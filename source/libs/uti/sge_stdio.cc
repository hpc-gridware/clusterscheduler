/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *   Copyright: 2001 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief stdio helpers, including popen/pclose with process control
 */
#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <sys/resource.h>
#include <sys/wait.h>
#include <grp.h>
#include <pwd.h>
#include <csignal>
#include <fcntl.h>

#include "uti/msg_utilib.h"
#include "uti/sge_log.h"
#include "uti/sge_os.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <thread>
#include <vector>

#include "msg_common.h"

#if defined(SOLARIS)
#   include "sge_smf.h"
#endif

#ifdef NO_SGE_COMPILE_DEBUG
#   undef SGE_EXIT
#   define sge_exit(x)     exit(x)
#endif

static void addenv(const char *, const char *);

static void addenv(const char *key, const char *value) {
   char *str;

   str = sge_malloc(strlen(key) + strlen(value) + 2);
   if (!str) {
      return;
   }

   strcpy(str, key);
   strcat(str, "=");
   strcat(str, value);

   putenv(str);
   /* there is intentionally no sge_free(&str) */
}

/**
 * @brief Write an error message of the sge_peopen() child to stderr
 *
 * Appends a newline to the message in err_str and writes it to file descriptor 2. A message
 * which fills the whole buffer gets its last character replaced by the newline. Called in
 * the child after fork(), so nothing is allocated.
 *
 * @param err_str buffer holding the message, the newline is appended in place
 * @param size size of the buffer err_str
 */
static void
sge_peopen_child_error(char *err_str, size_t size) {
   DENTER(TOP_LAYER);
   size_t len = strlen(err_str);
   if (len + 1 < size) {
      err_str[len++] = '\n';
      err_str[len] = '\0';
   } else if (len > 0) {
      err_str[len - 1] = '\n';
   }
   if (write(2, err_str, len) != static_cast<ssize_t>(len)) {
      // nothing we can do here - the child is about to exit anyway
   }
   DRETURN_VOID;
}

/* 
 * TODO: CLEANUP
 *
 * This function is DEPRECATED and should be removed with the next
 * major release.
 *
 * This function can't be used in multi threaded environments because it
 * might cause a deadlock in the executing qmaster thread.
 * Use sge_peopen_r() instead.
 */
/** @brief Start a command in a shell, with pipes to its standard streams
 *
 * Like `popen`, but gives the caller all three streams, lets the command run as
 * another user, and returns the pid so the caller can control the process.
 * Close it again with #sge_peclose.
 *
 * @param shell shell to run the command in
 * @param login_shell start the shell as a login shell
 * @param command the command line to run
 * @param user user to run as, or nullptr to stay the current one
 * @param env environment for the child, nullptr to inherit
 * @param[out] fp_in receives the pipe writing to the child's stdin
 * @param[out] fp_out receives the pipe reading the child's stdout
 * @param[out] fp_err receives the pipe reading the child's stderr
 * @param null_stderr send the child's stderr to /dev/null instead of @p fp_err
 * @return pid of the child, or -1 on error
 */
