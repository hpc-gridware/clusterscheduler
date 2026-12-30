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
 * @brief Sending a message to a list of recipients through the configured mailer
 */
#include <unistd.h>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <sys/types.h>
#include <sys/wait.h>
#include <cstdlib>
#include <cctype>
#include <grp.h>
#include <optional>
#include <pwd.h>
#include <string>
#include <vector>

#include "uti/sge_log.h"
#include "uti/sge_os.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_signal.h"
#include "uti/sge_stdio.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_mailrec.h"
#include "sgeobj/tom/ocs_tom_AN.h"
#include "sgeobj/tom/ocs_tom_MR.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "mail.h"
#include "msg_common.h"
#include "msg_daemons_common.h"

// not declared by <unistd.h> on every platform (FreeBSD), CS-3803
extern char **environ;

#if defined(SOLARIS)
#   include "uti/sge_smf.h"
#endif

/** @brief Seconds a mailer may run before it is killed, see ocs_mail_set_timeout() */
static int ocs_mail_timeout = 60;

/** @brief Set how long a mailer may run before it is killed
 *
 * The daemons keep the default of 60 seconds; the module test shortens it.
 *
 * @param seconds the limit in seconds, values below 1 are taken as 1
 */
void ocs_mail_set_timeout(const int seconds) {
   ocs_mail_timeout = seconds < 1 ? 1 : seconds;
}

/** @brief Split the configured mailer into the optional user and the path
 *
 * The value has the form `[user@]path`. A value which starts with a "/" is a path, also if it
 * contains an "@". The user ends at the first "@" which is followed by the "/" of the path. A value
 * without any "@" is taken as a path; whether the path is absolute is not checked here.
 *
 * @param value the value of the configuration parameter mailer, may be nullptr
 * @param user receives the user, empty if the value contains none
 * @param path receives the path
 * @return true on success, false if the value is not of this form
 *
 * @note MT-NOTE: ocs_mailer_split() is MT safe
 */
bool
ocs_mailer_split(const char *value, std::string &user, std::string &path) {
   DENTER(TOP_LAYER);

   user.clear();
   path.clear();
   if (value == nullptr || *value == '\0') {
      DRETURN(false);
   }

   const std::string mailer{value};
   if (mailer[0] == '/' || mailer.find('@') == std::string::npos) {
      path = mailer;
      DRETURN(true);
   }

   const size_t end = mailer.find("@/");
   if (end == std::string::npos || end == 0) {
      DRETURN(false);
   }
   for (size_t i = 0; i < end; i++) {
      if (isspace(static_cast<unsigned char>(mailer[i])) || mailer[i] == '/') {
         DRETURN(false);
      }
   }
   user = mailer.substr(0, end);
   path = mailer.substr(end + 1);
   DRETURN(true);
}

/** @brief Build the environment of a mailer which is started as another user
 *
 * The environment of the daemon, with `HOME`, `SHELL`, `USER` and `LOGNAME` of the user: a mail
 * program reads its start-up file from the home directory, which must not be the one of root.
 *
 * @param pw the user
 * @return the environment as "NAME=value" strings
 */
static std::vector<std::string>
ocs_mailer_build_env(const struct passwd &pw) {
   DENTER(TOP_LAYER);

   const std::vector<std::string> replaced{"HOME=", "SHELL=", "USER=", "LOGNAME="};
   std::vector<std::string> env;
   for (char **entry = environ; entry != nullptr && *entry != nullptr; entry++) {
      bool keep = true;
      for (const auto &name : replaced) {
         if (strncmp(*entry, name.c_str(), name.size()) == 0) {
            keep = false;
            break;
         }
      }
      if (keep) {
         env.emplace_back(*entry);
      }
   }
   env.push_back(replaced[0] + (pw.pw_dir != nullptr ? pw.pw_dir : "/"));
   env.push_back(replaced[1] + (pw.pw_shell != nullptr ? pw.pw_shell : ""));
   env.push_back(replaced[2] + pw.pw_name);
   env.push_back(replaced[3] + pw.pw_name);
   DRETURN(env);
}

