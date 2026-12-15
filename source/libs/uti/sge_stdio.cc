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
#include "uti/sge_signal.h"
#include "uti/sge_stdio.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_Alloc.h"
#include "uti/ocs_strerror.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <string>
#include <thread>
#include <vector>

#include "msg_common.h"

#if defined(SOLARIS)
#   include "sge_smf.h"
#endif

static void addenv(const char *, const char *);

/**
 * @brief Put "key=value" into the environment
 *
 * The string is allocated with ocs::uti::c_alloc_uninit() and handed to `putenv()`, which makes it part of the
 * environment, so it is never released. Called in the sge_peopen() child.
 *
 * @param key the name of the variable
 * @param value its value
 * @return nothing
 */
static void addenv(const char *key, const char *value) {
   const size_t size = strlen(key) + strlen(value) + 2;
   char *str = ocs::uti::c_alloc_uninit<char>(size);
   if (!str) {
      return;
   }

   snprintf(str, size, "%s=%s", key, value);

   putenv(str);
   /* there is intentionally no ocs::uti::c_free(str) */
}

/**
 * @brief Write an error message of the sge_peopen() child to stderr
 *
 * Appends a newline to the message in err_str and writes it to file descriptor 2. A message
 * which fills the whole buffer gets its last character replaced by the newline. Called in
 * the child after fork(), so it uses neither the allocator nor the logging and debug macros.
 *
 * @param err_str buffer holding the message, the newline is appended in place
 * @param size size of the buffer err_str
 */
static void
sge_peopen_child_error(char *err_str, const size_t size) {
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
}

/**
 * @brief Report a failed exec() of the sge_peopen() child to the parent and terminate the child
 *
 * Writes errno of the failed exec() to the status pipe and leaves through _exit(127), the shell's
 * code for a command that could not be run. Called in the child after fork(): only write() and
 * _exit(), both async-signal-safe.
 *
 * @param status_fd write end of the status pipe
 */
[[noreturn]] static void
ocs_peopen_child_exec_failed(const int status_fd) {
   const int exec_errno = errno;
   if (write(status_fd, &exec_errno, sizeof(exec_errno)) != static_cast<ssize_t>(sizeof(exec_errno))) {
      // nothing we can do here - the parent then sees the exit code 127 in sge_peclose()
   }
   _exit(127);
}

/**
 * @brief Wait in the parent until the sge_peopen() child has exec'ed the shell or failed to
 *
 * Closes the write end of the status pipe and reads from its read end. A successful exec() closes
 * the child's write end (close-on-exec), so end of file means the shell runs - or that the child
 * left before the exec() with _exit(1), which the caller sees as exit code in sge_peclose(). An
 * errno value means the exec() failed: the child is reaped, all pipe ends are closed and the
 * failure is logged.
 *
 * @param pid process id of the child
 * @param status_fds the status pipe, both ends are closed on return
 * @param pipefds the three stdin/stdout/stderr pipes, closed only if the exec() failed
 * @param shell shell the child tried to exec, for the log message
 * @param command command the shell should have run, for the log message
 * @return true if the exec() did not fail, false if it failed and everything has been cleaned up
 */
static bool
ocs_peopen_parent_exec_ok(const pid_t pid, int status_fds[2], int pipefds[3][2], const char *shell,
                          const char *command) {
   DENTER(TOP_LAYER);
   close(status_fds[1]);
   int exec_errno = 0;
   const ssize_t got = ocs_read_full(status_fds[0], &exec_errno, sizeof(exec_errno));
   close(status_fds[0]);
   if (got != static_cast<ssize_t>(sizeof(exec_errno))) {
      DRETURN(true);
   }

   for (int i = 0; i < 3; i++) {
      close(pipefds[i][0]);
      close(pipefds[i][1]);
   }
   // the child terminates right after it wrote the status. A process that ignores SIGCHLD or sets
   // SA_NOCLDWAIT (qmaster) has its children reaped by the system, and POSIX allows waitpid() to block
   // there until all children terminated, so it is not called then.
   struct sigaction chld_action {};
   const bool auto_reap = sigaction(SIGCHLD, nullptr, &chld_action) == 0 &&
                          (chld_action.sa_handler == SIG_IGN || (chld_action.sa_flags & SA_NOCLDWAIT) != 0);
   if (!auto_reap) {
      while (waitpid(pid, nullptr, 0) == -1 && errno == EINTR) {
      }
   }
   ERROR(MSG_SYSTEM_EXECFAILED_SSS, shell, command, ocs_strerror(exec_errno));
   DRETURN(false);
}