pid_t sge_peopen(const char *shell, int login_shell, const char *command,
                 const char *user, char **env, FILE **fp_in, FILE **fp_out,
                 FILE **fp_err, bool null_stderr) {
   DENTER(TOP_LAYER);
   pid_t pid;
   int pipefds[3][2];
   const char *could_not = MSG_SYSTEM_EXECBINSHFAILED;
   const char *not_root = MSG_SYSTEM_NOROOTRIGHTSTOSWITCHUSER;
   int i;
   char arg0[256];
   char err_str[256];
   int res;
   uid_t myuid;

   /* open pipes - close on failure */
   for (i = 0; i < 3; i++) {
      if (pipe(pipefds[i]) != 0) {
         while (--i >= 0) {
            close(pipefds[i][0]);
            close(pipefds[i][1]);
         }
         ERROR(SGE_EVENT, MSG_SYSTEM_FAILOPENPIPES_SS, command, strerror(errno));
         DRETURN(-1);
      }
   }

#if defined(SOLARIS)
   pid = sge_smf_contract_fork(err_str, 256);
#else
   pid = fork();
#endif
   if (pid == 0) {  /* child */
      int keep_open[6];
      keep_open[0] = 0;
      keep_open[1] = 1;
      keep_open[2] = 2;
      keep_open[3] = pipefds[0][0];
      keep_open[4] = pipefds[1][1];
      keep_open[5] = pipefds[2][1];
      sge_close_all_fds(keep_open, 6);
      /* shall we redirect stderr to /dev/null? */
      if (null_stderr) {
         /* open /dev/null */
         int fd = open("/dev/null", O_WRONLY);
         if (fd == -1) {
            snprintf(err_str, sizeof(err_str), MSG_ERROROPENINGFILEFORWRITING_SS, "/dev/null", strerror(errno));
            sge_peopen_child_error(err_str, sizeof(err_str));
            sge_exit(1);
         }

         /* set stderr to /dev/null */
         close(2);
         if (dup(fd) == -1) {
            /* we have a serious problem here - nothing we can do but exit */
            sge_exit(1);
         }

         /* we don't need the stderr the pipe - close it */
         close(pipefds[2][1]);
      } else {
         /* redirect stderr to the pipe */
         close(2);
         if (dup(pipefds[2][1]) == -1) {
            /* we have a serious problem here - nothing we can do but exit */
            sge_exit(1);
         }
      }

      /* redirect stdin and stdout to the pipes */
      close(0);
      close(1);
      if (dup(pipefds[0][0]) == -1 ||
          dup(pipefds[1][1]) == -1) {
         /* we have a serious problem here - nothing we can do but exit */
         sge_exit(1);
      }

      if (user) {
         struct passwd *pw;
         struct passwd pw_struct{};
         char *buffer;
         int size;

         size = get_pw_buffer_size();
         buffer = sge_malloc(size);
         SGE_ASSERT(buffer != nullptr);
         if (!(pw = sge_getpwnam_r(user, &pw_struct, buffer, size))) {
            snprintf(err_str, sizeof(err_str), MSG_SYSTEM_NOUSERFOUND_SS, user, strerror(errno));
            sge_peopen_child_error(err_str, sizeof(err_str));
            sge_free(&buffer);
            sge_exit(1);
         }

         myuid = geteuid();
         if (myuid != pw->pw_uid) {
            /* Only change user if we differ from the wanted user */
            if (myuid != SGE_SUPERUSER_UID) {
               // strlen, not sizeof(const char*) which is the 8-byte pointer
               // size and truncates the message (CS-2360, CWE-467).
               const size_t not_root_len = strlen(not_root);
               if (write(2, not_root, not_root_len) != static_cast<ssize_t>(not_root_len)) {
                  /* nothing we can do here - we are anyway about to exit */
               }
               sge_free(&buffer);
               sge_exit(1);
            }
            snprintf(err_str, sizeof(err_str), "%s %d\n", pw->pw_name, (int) pw->pw_gid);
            if (write(2, err_str, strlen(err_str)) != (ssize_t)strlen(err_str)) {
               /* TODO: required protocol step? If sending fails, exit? */
            }
            res = initgroups(pw->pw_name, pw->pw_gid);
            if (res) {
               snprintf(err_str, sizeof(err_str), MSG_SYSTEM_INITGROUPSFORUSERFAILED_ISS, res, user, strerror(errno));
               sge_peopen_child_error(err_str, sizeof(err_str));
               sge_free(&buffer);
               sge_exit(1);
            }

            /* drop the primary group before the uid - initgroups() only sets the
             * supplementary groups, so without this setgid() the child would keep
             * the parent's (root) gid (CS-2333). Must precede setuid() while
             * we are still privileged. */
            if (setgid(pw->pw_gid)) {
               snprintf(err_str, sizeof(err_str), MSG_SYSTEM_SETGIDFAILED_g, pw->pw_gid);
               sge_peopen_child_error(err_str, sizeof(err_str));
               sge_free(&buffer);
               sge_exit(1);
            }

            if (setuid(pw->pw_uid)) {
               snprintf(err_str, sizeof(err_str), MSG_SYSTEM_SWITCHTOUSERFAILED_SS, user, strerror(errno));
               sge_peopen_child_error(err_str, sizeof(err_str));
               sge_free(&buffer);
               sge_exit(1);
            }
         }

         addenv("HOME", pw->pw_dir);
         addenv("SHELL", pw->pw_shell);
         addenv("USER", pw->pw_name);
         addenv("LOGNAME", pw->pw_name);
         addenv("PATH", SGE_DEFAULT_PATH);

         sge_free(&buffer);
      }

      // bounded build of argv[0]; shell is conceptually a configurable path, so
      // never strcat it into the fixed arg0[256] (CS-2356, CWE-121). A
      // pathological shell path is truncated instead of overflowing the stack.
      snprintf(arg0, sizeof(arg0), "%s%s", login_shell ? "-" : "", shell);

      if (env) {
         for (; *env; env++) {
            putenv(*env);
         }
      }

      execlp(shell, arg0, "-c", command, nullptr);

      // strlen, not sizeof(const char*) which is the 8-byte pointer size and
      // truncates the message (CS-2360, CWE-467).
      const size_t could_not_len = strlen(could_not);
      if (write(2, could_not, could_not_len) != static_cast<ssize_t>(could_not_len)) {
         /* nothing we can do here - we are anyway about to exit */
      }
      sge_exit(1);
   } /* end child */

   if (pid < 0) {
      for (i = 0; i < 3; i++) {
         close(pipefds[i][0]);
         close(pipefds[i][1]);
      }
#if defined(SOLARIS)
      if (pid < -1 && err_str) {
          ERROR(MSG_SMF_FORK_FAILED_SS, "sge_peopen()", err_str);
      }
#endif
      /* fork could have failed, report it */
      ERROR(MSG_SMF_FORK_FAILED_SS, "sge_peopen()", strerror(errno));
      DRETURN(-1);
   }

   /* close the childs ends of the pipes */
   close(pipefds[0][0]);
   close(pipefds[1][1]);
   close(pipefds[2][1]);

   /* return filehandles for stdin and stdout */
   *fp_in = fdopen(pipefds[0][1], "a");
   *fp_out = fdopen(pipefds[1][0], "r");

   /* is stderr redirected to /dev/null? */
   if (null_stderr) {
      /* close the pipe and return nullptr as filehandle */
      close(pipefds[2][0]);
      *fp_err = nullptr;
   } else {
      /* return filehandle for stderr */
      *fp_err = fdopen(pipefds[2][0], "r");
   }

   DRETURN(pid);
}