/** @brief Prepare starting the configured mailer (CS-3734)
 *
 * Splits the value and looks up the user, its groups and its environment. This is done before the
 * mail children are forked: a lookup in the child of a multi-threaded process could deadlock.
 *
 * A daemon which was not started by root cannot switch to another user. It ignores the user and
 * starts the mailer as the user it runs as, which is not a privileged one.
 *
 * @param value the value of the configuration parameter mailer
 * @param mailer receives what is needed to start the mailer
 * @return true on success, false after logging the reason: no mail may be sent then, in particular
 *         not with the ids of the daemon
 *
 * @note MT-NOTE: ocs_mailer_prepare() is MT safe
 */
bool
ocs_mailer_prepare(const char *value, ocs_mailer &mailer) {
   DENTER(TOP_LAYER);

   mailer = ocs_mailer{};
   std::string user;
   if (!ocs_mailer_split(value, user, mailer.path)) {
      ERROR(MSG_MAIL_MAILERFORMAT_S, value != nullptr ? value : "");
      DRETURN(false);
   }
   if (user.empty()) {
      DRETURN(true);
   }
   if (!sge_is_start_user_superuser()) {
      DPRINTF("not started by root: ignoring the user %s of the mailer\n", user.c_str());
      DRETURN(true);
   }

   struct passwd pw_struct{};
   std::vector<char> buffer(get_pw_buffer_size());
   int lookup_error = 0;
   const struct passwd *pw = sge_getpwnam_r(user.c_str(), &pw_struct, buffer.data(), buffer.size(),
                                            &lookup_error);
   if (pw == nullptr) {
      if (lookup_error != 0) {
         ERROR(MSG_MAIL_MAILERUSER_SS, user.c_str(), ocs_strerror(lookup_error));
      } else {
         ERROR(MSG_MAIL_MAILERUSERUNKNOWN_S, user.c_str());
      }
      DRETURN(false);
   }

   int ngroups = 32;
   mailer.groups.resize(ngroups);
   while (getgrouplist(pw->pw_name, pw->pw_gid, mailer.groups.data(), &ngroups) == -1) {
      if (ngroups <= static_cast<int>(mailer.groups.size()) || ngroups > 65536) {
         ERROR(MSG_MAIL_MAILERUSER_SS, user.c_str(), "getgrouplist() failed");
         DRETURN(false);
      }
      mailer.groups.resize(ngroups);
   }
   mailer.groups.resize(ngroups);
   mailer.uid = pw->pw_uid;
   mailer.gid = pw->pw_gid;
   mailer.env = ocs_mailer_build_env(*pw);
   mailer.user = user;
   DRETURN(true);
}

/** @brief Send one message to every recipient in a list
 *
 * @param progid which daemon is sending, unused
 * @param user_list mail recipients list (MR), may be an empty handle
 * @param subj subject line
 * @param buf message contents
 * @param mail_type what the mail is about, used in the log
 */