/**
 * @brief Start a command in a shell, with pipes to its standard streams
 *
 * Like `popen`, but gives the caller all three streams, lets the command run as
 * another user, and returns the pid so the caller can control the process.
 * Close it again with #sge_peclose.
 *
 * The user is looked up before fork(). The child resets its signal state with
 * ocs_reset_signals_in_child() (CS-3343), sets up its streams, switches the user and execs the shell;
 * it leaves only through exec() or _exit(), never through exit(), which would run the atexit handlers
 * and static destructors of the parent in the copy. A failed exec() is reported to the parent through
 * a close-on-exec status pipe; the parent then reaps the child and returns -1.
 * A failure before the exec() makes the child write a message to its stderr and _exit(1), which the
 * caller sees as exit code 1 in #sge_peclose.
 *
 * @note MT-NOTE: sge_peopen() is not MT safe: the child calls initgroups() and, with @p user or
 *       @p env, allocates memory, which are not async-signal-safe. Use #sge_peopen_r in
 *       multi-threaded processes.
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
 * @return pid of the child (> 0); -1 if the user is unknown, a pipe or fork() failed or the shell
 *         could not be exec'ed. Exactly one process, the caller's, returns from the call.
 */
pid_t sge_peopen(const char *shell, int login_shell, const char *command,
                 const char *user, char **env, FILE **fp_in, FILE **fp_out,
                 FILE **fp_err, bool null_stderr) {
   DENTER(TOP_LAYER);
   pid_t pid;
   int pipefds[3][2];
   int status_fds[2];
   const char *not_root = MSG_SYSTEM_NOROOTRIGHTSTOSWITCHUSER;
   int i;
   char arg0[256];
   char err_str[256];
   int res;
   uid_t myuid;

   // look the user up before fork(): sge_getpwnam_r() is not async-signal-safe (CS-3286)
   struct passwd *pw = nullptr;
   struct passwd pw_struct{};
   std::vector<char> pw_buffer;
   if (user != nullptr) {
      pw_buffer.resize(get_pw_buffer_size());
      pw = sge_getpwnam_r(user, &pw_struct, pw_buffer.data(), pw_buffer.size());
      if (pw == nullptr) {
         ERROR(MSG_SYSTEM_NOUSERFOUND_SS, user, ocs_strerror(errno));
         DRETURN(-1);
      }
   }

   /* open pipes - close on failure */
   for (i = 0; i < 3; i++) {
      if (pipe(pipefds[i]) != 0) {
         while (--i >= 0) {
            close(pipefds[i][0]);
            close(pipefds[i][1]);
         }
         ERROR(MSG_SYSTEM_FAILOPENPIPES_SS, command, ocs_strerror(errno));
         DRETURN(-1);
      }
   }
   if (!ocs_pipe_cloexec(status_fds)) {
      ERROR(MSG_SYSTEM_FAILOPENPIPES_SS, command, ocs_strerror(errno));
      for (i = 0; i < 3; i++) {
         close(pipefds[i][0]);
         close(pipefds[i][1]);
      }
      DRETURN(-1);
   }

#if defined(SOLARIS)
   pid = sge_smf_contract_fork(err_str, 256);
#else
   pid = fork();
#endif
   if (pid == 0) {  /* child */
      // CS-3343: the command must not inherit the signal mask of the forking thread or an ignored
      // signal of the parent, see ocs_reset_signals_in_child()
      ocs_reset_signals_in_child();

      int keep_open[7];
      keep_open[0] = 0;
      keep_open[1] = 1;
      keep_open[2] = 2;
      keep_open[3] = pipefds[0][0];
      keep_open[4] = pipefds[1][1];
      keep_open[5] = pipefds[2][1];
      keep_open[6] = status_fds[1];
      sge_close_all_fds(keep_open, 7);
      /* shall we redirect stderr to /dev/null? */
      if (null_stderr) {
         /* open /dev/null */
         int fd = open("/dev/null", O_WRONLY);
         if (fd == -1) {
            snprintf(err_str, sizeof(err_str), MSG_ERROROPENINGFILEFORWRITING_SS, "/dev/null", ocs_strerror(errno));
            sge_peopen_child_error(err_str, sizeof(err_str));
            _exit(1);
         }

         /* set stderr to /dev/null */
         close(2);
         if (dup(fd) == -1) {
            /* we have a serious problem here - nothing we can do but exit */
            _exit(1);
         }

         /* we don't need the stderr the pipe - close it */
         close(pipefds[2][1]);
      } else {
         /* redirect stderr to the pipe */
         close(2);
         if (dup(pipefds[2][1]) == -1) {
            /* we have a serious problem here - nothing we can do but exit */
            _exit(1);
         }
      }

      /* redirect stdin and stdout to the pipes */
      close(0);
      close(1);
      if (dup(pipefds[0][0]) == -1 ||
          dup(pipefds[1][1]) == -1) {
         /* we have a serious problem here - nothing we can do but exit */
         _exit(1);
      }

      if (pw != nullptr) {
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
               _exit(1);
            }
            snprintf(err_str, sizeof(err_str), "%s %d\n", pw->pw_name, (int) pw->pw_gid);
            if (write(2, err_str, strlen(err_str)) != (ssize_t)strlen(err_str)) {
               /* TODO: required protocol step? If sending fails, exit? */
            }
            res = initgroups(pw->pw_name, pw->pw_gid);
            if (res) {
               snprintf(err_str, sizeof(err_str), MSG_SYSTEM_INITGROUPSFORUSERFAILED_ISS, res, user,
                        ocs_strerror(errno));
               sge_peopen_child_error(err_str, sizeof(err_str));
               _exit(1);
            }

            /* drop the primary group before the uid - initgroups() only sets the
             * supplementary groups, so without this setgid() the child would keep
             * the parent's (root) gid (CS-2333). Must precede setuid() while
             * we are still privileged. */
            if (setgid(pw->pw_gid)) {
               snprintf(err_str, sizeof(err_str), MSG_SYSTEM_SETGIDFAILED_g, pw->pw_gid);
               sge_peopen_child_error(err_str, sizeof(err_str));
               _exit(1);
            }

            if (setuid(pw->pw_uid)) {
               snprintf(err_str, sizeof(err_str), MSG_SYSTEM_SWITCHTOUSERFAILED_SS, user, ocs_strerror(errno));
               sge_peopen_child_error(err_str, sizeof(err_str));
               _exit(1);
            }
         }

         addenv("HOME", pw->pw_dir);
         addenv("SHELL", pw->pw_shell);
         addenv("USER", pw->pw_name);
         addenv("LOGNAME", pw->pw_name);
         addenv("PATH", SGE_DEFAULT_PATH);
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
      ocs_peopen_child_exec_failed(status_fds[1]);
   } /* end child */

   if (pid < 0) {
      for (i = 0; i < 3; i++) {
         close(pipefds[i][0]);
         close(pipefds[i][1]);
      }
      close(status_fds[0]);
      close(status_fds[1]);
#if defined(SOLARIS)
      if (pid < -1 && err_str) {
          ERROR(MSG_SMF_FORK_FAILED_SS, "sge_peopen()", err_str);
      }
#endif
      /* fork could have failed, report it */
      ERROR(MSG_SMF_FORK_FAILED_SS, "sge_peopen()", ocs_strerror(errno));
      DRETURN(-1);
   }

   if (!ocs_peopen_parent_exec_ok(pid, status_fds, pipefds, shell, command)) {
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
 * The child leaves only through exec() or _exit(), never through exit(), which would run the
 * atexit handlers and static destructors of the multi-threaded parent in the copy. Between fork()
 * and exec() it should call async-signal-safe functions only: the user, its groups and argv[0] are
 * prepared before fork(), and the child redirects its streams, switches the credentials with plain
 * system calls and execs. Known exception: sge_close_all_fds() reads the descriptor list from
 * /proc, which allocates memory and runs the DENTER/DPRINTF debug macros. A failed exec() is
 * reported to the parent through a close-on-exec status pipe; the parent then reaps the child,
 * closes the pipes, logs the error and returns -1. A failure before the exec() makes the child
 * _exit(1), which the caller sees as exit code 1 in
 * sge_peclose().
 *
 * @note MT-NOTE: sge_peopen_r() is MT safe when @p env is nullptr. With @p env the child calls
 *       putenv() and allocates memory, which are not async-signal-safe.
 *
 * @param[in]  shell       shell to exec (argv[0] is built before fork() into a std::string, the child only
 *                         reads it)
 * @param[in]  login_shell if true, prefix argv[0] with '-' to make it a login shell
 * @param[in]  command     command string passed as `-c command`
 * @param[in]  user        user to switch to before exec (root only); may be nullptr
 * @param[in]  env         extra environment for the child; nullptr keeps it reentrant
 * @param[out] fp_in       child stdin stream
 * @param[out] fp_out      child stdout stream
 * @param[out] fp_err      child stderr stream
 * @param[in]  null_stderr if true, redirect the child's stderr to /dev/null
 * @return child process id (> 0) on success; -2 if switching to @p user needs root rights the
 *         process does not have; -1 on any other error, including a failed exec() of @p shell.
 *         Exactly one process, the caller's, returns from the call.
 *
 * @see sge_peclose(), sge_peopen()
 */
pid_t sge_peopen_r(const char *shell, int login_shell, const char *command,
                   const char *user, char **env, FILE **fp_in, FILE **fp_out,
                   FILE **fp_err, bool null_stderr) {
   DENTER(TOP_LAYER);

   pid_t pid;
   int pipefds[3][2];
   int status_fds[2];
   int i;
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
         ERROR(MSG_SYSTEM_FAILOPENPIPES_SS, command, ocs_strerror(errno));
         DRETURN(-1);
      }
   }
   if (!ocs_pipe_cloexec(status_fds)) {
      ERROR(MSG_SYSTEM_FAILOPENPIPES_SS, command, ocs_strerror(errno));
      for (i = 0; i < 3; i++) {
         close(pipefds[i][0]);
         close(pipefds[i][1]);
      }
      DRETURN(-1);
   }

   /*
    * set arg0 for exec call correctly to that
    * either a normal shell or a login shell will be started
    */
   // argv[0] is built here, before fork(): shell is conceptually a configurable path (CS-2356, CWE-121),
   // and the child must not allocate, it only reads arg0 in its copy of the memory
   std::string arg0 = login_shell ? "-" : "";
   arg0.append(shell);
   DPRINTF("arg0 = %s\n", arg0.c_str());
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
         ERROR(MSG_SYSTEM_NOUSERFOUND_SS, user, ocs_strerror(errno));
         for (i = 0; i < 3; i++) {
            close(pipefds[i][0]);
            close(pipefds[i][1]);
         }
         close(status_fds[0]);
         close(status_fds[1]);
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
            close(status_fds[0]);
            close(status_fds[1]);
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
               close(status_fds[0]);
               close(status_fds[1]);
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
       * command and everything it starts can be signalled and see SIGPIPE.
       */
      ocs_reset_signals_in_child();

      /*
       * close all fd's except that ones mentioned in keep_open 
       */
      int keep_open[7];
      keep_open[0] = 0;
      keep_open[1] = 1;
      keep_open[2] = 2;
      keep_open[3] = pipefds[0][0];
      keep_open[4] = pipefds[1][1];
      keep_open[5] = pipefds[2][1];
      keep_open[6] = status_fds[1];
      sge_close_all_fds(keep_open, 7);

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
               _exit(1);
            }
            close(pipefds[2][1]);
         } else {
            _exit(1);
         }
      } else {
         close(2);
         if (dup(pipefds[2][1]) == -1) {
            _exit(1);
         }
      }

      /* 
       * redirect stdin and stdout to the pipes 
       */
      close(0);
      close(1);
      if (dup(pipefds[0][0]) == -1 ||
          dup(pipefds[1][1]) == -1) {
         _exit(1);
      }

      if (switch_user) {
         /* CS-3309: become root (the real uid root allows it), then set the supplementary groups,
          * the primary group (CS-2333) and last the uid, which sets the real, effective and saved
          * uid. seteuid(), setgroups(), setgid() and setuid() are system calls, safe after fork(). */
         if (geteuid() != SGE_SUPERUSER_UID && seteuid(SGE_SUPERUSER_UID) != 0) {
            _exit(1);
         }
         if (setgroups(groups.size(), groups.data()) != 0) {
            _exit(1);
         }
         if (setgid(tgid)) {
            _exit(1);
         }
         if (setuid(tuid)) {
            _exit(1);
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
      execlp(shell, arg0.c_str(), "-c", command, nullptr);
      ocs_peopen_child_exec_failed(status_fds[1]);
   }

   if (pid < 0) {
      for (i = 0; i < 3; i++) {
         close(pipefds[i][0]);
         close(pipefds[i][1]);
      }
      close(status_fds[0]);
      close(status_fds[1]);
#if defined(SOLARIS)
      if (pid < -1 && err_str) {
          ERROR(MSG_SMF_FORK_FAILED_SS, "sge_peopen()", err_str);
      }
#endif
      DRETURN(-1);
   }

   if (!ocs_peopen_parent_exec_ok(pid, status_fds, pipefds, shell, command)) {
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