/**
 * @brief Advanced popen() variant: run @p command under @p shell with pipes.
 *
 * Like sge_peopen() but reentrant as long as @p env is not provided, so it can
 * be used from multi-threaded processes (e.g. qmaster) in that case. Forks a
 * child that execs `shell -c command`, optionally as a login shell and/or as a
 * different user (root only), and returns the pipe streams. File descriptors
 * must be closed with sge_peclose().
 *
 * @note MT-NOTE: sge_peopen_r() is MT safe when @p env is nullptr.
 * @note DO NOT ADD ASYNC-SIGNAL-UNSAFE FUNCTIONS BETWEEN FORK AND EXEC: this is
 *       used in the multithreaded qmaster and could otherwise deadlock a thread.
 *
 * @param[in]  shell       shell to exec (argv[0] is built bounded into arg0[256])
 * @param[in]  login_shell if true, prefix argv[0] with '-' to make it a login shell
 * @param[in]  command     command string passed as `-c command`
 * @param[in]  user        user to switch to before exec (root only); may be nullptr
 * @param[in]  env         extra environment for the child; nullptr keeps it reentrant
 * @param[out] fp_in       child stdin stream
 * @param[out] fp_out      child stdout stream
 * @param[out] fp_err      child stderr stream
 * @param[in]  null_stderr if true, redirect the child's stderr to /dev/null
 * @return child process id on success, -1 on error
 *
 * @see sge_peclose(), sge_peopen()
 */