void mail_to_users([[maybe_unused]] const uint32_t progid, const ocs::tom::ConstList<ocs::tom::MR> user_list,
                   const char *subj, const char *buf, const char *mail_type) {
   DENTER(TOP_LAYER);

   // the mailer is read before sge_send_mail() forks, the child uses the parent's copy
   const std::optional<std::string> mailer_conf = mconf_get_mailer();
   const char *mailer = ocs_conf_c_str(mailer_conf);
   const int mailer_has_subj_line = 1;

   if (!buf) {
      buf = subj;
   }

   ocs_mailer prepared_mailer;
   if (!user_list.empty() && ocs_mailer_prepare(mailer, prepared_mailer)) {
      for (const auto ep : user_list) {
         const char *user = ep.get<MR_user>();
         const char *host = ep.get<MR_host>();
         if (!user && !host) {
            ERROR(SFNMAX, MSG_MAIL_EMPTYUSERHOST);
            DRETURN_VOID;
         } else if (!host) {
            INFO(MSG_MAIL_MAILUSER_SSSS, mail_type, user, mailer, subj ? subj : MSG_MAIL_NOSUBJ);
         } else {
            INFO(MSG_MAIL_MAILUSERHOST_SSSSS, mail_type, user, host, mailer, subj ? subj : MSG_MAIL_NOSUBJ);
         }
         // verify the recipient again before handing it to the mailer, so a recipient that reached
         // the daemon by other means than submit/alter cannot be read as an option, a pipe or a
         // file by the mailer (CS-3731)
         ocs::tom::ListPtr<ocs::tom::AN> verify_answer;
         if (!ocs_mailrec_verify_recipient(user, host, &verify_answer)) {
            ERROR(SFNMAX, (!verify_answer || verify_answer->empty())
                          ? MSG_MAIL_EMPTYUSERHOST : verify_answer->front().get<AN_text>());
            continue;
         }
         sge_send_mail(prepared_mailer, mailer_has_subj_line, user, host, subj, buf);
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Codes of the mail children (CS-3286)
 *
 * The intermediate child and the mailer child are forked copies of a multi-threaded daemon. They
 * must not log, because sge_log() takes a mutex that another thread of the parent may have held at
 * fork() time. A failure while starting the mailer is sent as a ocs_mail_child_status to the parent,
 * which logs it; every failure leaves the child through _exit() with its own code.
 */
enum ocs_mail_child_code : int {
   OCS_MAIL_CHILD_NOPIPE = 2,  ///< pipe() for the mailer's stdin failed
   OCS_MAIL_CHILD_NOFORK = 3,  ///< fork() of the mailer failed
   OCS_MAIL_CHILD_NODUP = 4,   ///< dup2() of the mailer's stdin failed
   OCS_MAIL_CHILD_NOEXEC = 5,  ///< exec() of the mailer failed
   OCS_MAIL_CHILD_NOWRITE = 6, ///< the message could not be written to the mailer
   OCS_MAIL_CHILD_WAIT0 = 7,   ///< waiting for the mailer failed, the mailer was killed
   OCS_MAIL_CHILD_TIMEOUT = 8, ///< the mailer did not finish in time and was killed
   OCS_MAIL_CHILD_STOPPED = 9, ///< no longer used: the mailer is waited for without WUNTRACED
   OCS_MAIL_CHILD_SIGNALED = 10, ///< the mailer was terminated by a signal
   OCS_MAIL_CHILD_NOSWITCH = 11 ///< switching to the user of the mailer failed (CS-3734)
};

/** @brief Record a mail child sends to the parent when starting the mailer failed */
struct ocs_mail_child_status {
   int code;      ///< one of ocs_mail_child_code
   int err;       ///< errno of the failed call
};

/**
 * @brief Report a failure of a mail child to the parent and terminate the child
 *
 * Called in a forked child: only write() and _exit(), both async-signal-safe.
 *
 * @param status_fd write end of the status pipe
 * @param code what failed, also the exit code of the child
 * @param err errno of the failed call
 */
[[noreturn]] static void
ocs_mail_child_fail(const int status_fd, const ocs_mail_child_code code, const int err) {
   const ocs_mail_child_status status{code, err};
   if (write(status_fd, &status, sizeof(status)) != static_cast<ssize_t>(sizeof(status))) {
      // nothing we can do here - the child is about to exit anyway
   }
   _exit(code);
}

/** @brief Set by ocs_mail_alarm_handler() in the intermediate mail child when the mailer's time is up */
static volatile sig_atomic_t ocs_mail_time_is_up = 0;

/**
 * @brief `SIGALRM` handler of the intermediate mail child: the mailer's time is up
 *
 * Installed without `SA_RESTART`, so the write to the mailer and the wait for it return `EINTR`. The
 * handler arms the alarm again: should the signal arrive just before the child enters one of these
 * calls, the next one interrupts it a second later. Calls only alarm(), which is async-signal-safe.
 *
 * @param sig the signal number, unused
 */
static void
ocs_mail_alarm_handler([[maybe_unused]] const int sig) {
   ocs_mail_time_is_up = 1;
   alarm(1);
}

/**
 * @brief Write a whole buffer to a file descriptor
 *
 * Called in a forked child: only write(), which is async-signal-safe. An interrupted write is
 * repeated until the mailer's time is up (CS-3343).
 *
 * @param fd file descriptor to write to
 * @param data the bytes to write
 * @param size number of bytes
 * @return true if every byte was written, false on error or when the time is up
 */
static bool
ocs_mail_write_all(const int fd, const char *data, size_t size) {
   while (size > 0) {
      if (ocs_mail_time_is_up) {
         return false;
      }
      const ssize_t n = write(fd, data, size);
      if (n < 0) {
         if (errno == EINTR) {
            continue;
         }
         return false;
      }
      data += n;
      size -= static_cast<size_t>(n);
   }
   return true;
}

/**
 * @brief Kill the mailer and everything it started, then reap the mailer
 *
 * Called in the intermediate mail child when the mailer's time is up or waiting for it failed. The
 * mailer runs in a process group of its own (CS-3346), so a mailer script that started e.g. sendmail
 * is stopped together with it: killing only the mailer would leave its children running. The group is
 * killed before the mailer is reaped, so that its pid, which is also the group id, cannot have been
 * reused. Should the group not exist because setpgid() failed in both processes, the mailer alone is
 * killed. A mailer that has finished just when its time was up is only reaped: what it left running in the
 * background, e.g. a sendmail delivering the message, is not killed. Only async-signal-safe calls: kill(),
 * alarm() and waitpid().
 *
 * @param pid the pid of the mailer, also the id of its process group
 * @return nothing
 */
static void
ocs_mail_kill_mailer(const pid_t pid) {
   // the alarm handler re-arms the alarm; a late one only makes waitpid() return EINTR, which is repeated
   alarm(0);
   if (waitpid(pid, nullptr, WNOHANG) == pid) {
      return;
   }
   if (kill(-pid, SIGKILL) != 0) {
      kill(pid, SIGKILL);
   }
   while (waitpid(pid, nullptr, 0) == -1 && errno == EINTR) {
      // interrupted by another signal, wait again
   }
}

/**
 * @brief Log a failed mailer start that a mail child reported
 *
 * @param mailer the mailer
 * @param status the record the child sent
 */
static void
ocs_mail_log_child_status(const ocs_mailer &mailer, const ocs_mail_child_status &status) {
   DENTER(TOP_LAYER);
   switch (status.code) {
      case OCS_MAIL_CHILD_NOPIPE:
         ERROR(MSG_MAIL_NOPIPE_S, ocs_strerror(status.err));
         break;
      case OCS_MAIL_CHILD_NOFORK:
         ERROR(MSG_MAIL_NOFORK_S, ocs_strerror(status.err));
         break;
      case OCS_MAIL_CHILD_NODUP:
         CRITICAL(MSG_MAIL_NODUP_S, ocs_strerror(status.err));
         break;
      case OCS_MAIL_CHILD_NOSWITCH:
         ERROR(MSG_MAIL_NOSWITCHUSER_SSS, mailer.user.c_str(), mailer.path.c_str(),
               ocs_strerror(status.err));
         break;
      default:
         CRITICAL(MSG_MAIL_NOEXEC_SS, mailer.path.c_str(), ocs_strerror(status.err));
         break;
   }
   DRETURN_VOID;
}

/**
 * @brief Give up root for good and become the user of the mailer (CS-3734)
 *
 * Called in the intermediate mail child. A daemon started by root has the real uid root and the
 * effective uid of the admin user, so root is taken back first; then the supplementary groups, the
 * primary group and last the uid are set. With the effective uid root, setgid() and setuid() set
 * the real, the effective and the saved id. Only system calls, no lookup: see ocs_mailer_prepare().
 *
 * @param mailer the prepared mailer, with a user
 * @return true on success, false on error with errno set; the mailer must not be started then
 */
static bool
ocs_mail_switch_user(const ocs_mailer &mailer) {
   if (geteuid() != SGE_SUPERUSER_UID && seteuid(SGE_SUPERUSER_UID) != 0) {
      return false;
   }
   return setgroups(mailer.groups.size(), mailer.groups.data()) == 0 && setgid(mailer.gid) == 0 &&
          setuid(mailer.uid) == 0;
}

/**
 * @brief Send one message to one recipient through the mailer, in the background
 *
 * Forks an intermediate child, which forks the mailer with the message on its stdin, writes the
 * message and waits for the mailer. The parent does not wait for the intermediate child; it waits
 * only until the mailer has been exec'ed, reading a close-on-exec status pipe: end of file means the
 * mailer runs, a ocs_mail_child_status means its start failed, and the parent logs it.
 *
 * The children are copies of a multi-threaded daemon. They leave only through exec() or _exit(),
 * never through exit(), which would run the daemon's atexit handlers and static destructors (e.g.
 * shut down commlib connections of the parent), and they do not log (CS-3286). A failure after the
 * mailer started is visible only as the exit code of the intermediate child: the mailer's exit code,
 * or one of ocs_mail_child_code.
 *
 * The intermediate child first gives up the signal state it inherited (CS-3343): in qmaster the
 * forking worker thread blocks all signals and `SIGCHLD` is ignored, and the mailer would keep both
 * across exec(). The mailer is forked with all dispositions at `SIG_DFL` and nothing blocked. Then the
 * intermediate child ignores `SIGPIPE`, so that a mailer that exits early makes the write fail, and
 * arms an alarm of ocs_mail_set_timeout() seconds (60 by default) that covers writing the message and
 * waiting for the mailer; when it fires, the mailer is killed together with the processes it started:
 * the mailer runs in a process group of its own (CS-3346).
 *
 * If a user is configured for the mailer, the intermediate child already switches to it, not only
 * the mailer (CS-3734): with the effective uid of the admin user it would not be allowed to kill a
 * mailer running as another user, and would wait for a hanging one forever.
 *
 * Declared in mail.h for the module test test_common_mail; the daemons call mail_to_users().
 *
 * @param mailer the mailer, prepared by ocs_mailer_prepare()
 * @param mailer_has_subj_line pass the subject with -s
 * @param user recipient user, nothing is sent if nullptr
 * @param host recipient host, or nullptr
 * @param subj subject line
 * @param buf message contents
 */
void
sge_send_mail(const ocs_mailer &mailer, const int mailer_has_subj_line, const char *user,
              const char *host, const char *subj, const char *buf) {
   DENTER(TOP_LAYER);

   int pid;
   int i;
   int pipefds[2];
   int status_fds[2];

   if (!user) {
      DRETURN_VOID;
   }

   // everything the children need is prepared here, before fork(): the children only read it, without
   // allocating; no fixed buffer, a long recipient used to be cut (CS-3559)
   std::string user_str{user};
   if (host) {
      user_str += '@';
      user_str += host;
   }
   // "--" stops the mailer from reading a recipient that starts with "-" as an option (CS-3731);
   // the recipient is also validated against a safe character set before it reaches this point
   std::vector<const char *> mailer_argv{"mail"};
   if (mailer_has_subj_line) {
      mailer_argv.push_back("-s");
      mailer_argv.push_back(subj != nullptr ? subj : "");
   }
   mailer_argv.push_back("--");
   mailer_argv.push_back(user_str.c_str());
   mailer_argv.push_back(nullptr);
   std::vector<const char *> mailer_env;
   for (const auto &entry : mailer.env) {
      mailer_env.push_back(entry.c_str());
   }
   mailer_env.push_back(nullptr);
   if (!ocs_pipe_cloexec(status_fds)) {
      ERROR(MSG_MAIL_NOPIPE_S, ocs_strerror(errno));
      DRETURN_VOID;
   }

#if defined(SOLARIS)
   char err_str[256];
   i = sge_smf_contract_fork(err_str, 256);
   /* 
    * -2 and lower is SMF contract failure, 
    * -1 is fork() failure and will be handled later 
    */
   if (i < -1){
      ERROR(MSG_SMF_MAIL_FORK_FAILED_S, err_str);
   }
#else
   i = fork();
#endif
   if (i > 0) {
      close(status_fds[1]);
      ocs_mail_child_status child_status{};
      const ssize_t got = ocs_read_full(status_fds[0], &child_status, sizeof(child_status));
      close(status_fds[0]);
      if (got == static_cast<ssize_t>(sizeof(child_status))) {
         ocs_mail_log_child_status(mailer, child_status);
      }
      DRETURN_VOID;
   } else if (i < 0) { /* still in parent */
      close(status_fds[0]);
      close(status_fds[1]);
      if (i == -1) {
         ERROR(MSG_MAIL_NOFORK_S, ocs_strerror(errno));
      }
      DRETURN_VOID;
   }

   // intermediate child: no logging and no exit() from here on, see the function's description
   ocs_reset_signals_in_child();
   SETPGRP;

   int keep_open[1] = {status_fds[1]};
   sge_close_all_fds(keep_open, 1);

   if (!mailer.user.empty() && !ocs_mail_switch_user(mailer)) {
      ocs_mail_child_fail(status_fds[1], OCS_MAIL_CHILD_NOSWITCH, errno);
   }

   if (pipe(pipefds) < 0) {
      ocs_mail_child_fail(status_fds[1], OCS_MAIL_CHILD_NOPIPE, errno);
   }
   /* Don't need to start in new contract on Solaris - already in new one */
   if ((pid = fork()) < 0) {
      ocs_mail_child_fail(status_fds[1], OCS_MAIL_CHILD_NOFORK, errno);
   }
   if (!pid) {
      // mailer child: the signal state is the reset one of the intermediate child, the status pipe is
      // closed by a successful exec()
      // a process group of its own, so that the timeout also kills what the mailer starts (CS-3346); set
      // here and in the intermediate child, whichever runs first, and a failure leaves only the mailer to kill
      setpgid(0, 0);
      if (dup2(pipefds[0], 0) < 0) {
         ocs_mail_child_fail(status_fds[1], OCS_MAIL_CHILD_NODUP, errno);
      }

      close(pipefds[1]);

      execve(mailer.path.c_str(), const_cast<char *const *>(mailer_argv.data()),
             mailer.env.empty() ? environ : const_cast<char *const *>(mailer_env.data()));
      ocs_mail_child_fail(status_fds[1], OCS_MAIL_CHILD_NOEXEC, errno);
   }

   // see the mailer child: the group must exist before the intermediate child may have to kill it
   setpgid(pid, pid);

   // the mailer's time starts now: the alarm interrupts writing the message and waiting for the mailer
   struct sigaction alarm_action {};
   alarm_action.sa_handler = ocs_mail_alarm_handler;
   sigemptyset(&alarm_action.sa_mask);
   alarm_action.sa_flags = 0;
   sigaction(SIGALRM, &alarm_action, nullptr);
   struct sigaction ignore_action {};
   ignore_action.sa_handler = SIG_IGN;
   sigemptyset(&ignore_action.sa_mask);
   sigaction(SIGPIPE, &ignore_action, nullptr);
   alarm(ocs_mail_timeout);

   // the mailer has its own copy of the write end, the parent reads end of file once it exec'ed
   close(status_fds[1]);
   close(pipefds[0]);
   const bool written = ocs_mail_write_all(pipefds[1], buf, strlen(buf)) &&
                        ocs_mail_write_all(pipefds[1], "\n", 1);
   const bool closed = close(pipefds[1]) == 0;
   if (ocs_mail_time_is_up) {
      ocs_mail_kill_mailer(pid);
      _exit(OCS_MAIL_CHILD_TIMEOUT);
   }
   if (!closed || !written) {
      _exit(OCS_MAIL_CHILD_NOWRITE);
   }

   int status;
   pid_t waited;
   while ((waited = waitpid(pid, &status, 0)) == -1 && errno == EINTR && !ocs_mail_time_is_up) {
      // interrupted by a signal other than the alarm, wait again
   }
   alarm(0);
   if (waited != pid) {
      ocs_mail_kill_mailer(pid);
      _exit(ocs_mail_time_is_up ? OCS_MAIL_CHILD_TIMEOUT : OCS_MAIL_CHILD_WAIT0);
   }

   // the mailer's own exit code, or a code of our own if a signal ended it
   _exit(WIFEXITED(status) ? WEXITSTATUS(status) : OCS_MAIL_CHILD_SIGNALED);
}
