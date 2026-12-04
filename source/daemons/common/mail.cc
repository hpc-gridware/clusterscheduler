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
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/
#include <unistd.h>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <sys/types.h>
#include <sys/wait.h>
#include <cstdlib>

#include "uti/sge_log.h"
#include "uti/sge_os.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_signal.h"
#include "uti/sge_stdio.h"
#include "uti/sge_unistd.h"

#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_mailrec.h"

#include "mail.h"
#include "msg_common.h"
#include "msg_daemons_common.h"

#if defined(SOLARIS)
#   include "uti/sge_smf.h"
#endif

/** @brief Seconds a mailer may run before it is killed, see ocs_mail_set_timeout() */
static int ocs_mail_timeout = 60;

/** @brief Set by ocs_mail_alarm_handler() in the intermediate mail child when the mailer's time is up */
static volatile sig_atomic_t ocs_mail_time_is_up = 0;

/** @brief Set how long a mailer may run before it is killed
 *
 * The daemons keep the default of 60 seconds; the module test shortens it.
 *
 * @param seconds the limit in seconds, values below 1 are taken as 1
 */
void ocs_mail_set_timeout(const int seconds) {
   ocs_mail_timeout = seconds < 1 ? 1 : seconds;
}

/** @brief Send one message to every recipient in a list
 *
 * @param progid which daemon is sending, unused
 * @param user_list mail recipients list (MR_Type)
 * @param subj subject line
 * @param buf message contents
 * @param mail_type what the mail is about, used in the log
 */
void cull_mail([[maybe_unused]] u_long32 progid, const lList *user_list, const char *subj, const char *buf,
               const char *mail_type) {
   char *mailer;
   int mailer_has_subj_line;
   const lListElem *ep;
   const char *user, *host;

   DENTER(TOP_LAYER);

   mailer = mconf_get_mailer();
   mailer_has_subj_line = 1;

   if (!buf) {
      buf = subj;
   }

   if (user_list) {
      for_each_ep(ep, user_list) {
         user = lGetString(ep, MR_user);
         host = lGetHost(ep, MR_host);
         if (!user && !host) {
            ERROR(SFNMAX, MSG_MAIL_EMPTYUSERHOST);
            sge_free(&mailer);
            DRETURN_VOID;
         } else if (!host) {
            INFO(MSG_MAIL_MAILUSER_SSSS, mail_type, user, mailer, subj ? subj : MSG_MAIL_NOSUBJ);
         } else {
            INFO(MSG_MAIL_MAILUSERHOST_SSSSS, mail_type, user, host, mailer, subj ? subj : MSG_MAIL_NOSUBJ);
         }
         sge_send_mail(mailer, mailer_has_subj_line, user, host, subj, buf);
      }
   } 

   sge_free(&mailer);
   DRETURN_VOID;
}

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
 * @brief Send one message to one recipient through the mailer, in the background
 *
 * Forks an intermediate child, which forks the mailer with the message on its stdin, writes the
 * message and waits for the mailer. The parent does not wait for the intermediate child.
 *
 * The intermediate child first gives up the signal state it inherited (CS-3343): in qmaster the
 * forking worker thread blocks all signals and `SIGCHLD` is ignored, and the mailer would keep both
 * across exec(). The mailer is forked with all dispositions at `SIG_DFL` and nothing blocked. Then the
 * intermediate child ignores `SIGPIPE`, so that a mailer that exits early makes the write fail, and
 * arms an alarm of ocs_mail_set_timeout() seconds (60 by default) that covers writing the message and
 * waiting for the mailer; when it fires, the mailer is killed together with the processes it started:
 * the mailer runs in a process group of its own (CS-3346). The children leave only through exec() or
 * _exit().
 *
 * Declared in mail.h for the module test test_common_mail; the daemons call cull_mail().
 *
 * @param mailer path of the mailer
 * @param mailer_has_subj_line pass the subject with -s
 * @param user recipient user, nothing is sent if nullptr
 * @param host recipient host, or nullptr
 * @param subj subject line
 * @param buf message contents
 */