pid_t sge_peopen_r(const char *shell, int login_shell, const char *command,
                   const char *user, char **env, FILE **fp_in, FILE **fp_out,
                   FILE **fp_err, bool null_stderr) {
   DENTER(TOP_LAYER);

   pid_t pid;
   int pipefds[3][2];
   int i;
   char arg0[256];
#if defined(SOLARIS)
   char err_str[256];
#endif
   // pw points into pw_struct and pw_buffer; both live until the function returns, so the child after
   // fork() still finds the user's entry in its copy of the memory
   struct passwd *pw = nullptr;
   struct passwd pw_struct {};
   std::vector<char> pw_buffer;
   uid_t tuid = geteuid();
   gid_t tgid = (gid_t) -1;
   // CS-3309: the credentials are changed in the child only. The effective ids belong to the process,
   // switching to root here made every thread of qmaster run as root until the switch back.
   bool switch_user = false;
   std::vector<gid_t> groups;

   /* 
    * open pipes - close on failure 
    */
   for (i = 0; i < 3; i++) {
      if (pipe(pipefds[i]) != 0) {
         while (--i >= 0) {
            close(pipefds[i][0]);
            close(pipefds[i][1]);
         }
         ERROR(MSG_SYSTEM_FAILOPENPIPES_SS, command, strerror(errno));
         DRETURN(-1);
      }
   }

   /*
    * set arg0 for exec call correctly to that
    * either a normal shell or a login shell will be started
    */
   // bounded build of argv[0]; shell is conceptually a configurable path, so
   // never strcat it into the fixed arg0[256] (CS-2356, CWE-121). A pathological
   // shell path is truncated instead of overflowing the stack.
   snprintf(arg0, sizeof(arg0), "%s%s", login_shell ? "-" : "", shell);
   DPRINTF("arg0 = %s\n", arg0);
   DPRINTF("arg1 = -c\n");
   DPRINTF("arg2 = %s\n", command);


   /*
    * prepare the change of the user which might be done after fork()
    * if a user name is provided.
    *
    * this has to be done before the fork() afterwards it might cause
    * a deadlock of the child because getpwnam() is not async-thread safe.
    */
   if (user) {
      pw_buffer.resize(get_pw_buffer_size());

      /*
       * get information about the target user
       */
      pw = sge_getpwnam_r(user, &pw_struct, pw_buffer.data(), pw_buffer.size());
      if (pw == nullptr) {
         ERROR(MSG_SYSTEM_NOUSERFOUND_SS, user, strerror(errno));
         for (i = 0; i < 3; i++) {
            close(pipefds[i][0]);
            close(pipefds[i][1]);
         }
         DRETURN(-1);
      }

      DPRINTF("was able to resolve user\n");

      /*
       * CS-3309: switch whenever the real or the effective uid differs from the target user:
       * qmaster runs with the real uid root and the effective uid of the admin user, and a child
       * that kept the real uid root could become root again.
       */
      if (getuid() != pw->pw_uid || geteuid() != pw->pw_uid) {
         if (getuid() != SGE_SUPERUSER_UID && geteuid() != SGE_SUPERUSER_UID) {
            DPRINTF("only root is allowed to switch to a different user\n");
            ERROR(SFNMAX, MSG_SYSTEM_NOROOTRIGHTSTOSWITCHUSER);
            for (i = 0; i < 3; i++) {
               close(pipefds[i][0]);
               close(pipefds[i][1]);
            }
            DRETURN(-2);
         }

         /*
          * The supplementary groups are looked up here and set in the child with setgroups(), a plain
          * system call. initgroups() in the parent gave qmaster the groups of the JSV user for good,
          * and in the child of a multi-threaded process it could deadlock, as it reads the group
          * database. A failure is returned instead of terminating the process.
          */
         int ngroups = 32;
         groups.resize(ngroups);
         while (getgrouplist(pw->pw_name, pw->pw_gid, groups.data(), &ngroups) == -1) {
            if (ngroups <= static_cast<int>(groups.size()) || ngroups > 65536) {
               ERROR(MSG_SYSTEM_INITGROUPSFORUSERFAILED_ISS, -1, user, "getgrouplist() failed");
               for (i = 0; i < 3; i++) {
                  close(pipefds[i][0]);
                  close(pipefds[i][1]);
               }
               DRETURN(-1);
            }
            groups.resize(ngroups);
         }
         groups.resize(ngroups);
         switch_user = true;
      }
      DPRINTF("user = %s\n", user);
      if (pw != nullptr) {
         tuid = pw->pw_uid;
         tgid = pw->pw_gid;
         DPRINTF("target uid = %d\n", (int) tuid);
      }
   }

   DPRINTF("Now process will fork\n");

#if defined(SOLARIS)
   pid = sge_smf_contract_fork(err_str, 256);
#else
   pid = fork();
#endif

   /* 
    * in the child pid is 0 
    */
   if (pid == 0) {
      /*
       * CS-3317: the threads of qmaster block all signals, and a child inherits the mask of the
       * thread that forked it. Unblock all signals and reset the dispositions, so that the
       * command and everything it starts can be signalled and see SIGPIPE. sigprocmask() and
       * sigaction() are async-signal-safe.
       */
      sigset_t no_signals;
      sigemptyset(&no_signals);
      sigprocmask(SIG_SETMASK, &no_signals, nullptr);
      struct sigaction default_action {};
      default_action.sa_handler = SIG_DFL;
      sigemptyset(&default_action.sa_mask);
      for (int sig = 1; sig < NSIG; sig++) {
         if (sig != SIGKILL && sig != SIGSTOP) {
            sigaction(sig, &default_action, nullptr);
         }
      }

      /*
       * close all fd's except that ones mentioned in keep_open 
       */
      int keep_open[6];
      keep_open[0] = 0;
      keep_open[1] = 1;
      keep_open[2] = 2;
      keep_open[3] = pipefds[0][0];
      keep_open[4] = pipefds[1][1];
      keep_open[5] = pipefds[2][1];
      sge_close_all_fds(keep_open, 6);

      /* 
       * shall we redirect stderr to /dev/null? Then
       *    - open "/dev/null"
       *    - set stderr to "dev/null"
       *    - close the stderr-pipe
       * otherwise
       *    - redirect stderr to the pipe
       */
      if (null_stderr) {
         int fd = open("/dev/null", O_WRONLY);

         if (fd != -1) {
            close(2);
            if (dup(fd) == -1) {
               sge_exit(1);
            }
            close(pipefds[2][1]);
         } else {
            sge_exit(1);
         }
      } else {
         close(2);
         if (dup(pipefds[2][1]) == -1) {
            sge_exit(1);
         }
      }

      /* 
       * redirect stdin and stdout to the pipes 
       */
      close(0);
      close(1);
      if (dup(pipefds[0][0]) == -1 ||
          dup(pipefds[1][1]) == -1) {
         sge_exit(1);
      }

      if (switch_user) {
         /* CS-3309: become root (the real uid root allows it), then set the supplementary groups,
          * the primary group (CS-2333) and last the uid, which sets the real, effective and saved
          * uid. seteuid(), setgroups(), setgid() and setuid() are system calls, safe after fork(). */
         if (geteuid() != SGE_SUPERUSER_UID && seteuid(SGE_SUPERUSER_UID) != 0) {
            sge_exit(1);
         }
         if (setgroups(groups.size(), groups.data()) != 0) {
            sge_exit(1);
         }
         if (setgid(tgid)) {
            sge_exit(1);
         }
         if (setuid(tuid)) {
            sge_exit(1);
         }
      }

      /*
       * set the environment if we got one as argument
       */
      if (env != nullptr) {
         if (pw != nullptr) {
            addenv("HOME", pw->pw_dir);
            addenv("SHELL", pw->pw_shell);
            addenv("USER", pw->pw_name);
            addenv("LOGNAME", pw->pw_name);
         }
         addenv("PATH", SGE_DEFAULT_PATH);
         for (; *env; env++) {
            putenv(*env);
         }
      }
      execlp(shell, arg0, "-c", command, nullptr);
   }

   if (pid < 0) {
      for (i = 0; i < 3; i++) {
         close(pipefds[i][0]);
         close(pipefds[i][1]);
      }
#if defined(SOLARIS)
      if (pid < -1 && err_str) {
          ERROR(MSG_SMF_FORK_FAILED_SS, "sge_peopen()", err_str);
      }
#endif
      DRETURN(-1);
   }

   /* close the childs ends of the pipes */
   close(pipefds[0][0]);
   close(pipefds[1][1]);
   close(pipefds[2][1]);

   /* return filehandles for stdin and stdout */
   *fp_in = fdopen(pipefds[0][1], "a");
   *fp_out = fdopen(pipefds[1][0], "r");

   /* is stderr redirected to /dev/null? */
   if (null_stderr) {
      /* close the pipe and return nullptr as filehandle */
      close(pipefds[2][0]);
      *fp_err = nullptr;
   } else {
      /* return filehandle for stderr */
      *fp_err = fdopen(pipefds[2][0], "r");
   }

   DRETURN(pid);
}

/**
 * @brief pclose() counterpart for #sge_peopen
 *
 * Closes the three streams handed out by #sge_peopen and reaps the child.
 *
 * Without @p timeout the call blocks until the child exits. With @p timeout it
 * polls the child with `waitpid(WNOHANG)`, sleeping 1 ms between the first polls
 * and doubling the pause up to 50 ms, until @p timeout->tv_sec seconds have
 * passed on the monotonic clock (`tv_usec` is ignored). Then the child is killed
 * with `SIGKILL` and the call blocks until it is reaped. A child that exits
 * right after its streams were closed, like a JSV after `QUIT`, is reaped within
 * milliseconds instead of after a full second (CS-960). @p timeout is not
 * modified. A wait interrupted by a signal is repeated.
 *
 * @param pid process id returned by #sge_peopen
 * @param fp_in the child's stdin stream, or nullptr
 * @param fp_out the child's stdout stream, or nullptr
 * @param fp_err the child's stderr stream, or nullptr
 * @param timeout seconds to wait for the child before it is killed, 0 to kill
 *                it at once if it has not exited yet, or nullptr to wait
 *                indefinitely
 *
 * @return exit code of the command, or -1 if it was terminated by a signal or
 *         the wait failed
 *
 * @note MT-NOTE: sge_peclose() is MT safe
 *
 * @see #sge_peopen
 */