void sge_send_mail(const char *mailer, const int mailer_has_subj_line, const char *user, const char *host,
                   const char *subj, const char *buf) {
   int pid;
   int i;
   int pipefds[2];
   stringT user_str;

   DENTER(TOP_LAYER);

   if (!user) {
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
   if (i>0) {
      DPRINTF("PARENT RETURNS\n");
      DRETURN_VOID;
   }
   /* log fork() failure */
   else if (i == -1) { /* still in parent */
      ERROR(MSG_MAIL_NOFORK_S, strerror(errno));
      DRETURN_VOID;
   } /* else in child */

   // CS-3343: no signal blocked or ignored as in the forking thread, see ocs_reset_signals_in_child()
   ocs_reset_signals_in_child();

   DPRINTF("CHILD CONTINUES\n");
   SETPGRP;

   sge_close_all_fds(nullptr, 0);

   /*
      may never call sge_exit() or exit() here: this is a forked copy of a multithreaded
      daemon, exit() would run the daemon's atexit handlers and static destructors
      (e.g. shut down commlib connections of the parent), use _exit()
   */
   if (pipe(pipefds) < 0) {
      ERROR(MSG_MAIL_NOPIPE_S, strerror(errno));
      _exit(1);
   }
   /* Don't need to start in new contract on Solaris - already in new one */
   if ((pid = fork()) < 0) {
      ERROR(MSG_MAIL_NOFORK_S, strerror(errno));
      _exit(1);
   }
   if (!pid) {
      // mailer child: the signal state is the reset one of the intermediate child
      // a process group of its own, so that the timeout also kills what the mailer starts (CS-3346); set
      // here and in the intermediate child, whichever runs first, and a failure leaves only the mailer to kill
      setpgid(0, 0);
      if (host)
         snprintf(user_str, sizeof(user_str), "%s@%s", user, host);
      else
         snprintf(user_str, sizeof(user_str), "%s", user);

      if (dup2(pipefds[0], 0) < 0) {
         CRITICAL(MSG_MAIL_NODUP_S, strerror(errno));
         _exit(1);
      }

      close(pipefds[1]);

      if (mailer_has_subj_line) {
         DPRINTF("%s mail -s %s %s", mailer, subj, user_str);
         execl(mailer, "mail", "-s", subj, user_str, nullptr);
      }
      else {
         DPRINTF("%s mail %s", mailer, user_str);
         execl(mailer, "mail", user_str, nullptr);
      }
      CRITICAL(MSG_MAIL_NOEXEC_SS, mailer, strerror(errno));
      _exit(1);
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

   close(pipefds[0]);
   const bool written = ocs_mail_write_all(pipefds[1], buf, strlen(buf)) &&
                        ocs_mail_write_all(pipefds[1], "\n", 1);
   const bool closed = close(pipefds[1]) == 0;
   if (ocs_mail_time_is_up) {
      ocs_mail_kill_mailer(pid);
      ERROR(SFNMAX, MSG_MAIL_NOMAIL2);
      _exit(1);
   }
   if (!closed || !written) {
      CRITICAL(MSG_FILE_ERRORCLOSEINGXY_SS, "<pipefds>", strerror(errno));
      _exit(1);
   }

   int status;
   pid_t waited;
   while ((waited = waitpid(pid, &status, 0)) == -1 && errno == EINTR && !ocs_mail_time_is_up) {
      // interrupted by a signal other than the alarm, wait again
   }
   alarm(0);
   if (waited != pid) {
      ocs_mail_kill_mailer(pid);
      if (ocs_mail_time_is_up) {
         ERROR(SFNMAX, MSG_MAIL_NOMAIL2);
      } else {
         ERROR(SFNMAX, MSG_MAIL_NOMAIL1);
      }
      _exit(1);
   }

   DPRINTF("mailer exited with exit status %d\n", status);
   _exit(status);
}