int sge_peclose(pid_t pid, FILE *fp_in, FILE *fp_out, FILE *fp_err,
                struct timeval *timeout) {
   DENTER(TOP_LAYER);

   int i, status;

   if (fp_in != nullptr) {
      FCLOSE(fp_in);
   }
   if (fp_out != nullptr) {
      FCLOSE(fp_out);
   }
   if (fp_err != nullptr) {
      FCLOSE(fp_err);
   }

   {
      // poll in short steps: a child that exits right away must not cost a full second (CS-960)
      constexpr std::chrono::milliseconds first_pause{1};
      constexpr std::chrono::milliseconds max_pause{50};
      bool polling = timeout != nullptr;
      const auto deadline = std::chrono::steady_clock::now() +
                            std::chrono::seconds(polling ? std::max<time_t>(timeout->tv_sec, 0) : 0);
      auto pause = first_pause;
      do {
         i = waitpid(pid, &status, polling ? WNOHANG : 0);
         if (i == -1) {
            if (errno == EINTR) {
               continue; // a signal interrupted the wait, the child still has to be reaped
            }
            DRETURN(-1);
         }
         if (i == 0) { /* not yet exited */
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
               DPRINTF("killing\n");
               polling = false;
               kill(pid, SIGKILL);
            } else {
               const auto left = std::chrono::ceil<std::chrono::milliseconds>(deadline - now);
               std::this_thread::sleep_for(std::min(pause, left));
               pause = std::min(pause * 2, max_pause);
            }
         }
      } while (i != pid);
   }

   if (status & 0xff) {    /* terminated by signal */
      DRETURN(-1);
   }

   DRETURN((status & 0xff00) >> 8);  /* return exitcode */
   FCLOSE_ERROR:
   return -1;
}

/** @brief Print one option and its explanation, for a usage message
 *
 * @param fp where to print
 * @param option the option as the user would type it
 * @param meaning what it does, or nullptr to print the option alone
 */
void
print_option_syntax(FILE *fp, const char *option, const char *meaning) {
   if (!meaning)
      fprintf(fp, "   %s\n", option);
   else
      fprintf(fp, "   %-40.40s %s\n", option, meaning);
}

/** @brief Is a stream still connected to the expected descriptor?
 *
 * Detects that stdout or stderr was closed or redirected behind the program's
 * back, which would otherwise make later output go somewhere unexpected.
 *
 * @param file the stream to check
 * @param fd the descriptor it should be attached to
 * @return true when @p file still refers to @p fd
 */
bool sge_check_stdout_stream(FILE *file, int fd) {
   if (fileno(file) != fd) {
      return false;
   }

   if (fprintf(file, "%s", "") < 0) {
      return false;
   }

   return true;
}

