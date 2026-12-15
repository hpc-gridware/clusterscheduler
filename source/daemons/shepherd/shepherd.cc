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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2011 Univa Corporation
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The shepherd: one process per job, from fork to exit status
 *
 * @see shepherd.h for why a job gets a process of its own.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <fcntl.h>
#include <pwd.h>
#include <cerrno>
#include <poll.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <string>
#include <string_view>
#include <vector>

/* TODO: (SH) get_path.h is a header-file of execd. We have to do a CLEANUP here. */
#include "get_path.h"

#if defined(LINUX)
#  include <grp.h>
#endif

#include "uti/sge.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_Bits.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"
#include "uti/sge_unistd.h"
#include "uti/config_file.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_stdio.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_signal.h"
#include "uti/sge_time.h"
#include "uti/sge_os.h"
#include "uti/ocs_Systemd.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/ocs_Version.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_report.h"
#include "sgeobj/sge_feature.h"

#include <termios.h>

#include "ocs_Ternary.h"
#if defined(DARWIN)
#  include <sys/ttycom.h>
#  include <sys/ioctl.h>
#endif

#include "ocs_shepherd_systemd.h"
#include "ocs_BindingShepherd.h"
#include "ocs_shepherd_pty.h"
#include "sge_ijs_threads.h"
#include "sge_shepherd_ijs.h"
#include "shepherd.h"
#include "sge_pset.h"
#include "sge_shepconf.h"
#include "sge_fileio.h"
#include "qlogin_starter.h"
#include "pdc.h"
#include "builtin_starter.h"
#include "err_trace.h"
#include "setrlimits.h"
#include "signal_queue.h"
#include "execution_states.h"
#include "msg_common.h"

#if defined(SOLARIS)
/* wait3() prototype only available if _XOPEN_SOURCE_EXTENDED is defined */
pid_t wait3(int *, int, struct rusage *);
#endif



/** @name How the job is checkpointed, as a bitmask in ckpt_info_t::type
 * @{
 */
#define NO_CKPT          0x000     ///< Not a checkpointing job
#define CKPT             0x001     ///< set for all ckpt jobs
#define CKPT_KERNEL      0x002     ///< set for kernel level ckpt jobs
#define CKPT_USER        0x004     ///< set for user-defined ckpt job
#define CKPT_TRANS       0x008     ///< set for transparent ckpt jobs
#define CKPT_HIBER       0x010     ///< set for hibernator ckpt jobs
#define CKPT_CPR         0x020     ///< set for cpr ckpt jobs
#define CKPT_CRAY        0x040     ///< set for cray ckpt jobs
#define CKPT_REST_KERNEL 0x080     ///< set for all restarted kernel ckpt jobs
#define CKPT_REST        0x100     ///< set for all restarted ckpt jobs
#define CKPT_APPLICATION 0x200     ///< application checkpointing
/** @} */

/** @brief Exit status telling the daemon to put the job back in the queue */
#define RESCHEDULE_EXIT_STATUS 99
/** @brief Exit status telling the daemon the job failed for an application reason */
#define APPERROR_EXIT_STATUS 100

/* global variables */
bool g_new_interactive_job_support = false;   ///< Whether the built-in interactive job support is in use
int  g_noshell = 0;   ///< Start the job directly rather than through a shell

char shepherd_job_dir[2048];   ///< The job's active_jobs directory, where the report files go
int  received_signal=0;  ///< set by signal handler, when a signal arrives
int  g_sr_fifo_fd=-1;    ///< CS-2226: per-job signal_pipe FIFO read fd; carries job control signals (suspend/resume + arbitrary qsig signals); -1 = none/legacy


/* module variables */
// the expanded checkpointing commands, "none" when there is none (CS-3282: no fixed length)
static std::string ckpt_command, migr_command;
static std::string rest_command, clean_command;

static int notify;      /* 0 if no notify or # of seconds to delay signal */
static int exit_status_for_qrsh = 0;

static int ckpt_signal = 0;        /* signal to send to ckpt job */
static int signalled_ckpt_job = 0; /* marker if signalled a ckpt job */

/* CS-2476: a suspend/resume can lose the race against job startup: the job
 * child gets its own process group (setpgid) and joins its systemd scope only
 * *after* it has been forked, so a kill(-job_pid) arriving in between fails
 * with ESRCH and FreezeUnit()/ThawUnit() fails with "Unit ... not loaded".
 * Neither failure used to be acted upon - the suspend was simply dropped and
 * the job kept running until the qmaster resent the signal 60 s later.
 * A failed SIGSTOP/SIGCONT delivery is therefore retried from the SIGALRM
 * path until it sticks (the window is a few tens of milliseconds). */
#define SUSPEND_RETRY_DELAY  1   ///< seconds between two delivery attempts
#define SUSPEND_RETRY_MAX   15   ///< give up after that many attempts

/* CS-2476: signals which arrived before the job child was forked are kept in
 * the signal ring buffer and delivered from the SIGALRM path this many seconds
 * after the fork, to give the child time to create its process group and to
 * move itself into its systemd scope. This used to be a hardcoded 10 s, chosen
 * as a generous "surely started by now" value because a delivery that came too
 * early was lost for good - which made *every* suspend of a just-started job
 * take 10 seconds. Measured setup time of the child is ~23 ms, so 1 s is still
 * ~40x headroom, and a delivery that is nevertheless too early is now retried
 * (see deliver_signal_or_method_with_retry()) instead of being dropped. */
/** @brief Seconds to wait after the fork before delivering a queued signal
 *
 * See the comment above for why this is 1 and not the 10 it used to be.
 */
#define SIGNAL_DELIVERY_DELAY_AFTER_FORK  1
static int suspend_retry_signal = 0; /* SIGSTOP/SIGCONT awaiting a retry, 0 = none */
static int suspend_retry_count = 0;  /* attempts already made for suspend_retry_signal */
static int suspend_retry_saved_alarm = 0; /* remainder of the alarm the retry preempted */


/* function forward declarations */
static int notify_tasker(uint32_t exit_status);
static int start_child(const char *childname, char *script_file, pid_t *pidp,
                       int timeout, int ckpt_type, bool is_interactive_job);
static int wait_my_builtin_ijs_child(int pid, const char *childname, int timeout,
   ckpt_info_t *p_ckpt_info, ijs_fds_t *p_ijs_fds, struct rusage *rusage,
   std::string &error);

/* checkpointing functions */
static int check_ckpttype();
static void set_ckpt_params(int ckpt_type, std::string &ckpt_command, std::string &migr_command,
                            std::string &clean_command, int *ckpt_interval);
static void set_ckpt_restart_command(const char *childname, int ckpt_type, std::string &rest_command);

static void handle_job_pid(int ckpt_type, int pid, int *ckpt_pid);

static int start_async_command(const char *descr, char *cmd);
static void start_clean_command(char *cmd);


/* overridable control methods */
static void verify_method(const char *method_name);

/* signal functions */
static void signal_handler(int signal);
static void set_shepherd_signal_mask();
static void change_shepherd_signal_mask();
static void shepherd_deliver_signal(int sig,
                                    int pid,
                                    int *postponed_signal,
                                    int remaining_alarm,
                                    pid_t *ctrl_pid);
static int map_signal(int signal);
static void set_sig_handler(int sig_num);
static void shepherd_signal_handler(int dummy);
static bool shepconf_deliver_signal_or_method(int sig, int pid, pid_t *ctrl_pid);
static bool deliver_signal_or_method_with_retry(int sig, int pid, int remaining_alarm,
                                                pid_t *ctrl_pid);
static void forward_signal_to_job(int pid, int timeout, int *postponed_signal,
                       int remaining_alarm, pid_t ctrl_pid[3]);

static int do_prolog(int timeout, int ckpt_type, bool is_interactive);
static int do_epilog(int timeout, int ckpt_type, bool is_interactive_job);
static int do_pe_start(int timeout, int ckpt_type, pid_t *pe_pid, bool is_interactive_job);
static int do_pe_stop(int timeout, int ckpt_type, pid_t *pe_pid, bool is_interactive_job);

/**
 * @brief Open a file with the effective user and group id of the job owner
 *
 * Used for the output files of a `qsub -pty` job. The effective ids are switched to those of the job
 * owner for the open() and switched back afterwards, also when the open fails. The switches go through
 * ocs_seteuid() and ocs_setegid(), so they apply to the calling thread only where the shepherd switches
 * ids per thread.
 *
 * @param file  path of the file to open
 * @param owner name of the job owner
 * @param rw    true to open or create the file for appending, false to open it read-only
 * @return the file descriptor, or -1 if the file could not be opened or the ids could not be switched
 *
 * @note The caller has to have SGE_SUPERUSER_UID as real user id.
 */
static int handle_io_file(const char *file, const char *owner, const bool rw) {
   if (file == nullptr) {
      shepherd_trace("Invalid output-file!");
      return -1;
   }

   uid_t jobuser_id;
   gid_t jobuser_gid;
   if (sge_user2uid(owner, &jobuser_id, &jobuser_gid, 1) != 0) {
      shepherd_trace("Cannot get user-id of %s", owner);
      return -1;
   }

   const uid_t old_euid = geteuid();
   const gid_t old_egid = getegid();

   // only root may switch the effective ids to an arbitrary user
   if (ocs_seteuid(SGE_SUPERUSER_UID) != 0) {
      shepherd_trace("Cannot become root due to %s", ocs_strerror(errno));
      return -1;
   }

   int fd = -1;
   if (ocs_setegid(jobuser_gid) != 0) {
      shepherd_trace("Cannot change egid due to %s", ocs_strerror(errno));
   } else if (ocs_seteuid(jobuser_id) != 0) {
      shepherd_trace("Cannot become %s due to %s", owner, ocs_strerror(errno));
   } else if (rw) {
      // create the file with the credentials of the job owner
      fd = SGE_OPEN3(file, O_WRONLY | O_CREAT | O_APPEND, 0644);
      if (fd == -1) {
         shepherd_trace("Cannot open %s due to %s", file, ocs_strerror(errno));
      }
   } else {
      fd = SGE_OPEN2(file, O_RDONLY);
      if (fd == -1) {
         shepherd_trace("Cannot open %s.", file);
      }
   }

   // back to root first, which may set any effective group id, then to the ids we came with
   bool restored = ocs_seteuid(SGE_SUPERUSER_UID) == 0;
   if (restored && ocs_setegid(old_egid) != 0) {
      shepherd_trace("Cannot reset egid due to %s", ocs_strerror(errno));
      restored = false;
   }
   if (restored && ocs_seteuid(old_euid) != 0) {
      shepherd_trace("Cannot reset euid due to %s", ocs_strerror(errno));
      restored = false;
   }
   if (!restored && fd != -1) {
      SGE_CLOSE(fd);
      fd = -1;
   }

   return fd;
}

/**
 * @brief In the child: wait until the parent shepherd has registered at the qrsh client (IJS)
 *
 * The parent writes "noshell = <n>" into the pipe; <n> is 0 or 1, any other value means that the parent
 * could not register. Since CS-3409 the message is split with ocs::uti::Tokenizer and the number parsed
 * strictly with ocs::uti::parse_number(); a number with text attached leaves g_noshell unchanged.
 *
 * @param fd_pipe_to_child the pipe from the parent, both ends are closed here
 * @return the number of bytes read, or -1 if the pipe could not be read or the parent did not register
 */
static int wait_until_parent_has_registered_to_server(int fd_pipe_to_child[]) {
   int  ret;
   char tmpbuf[100];

   memset(tmpbuf, 0, sizeof(tmpbuf));

   /* TODO: Why do we ingore SIGWINCH here? Why do we ignore only SIGWINCH here?*/
   SIGIGNORE(SIGWINCH);

   /* close parents end of our copy of the pipe */
   shepherd_trace("child: closing parent side ends of pipes: %d", fd_pipe_to_child[1]);
   close(fd_pipe_to_child[1]);
   fd_pipe_to_child[1] = -1;

   /* wait until parent has registered at the server */
   shepherd_trace("child: trying to read from parent through the pipe_to_child[0] = %d", fd_pipe_to_child[0]);
   ret = read(fd_pipe_to_child[0], tmpbuf, 11);
   if (ret <= 0) {
      shepherd_trace("child: error communicating with parent: %d, %s", errno, ocs_strerror(errno));
      ret = -1;
   } else {
      /* close other side of our copy of the pipe */
      shepherd_trace("child: closing child side ends of pipes: %d", fd_pipe_to_child[0]);
      close(fd_pipe_to_child[0]);
      fd_pipe_to_child[0] = -1;
      shepherd_trace("child: parent sent us '%s'", tmpbuf);
      // strict (CS-3423): the parent sends exactly "noshell = <n>"; a message that does not parse is the
      // same error as a value other than 0 or 1, sscanf() left g_noshell at 0 then and the child went on
      constexpr std::string_view noshell_prefix = "noshell = ";
      const std::string_view message{tmpbuf};
      if (!message.starts_with(noshell_prefix) ||
          !ocs::uti::parse_number(message.substr(noshell_prefix.size()), g_noshell)) {
         g_noshell = -1;
      }
      if (g_noshell != 0 && g_noshell != 1) {
         shepherd_trace("child: parent didn't register to server. %d, %s", errno, ocs_strerror(errno));
         ret = -1;
      }
   }
   return ret;
}

/**
 * @brief Map the signal the shepherd received to the signal it delivers to the job
 *
 * SIGTTIN stands for the signal written into the file "signal" (read with ocs_read_number(), strict since
 * CS-3409: text after the number is an error and SIGTTIN is kept), SIGUSR2 for SIGXCPU or SIGKILL; every
 * other signal is delivered as it is.
 *
 * @param sig the signal the shepherd received
 * @return the signal to deliver
 */
static int map_signal(const int sig) {
   int ret = sig;

   if (sig == SIGTTIN) {
     /* SIGSTOP would also be delivered using SIGTTIN due to problems with
      * delivering SIGWINCH to shepherd, see CR 6623174
      */
      FILE *signal_file = fopen("signal", "r");

      if (signal_file != nullptr) {
         // strict since CS-3409: text after the signal number is an error, ret stays the signal received
         if (!ocs_read_number(signal_file, ret)) {
            shepherd_trace("error reading signal file");
         }
         FCLOSE(signal_file);
      }
   } else if (sig == SIGTTOU) {
      /* checkpoint signal value */
      ;
   } else if (sig == SIGUSR2) {
#ifdef SIGXCPU
      ret = SIGXCPU;
#else
      ret = SIGKILL;
#endif
   } else if (sig == SIGTSTP) {
      ret = SIGKILL;
   } else if (sig == SIGUSR1 || sig == SIGCONT) {
      /* identically */
      ;
   } else {
      /* unmapable signal */
      shepherd_trace("should map unmapable signal");
   }

   if (sig != ret) {
      shepherd_trace("mapped signal %s to signal %s",
                     sge_sys_sig2str(sig), sge_sys_sig2str(ret));
   } else {
      shepherd_trace("no need to map signal %s", sge_sys_sig2str(sig));
   }
   return ret;
FCLOSE_ERROR:
   shepherd_trace(MSG_FILE_ERRORCLOSEINGXY_SS, "signal", ocs_strerror(errno));
   return ret;
}

/**
 * @brief Run the prolog of the queue, if one is configured
 *
 * @param timeout seconds the prolog may run
 * @param ckpt_type the checkpointing type bits of the job (CKPT_*)
 * @param is_interactive whether the job is an interactive one
 * @return 0 when there is no prolog or it succeeded; SSTATE_BEFORE_PROLOG when it could not be
 *         started; SSTATE_PROLOG_FAILED when it exited with non-zero
 */
static int do_prolog(int timeout, int ckpt_type, bool is_interactive) {
   char *prolog;
   std::string command;
   int exit_status;

   shepherd_state = SSTATE_BEFORE_PROLOG;

   /* start prolog */
   prolog = get_conf_val("prolog");
   if (strcasecmp(NONE_STR, prolog)) {
      int i, n_exit_status = count_exit_status();

      replace_params(prolog, &command, prolog_epilog_variables);
      exit_status = start_child("prolog", command.data(), nullptr, timeout, ckpt_type, is_interactive);

      if (n_exit_status<(i=count_exit_status())) {
         shepherd_trace("exit states increased from %d to %d", n_exit_status, i);
         /* in this case the child didn't get to the exec call, or it failed */
         shepherd_trace("failed starting prolog");
         return SSTATE_BEFORE_PROLOG;
      }

      if (exit_status) {
         /*
          * We should not exit here:
          *    We may neither start the job nor pe_start procedure,
          *    but we should try to run the epilog procedure if it
          *    exists, to allow some cleanup. The exit status of
          *    this prolog failure may not get lost.
          */
         switch( exit_status ) {
            case RESCHEDULE_EXIT_STATUS:
               shepherd_state = SSTATE_AGAIN;
               break;
            case APPERROR_EXIT_STATUS:
               shepherd_state = SSTATE_APPERROR;
               break;
            default:
               shepherd_state = SSTATE_PROLOG_FAILED;
         }
         shepherd_error(0, "exit_status of prolog = %d", exit_status);
         return SSTATE_PROLOG_FAILED;
      }
   } else {
      shepherd_trace("no prolog script to start");
   }

   return 0;
}

/**
 * @brief Run the epilog of the queue, if one is configured
 *
 * @param timeout seconds the epilog may run
 * @param ckpt_type the checkpointing type bits of the job (CKPT_*)
 * @param is_interactive_job whether the job is an interactive one
 * @return 0 when there is no epilog or it succeeded; SSTATE_BEFORE_EPILOG when it could not be
 *         started; SSTATE_EPILOG_FAILED when it exited with non-zero
 */
static int do_epilog(int timeout, int ckpt_type, bool is_interactive_job) {
   char *epilog;
   std::string command;
   int exit_status;

   shepherd_state = SSTATE_BEFORE_EPILOG;

   epilog = get_conf_val("epilog");
   if (strcasecmp(NONE_STR, epilog)) {
      int i, n_exit_status = count_exit_status();

      /* start epilog */
      replace_params(epilog, &command, prolog_epilog_variables);
      exit_status = start_child("epilog", command.data(), nullptr, timeout, ckpt_type, is_interactive_job);
      if (n_exit_status<(i=count_exit_status())) {
         shepherd_trace("exit states increased from %d to %d", n_exit_status, i);
         /*
         ** in this case the child didn't get to the exec call, or it failed
         ** the status that waitpid and finally start_child returns is
         ** reserved for the exit status of the job
         */
         shepherd_trace("failed starting epilog");
         return SSTATE_BEFORE_EPILOG;
      }

      if (exit_status) {
         switch(exit_status) {
            case RESCHEDULE_EXIT_STATUS:
               shepherd_state = SSTATE_AGAIN;
               break;
            case APPERROR_EXIT_STATUS:
               shepherd_state = SSTATE_APPERROR;
               break;
            default:
               shepherd_state = SSTATE_EPILOG_FAILED;
         }
         shepherd_error(0, "exit_status of epilog = %d", exit_status);
         return SSTATE_EPILOG_FAILED;
      }
   } else {
      shepherd_trace("no epilog script to start");
   }

   return 0;
}

/**
 * @brief Run the start procedure of the parallel environment, if one is configured
 *
 * @param timeout seconds the procedure may run
 * @param ckpt_type the checkpointing type bits of the job (CKPT_*)
 * @param[out] pe_pid receives the pid of the procedure, which is not killed when it succeeds
 * @param is_interactive_job whether the job is an interactive one
 * @return 0 when there is no start procedure or it succeeded; SSTATE_BEFORE_PESTART when it could
 *         not be started; SSTATE_PESTART_FAILED when it exited with non-zero
 */
static int do_pe_start(int timeout, int ckpt_type, pid_t *pe_pid, bool is_interactive_job) {
   char *pe_start;
   std::string command;
   int exit_status;

   shepherd_state = SSTATE_BEFORE_PESTART;

   /* start pe_start */
   pe_start = get_conf_val("pe_start");
   if (strcasecmp(NONE_STR, pe_start)) {
      int i, n_exit_status = count_exit_status();

      shepherd_trace("%s", pe_start);
      replace_params(pe_start, &command, pe_variables);
      shepherd_trace("%s", command.c_str());

      /*
         starters of parallel environments may not get killed
         in case of success - so we save their pid for later use
      */
      exit_status = start_child("pe_start", command.data(), pe_pid, timeout, ckpt_type, is_interactive_job);
      if (n_exit_status<(i=count_exit_status())) {
         shepherd_trace("exit states increased from %d to %d", n_exit_status, i);
         /*
         ** in this case the child didn't get to the exec call, or it failed
         ** the status that waitpid and finally start_child returns is
         ** reserved for the exit status of the job
         */
         shepherd_trace("failed starting pe_start");
         return SSTATE_BEFORE_PESTART;
      }
      if (exit_status) {
         /*
          * We should not exit here:
          *    We may not start the job, but we should try to run
          *    the pe_stop and epilog procedures if they exist, to
          *    allow some cleanup. The exit status of this pe_start
          *    failure may not get lost.
          */
         switch( exit_status ) {
            case RESCHEDULE_EXIT_STATUS:
               shepherd_state = SSTATE_AGAIN;
               break;
            case APPERROR_EXIT_STATUS:
               shepherd_state = SSTATE_APPERROR;
               break;
            default:
               shepherd_state = SSTATE_PESTART_FAILED;
         }

         shepherd_error(0, "exit_status of pe_start = %d", exit_status);
         return SSTATE_PESTART_FAILED;
      }
   } else {
      shepherd_trace("no pe_start script to start");
   }

   return 0;
}

/**
 * @brief Run the stop procedure of the parallel environment, if one is configured
 *
 * @param timeout seconds the procedure may run
 * @param ckpt_type the checkpointing type bits of the job (CKPT_*)
 * @param pe_pid the pid of the start procedure
 * @param is_interactive_job whether the job is an interactive one
 * @return 0 when there is no stop procedure or it succeeded; SSTATE_BEFORE_PESTOP when it could
 *         not be started; SSTATE_PESTOP_FAILED when it exited with non-zero
 */
static int do_pe_stop(int timeout, int ckpt_type, pid_t *pe_pid, bool is_interactive_job) {
   char *pe_stop;
   std::string command;
   int exit_status;

   pe_stop = get_conf_val("pe_stop");
   if (strcasecmp(NONE_STR, pe_stop)) {
      int i, n_exit_status = count_exit_status();

      shepherd_state = SSTATE_BEFORE_PESTOP;

      shepherd_trace("%s", pe_stop);
      replace_params(pe_stop, &command, pe_variables);
      shepherd_trace("%s", command.c_str());
      exit_status = start_child("pe_stop", command.data(), nullptr, timeout, ckpt_type, is_interactive_job);

      /* send a kill to pe_start process
       *
       * For now, don't do it !!!! This murders the PVMD, and if
       * another job uses it ...
       * shepherd_signal_job(-*pe_pid, SIGKILL);
       */

      if (n_exit_status<(i=count_exit_status())) {
         shepherd_trace("exit states increased from %d to %d", n_exit_status, i);
         /*
         ** in this case the child didn't get to the exec call, or it failed
         ** the status that waitpid and finally start_child returns is
         ** reserved for the exit status of the job
         */
         shepherd_trace("failed starting pe_stop");
         return SSTATE_BEFORE_PESTOP;
      }

      if (exit_status) {
         /*
          * We should not exit here:
          *    We should try to run the epilog procedure if it
          *    exists, to allow cleanup. The exit status of this
          *    pe_start failure may not get lost.
          */
         switch( exit_status ) {
            case RESCHEDULE_EXIT_STATUS:
               shepherd_state = SSTATE_AGAIN;
               break;
            case APPERROR_EXIT_STATUS:
               shepherd_state = SSTATE_APPERROR;
               break;
            default:
               shepherd_state = SSTATE_PESTOP_FAILED;
         }

         shepherd_error(0, "exit_status of pe_stop = %d", exit_status);
         return SSTATE_PESTOP_FAILED;
      }
   } else {
      shepherd_trace("no pe_stop script to start");
   }

   return 0;
}

/************************************************************************
 This is the shepherd. For each job we start under the control of SGE
 we first start a shepherd.

 shepherd is responsible for:

 - setting up the environment for the job
 - starting the job
 - retrieve the job usage information for the finished job
 - passing through of signals sent by execd to the job

 Strategy: Do all communication with the execd per filesystem. This gives
           us a chance to see what's happening from outside. This decouples
           shepherd from the execd. In filesystems we trust, in communication
           we do not.

 Each shepherd has its own directory. The caller has to cd to this directory
 before starting shepherd.

 Input to the shepherd:
    "config"-file   holds configuration data (config_file.c)
    "signal"-file   when execd wants a signal to be delivered

 Output from shepherd:
    "trace"-file    reports activities of shepherd (err_trace.c)
    "pid"-file      contains pid of shepherd
    "error"-file    contains error strings. This can be used by execd for
                    problem reports. (err_trace.c):w

    "exit_status"-file
                    contains the exit status of shepherd after termination.



 How can a caller see whats going on:

 If the shepherd was started the "pid" file exists. This file contains the
 pid of the shepherd and can be used to search the process table.

 If shepherd cant be found in the process table and the "exit_status"-file
 does not exist the shepherd terminated irregular. Only kill(-9) or a system
 breakdown should cause this.

 If the "exit_status"-file exists the shepherd has terminated regular.
 If exit_status==0 everything is fine. If exit_status!=0 a problem occurred.
 The error file should give hints what happened.
 exit_status values: see shepherd_states header file

 ************************************************************************/

static void signal_handler(int signal) {
   /* may not log in signal handler
      as long as Async-Signal-Safe functions such as fopen() are used in
      shepherd logging code */
#if 0
   shepherd_trace("received signal %s", sge_sys_sig2str(signal));
#endif

   received_signal = signal;
}

static void show_shepherd_version() {

   printf("%s %s\n", ocs::Version::get_short_product_name().c_str(), ocs::Version::get_version_string().c_str());
   printf("%s %s [options]\n", MSG_GDI_USAGE_USAGESTRING , "sge_shepherd");
   printf("   %-40.40s %s\n", MSG_GDI_USAGE_help_OPT , MSG_GDI_UTEXT_help_OPT);

}

/**
 * @brief Entry point of the shepherd
 *
 * Reads the configuration file of the job directory, sets up the processor set and binding,
 * runs prolog, pe_start, job, pe_stop and epilog, and writes the exit status of the job for execd.
 *
 * @param argc number of command line arguments
 * @param argv command line arguments; only `-help` is evaluated
 * @return the exit code of the shepherd
 */
int main(int argc, char **argv) {
   char *admin_user;
   char *script_file;
   char *pe;
   pid_t pe_pid;
   int script_timeout;
   int exit_status = 0;
   int uid, i, ret;
   pid_t pid;
   SGE_STRUCT_STAT buf;
   int ckpt_type;
   int return_code = 0;
   int run_epilog, run_pe_stop;
   bool is_interactive_job = false; // is a qrsh/qlogin/qrlogin job

   if (argc >= 2) {
      if ( strcmp(argv[1],"-help") == 0) {
         show_shepherd_version();
         return 0;
      }
   }
   // The shepherd runs threads (interactive jobs, commlib) while it switches between root and the admin
   // user, e.g. to signal the job or to talk to systemd. Each switch must only change the ids of the thread
   // that makes it (CS-3410).
   const bool thread_scope_ids = ocs_uidgid_set_thread_scope(true);
   shepherd_trace_init();
   if (!thread_scope_ids) {
      shepherd_trace("effective user id switches apply to all threads on this platform");
   }

   shepherd_trace("shepherd called with uid = " uid_t_fmt ", euid = " uid_t_fmt,
                  getuid(), geteuid());

   shepherd_state = SSTATE_BEFORE_PROLOG;
   if (getcwd(shepherd_job_dir, 2047) == nullptr) {
      shepherd_error(1, "can't read cwd - getcwd failed: %s", ocs_strerror(errno));
   }

   /* CS-2226: open the FIFO (created by execd in the
    * active job dir == cwd). O_RDWR so poll() never reports EOF while no
    * execd writer is attached; O_NONBLOCK for draining; O_CLOEXEC so the
    * job child does not inherit it. Absent (old execd / mkfifo failed) ->
    * fd stays -1 and the legacy signal path is used. The shepherd parent
    * stays root for the job's lifetime, so there is no setuid/ownership
    * issue with holding this fd. */
   g_sr_fifo_fd = open("signal_pipe", O_RDWR | O_NONBLOCK | O_CLOEXEC);
   if (g_sr_fifo_fd < 0 && errno != ENOENT) {
      shepherd_trace("open(signal_pipe) failed: %s", ocs_strerror(errno));
   } else {
      shepherd_trace("opened signal_pipe successfully");
   }

   if (argc >= 2 && strcmp("-bg", argv[1]) == 0) {
      foreground = false;   // no shepherd_trace() output to stdout
   }

   set_shepherd_signal_mask();

   config_errfunc = shepherd_error_ptr;

   /*
    * read configuration file
    * this is done because we need to know the name of the admin user
    * for file creation
    */
   if ((ret=read_config("config"))) {

      /* if we can't read the config file, try to switch to admin user
       * that our error/trace message can be successfully logged
       * this is done in case where our getuid() is root and our
       * geteuid() is a normal user id
       */
       if(getuid() == SGE_SUPERUSER_UID &&
          geteuid() != SGE_SUPERUSER_UID) {
          char name[128];
          if (!sge_uid2user(geteuid(), name, sizeof(name), MAX_NIS_RETRIES)) {
             std::string ignored;
             sge_set_admin_username(name, ignored);
             sge_switch2admin_user();
          }
      }
      shepherd_error(1, "can't read configuration file: %s", ocs_strerror(errno));
   }

   {
      char *tmp_rsh_daemon;
      char *tmp_rlogin_daemon;
      char *tmp_qlogin_daemon;

      /*
       * Check if we have to use the old or the new (builtin)
       * interactive job support.
       * TODO: allow dynamic configuration for each job?
       */
      config_errfunc = nullptr;
      script_file = get_conf_val("script_file");
      if (script_file != nullptr && strcasecmp(script_file, JOB_TYPE_STR_QRSH) == 0) {
         is_interactive_job = true;
         tmp_rsh_daemon = get_conf_val("rsh_daemon");
         if (tmp_rsh_daemon != nullptr
             && strcasecmp(tmp_rsh_daemon, "builtin") == 0) {
            g_new_interactive_job_support = true;
            shepherd_trace("rsh_daemon = %s", tmp_rsh_daemon);
         }
      }

      if (script_file != nullptr && strcasecmp(script_file, JOB_TYPE_STR_QRLOGIN) == 0) {
         is_interactive_job = true;
         tmp_rlogin_daemon = get_conf_val("rlogin_daemon");
         if (tmp_rlogin_daemon != nullptr
             && strcasecmp(tmp_rlogin_daemon, "builtin") == 0) {
            g_new_interactive_job_support = true;
            shepherd_trace("rlogin_daemon = %s", tmp_rlogin_daemon);
         }
      }

      if (script_file != nullptr && strcasecmp(script_file, JOB_TYPE_STR_QLOGIN) == 0) {
         is_interactive_job = true;
         tmp_qlogin_daemon = get_conf_val("qlogin_daemon");
         if (tmp_qlogin_daemon != nullptr
             && strcasecmp(tmp_qlogin_daemon, "builtin") == 0) {
            g_new_interactive_job_support = true;
            shepherd_trace("qlogin_daemon = %s", tmp_qlogin_daemon);
         }
      }
      config_errfunc = shepherd_error_ptr;
   }

   /* init admin user stuff */
   admin_user = get_conf_val("admin_user");
   if (std::string admin_err; sge_set_admin_username(admin_user, admin_err)) {
      shepherd_error(1, SFNMAX, admin_err.c_str());
   }

   if (sge_switch2admin_user()) {
      shepherd_error(1, "can't switch to admin user: sge_switch2admin_user() failed");
   }

	/* finalize initialization of shepherd_trace - give the trace file
	 * to the job owner so not only root/admin user but also he can use
	 * the trace file later.
	 */
   shepherd_trace_chown(get_conf_val("job_owner"));
   /*
    * Close trace file to force a new open() with super user credentials for
    * NFS writes. Otherwise, we will see EACCESS for all writes from now on
    * until start bracketing file operations with seteuid(0), seteuid(admin_user).
    * The next shepherd_trace() will open the trace file automatically.
    */
   shepherd_trace_exit();

   if (shepherd_trace("starting up %s", ocs_feature_product_name(FS_VERSION).c_str()) != 0) {
      shepherd_error(1, "can't write to \"trace\" file");
   }

   /* do not start job in cases of wrong configuration of job control methods */
   verify_method("terminate_method");
   verify_method("suspend_method");
   verify_method("resume_method");

   /* write our pid to file */
   pid = getpid();

   {
      // the reason is no longer cut at 255 characters (CS-3463)
      std::string pid_file_error;
      if (!shepherd_write_pid_file(pid, pid_file_error)) {
         shepherd_error(1, "%s", pid_file_error.c_str());
      }
   }

   uid = getuid();

   if (!sge_is_start_user_superuser()) {
      shepherd_trace("warning: starting not as superuser (uid=%d)", uid);
   }

   /* Shepherd in own process group */
   i = setpgid(pid, pid);
   shepherd_trace("setpgid(" pid_t_fmt ", " pid_t_fmt ") returned %d", pid, pid, i);

   if ((ckpt_type = check_ckpttype()) == -1) {
      shepherd_error(1, "checkpointing with incomplete specification or "
                     "unknown interface requested");
   }

   script_timeout = get_conf_number<int>("script_timeout");
   notify = get_conf_number<int>("notify");

   ocs::shepherd_systemd_init();

   /*
    * Create processor set
    */
   sge_pset_create_processor_set();

   // do the new scheduler-binding
#if defined(OCS_HWLOC)
   ocs::BindingShepherd::do_thread_binding();
#endif

   pe = get_conf_val("pe");
   if (!strcasecmp(pe, NONE_STR)) {
      pe = nullptr;
   }

   run_epilog = 1;
   if ((exit_status = do_prolog(script_timeout, ckpt_type, is_interactive_job))) {
      if (exit_status == SSTATE_BEFORE_PROLOG)
         run_epilog = 0;
   } else if (pending_sig(SIGTTOU)) {
      /* got a signal during prolog causing job to migrate? */
      shepherd_trace("got SIGMIGR before job start");
      exit_status = 0; /* no error */
      create_checkpointed_file(0);
   } else if (pending_sig(SIGKILL)) {
      /* got a signal during prolog causing job exit ? */
      shepherd_trace("got SIGKILL before job start");
      exit_status = 0; /* no error */
   } else {
      /* start pe_start */
      run_pe_stop = 1;
      if (pe && (exit_status = do_pe_start(script_timeout, ckpt_type, &pe_pid, is_interactive_job))) {
         if (exit_status == SSTATE_BEFORE_PESTART) {
            run_pe_stop = 0;
         }
      } else {
         shepherd_state = SSTATE_BEFORE_JOB;
         /* start job script */
         script_file = get_conf_val("script_file");
         if (strcasecmp(NONE_STR, script_file)) {
            if (pending_sig(SIGKILL)) {
               shepherd_trace("got SIGKILL before job start");
               exit_status = 0; /* no error */
            } else if (pending_sig(SIGTTOU)) {
               shepherd_trace("got SIGMIGR before job start");
               create_checkpointed_file(0);
               exit_status = 0; /* no error */
            } else {
               exit_status = start_child("job", script_file, nullptr, 0, ckpt_type, is_interactive_job);
               // the Result of the job scope is final only when systemd has stopped it
               ocs::shepherd_systemd_wait_for_job_scope_stopped();

               if (count_exit_status()>0) {
                  /*
                  ** in this case the child didn't get to the exec call or it failed
                  ** the status that waitpid and finally start_child returns is
                  ** reserved for the exit status of the job
                  */

                  /* we may not give up here
                     start pe_stop and epilog before exiting */
                  shepherd_trace("failed starting job");
               } else {
                  bool call_error_impl = false;

                  switch( exit_status ) {
                     case RESCHEDULE_EXIT_STATUS:
                        if (get_conf_number<int>("forbid_reschedule") == 0) {
                           shepherd_state = SSTATE_AGAIN;
                           call_error_impl = true;
                        }
                        break;
                     case APPERROR_EXIT_STATUS:
                        if (get_conf_number<int>("forbid_apperror") == 0) {
                           shepherd_state = SSTATE_APPERROR;
                           call_error_impl = true;
                        }
                        break;
                  }
                  if( call_error_impl ) {
                     shepherd_error(0, "exit_status of job start = %d",
                                    exit_status);
                  }
               }
            }
         } else {
            shepherd_trace("no script to start");
         }

         clear_queued_signals();
      }

      /* start pe_stop */
      if (pe && run_pe_stop) {
         do_pe_stop(script_timeout, ckpt_type, &pe_pid, is_interactive_job);
      }
   }

   if (run_epilog) {
      do_epilog(script_timeout, ckpt_type, is_interactive_job);
   }

   /*
    * Free previously created processor set
    */
   sge_pset_free_processor_set();

   if (!SGE_STAT("exit_status", &buf) && buf.st_size) {
      shepherd_read_exit_status_file(&return_code);
   } else {
      /* ensure an exit status file exists */
		shepherd_write_exit_status("0");
      return_code = 0;
   }

   if (search_conf_val("qrsh_control_port") != nullptr) {
      shepherd_write_shepherd_about_to_exit_file();
      if (!g_new_interactive_job_support) {
         write_exit_code_to_qrsh(exit_status_for_qrsh);
      } else {
         shepherd_trace("writing exit status to qrsh: %d", exit_status_for_qrsh);
         close_parent_loop(exit_status_for_qrsh);
      }
   }

   shepherd_trace("shepherd about to exit %d", return_code);
   shepherd_trace_exit();
   return return_code;
}

/**
 * @brief Start a child - the job or one of its procedures - and wait for its end
 *
 * @param childname "prolog", "pe_start", "job", "pe_stop" or "epilog"
 * @param script_file the command line or script to start; for a procedure the expanded method,
 *        which the child may modify
 * @param[out] pidp nullptr to kill the process group after the child exited, so nothing hangs
 *        around; otherwise a kill is only sent on an error, and the pid is saved here for later use
 * @param timeout seconds the child may run, 0 for no limit
 * @param ckpt_type the checkpointing type bits of the job (CKPT_*)
 * @param is_interactive_job whether the job is an interactive one
 *
 * The configuration value "pty" is parsed strictly with ocs::uti::parse_number() (CS-3409): a value with
 * text attached is taken as unset, sscanf() took its number.
 *
 * @return the exit status of the child
 */
static int start_child(
   const char *childname,
   /* prolog, job, epilog */
   char *script_file,
   pid_t *pidp,
   int timeout,
   int ckpt_type, bool is_interactive_job
) {
   SGE_STRUCT_STAT buf;
   struct rusage rusage;
   uint64_t start_time, end_time;
   uint32_t wait_status = 0;
   int pid, status, core_dumped, ret;
   int child_signal = 0;
   int exit_status = 0;
   int wexit_flag_true = 1;
   int fd_pipe_in[2] = {-1, -1};
   int fd_pipe_out[2] = {-1, -1};
   int fd_pipe_err[2] = {-1, -1};
   int fd_pipe_to_child[2] = {-1, -1};
   int fd_pty_master = -1;
   auto use_pty = ocs::Ternary::Unset;
   // error text of fork_pty(), fork_no_pty() and wait_my_builtin_ijs_child(); it allocated on the heap
   // before CS-3463 as well, also in the child of fork_pty() and fork_no_pty(), which write it after the fork
   std::string error;
   bool is_interactive = false;
   ckpt_info_t ckpt_info = {0, 0, 0};

   ckpt_info.type = ckpt_type;

   // Is what we are starting an interactive job?
   // It could also be e.g a prolog/epilog script of an interactive job
   if (strcmp(childname, "job") == 0) {
      is_interactive = is_interactive_job;
   }

   /* Try to read "pty" from config, if it is not there or set to "2", use default */
   {
      char *conf_val = get_conf_val("pty");
      // strict (CS-3423): a value that is no number keeps the default, as before; "1x" was taken as 1
      if (int pty = 0; conf_val != nullptr && ocs::uti::parse_number(conf_val, pty) &&
                       pty >= static_cast<int>(ocs::Ternary::No) && pty <= static_cast<int>(ocs::Ternary::Unset)) {
         use_pty = static_cast<ocs::Ternary>(pty);
      }
      if (use_pty == ocs::Ternary::Unset) {  /* use default */
         if (strcasecmp(script_file, JOB_TYPE_STR_QRSH) == 0) {
            /* by default, qrsh <no command> doesn't use a pty */
            use_pty = ocs::Ternary::No;
         } else {
            /* by default, qrsh <command> and qlogin use a pty */
            use_pty = ocs::Ternary::Yes;
         }
      }
   }

   /* Don't care about checkpointing for "commands other than "job" */
   if (strcmp(childname, "job")) {
      ckpt_info.type = 0;
   }

   if (ocs::uti::has_all(ckpt_info.type, CKPT_REST_KERNEL) && strcmp(childname, "job") == 0) {
      set_ckpt_restart_command(childname, ckpt_info.type, rest_command);
      shepherd_trace("restarting job from checkpoint arena");

      shepherd_trace("restarting job from checkpoint arena");
      pid = start_async_command("restart", rest_command.data());
   } else { /* not job or job and not checkpointing */
      if (!g_new_interactive_job_support || !is_interactive) {
         if (use_pty == ocs::Ternary::Yes && strcasecmp(script_file, JOB_TYPE_STR_QSH) != 0) {
            shepherd_trace("calling fork_pty()");
            pid = fork_pty(&fd_pty_master, fd_pipe_err, error);
         } else {
            pid = fork();
         }
      } else {
         /*
          * Create a pipe to tell child when communication to client is set up
          * and child can start the job.
          */
         ret = pipe(fd_pipe_to_child);
         shepherd_trace("pipe to child uses fds %d and %d", fd_pipe_to_child[0], fd_pipe_to_child[1]);
         if (ret < 0) {
            shepherd_error(1, "can't create pipe to child! %s (%d)", ocs_strerror(errno), errno);
            return 1;
         }

         /*
          * Open a pty and do the fork. The parent gets the pty master, the
          * child gets the pty slave. The slave pty becomes stdin/stdout/stderr
          * of the child.
          */
         if (use_pty == ocs::Ternary::Yes) {
            shepherd_trace("calling fork_pty()");
            pid = fork_pty(&fd_pty_master, fd_pipe_err, error);
         } else {
            shepherd_trace("calling fork_no_pty()");
            pid = fork_no_pty(fd_pipe_in, fd_pipe_out, fd_pipe_err, error);
         }
      }

      if (pid == 0) { // child
         if (g_new_interactive_job_support && is_interactive) {
            // When we are running a builtin interactive job, in foreground mode shepherd_trace() would
            // print the messages to stdout which is redirected to a pipe to the shepherd parent.
            // The output would then be forwarded to the qrsh client.
            // Disable foreground mode.
            foreground = false;

            // Why do we wait until the connection to qrsh is up?
            // To avoid starting the job when the qrsh client has terminated in the meantime?
            ret = wait_until_parent_has_registered_to_server(fd_pipe_to_child);
            if (ret < 0) {
               return ret;
            }
         }
         shepherd_trace("child: starting son(%s, %s, 0);", childname, script_file);
         son(childname, script_file, 0, is_interactive_job);
      }
   }

   if (pid == -1) {
      if (!g_new_interactive_job_support || !is_interactive) {
         shepherd_error(1, "can't fork \"%s\"", childname);
      } else {
         // fork_pty() and fork_no_pty() also set the text when fork() itself fails (CS-3543); it was empty
         // before, and "(null)" was printed before CS-3463
         shepherd_error(1, "can't fork \"%s\": %s", childname, error.c_str());
      }
   }

   /* parent */
   shepherd_trace("parent: forked \"%s\" with pid %d", childname, pid);

   change_shepherd_signal_mask();

   start_time = sge_get_gmt64();

   /* Write pid to job_pid file and set ckpt_pid to original job pid
    * Kill job if we can't write job_pid file and exit with error
    * sets ckpt_pid to 0 for non-kernel level checkpointing jobs
    */
   if (strcmp(childname, "job") == 0) {
      handle_job_pid(ckpt_info.type, pid, &(ckpt_info.pid));
   }

   /* Does not affect pe/prolog/epilog etc. since ckpt_type is set to 0 */
   set_ckpt_params(ckpt_info.type, ckpt_command, migr_command, clean_command, &(ckpt_info.interval));

   if (received_signal > 0 && received_signal != SIGALRM) {
      int sig = map_signal(received_signal);
      int tmp_ret = add_signal(sig);

      received_signal = 0;
      if (tmp_ret) {
         shepherd_trace("failed to store received signal");
      }
   }

   if (timeout) {
      shepherd_trace("using signal delivery delay of %d seconds", timeout);
      alarm(timeout);
   } else {
      int number_of_signals = get_n_sigs();

      if (number_of_signals > 0) {
         shepherd_trace("there are %d signals to deliver. Wait %d s until "
                        "job has been started.", number_of_signals,
                        SIGNAL_DELIVERY_DELAY_AFTER_FORK);
         alarm(SIGNAL_DELIVERY_DELAY_AFTER_FORK);
      }
   }

   if (ckpt_info.type) {
      shepherd_trace("parent: %s-pid: %d - ckpt_pid: %d - "
                     "ckpt_interval: %d - ckpt_signal %d", childname,
                     pid, ckpt_info.pid, ckpt_info.interval, ckpt_signal);
   } else {
      shepherd_trace("parent: %s-pid: %d", childname, pid);
   }

   if (!g_new_interactive_job_support || !is_interactive) {
      /* Wait until child finishes ----------------------------------------*/
      status = wait_my_child(pid, childname, timeout, &ckpt_info, &rusage,
                             fd_pty_master, fd_pipe_err[0]);
   } else { /* g_new_interactive_job_support is true && is_interactive */
      ijs_fds_t ijs_fds;

      ijs_fds.pty_master    = fd_pty_master;
      ijs_fds.pipe_in       = fd_pipe_in[1];        /* write end of pipe */
      ijs_fds.pipe_out      = fd_pipe_out[0];       /* read end of pipe */
      ijs_fds.pipe_err      = fd_pipe_err[0];       /* read end of pipe */
      ijs_fds.pipe_to_child = fd_pipe_to_child[1];  /* write end of pipe */

      /* close the not used ends of the pipes */
      close(fd_pipe_in[0]);       fd_pipe_in[0] = -1;
      close(fd_pipe_out[1]);      fd_pipe_out[1] = -1;
      close(fd_pipe_err[1]);      fd_pipe_err[1] = -1;
      close(fd_pipe_to_child[0]); fd_pipe_to_child[0] = -1;

      /* wait blocking until the child process has ended */
      status = wait_my_builtin_ijs_child(pid, childname, timeout,
                  &ckpt_info, &ijs_fds, &rusage, error);
   }
   alarm(0);
   end_time = sge_get_gmt64();

   shepherd_trace("reaped \"%s\" with pid %d", childname, pid);

   if (ckpt_info.type) {
      /*
       * empty file is a hint to reschedule that job. If we already have a
       * checkpoint in the arena there is a dummy string in the file
       */
      if (!checkpointed_file_exists()) {
         create_checkpointed_file(0);
      }
   }

   if (WIFSIGNALED(status)) {
      shepherd_trace("%s exited due to signal", childname);

      if (ckpt_info.type != 0 && !signalled_ckpt_job) {
         unlink("checkpointed");
         shepherd_trace("%s exited due to signal but not due to checkpoint", childname);
         if (ocs::uti::has_all(ckpt_info.type, CKPT_KERNEL)) {
            shepherd_trace("starting ckpt clean command");
            start_clean_command(clean_command.data());
         }
      }

      child_signal = WTERMSIG(status);
#ifdef WCOREDUMP
      core_dumped = WCOREDUMP(status);
#else
      core_dumped = status & 80;
#endif
      if (timeout && child_signal == SIGALRM) {
         shepherd_trace("%s expired timeout of %d seconds and was "
                        "killed%s", childname, timeout,
                        core_dumped ? " (core dumped)": "");
      } else {
         shepherd_trace("%s signaled: %d%s", childname,
                        child_signal,
                        core_dumped ? " (core dumped)": "");
      }

      exit_status = 128 + child_signal;

      wait_status = SGE_SET_WSIGNALED(wait_status, wexit_flag_true);
      wait_status = SGE_SET_WCOREDUMP(wait_status, core_dumped);
      wait_status = SGE_SET_WSIGNAL(wait_status, sge_map_signal(child_signal));
   } else {
      shepherd_trace("%s exited not due to signal", childname);

      if (ckpt_info.type != 0 && !signalled_ckpt_job) {
         shepherd_trace("checkpointing job exited normally");
         unlink("checkpointed");
         if (ocs::uti::has_all(ckpt_info.type, CKPT_KERNEL)) {
            shepherd_trace("starting ckpt clean command");
            start_clean_command(clean_command.data());
         }
      }

      if (WIFEXITED(status)) {
         exit_status = WEXITSTATUS(status);
         shepherd_trace("%s exited with status %d%s",
            childname, exit_status,
            (exit_status==RESCHEDULE_EXIT_STATUS || exit_status==APPERROR_EXIT_STATUS)?
            " -> rescheduling":"");

         wait_status = SGE_SET_WEXITED(wait_status, wexit_flag_true);
         wait_status = SGE_SET_WEXITSTATUS(wait_status, exit_status);

      } else {
         /* should be virtually impossible, see wait_my_child() why */
         exit_status = -1;
         shepherd_trace("%s did not exit and was not signaled",
                                childname);
      }
   }

   if (!pidp || exit_status != 0) {
      /* Kill all processes of the process group of the forked child.
         This is to ensure that nothing hangs around. */
      if (!strcmp("job", childname)) {
         if (ckpt_info.pid != 0)   {
            shepherd_signal_job(-ckpt_info.pid, SIGKILL);
         } else {
            shepherd_signal_job(-pid, SIGKILL);
         }
      }
   } else {
      *pidp = pid;
   }

   /*
   ** write no usage in case of error (son() has written to error file)
   */
   if (!SGE_STAT("exit_status", &buf) && buf.st_size) {
      /*
      ** in this case the child didn't get to the exec call, or it failed
      ** the status that waitpid and finally start_child returns is
      ** reserved for the exit status of the job
      */
      notify_tasker(exit_status);
      return exit_status;
   }

   if (!strcmp("job", childname)) {
      /*
       * The new interactive job support uses the qrsh_starter in case of
       * qrsh <with command> jobs.
       */
      if (!g_new_interactive_job_support ||
          (g_new_interactive_job_support &&
           strcasecmp(script_file, JOB_TYPE_STR_QRSH) == 0)) {
         if (search_conf_val("rsh_daemon") != nullptr) {
            int qrsh_exit_code = -1;
            int success = 1;

            sge_switch2start_user();
            success = get_exit_code_of_qrsh_starter(&qrsh_exit_code);
            delete_qrsh_pid_file();
            sge_switch2admin_user();

            if (success != 0) {
               /*
                * qrsh_starter did not write the exit code of the command, e.g. because it was
                * killed together with the command (kill of the process group, OOM kill of the
                * job scope). Keep the exit status of qrsh_starter itself.
                */
               shepherd_trace("can't get qrsh_exit_code, using the exit status %d of qrsh_starter",
                              exit_status);
            } else if (WIFEXITED(qrsh_exit_code)) {
               /* normal exit */
               exit_status = WEXITSTATUS(qrsh_exit_code);

               if (const auto qrsh_error = get_error_of_qrsh_starter(); qrsh_error) {
                  shepherd_error(1, "startup of qrsh job failed: " SFN, qrsh_error->c_str());
               } else {
                  shepherd_trace("job exited normally, exit code is %d", exit_status);
               }
            } else if (WIFSIGNALED(qrsh_exit_code)) {
               /* qrsh job was signaled */
               child_signal = WTERMSIG(qrsh_exit_code);
               exit_status = 128 + child_signal;
               shepherd_trace("job exited on signal %d, exit code is %d",
                              child_signal, exit_status);
            }
         }
      }

      /******* write usage to file "usage" ************/
      shepherd_write_usage_file(wait_status, exit_status, child_signal, start_time, end_time, &rusage);

      /* this is SEMPA stuff */
      notify_tasker(exit_status);

      exit_status_for_qrsh = exit_status;

      /*
       *  we are not interested in exit status of job
       *  except it was the RESCHEDULE_EXIT_STATUS or APPERROR_EXIT_STATUS
       */
      if( exit_status != RESCHEDULE_EXIT_STATUS
       && exit_status != APPERROR_EXIT_STATUS ) {
         exit_status = 0;
      } else if( exit_status == RESCHEDULE_EXIT_STATUS ) {
         shepherd_trace("keep RESCHEDULE_EXIT_STATUS");
      } else if( exit_status == APPERROR_EXIT_STATUS ) {
         shepherd_trace("keep APPERROR_EXIT_STATUS");
      }

   } /* if child == job */

   /* All done. Leave the rest to the execd */
   return exit_status;
}

/**
 * @brief Read the hostname and the port of the builtin IJS server from the job config
 *
 * The builtin IJS server runs in the qrsh or qlogin client; its address is the
 * config entry `qrsh_control_port` in the form `host:port`.
 *
 * @note MT-NOTE: get_remote_host_and_port_from_config() is not MT safe
 *
 * @param[out] hostname the name of the remote host (= submit host) of this builtin qrsh/qlogin job;
 *                      only modified if the function succeeds
 * @param[out] port the port of the builtin IJS server; only modified if the function succeeds
 * @param[out] error gets the error message in case of error, replacing its content; not modified on success
 * @return 0 on success, 2 if `qrsh_control_port` is not set in the config, 3 if the value of
 *         `qrsh_control_port` is invalid (1 is no longer returned, it stood for a nullptr error buffer)
 */
static int get_remote_host_and_port_from_config(std::string &hostname, int *port, std::string &error) {
   const char *address = get_conf_val("qrsh_control_port");
   if (address == nullptr) {
      error = "config does not contain entry for qrsh_control_port";
      return 2;
   }

   const char *separator = strchr(address, ':');
   if (separator == nullptr) {
      error.clear();
      ocs::uti::sprintf_append(error, "illegal value for qrsh_control_port: \"%s\". Should be host:port", address);
      return 3;
   }

   // strict (CS-3438): atoi() made a broken port 0 and the connect failed later without saying why
   int parsed_port = 0;
   if (!ocs::uti::parse_number(separator + 1, parsed_port) || parsed_port <= 0 || parsed_port > 65535) {
      error.clear();
      ocs::uti::sprintf_append(error, "illegal port in qrsh_control_port: \"%s\". Should be host:port", address);
      return 3;
   }

   // copy the host part, independently of the configuration buffer
   hostname.assign(address, separator - address);
   *port = parsed_port;

   return 0;
}

/**
 * @brief Wait until the builtin IJS job finishes
 *
 * In case of severe errors this function exits the shepherd!
 *
 * @note MT-NOTE: wait_my_builtin_ijs_child() is not MT safe
 * @see wait_my_child()
 *
 * @param pid PID of the builtin IJS job
 * @param childname what kind of job it is: "job", "pe_start", ...
 * @param timeout timeout for prolog/epilog script, 0 for the job
 * @param p_ckpt_info checkpointing info
 * @param p_ijs_fds the fds that connect us to the job
 * @param[out] rusage gets filled with the usage of the job
 * @param[in,out] error gets the error message if an error happens, replacing its content; in that case the
 *                shepherd exits with it (printed cut at 100 characters)
 * @return the exit status of the job
 */
static int wait_my_builtin_ijs_child(
int           pid,           /* IN: pid of child/job */
const char    *childname,    /* IN: "job", "pe_start", ...     */
int           timeout,       /* IN: used for prolog/epilog script, 0 for job */
ckpt_info_t   *p_ckpt_info,  /* IN: data for checkpointing handling */
ijs_fds_t     *p_ijs_fds,    /* IN: file descriptors needed for IJS */
struct rusage *rusage,       /* OUT: accounting information */
std::string   &error         /* OUT: error message - if any */
) {
   char    *job_owner;
   std::string remote_host;
   int     ret;
   int     remote_port  = 0;
   int     exit_status  = -1;

   /* read destination host and port from config */
   // on success the host name is always set
   ret = get_remote_host_and_port_from_config(remote_host, &remote_port, error);
   if (ret != 0 || remote_port == 0) {
      shepherd_error(1, "startup of qrsh job failed: " SFN, error.c_str());
   }
   job_owner = get_conf_val("job_owner");

   /*
    * For performance reasons, we read the tls state from the config,
    * not from the bootstrap file. The bootstrap file might reside on
    * a very, very slow drive.
    */
   cl_framework_t communication_mode = CL_CT_TCP;
   if (strcasecmp(get_conf_val("tls"), "true") == 0 ||
              strcasecmp(get_conf_val("tls"), "1") == 0) {
      communication_mode = CL_CT_SSL_TLS;
      shepherd_trace("using tls encryption");
   }

   // parent_loop() replaces the text of error, it is only read when parent_loop() failed
   ret = parent_loop(pid, childname, timeout, p_ckpt_info, p_ijs_fds, job_owner, remote_host.c_str(), remote_port,
                     communication_mode, &exit_status, rusage, error);
   if (ret != 0) {
      shepherd_error(1, "startup of qrsh job failed: " SFN, error.c_str());
   }

   /*shepherd_signal_job(-pid, SIGKILL);*/
   sge_switch2start_user();
   kill(-pid, SIGKILL);
   sge_switch2admin_user();

   p_ckpt_info->interval = 0;

   return exit_status;
}

static void verify_method(const char *method_name) {
   char *override_signal;

   if ((override_signal = search_nonone_conf_val(method_name))) {

      if (!config_is_absolute_script_path(override_signal) &&
         shepherd_sys_str2signal(override_signal)<0) {
         shepherd_error(1, "cannot convert " SFN " " SFQ " into a "
                              "valid signal number at this machine",
                              method_name, override_signal);
      } /* else:
         it must be path of a signal script:
         AH: I'd like to do a stat(2) on the path to ensure that the
         signal script can be started before starting the job itself.
         But therefore we had to change into the jobs target user ..
      */
   }
}

/****** shepherd/core/forward_signal_to_job() *********************************
*  NAME
*     forward_signal_to_job() -- Forward signal to job.
*
*  SYNOPSIS
*     static void forward_signal_to_job(int pid, int timeout,
*                                       int *postponed_signal,
*                                       int remaining_alarm,
*                                       pid_t ctrl_pid[3])
*
*  FUNCTION
*     We have gotten a signal. Look for it and forward it to the
*     group of the jobs.
*
*  INPUTS
*     int pid               - pid of the process (group) to be signaled
*     int timeout           - timeout value (0 means implicitly the job)
*     int *postponed_signal - input/output parameter.
*                             used to detect and prevent repeated
*                             initiation of notify mechanism
*                             as this can delay final job
*                             suspension endlessly
*     int remaining_alarm   - if it is necessary to set the alarm
*                             clock, then this timeout value
*                             will be used.
*     pid_t ctrl_pid[3]     - used to store the pids of:
*                             resume_method, stop_method, terminate_method
*******************************************************************************/
static void forward_signal_to_job(int pid, int timeout,
                                  int *postponed_signal,
                                  int remaining_alarm,
                                  pid_t ctrl_pid[3]) {
   int sig;
   static int replace_qrsh_pid = 1; /* cache */

   if (received_signal==SIGALRM) {
      /* a timeout expired */
      if (timeout) {
         shepherd_trace("SIGALRM with timeout");
         if (get_n_sigs() > 0) {
            /* kill directly - a timeout of a script expired */
            shepherd_trace("timeout expired - killing process");
            shepherd_signal_job(-pid, SIGKILL);
         }
         return;
      } else {
         shepherd_trace("SIGALRM without timeout");
      }
      received_signal = 0;
   }

   /* store signal if we got one */
   if (received_signal) {
      shepherd_trace("forward_signal_to_job(): mapping signal %d %s",
         received_signal, sge_sys_sig2str(received_signal));
      sig = map_signal(received_signal);

      received_signal = 0;
      /* store signal in ring buffer */
      if (add_signal(sig)) {
         shepherd_trace("failed to store received signal");
         return;
      }
   }

   /*
   ** jg: in qrsh case, replace job_pid with pid from qrsh_starter
   */
   /* cached info exists? */
   if (replace_qrsh_pid) {
      /* do we signal a qrsh job? */
      if (search_conf_val("qrsh_pid_file") == nullptr) {
         replace_qrsh_pid = 0;
      } else {
         char *qrsh_pid_file;
         pid_t qrsh_pid;

         /* read pid from qrsh_starter */
         qrsh_pid_file = get_conf_val("qrsh_pid_file");

         shepherd_read_qrsh_pid_file(qrsh_pid_file, &qrsh_pid,
                                     &replace_qrsh_pid);

      }
   }

   /* forward signals */
   if (!timeout) { /* signals for scripts with timeouts are stored */
      sig = get_signal();
      while (sig != -1 && sig != 0) {
         switch (sig) {
         case SIGCONT:
            shepherd_deliver_signal(sig, pid, postponed_signal,
                                    remaining_alarm, &(ctrl_pid[0]));
            break;
         case SIGSTOP:
            shepherd_deliver_signal(sig, pid, postponed_signal,
                                    remaining_alarm, &(ctrl_pid[1]));
            break;
         case SIGKILL:
            signalled_ckpt_job = 0;
            shepherd_deliver_signal(sig, pid, postponed_signal,
                                    remaining_alarm, &(ctrl_pid[2]));
            break;
         case SIGTTOU:
            signalled_ckpt_job = 1;
            sig = SIGKILL;
            shepherd_signal_job(-pid, sig);
            shepherd_trace("kill(%d, %s) -> checkpoint initiation -> "
                           "killing job", -pid, sge_sys_sig2str(sig));
            break;
         case SIGUSR1:
            signalled_ckpt_job = 0;
            shepherd_trace("kill(%d, %s)", -pid, sge_sys_sig2str(sig));
            shepherd_signal_job(-pid, sig);
            break;
         case SIGUSR2:
            signalled_ckpt_job = 0;
            shepherd_trace("kill(%d, %s)", -pid, sge_sys_sig2str(sig));
            shepherd_signal_job(-pid, sig);
            break;
         default:
            shepherd_trace("kill(%d, %s)", -pid, sge_sys_sig2str(sig));
            shepherd_signal_job(-pid, sig);
            break;
         }
         sig = get_signal();
      }
   }
}

static const char *method_name[] = {
   "resume_method",
   "suspend_method",
   "terminate_method",
   nullptr
};


static int signal_array[] = {
   SIGCONT,
   SIGSTOP,
   SIGKILL,
   0
};

static const char *notify_name[] = {
      "",
      "notify_susp",
      "notify_kill",
      nullptr
};

/****** shepherd/core/shepherd_find_method() *********************************
*  NAME
*     shepherd_find_method() -- find the method_name for a signal
*
*  SYNOPSIS
*     static const char* shepherd_find_method(int sig)
*
*  FUNCTION
*
*    find the method_name for a signal
*
*  INPUTS
*     int pid               - the signal
*******************************************************************************/
static const char* shepherd_find_method(int sig) {

   int index;

   /*
    * Find names of variables stored in the config file
    */
   for (index = 0; method_name[index] != nullptr; index++) {
      if (signal_array[index] == sig) {
         break;
      }
   }
   return method_name[index];
}

/****** shepherd/core/shepherd_find_notify() *********************************
*  NAME
*     shepherd_find_method() -- find the notify_name for a signal
*
*  SYNOPSIS
*     static const char* shepherd_find_notify(int sig)
*
*  FUNCTION
*
*    find the notify_name for a signal
*
*  INPUTS
*     int pid               - the signal
*******************************************************************************/
static const char* shepherd_find_notify(int sig) {

   int index;

   /*
    * Find names of variables stored in the config file
    */
   for (index = 0; notify_name[index] != nullptr; index++) {
      if (signal_array[index] == sig) {
         break;
      }
   }
   return notify_name[index];
}

/****** shepherd/core/shepherd_deliver_signal() ********************************
*  NAME
*     shepherd_deliver_signal() -- Resume/Suspend/Terminate processgroup
*
*  SYNOPSIS
*     void shepherd_deliver_signal(int sig,
*                                  int pid,
*                                  int *postponed_signal,
*                                  int *remaining_alarm,
*                                  pid_t *ctrl_pid)
*
*  FUNCTION
*     Depending on "sig" the function either resumes, suspends or
*     terminates all processes being part of process group "-pid".
*     This function heeds the configured resume, suspend and terminate
*     method just as the notify mechanism.
*
*     "postponed_signal" and "remaining_alarm" will be used to detect
*     repeated signals which arrive during the time between the processes
*     got their notification signal and the final signal/method
*     (e.g. SIGKILL arrives but SIGUSR2 was already sent due to a
*      previous SIGKILL).
*
*     "ctrl_pid" will only be used if a script has to be started.
*     This variable will then contain the pid of the scripts process.
*
*  INPUTS
*     int sig               - signal (SIGCONT, SIGSTOP or SIGKILL)
*     int pid               - pid
*     int *postponed_signal - used for notification mechanism
*     int remaining_alarm   - used for notification mechanism
*     pid_t *ctrl_pid       - pid of applications which might be started
*
*  RESULT
*     void - none
*******************************************************************************/
void shepherd_deliver_signal(int sig, int pid, int *postponed_signal,
                             int remaining_alarm, pid_t *ctrl_pid) {
   const char* notify_name = shepherd_find_notify(sig);

   /*
    * When notify is used for SIGSTOP the SIGCONT might be sent by execd before
    * the actual SIGSTOP has been delivered. We must clean this state at this point
    * otherwise the next SIGSTOP signal will be delivered without a notify because
    * it is then seen just as repeated initiation of notify mechanism
    */
   if (sig == SIGCONT && notify && *postponed_signal == SIGSTOP)
      *postponed_signal = 0;

   /*
    * Job notification
    */
   if (sig == SIGSTOP || sig == SIGKILL) {
      int seconds = 0;

      if (shepconf_has_to_notify_before_signal(&seconds)) {

         /* sig  *postponed_signal
          *
          * STOP KILL    --> Termination in progress
          *                  Don't send a stop notification
          * KILL KILL    --> Termination notification already handled
          * STOP STOP    --> Suspension notification already handled
          *
          * KILL STOP    ++> Suspension in progress
          *                  Notify the processes about the termination
          */
         if ((sig == SIGSTOP && *postponed_signal == SIGKILL) ||
             (sig == SIGKILL && *postponed_signal == SIGKILL) ||
             (sig == SIGSTOP && *postponed_signal == SIGSTOP)) {
            /*
             * Detect and prevent repeated initiation of notify mechanism
             * as this can delay termination endlessly
             */
            if (sig == *postponed_signal) {
               shepherd_trace("ignoring repeated %s notification",
                              sge_sys_sig2str(*postponed_signal));
            } else if (sig == SIGSTOP) {
               shepherd_trace("termination in progress - ignoring %s notification",
                              sge_sys_sig2str(*postponed_signal));
            }
            alarm(remaining_alarm);
            return;
         } else {
            int notify_signal = 0;

            if (shepconf_has_notify_signal(notify_name,&notify_signal)) {
               shepherd_trace("kill(%d, %s) -> notification "
                              "for delayed (%d s) signal %s", -pid,
                              sge_sys_sig2str(notify_signal),
                              seconds, sge_sys_sig2str(sig));
            } else {
               shepherd_trace("No notif. signal -> notification "
                              "for delayed (%d s) signal %s",
                              seconds, sge_sys_sig2str(sig));
            }

            if (notify_signal) {
               *postponed_signal = sig;
               shepherd_signal_job(-pid, notify_signal);
               alarm(notify);
               return;
            }
         }
      }
   }

   deliver_signal_or_method_with_retry(sig, pid, remaining_alarm, ctrl_pid);
}

/**
 * @brief Deliver a signal to the job or start the user defined method that replaces it
 *
 * The methods are terminate_method, resume_method and suspend_method.
 *
 * @param sig the signal to deliver
 * @param pid pid of the job
 * @param[in,out] ctrl_pid pid of a method that might be started, -999 when none is running
 * @return true if the signal reached the job (or a user defined method was started), false if
 *         delivery failed, e.g. because the job's process group / systemd scope does not exist
 *         yet; see deliver_signal_or_method_with_retry()
 */
static bool shepconf_deliver_signal_or_method(int sig, int pid, pid_t *ctrl_pid) {

   const char* method_name = shepherd_find_method(sig);
   int new_sig;
   bool delivered = true;
   // reached from the main loop of the shepherd, not from a signal handler (signals are queued, see
   // signal_queue.h); it allocated on the heap before CS-3463 as well
   std::string method;

   /*
    * There are three different ways to signal the processes:
    *
    *    a) Userdefined signal
    *    b) Userdefined method
    *    c) Default signal
    */
   if (shepconf_has_userdef_signal(method_name, &new_sig)) {
      shepherd_trace("kill(%d, %s) -> overriddes kill(%d, %s)",
                     -pid, sge_sys_sig2str(new_sig),
                     -pid, sge_sys_sig2str(sig));
      delivered = shepherd_signal_job(-pid, new_sig);
   } else if (shepconf_has_userdef_method(method_name, method)) {
      shepherd_trace("%s -> overriddes kill(%d, %s)",
                     method.c_str(), -pid,
                     sge_sys_sig2str(sig));
      if (*ctrl_pid == -999) {
         std::string command;

         replace_params(method.c_str(), &command, ctrl_method_variables);
         *ctrl_pid = start_async_command(method_name, command.data());
      } else {
         shepherd_trace("Skipped start of suspend: previous command "
                        "(pid= " pid_t_fmt ") is still active", *ctrl_pid);
      }
   } else {
      shepherd_trace("kill(%d, %s)", -pid, sge_sys_sig2str(sig));
      delivered = shepherd_signal_job(-pid, sig);
   }
   return delivered;
}

/****** shepherd/core/deliver_signal_or_method_with_retry() *******************
*  NAME
*     deliver_signal_or_method_with_retry() -- deliver, retry on a lost race
*
*  SYNOPSIS
*     static bool deliver_signal_or_method_with_retry(int sig, int pid,
*                                                     int remaining_alarm,
*                                                     pid_t *ctrl_pid)
*
*  FUNCTION
*     CS-2476: wrapper around shepconf_deliver_signal_or_method() which makes
*     a failed SIGSTOP/SIGCONT delivery survive.
*
*     Right after the job child has been forked it is neither in its own
*     process group nor in its systemd scope yet - the child creates both
*     itself, which takes a few tens of milliseconds (moving into the cgroup
*     v2 scope alone is measured at ~23 ms). A suspend arriving inside that
*     window fails: kill(-job_pid) returns ESRCH and FreezeUnit() reports
*     "Unit ... not loaded". Before, such a failure was only traced and the
*     suspend was lost until the qmaster resent the signal after 60 s.
*
*     Now the signal is remembered and re-delivered from the SIGALRM path
*     every SUSPEND_RETRY_DELAY seconds until it sticks (or SUSPEND_RETRY_MAX
*     attempts have been made). Any foreign alarm the retry had to preempt
*     (notify, checkpoint interval) is restored once the retry is done.
*
*     Only SIGSTOP/SIGCONT are retried. SIGKILL and friends have their own
*     resend/escalation handling in execd and qmaster and must not be delayed.
*
*  INPUTS
*     int sig               - signal to deliver
*     int pid               - pid of the job
*     int remaining_alarm   - remainder of the alarm the caller paused, 0 if none;
*                             restored once the retries are done
*     pid_t *ctrl_pid       - pid of applications which might be started
*
*  RESULT
*     bool - true if the signal reached the job, false if a retry was armed
*            (or the retry budget is exhausted)
*******************************************************************************/
static bool deliver_signal_or_method_with_retry(int sig, int pid, int remaining_alarm,
                                                pid_t *ctrl_pid) {
   bool delivered = shepconf_deliver_signal_or_method(sig, pid, ctrl_pid);

   if (sig != SIGSTOP && sig != SIGCONT) {
      return delivered;
   }

   if (delivered) {
      if (suspend_retry_signal != 0) {
         shepherd_trace("delivery of %s succeeded after %d retries",
                        sge_sys_sig2str(sig), suspend_retry_count);
         suspend_retry_signal = 0;
         suspend_retry_count = 0;
         if (suspend_retry_saved_alarm > 0) {
            alarm(suspend_retry_saved_alarm);
            suspend_retry_saved_alarm = 0;
         }
      }
      return true;
   }

   if (suspend_retry_count >= SUSPEND_RETRY_MAX) {
      shepherd_trace("giving up on delivering %s after %d attempts",
                     sge_sys_sig2str(sig), suspend_retry_count);
      suspend_retry_signal = 0;
      suspend_retry_count = 0;
      if (suspend_retry_saved_alarm > 0) {
         alarm(suspend_retry_saved_alarm);
         suspend_retry_saved_alarm = 0;
      }
      return false;
   }

   if (suspend_retry_signal == 0) {
      /* first failure - remember what was armed so we can put it back */
      suspend_retry_saved_alarm = remaining_alarm;
   }
   suspend_retry_signal = sig;
   suspend_retry_count++;
   shepherd_trace("delivery of %s failed (job not fully started yet?) - "
                  "retrying in %d s (attempt %d of %d)", sge_sys_sig2str(sig),
                  SUSPEND_RETRY_DELAY, suspend_retry_count, SUSPEND_RETRY_MAX);
   alarm(SUSPEND_RETRY_DELAY);

   return false;
}

/*--------------------------------------------------------------------
 * set_shepherd_signal_mask
 * set signal mask that shpher can handle signals from execd
 *--------------------------------------------------------------------*/
static void set_shepherd_signal_mask() {
   struct sigaction sigact, sigact_old;
   sigset_t mask;

   /* make sure pending SIGPIPE signals logged in trace file */
   set_sig_handler(SIGPIPE);
   {
      sigset_t sigset;
      sigemptyset(&sigset);

      /* already set a handler for SIGPIPE */
      sigaddset(&sigset, SIGPIPE);
       /* don't touch shepherds known signals (handlers set in set_shepherd_signal_mask) */
      sigaddset(&sigset, SIGTTOU);
      sigaddset(&sigset, SIGTTIN);
      sigaddset(&sigset, SIGUSR1);
      sigaddset(&sigset, SIGUSR2);
      sigaddset(&sigset, SIGCONT);
      sigaddset(&sigset, SIGWINCH);
      sigaddset(&sigset, SIGTSTP);
      sge_set_def_sig_mask(&sigset, nullptr);
   }


   /* get mask */
   sigprocmask(SIG_SETMASK, nullptr, &mask);

   sigact.sa_handler = signal_handler;
   sigact.sa_mask = mask;

   /* SA_INTERRUPT is at least needed on SUN4 to interupt waitxx()
    * when a signal arrives
    */

#ifdef SA_INTERRUPT
   sigact.sa_flags = SA_INTERRUPT;
#else
   sigact.sa_flags = 0;
#endif

   sigaction(SIGTTOU, &sigact, &sigact_old); /* init checkpointing    */
   sigaction(SIGTTIN, &sigact, &sigact_old); /* read signal from file */
   sigaction(SIGUSR1, &sigact, &sigact_old);
   sigaction(SIGUSR2, &sigact, &sigact_old);
   sigaction(SIGCONT, &sigact, &sigact_old);
   sigaction(SIGWINCH, &sigact, &sigact_old);
   sigaction(SIGTSTP, &sigact, &sigact_old);
   sigaction(SIGALRM, &sigact, &sigact_old);

   /* allow some more signals */
   sigdelset(&mask, SIGTTOU);
   sigdelset(&mask, SIGTTIN);
   sigdelset(&mask, SIGUSR1);
   sigdelset(&mask, SIGUSR2);
   sigdelset(&mask, SIGCONT);
   sigdelset(&mask, SIGWINCH);
   sigdelset(&mask, SIGTSTP);
   sigdelset(&mask, SIGALRM);

   /* set mask */
   sigprocmask(SIG_SETMASK, &mask, nullptr);
}

static void change_shepherd_signal_mask() {
   sigset_t mask;

   sigprocmask(SIG_SETMASK, nullptr, &mask);
   sigdelset(&mask, SIGTERM);
   sigprocmask(SIG_SETMASK, &mask, nullptr);
}

/**
 * @brief Determine the checkpointing type of the job from its configuration
 *
 * A checkpointing job needs the complete set of `ckpt_*` entries; `ckpt_restarted` must be a number
 * (strict since CS-3438, atoi() took a broken value as 0, i.e. as a job that was never restarted).
 *
 * @return -1 on an incomplete or invalid specification, 0 for no checkpointing, otherwise the bitmask of the
 *         checkpointing type
 */
static int check_ckpttype() {
   char *ckpt_job, *ckpt_interface, *ckpt_restarted, *ckpt_migr_command,
        *ckpt_rest_command, *ckpt_command, *ckpt_pid, *ckpt_osjobid,
        *ckpt_clean_command, *ckpt_dir, *ckpt_signal_str;
   int ckpt_type, ckpt;
   int restarted = 0;

   ckpt_type = 0;

   if ((ckpt_job = get_conf_val("ckpt_job")) && get_conf_number<int>("ckpt_job") > 0)
      ckpt = 1;
   else
      ckpt = 0;

   ckpt_interface = search_conf_val("ckpt_interface");
   ckpt_restarted = search_conf_val("ckpt_restarted");
   ckpt_command = search_conf_val("ckpt_command");
   ckpt_migr_command = search_conf_val("ckpt_migr_command");
   ckpt_rest_command = search_conf_val("ckpt_rest_command");
   ckpt_clean_command = search_conf_val("ckpt_clean_command");
   ckpt_pid = search_conf_val("ckpt_pid");
   ckpt_osjobid = search_conf_val("ckpt_osjobid");
   ckpt_dir = search_conf_val("ckpt_dir");
   ckpt_signal_str = search_conf_val("ckpt_signal");

   ckpt_type = 0;
   if (!ckpt)
      ckpt_type = 0;
   else if (!(ckpt_interface && ckpt_restarted &&
       ckpt_command && ckpt_migr_command && ckpt_rest_command &&
       ckpt_clean_command && ckpt_pid && ckpt_osjobid && ckpt_dir && ckpt_signal_str ))
      ckpt_type = -1;
   else if (!ocs::uti::parse_number(ckpt_restarted, restarted)) {
      shepherd_trace("ckpt_restarted \"%s\" is no number", ckpt_restarted);
      ckpt_type = -1;
   }
   else if (!strcasecmp(ckpt_interface, "hibernator") ||
            !strcasecmp(ckpt_interface, "cpr") ||
            !strcasecmp(ckpt_interface, "cray-ckpt") ||
            !strcasecmp(ckpt_interface, "application-level")) {

      ckpt_type = CKPT | CKPT_KERNEL;

      if (!strcasecmp(ckpt_interface, "hibernator"))
         ckpt_type = ocs::uti::set_bits(ckpt_type, CKPT_HIBER);
      else if (!strcasecmp(ckpt_interface, "cpr"))
         ckpt_type = ocs::uti::set_bits(ckpt_type, CKPT_CPR);
      else if (!strcasecmp(ckpt_interface, "cray-ckpt"))
         ckpt_type = ocs::uti::set_bits(ckpt_type, CKPT_CRAY);
      else if (!strcasecmp(ckpt_interface, "application-level"))
         ckpt_type = ocs::uti::set_bits(ckpt_type, CKPT_APPLICATION);

      if (restarted > 1)
         ckpt_type = ocs::uti::set_bits(ckpt_type, CKPT_REST);

      if ((restarted > 1) && !ocs::uti::has_all(ckpt_type, CKPT_APPLICATION))
         ckpt_type = ocs::uti::set_bits(ckpt_type, CKPT_REST_KERNEL);

      /* special hack to avoid restart from restart command if resart = "none" */
      if (ocs::uti::has_all(ckpt_type, CKPT_REST_KERNEL) && !strcasecmp(ckpt_rest_command, NONE_STR))
         ckpt_type = ocs::uti::clear_bits(ckpt_type, CKPT_REST_KERNEL);

      if (strcasecmp(ckpt_signal_str, NONE_STR)) {
         ckpt_signal = sge_sys_str2signal(ckpt_signal_str);
         if (ckpt_signal == -1)
            ckpt_type = -1;
      }
   }
   else if (!strcasecmp(ckpt_interface, "transparent")) {
      ckpt_type = CKPT | CKPT_TRANS;

      if (restarted > 1)
         ckpt_type = ocs::uti::set_bits(ckpt_type, CKPT_REST);

      if (!strcasecmp(ckpt_signal_str, NONE_STR))
         ckpt_type = -1;
      else {
         ckpt_signal = sge_sys_str2signal(ckpt_signal_str);
         if (ckpt_signal == -1)
            ckpt_type = -1;
      }
   }
   else if (!strcasecmp(ckpt_interface, "userdefined")) {
      ckpt_type = CKPT | CKPT_USER;

      if (restarted > 1)
         ckpt_type = ocs::uti::set_bits(ckpt_type, CKPT_REST);
      if (strcasecmp(ckpt_signal_str, NONE_STR)) {
         ckpt_signal = sge_sys_str2signal(ckpt_signal_str);
         if (ckpt_signal == -1)
            ckpt_type = -1;
      }
   }

   return ckpt_type;
}

/**
 * @brief Handle what woke up the wait loop of a child: a signal or the end of a process
 *
 * Forwards received signals to the job or its methods, starts the checkpoint and migrate commands,
 * and books the end of the job, a control method or the checkpoint or migrate command.
 *
 * @param npid the pid wait returned, -1 when a signal interrupted it
 * @param pid pid of the job
 * @param[in,out] postponed_signal a signal that could not be delivered yet, 0 for none
 * @param[in,out] ctrl_pid pids of the running control methods, -999 for none
 * @param p_ckpt_info checkpointing type, interval and pid of the job
 * @param[in,out] ckpt_cmd_pid pid of the running checkpoint command, -999 for none
 * @param[in,out] rest_ckpt_interval seconds until the next regular checkpoint
 * @param timeout seconds the child may run, 0 for no limit
 * @param[in,out] migr_cmd_pid pid of the running migrate command, -999 for none
 * @param[in,out] kill_job_after_checkpoint set when the job is to be killed after the checkpoint
 * @param status the wait status of @p npid
 * @param[in,out] inArena set once a checkpoint was written successfully
 * @param[in,out] inCkpt set while a checkpoint or migrate command runs
 * @param childname name of the child, for the trace
 * @param[out] job_status receives the wait status of the job when it ended
 * @param[out] job_pid set to -999 when the job ended
 */
static void handle_signals_and_methods(
        int npid,
        int pid,
        int *postponed_signal,
        pid_t ctrl_pid[3],
        ckpt_info_t *p_ckpt_info,
        int *ckpt_cmd_pid,
        int *rest_ckpt_interval,
        int timeout,
        int *migr_cmd_pid,
        int *kill_job_after_checkpoint,
        int status,
        int *inArena,
        int *inCkpt,
        const char *childname,
        int *job_status,
        int *job_pid) {
   int remaining_alarm  = 0;
   int i;

   remaining_alarm = alarm(0);

   /* got a signal? should compare errno with EINTR */
   if (npid == -1) {
      /* got SIGALRM */
      if (received_signal == SIGALRM) {
         /* a previous suspend/resume delivery lost the race against job
          * startup - try again (see deliver_signal_or_method_with_retry) */
         if (suspend_retry_signal != 0) {
            int retry_signal = suspend_retry_signal;

            /* the retry alarm ate SUSPEND_RETRY_DELAY seconds of whatever
             * alarm it preempted - account for that before it is restored */
            if (suspend_retry_saved_alarm > SUSPEND_RETRY_DELAY) {
               suspend_retry_saved_alarm -= SUSPEND_RETRY_DELAY;
            } else {
               suspend_retry_saved_alarm = 0;
            }

            shepherd_trace("retrying delivery of %s to the job",
                           sge_sys_sig2str(retry_signal));
            received_signal = 0;
            deliver_signal_or_method_with_retry(retry_signal, pid, 0, ctrl_pid);
         } else if (*postponed_signal) {
            /* notify: postponed signals SIGSTOP, SIGKILL */
            shepherd_trace("kill(%d, %s) -> delivering postponed signal", -pid,
                           sge_sys_sig2str(*postponed_signal));

            deliver_signal_or_method_with_retry(*postponed_signal, pid, remaining_alarm, ctrl_pid);
            /*shepherd_signal_job(-pid, postponed_signal);*/
            *postponed_signal = 0;
         } else {
            shepherd_trace("no postponed signal");

            /* userdefined ckpt has always ckpt_interval = 0 */
            if (p_ckpt_info->interval) {
               if (ocs::uti::has_all(p_ckpt_info->type, CKPT_KERNEL)) {
                  shepherd_trace("initiate regular kernel level checkpoint");
                  *ckpt_cmd_pid = start_async_command("ckpt", ckpt_command.data());
                  *rest_ckpt_interval = 0;
                  if (*ckpt_cmd_pid == -1) {
                     *ckpt_cmd_pid = -999;
                     *rest_ckpt_interval = p_ckpt_info->interval;
                  }
                  else
                     *inCkpt = 1;
               } else if (ocs::uti::has_all(p_ckpt_info->type, CKPT_TRANS)) {
                  shepherd_trace("send checkpointing signal to transparent "
                                 "checkpointing job");
                  sge_switch2start_user();
                  kill(-pid, ckpt_signal);
                  sge_switch2admin_user();
               } else if (ocs::uti::has_all(p_ckpt_info->type, CKPT_USER)) {
                  shepherd_trace("send checkpointing signal to userdefined "
                                 "checkpointing job");
                  sge_switch2start_user();
                  kill(-pid, ckpt_signal);
                  sge_switch2admin_user();
               }
            }
            forward_signal_to_job(pid, timeout, postponed_signal,
                                  remaining_alarm, ctrl_pid);
         }
      } else if (p_ckpt_info->pid && (received_signal == SIGTTOU)) {
         shepherd_trace("initiate checkpoint due to migration request");
         *rest_ckpt_interval = 0; /* disable regular checkpoint */
         if (!(*inCkpt)) {
            *migr_cmd_pid = start_async_command("migrate", migr_command.data());
            if (*migr_cmd_pid == -1) {
               *migr_cmd_pid = -999;
            } else {
               *inCkpt = 1;
               signalled_ckpt_job = 1;
            }
         } else {
            /* kill job after end of ckpt_command */
            *kill_job_after_checkpoint = 1;
         }
      } else if (received_signal != 0 || *postponed_signal != 0) { /* received any other signal */
            forward_signal_to_job(pid, timeout, postponed_signal, remaining_alarm, ctrl_pid);
      } else {
         /*
          * Didn't receive a signal, just continue,
          * the following code is prepared for it.
          */
      }
   }
   // @todo don't we have to reset received_signal to 0 after we handled it?

   /* here we reap the control action methods */
   for (i=0; i<3; i++) {
      static const char *cm_descr[] = {
         "resume",
         "suspend",
         "terminate"
      };
      if ((npid == ctrl_pid[i]) && ((WIFSIGNALED(status) || WIFEXITED(status)))) {
         shepherd_trace("reaped %s command", cm_descr[i]);
         ctrl_pid[i] = -999;
      }
   }

   /* here we reap the checkpoint command */
   if ((npid == *ckpt_cmd_pid) && ((WIFSIGNALED(status) || WIFEXITED(status)))) {
      *inCkpt = 0;
      shepherd_trace("reaped checkpoint command");
      if (!(*kill_job_after_checkpoint))
         *rest_ckpt_interval = p_ckpt_info->interval;
      *ckpt_cmd_pid = -999;
      if (WIFEXITED(status)) {
         shepherd_trace("checkpoint command exited normally");
         if (WEXITSTATUS(status)==0 && !(*inArena)) {
            shepherd_trace("checkpoint is in the arena after regular checkpoint");
            create_checkpointed_file(1);
            *inArena = 1;
         }
      }
      /* A migration request occurred, and we just did a regular checkpoint */
      if (*kill_job_after_checkpoint) {
          shepherd_trace("killing job after regular checkpoint due to migration request");
          shepherd_signal_job(-pid, SIGKILL);
      }
   }

   /* here we reap the migration command */
   if ((npid == *migr_cmd_pid) &&
       ((WIFSIGNALED(status) || WIFEXITED(status)))) {
      /*
       * If the migrate command exited but the job did
       * not stop (due to error in the migrate script) we have
       * to reset internal state. As result further migrate
       * commands will be executed (qmod -f -s).
       */
      *inCkpt = 0;
      shepherd_trace("if jobs and shepherd do not exit there is some error "
                     "in the migrate command");
      shepherd_trace("reaped migration checkpoint command");
      *migr_cmd_pid = -999;
      if (WIFEXITED(status)) {
         shepherd_trace("checkpoint command exited normally");
         if (WEXITSTATUS(status) == 0 && !(*inArena)) {
            shepherd_trace("checkpoint is in the arena after migration request");
            create_checkpointed_file(1);
            *inArena = 1;
         }
      }
   }

   /* reap job */
   if ((npid == pid) && ((WIFSIGNALED(status) || WIFEXITED(status)))) {
      shepherd_trace("%s exited with exit status %d", childname, WEXITSTATUS(status));
      *job_status = status;
      *job_pid = -999;

      /* nothing left to suspend/resume - drop a pending delivery retry */
      if (suspend_retry_signal != 0) {
         shepherd_trace("job exited - dropping pending %s delivery retry",
                        sge_sys_sig2str(suspend_retry_signal));
         suspend_retry_signal = 0;
         suspend_retry_count = 0;
         suspend_retry_saved_alarm = 0;
      }
   }

   /* CS-2373: alarm(0) at the top of this function paused any pending notify
    * timer to measure it. The npid==-1 block above re-arms it (via
    * forward_signal_to_job / shepherd_deliver_signal) when it handles a signal.
    * But a suspend delivered through the CS-2226 signal_pipe FIFO arrives with
    * npid==0 and received_signal==0, so that block is skipped and the paused
    * timer - which is what fires the delayed SIGSTOP/SIGKILL after the notify
    * period - would be lost, leaving the job never suspended. Whenever a
    * postponed signal is still scheduled and the block did not run (npid != -1),
    * restore the timer. (npid==-1 paths never set a new alarm here, so this
    * cannot clobber a freshly-armed one.)
    * The same applies to the retry timer of a suspend/resume whose delivery
    * lost the race against job startup - without the re-arm the retry would
    * never fire and the job would stay unsuspended. */
   if (npid != -1 && (*postponed_signal != 0 || suspend_retry_signal != 0) &&
       remaining_alarm > 0) {
      shepherd_trace("re-arming paused alarm (%d s) for pending signal %s",
                     remaining_alarm,
                     sge_sys_sig2str(*postponed_signal != 0 ? *postponed_signal
                                                            : suspend_retry_signal));
      alarm(remaining_alarm);
   }
}
/*------------------------------------------------------------------------*/
/**
 * @brief Open a pidfd for the job child (CS-2226).
 *
 * A pidfd is a file descriptor that refers to a process and becomes
 * readable (POLLIN) once that process terminates. It lets the shepherd
 * wait for job exit via poll() instead of a blocking wait3().
 *
 * Required by the CS-2226 fix: the shepherd must learn about
 * job control signals (suspend/resume + arbitrary qsig signals) by poll()ing the per-job "signal_pipe" FIFO (no coalescing signal doorbell is allowed), yet it must still detect job
 * exit. The FIFO fd and this pidfd are placed in one poll() set, waking
 * on either { FIFO data, job exit } with no busy-polling and no SIGCHLD
 * handler. The pidfd is only the wake mechanism; reaping/accounting
 * still go through wait3(WNOHANG) as before.
 *
 * Implementation: the raw syscall is used (not the glibc pidfd_open()
 * wrapper, which only exists since glibc 2.36) so it builds against old
 * libc. `__NR_pidfd_open` comes from <sys/syscall.h>; the `#ifndef` ... 434
 * fallback covers tool-chains whose headers predate it (434 is the
 * syscall number on the common architectures' generic table).
 *
 * @param p  pid of the (already forked, not yet reaped) job child.
 * @return   a new fd (>= 0) on success; -1 if unavailable.
 *
 * @note Requires Linux >= 5.3. On older kernels (e.g. RHEL/CentOS 7,
 *       kernel 3.10 - pidfd_open is not backported there) the syscall
 *       returns -1/ENOSYS. The caller treats any -1 as "no FIFO support"
 *       and reverts to the legacy blocking wait3() + "signal"+SIGTTIN
 *       relay, i.e. exactly the pre-fix behaviour (no regression).
 * @note Functionally moot there anyway: CS-2226 is a systemd cgroup-v2
 *       scope freeze/thaw race; systems without it (CentOS 7: systemd
 *       219, cgroup v1) use the classic kill(-pid) suspend/resume which
 *       never had this race, so the FIFO path is intentionally not
 *       engaged there.
 * @note The hardcoded 434 fallback is safe in practice (on the relevant
 *       old kernels that number is unallocated -> ENOSYS). It could be
 *       made bullet-proof by also checking errno == ENOSYS, but that is
 *       unnecessary since any -1 falls back to the legacy path.
 * @note Non-Linux builds use the stub returning -1 (the feature targets
 *       Linux / systemd cgroup-v2 only).
 */
#if defined(LINUX)
#  ifndef __NR_pidfd_open
#    define __NR_pidfd_open 434
#  endif
static int sr_pidfd_open(pid_t p) {
   return (int)syscall(__NR_pidfd_open, p, 0);
}
#else
static int sr_pidfd_open(pid_t) {
   return -1;
}
#endif

/**
 * @brief Drain the per-job "signal_pipe" FIFO and enqueue its signals
 *        (CS-2226).
 *
 * Reads all currently available records from the non-blocking FIFO
 * (g_sr_fifo_fd) and, for each, enqueues the signal - in order - into
 * the existing shepherd signal ring buffer via add_signal(). Records
 * are "<seq> <signum>\n" as written by the execd. Because the FIFO is
 * an ordered byte stream that is fully drained here, a suspend
 * immediately followed by a resume cannot be coalesced/lost (the root
 * CS-2226 defect of the old SIGTTIN + single "signal"-file relay).
 *
 * A partial trailing record (short read across a record boundary) is
 * carried in a static string to the next call; overlong garbage with no
 * newline (more than 255 bytes) is dropped to resync. A record is split with
 * ocs::uti::Tokenizer and its numbers are parsed strictly with
 * ocs::uti::parse_number() (CS-3409): a record with text after the signal
 * number is ignored, sscanf() took the numbers.
 *
 * @return number of signals enqueued into the ring buffer.
 *
 * @note Reuses the existing add_signal()/get_signal() ring buffer and
 *       forward_signal_to_job() dispatch, so freeze/thaw, notify and
 *       postponed-signal logic are unchanged - only the transport into
 *       the ring buffer differs.
 */
static int sr_fifo_drain() {
   // the longest record kept; a longer one is garbage
   constexpr std::size_t max_record = 255;
   static std::string carry;
   int enq = 0;
   char rbuf[512];
   ssize_t n;

   while ((n = read(g_sr_fifo_fd, rbuf, sizeof(rbuf))) > 0) {
      for (size_t i = 0; i < (size_t)n; i++) {
         if (carry.size() < max_record) {
            carry.push_back(rbuf[i]);
         }
         if (rbuf[i] == '\n') {
            unsigned long seq = 0;
            int sig = 0;
            ocs::uti::Tokenizer tok{carry, " \t\n"};
            const auto seq_field = tok.next();
            const auto sig_field = tok.next();
            if (seq_field && sig_field && !tok.next() && ocs::uti::parse_number(*seq_field, seq) &&
                ocs::uti::parse_number(*sig_field, sig) && sig > 0) {
               if (add_signal(sig) == 0) {
                  enq++;
               } else {
                  shepherd_trace("add_signal(%d) failed (ring full)", sig);
               }
            }
            carry.clear();
         } else if (carry.size() >= max_record) {
            /* overlong garbage with no newline - drop and resync */
            carry.clear();
         }
      }
   }
   return enq;
}

/** @brief Wait for the job to end, checkpointing and signalling it meanwhile
 *
 * This is where the shepherd spends nearly all its life. It reaps the child,
 * services the queued signals, triggers checkpoints on the configured
 * interval, and enforces the notify delay.
 *
 * @param pid the job process
 * @param childname what the child is, for the trace file: `job`, `prolog`, …
 * @param timeout seconds to wait before giving up; 0 for no timeout
 * @param p_ckpt_info the checkpointing configuration, or nullptr
 * @param[out] rusage receives what the kernel accounted for the child
 * @param fd_pty_master the pty master for an interactive job, -1 otherwise
 * @param fd_std_err the child's standard error, for an interactive job
 * @return the child's exit status
 */
int wait_my_child(
int pid,                   /* pid of job */
const char *childname,     /* "job", "pe_start", ...     */
int timeout,               /* used for prolog/epilog script, 0 for job */
ckpt_info_t *p_ckpt_info,  /* infos used for checkpointing */
struct rusage *rusage,     /* accounting information */
int fd_pty_master,         /* fd of the pty-master. -1 if not set */
int fd_std_err             /* fd of stderr. -1 if not set */
) {
   int i, npid, status, job_status;
   int ckpt_cmd_pid, migr_cmd_pid;
   int rest_ckpt_interval;
   int inArena, inCkpt, kill_job_after_checkpoint, job_pid;
   int postponed_signal = 0; /* used for implementing SIGSTOP/SIGKILL notifiy mechanism */
   pid_t ctrl_pid[3];
   int wait_options = 0;
   std::string stdout_path;
   std::string stderr_path;
   char* stdin_path = nullptr;
   int fdout = -1;
   int fderr = -1;
   int fdin = -1;
   int poll_size = 0;
   std::vector<pollfd> pty_fds; // only for qsub -pty

   /* handle qsub -pty */
   if (fd_pty_master != -1) {
      char* job_owner = nullptr;
      /* in case auf qsub -pty, the wait call should not block until the job finishs */
      wait_options |= WNOHANG;

      /* get and open the right output-files */
      stdout_path = build_path(SGE_STDOUT);
      stderr_path = build_path(SGE_STDERR);
      stdin_path = get_conf_val("stdin_path");

      /* get gid and uid of job_owner (stored in pw) */
      job_owner = get_conf_val("job_owner");

      if (job_owner == nullptr) {
         shepherd_trace("Cannot determine the job-owner!");
         shepherd_signal_job(-pid, SIGTERM);
      }

      /* open input file if set */
      if (strcasecmp(stdin_path, "/dev/null") != 0) {
         fdin = handle_io_file(stdin_path, job_owner, false);
         if (fdin == -1) {
            shepherd_signal_job(-pid, SIGTERM);
         }
      }

      /* create the file as job_owner */
      fdout = handle_io_file(stdout_path.c_str(), job_owner, true);
      if (fdout == -1) {
         shepherd_signal_job(-pid, SIGTERM);
      }

      /* create the file as job_owner */
      fderr = handle_io_file(stderr_path.c_str(), job_owner, true);
      if (fderr == -1) {
         shepherd_signal_job(-pid, SIGTERM);
      }

      /* register the necessary fds for the poll call */
      if (fd_std_err != -1) {
         poll_size = 2;
      } else {
         poll_size = 1;
      }
      pty_fds.resize(poll_size); // value-initialised, revents start at 0

      pty_fds[0].fd = fd_pty_master;
      if (fdin != -1) {
         pty_fds[0].events = POLLIN | POLLPRI | POLLOUT;
      } else {
         pty_fds[0].events = POLLIN | POLLPRI;
      }
      if (fd_std_err != -1) {
         pty_fds[1].fd = fd_std_err;
         pty_fds[1].events = POLLIN | POLLPRI;
      }
   }

   memset(rusage, 0, sizeof(*rusage));
   kill_job_after_checkpoint = 0;
   inCkpt = 0;
   rest_ckpt_interval = p_ckpt_info->interval;
   job_pid = pid;
   ckpt_cmd_pid = migr_cmd_pid = -999;
   job_status = 0;
   for (i=0; i<3; i++)
      ctrl_pid[i] = -999;

   rest_ckpt_interval = p_ckpt_info->interval;

   /* Write info that we already have a checkpoint in the arena */
   if (ocs::uti::has_all(p_ckpt_info->type, CKPT_REST_KERNEL)) {
      inArena = 1;
      create_checkpointed_file(1);
   } else {
      inArena = 0;
   }

   /* CS-2226: if execd created the per-job signal_pipe FIFO, obtain a
    * pidfd for the child so the wait loop can poll() the FIFO and child
    * exit together. If pidfd is unavailable (old kernel) fall back to the
    * legacy blocking wait3()/signal path for this job and drop the FIFO so
    * execd uses the legacy "signal"+SIGTTIN relay (ENXIO -> legacy). */
   int sr_pidfd = -1;
   bool sr_use_fifo = false;
   if (g_sr_fifo_fd >= 0) {
      sr_pidfd = sr_pidfd_open(pid);
      if (sr_pidfd >= 0) {
         fcntl(sr_pidfd, F_SETFD, FD_CLOEXEC);
         sr_use_fifo = true;
      } else {
         shepherd_trace("pidfd_open failed (%s) - legacy signal path", ocs_strerror(errno));
         close(g_sr_fifo_fd);
         g_sr_fifo_fd = -1;
      }
   }

   do {
      if (p_ckpt_info->interval != 0 && rest_ckpt_interval != 0) {
         alarm(rest_ckpt_interval);
      }

      if (sr_use_fifo && job_pid > 0 && fd_pty_master == -1) {
         /* CS-2226: event-wait on { FIFO data, job exit, command exit } - no coalescing
          * signal doorbell. Other signals still EINTR poll() (SA_INTERRUPT)
          * and are processed below exactly as in the legacy path. Once the
          * job has exited (job_pid == 0) suspend/resume is moot, so we drop
          * back to the legacy blocking wait3() to drain ckpt/ctrl children
          * without busy-polling a reaped pidfd. */
         std::vector<struct pollfd> sp{{g_sr_fifo_fd, POLLIN, 0}, {sr_pidfd, POLLIN, 0}};
         /* The checkpoint, migration and control method commands are children as well. Their exit
          * has to wake the wait, or a finished command is only reaped with the next signal, and the
          * regular checkpoint timer, which is off while a checkpoint command runs, never restarts.
          * A pidfd of a child that has already exited is readable at once, so no exit is missed.
          * If a pidfd cannot be opened, the wait falls back to a one second poll. */
         int poll_timeout = -1;
         for (const pid_t cmd_pid : {ckpt_cmd_pid, migr_cmd_pid, ctrl_pid[0], ctrl_pid[1], ctrl_pid[2]}) {
            if (cmd_pid > 0) {
               const int cmd_pidfd = sr_pidfd_open(cmd_pid);
               if (cmd_pidfd >= 0) {
                  sp.push_back({cmd_pidfd, POLLIN, 0});
               } else {
                  poll_timeout = 1000;
               }
            }
         }

         int pr = poll(sp.data(), sp.size(), poll_timeout);
         for (size_t i = 2; i < sp.size(); i++) {
            close(sp[i].fd);
         }
         if (pr > 0 && (sp[0].revents & POLLIN)) {
            /* drain ordered records into the existing ring buffer and
             * dispatch them via the existing path (freeze/thaw, notify,
             * postponed-signal logic all unchanged). received_signal == 0
             * here so forward_signal_to_job() just runs the get_signal()
             * drain loop. alarm(0) mirrors handle_signals_and_methods(). */
            int ra = alarm(0);
            sr_fifo_drain();
            forward_signal_to_job(pid, timeout, &postponed_signal, ra, ctrl_pid);
         }
         /* reap without blocking; pidfd readable => the job has exited */
         npid = wait3(&status, wait_options | WNOHANG, rusage);
         /* emulate the legacy "interrupted by signal" return so that
          * handle_signals_and_methods() processes received_signal
          * (SIGKILL / notify / SIGALRM / migration) just as in the
          * blocking wait3() path */
         if (npid == 0 && received_signal != 0) {
            npid = -1;
         }
      } else {
         npid = wait3(&status, wait_options, rusage);
      }

      if (npid == -1) {
         shepherd_trace("wait3 returned -1, errno = %d: %s", errno, ocs_strerror(errno));
         if (errno == ECHILD) {
            shepherd_trace("all childs have exited, quit wait3() loop.");
            break;
         }
      } else if (npid != 0){
         shepherd_trace("wait3 returned %d (status: %d; WIFSIGNALED: %d, "
                        " WIFEXITED: %d, WEXITSTATUS: %d)", npid, status,
                        WIFSIGNALED(status), WIFEXITED(status),
                        WEXITSTATUS(status));
      }

      /* qsub -pty handling */
      if (fd_pty_master != -1) {
         int ret;
         int stop_job = 0;    /* This flag will be set if an error occurred */
         int stop_poll = 1;   /* This flag will be reset if polling is still necessary */

         /* look for data to write */
         ret = poll(pty_fds.data(), poll_size, 10);
         if (ret > 0) {
            /* write the data from the job to the output-files */
            if (pty_fds[0].revents & POLLIN || pty_fds[0].revents & POLLPRI) {
               char buffer[MAX_STRING_SIZE];
               int read_bytes = -1;

               read_bytes = read(pty_fds[0].fd, buffer, MAX_STRING_SIZE-1);
               if (read_bytes > 0) {
                  int written_bytes = 0;
                  while (written_bytes != read_bytes) {
                     // CS-3562: a partial write continues behind what was written, a failed one ends the loop
                     const int tmp_written = write(fdout, &buffer[written_bytes], read_bytes - written_bytes);
                     if (tmp_written == -1) {
                        if (errno == EINTR) {
                           continue;
                        }
                        stop_job = 1;
                        shepherd_trace("Could not write to %s. Error: %s", stdout_path.c_str(), ocs_strerror(errno));
                        break;
                     }
                     written_bytes += tmp_written;
                  }
               } else if (read_bytes == -1) {
                  /* if read was interrupted by a signal we do not have to abort */
                  if (errno != EINTR) {
                     stop_job = 1;
                     shepherd_trace("Could not read from pty_master fd. Error: %s", ocs_strerror(errno));
                  }
               }
            }

            if (fd_std_err != -1) {
               if (pty_fds[1].revents & POLLIN || pty_fds[1].revents & POLLPRI) {
                  char buffer[MAX_STRING_SIZE];
                  int read_bytes = -1;

                  read_bytes = read(pty_fds[1].fd, buffer, MAX_STRING_SIZE-1);
                  if (read_bytes > 0) {
                     int written_bytes = 0;
                     while (written_bytes != read_bytes) {
                        // CS-3562: a partial write continues behind what was written, a failed one ends the loop
                        const int tmp_written = write(fderr, &buffer[written_bytes], read_bytes - written_bytes);
                        if (tmp_written == -1) {
                           if (errno == EINTR) {
                              continue;
                           }
                           stop_job = 1;
                           shepherd_trace("Could not write to %s. Error: %s", stderr_path.c_str(), ocs_strerror(errno));
                           break;
                        }
                        written_bytes += tmp_written;
                     }
                  } else if (read_bytes == -1) {
                     /* if read was interrupted by a signal we do not have to abort */
                     if (errno != EINTR) {
                        stop_job = 1;
                        shepherd_trace("Could not read from std_err fd. Error: %s", ocs_strerror(errno));
                     }
                  }
               }
            }

            if (pty_fds[0].revents & POLLOUT && fdin != -1) {
               char buffer[MAX_STRING_SIZE];
               int read_bytes = -1;

               read_bytes = read(fdin, buffer, MAX_STRING_SIZE-1);

               if (read_bytes > 0) {
                  int written_bytes = 0;
                  while (written_bytes != read_bytes) {
                     int tmp_written = 0;
                     tmp_written = write(pty_fds[0].fd, &buffer[written_bytes], read_bytes - written_bytes);
                     if (tmp_written == -1) {
                        /* if write was interrupted by a signal we do not have to abort */
                        if (errno != EINTR) {
                           stop_job = 1;
                           shepherd_trace("Could not write to PTY. Error: %s", ocs_strerror(errno));
                           break;   // CS-3562: adding -1 to written_bytes looped forever
                        } else {
                           tmp_written = 0;
                        }
                     }
                     written_bytes += tmp_written;
                  }
               } else if (read_bytes == -1) {
                  /* if read was interrupted by a signal we do not have to abort */
                  if (errno != EINTR) {
                     stop_job = 1;
                     shepherd_trace("Could not read from %s. Error: %s", stdin_path, ocs_strerror(errno));
                  }
               } else if (read_bytes == 0) {
                  shepherd_trace("Reached end of %s", stdin_path);
                  pty_fds[0].events = POLLIN | POLLPRI;
               }
            }
            /* Handle possible error-events of the poll call */

            for (i = 0; i < poll_size; i++) {
               if (pty_fds[i].revents & POLLHUP) {
                  pty_fds[i].events = 0;
                  shepherd_trace("Poll received POLLHUP (Hang up). Unregister the FD.");
               }
               if(pty_fds[i].revents & POLLERR || pty_fds[i].revents & POLLNVAL) {
                  stop_job = 1;
                  shepherd_trace("Poll received an error from pty. Exit!");
               }
               /* Check if there are still fds which has to be polled */
               if (pty_fds[i].events != 0) {
                  stop_poll = 0;
               }
            }

            /* There is no fd which has to be polled. Reset poll and wait */
            if (stop_poll == 1) {
               /* Reset fd_pty_master as we do not have to poll again. */
               fd_pty_master = -1;
               /* Remove WNOHANG from wait-options as we just have to wait for the end of the job */
               wait_options |= WNOHANG;
            }
         } else if (ret == -1) {
            /* if read was interrupted by a signal we do not have to abort */
            if (errno != EINTR) {
               /* On all other errors we have to exit. */
               stop_job = 1;
               shepherd_trace("Could not poll pty fds. Error: %s", ocs_strerror(errno));
            }
         }

         /* If an error occurred we have to terminate the job. */
         if (stop_job == 1) {
            shepherd_trace("An error occurred while executing the job. Job will be terminated.");
            shepherd_signal_job(-pid, SIGTERM);
            /* Reset fd_pty_master as we do not have to poll again. */
            fd_pty_master = -1;
            /* Remove WNOHANG from wait-options as we just have to wait for the end of the job */
            wait_options |= WNOHANG;
         }

         /* CS-2226: pty jobs run the 10ms pty poll loop above (not the
          * dedicated FIFO/pidfd poll path); drain the signal_pipe FIFO
          * here so suspend/resume works for pty jobs too - ordered,
          * non-coalescing, <=10ms latency. */
         if (g_sr_fifo_fd >= 0) {
            if (sr_fifo_drain() > 0) {
               int ra = alarm(0);
               forward_signal_to_job(pid, timeout, &postponed_signal, ra, ctrl_pid);
            }
         }
      }

      handle_signals_and_methods(
         npid,
         pid,
         &postponed_signal,
         ctrl_pid,
         p_ckpt_info,
         &ckpt_cmd_pid,
         &rest_ckpt_interval,
         timeout,
         &migr_cmd_pid,
         &kill_job_after_checkpoint,
         status,
         &inArena,
         &inCkpt,
         childname,
         &job_status,
         &job_pid);


   } while ((job_pid > 0) || (migr_cmd_pid > 0) || (ckpt_cmd_pid > 0) ||
            (ctrl_pid[0] > 0) || (ctrl_pid[1] > 0) || (ctrl_pid[2] > 0));

   if (fdout != -1) {
      SGE_CLOSE(fdout);
   }
   if (fderr != -1) {
      SGE_CLOSE(fderr);
   }
   if (fdin != -1) {
      SGE_CLOSE(fdin);
   }

   /* CS-2226: the pidfd is per child (per wait_my_child call); close it
    * here. g_sr_fifo_fd is per job dir and is kept open across phases
    * (prolog/job/epilog) until the shepherd process exits. */
   if (sr_pidfd >= 0) {
      close(sr_pidfd);
   }

   return job_status;
}

/**
 * @brief Expand the checkpoint, migrate and clean commands and get the checkpoint interval
 *
 * May not be called before "job_pid" is known and set in the configuration. For a job without
 * checkpointing nothing is done except setting the interval to 0.
 *
 * @param ckpt_type the checkpointing type bits of the job (CKPT_*)
 * @param[out] ckpt_command receives the checkpoint command, "none" if there is none
 * @param[out] migr_command receives the migrate command, "none" if there is none
 * @param[out] clean_command receives the clean command, "none" if there is none
 * @param[out] ckpt_interval receives the checkpoint interval in seconds, 0 for none
 */
static void set_ckpt_params(int ckpt_type, std::string &ckpt_command, std::string &migr_command,
                            std::string &clean_command, int *ckpt_interval) {
   const char *cmd;

   ckpt_command = "none";
   migr_command = "none";
   clean_command = "none";

   if (ocs::uti::has_all(ckpt_type, CKPT_KERNEL)) {
      cmd = get_conf_val("ckpt_command");
      if (strcasecmp(NONE_STR, cmd)) {
         shepherd_trace("%s", cmd);
         replace_params(cmd, &ckpt_command, ckpt_variables);
         shepherd_trace("%s", ckpt_command.c_str());
      }

      cmd = get_conf_val("ckpt_migr_command");
      if (strcasecmp(NONE_STR, cmd)) {
         shepherd_trace("%s", cmd);
         replace_params(cmd, &migr_command, ckpt_variables);
         shepherd_trace("%s", migr_command.c_str());
      }

      cmd = get_conf_val("ckpt_clean_command");
      if (strcasecmp(NONE_STR, cmd)) {
         shepherd_trace("%s", cmd);
         replace_params(cmd, &clean_command, ckpt_variables);
         shepherd_trace("%s", clean_command.c_str());
      }
   }

   /* Don't perform regular checkpoint for userdefined checkpointing */
   if (ckpt_type) {
#if 0
      if (ocs::uti::has_all(ckpt_type, CKPT_USER))
         *ckpt_interval = 0;
      else
#endif
         *ckpt_interval = get_conf_number<int>("ckpt_interval");
   } else {
      *ckpt_interval = 0;
   }
}

/**
 * @brief Set the restart command of a kernel level checkpointing job
 *
 * May only be called for a restart of a kernel level checkpointing mechanism. Sets the config entry
 * "job_pid" from "ckpt_pid", which was saved during the migration: "job_pid" is the original pid of
 * the checkpointed job, not the pid of the restart command.
 *
 * @param childname the name of the child, the restart command is only set for "job"
 * @param ckpt_type the checkpointing type bits (CKPT_*)
 * @param[out] rest_command receives the restart command, "none" if there is none
 */
static void set_ckpt_restart_command(const char *childname, int ckpt_type, std::string &rest_command) {
   const char *cmd;

   rest_command = "none";

   /* Need to retrieve job pid here */
   add_config_entry("job_pid", get_conf_val("ckpt_pid"));

   /* Only set rest_command for "job" */
   if ((!strcmp(childname, "job")) && ocs::uti::has_all(ckpt_type, CKPT_REST_KERNEL)) {
      cmd = get_conf_val("ckpt_rest_command");
      if (strcasecmp(NONE_STR, cmd)) {
         shepherd_trace("%s", cmd);
         replace_params(cmd, &rest_command, ckpt_variables);
         shepherd_trace("%s", rest_command.c_str());
      }
   }
}

/**
 * @brief Add job_pid to the configuration and write the job pid file
 *
 * job_pid is set to the pid of the job, or to the original pid of the job for a kernel level
 * checkpointing restart. ckpt_pid is set to 0 for jobs without kernel level checkpointing.
 *
 * @param ckpt_type the checkpointing type bits (CKPT_*)
 * @param pid the pid of the started job
 * @param ckpt_pid returns the pid to checkpoint, 0 if none
 */
static void handle_job_pid(int ckpt_type, int pid, int *ckpt_pid) {
   char pidbuf[64];
   const char *job_pid = nullptr;

   /* Set job_pid to real pid or to saved pid for Hibernator restart
    * for Hibernator restart a part of the job is already done
    */
   if (ocs::uti::has_all(ckpt_type, CKPT_REST_KERNEL)) {
      snprintf(pidbuf, sizeof(pidbuf), "%s", get_conf_val("ckpt_pid"));
      *ckpt_pid = get_conf_number<int>("ckpt_pid");
   } else {
      snprintf(pidbuf, sizeof(pidbuf), "%d", pid);
      add_config_entry("job_pid", pidbuf);
      if (ocs::uti::has_all(ckpt_type, CKPT_KERNEL))
         *ckpt_pid = pid;
      else
         *ckpt_pid = 0;
   }
   job_pid = get_conf_val("job_pid");

   if (!shepherd_write_job_pid_file(job_pid)) {
      /* No use to go on further */
      shepherd_signal_job(pid, SIGKILL);
      shepherd_error(1, "can't write \"job_pid\" file");
   }
}

/**
 * @brief Fork a child that runs an asynchronous command as the job owner
 *
 * Used for the checkpointing commands and the signal methods. The child switches to
 * the job owner, sets up the job environment and starts the command via
 * start_command(). Exits the shepherd if the password entry of the job owner
 * cannot be read.
 *
 * @param descr description of the command for the trace file, e.g. "clean"
 * @param cmd the command line to start
 * @return the pid of the child in the parent, 0 in the child, -1 if the fork failed
 */
static int start_async_command(const char *descr, char *cmd) {
   int pid;
   char *cwd;

   {
      // the getpwnam is only a verification - the result is not used - the buffer is released before the fork
      struct passwd pw_struct;
      std::vector<char> buffer(get_pw_buffer_size());
      int lookup_error = 0;
      const struct passwd *pw = sge_getpwnam_r(get_conf_val("job_owner"), &pw_struct, buffer.data(),
                                               buffer.size(), &lookup_error);

      if (pw == nullptr) {
         shepherd_error_user_lookup(get_conf_val("job_owner"), lookup_error);
      }
   }

	/* Create "error" and "exit_status" files here */
	shepherd_error_init();

   if ((pid = fork()) == -1) {
      shepherd_trace("can't fork for starting %s command", descr);
   } else if (pid == 0) {
      foreground = false;

      int use_qsub_gid;
      gid_t gid;
      char *tmp_str;
      bool skip_silently = false;

      shepherd_trace("starting %s command: %s", descr, cmd);
      pid = getpid();
      setpgid(pid, pid);
      setrlimits(0);

      // @todo if we want to account prolog etc. to the job, then we need to move the child process into the job scope
      // move_shepherd_child_to_job_scope(pid);

      // the async commands - the checkpointing commands and the signal methods - switch to
      // the job owner below, so they keep the environment of the submission
      sge_set_environment(false);
      umask(022);
      tmp_str = search_conf_val("qsub_gid");
      if (tmp_str && strcmp(tmp_str, "no")) {
         use_qsub_gid = 1;
         // strict (CS-3438): atol() made a broken value 0, the group of root
         if (!ocs::uti::parse_number(tmp_str, gid)) {
            shepherd_error(1, "qsub_gid \"%s\" in the configuration is no group id", tmp_str);
         }
      } else {
         use_qsub_gid = 0;
         gid = 0;
      }
      tmp_str = search_conf_val("skip_ngroups_max_silently");
      if (tmp_str && strcmp(tmp_str, "yes")) {
         skip_silently = true;
      }
      std::string err_str;
      if (sge_set_uid_gid_addgrp(get_conf_val("job_owner"), nullptr, 0, 0, 0,
                                 err_str, use_qsub_gid, gid, skip_silently) > 0) {
         shepherd_trace(SFNMAX, err_str.c_str());
         exit(1);
      }

      sge_close_all_fds(nullptr, 0);

      /* we have to provide the async command with valid io file handles
       * else it might fail
       */
      int failed_fd = sge_occupy_first_three();
      if (failed_fd != -1) {
         shepherd_trace("error opening std* file descriptor %d", failed_fd);
         exit(1);
      }

      cwd = get_conf_val("cwd");
      if (sge_chdir(cwd)) {
         shepherd_trace("%s: can't chdir to %s", descr, cwd);
      }

      sge_set_def_sig_mask(nullptr, nullptr);
      start_command(descr, get_conf_val("shell_path"),
                    cmd, cmd, "start_as_command", 0, 0, 0, 0, "", 0);
      return 0;
   }

   return pid;
}

/*-------------------------------------------------------------------------*/
/**
 * @brief Run the clean command of a checkpointing job and wait for it
 *
 * Nothing is started when the command is unset (nullptr, empty or `NONE` in any case).
 *
 * @param cmd the clean command
 */
static void start_clean_command(char *cmd) {
   int pid, npid, status;

   shepherd_trace("starting ckpt clean command");

   if (!cmd || *cmd == '\0' || !strcasecmp(cmd, NONE_STR)) {
      shepherd_trace("no checkpointing clean command to start");
      return;
   }

   if ((pid = start_async_command("clean", cmd)) == -1) {
      shepherd_trace("couldn't start clean command");
      return;
   }


   do {
      npid = waitpid(pid, &status, 0);
   } while ((npid <= 0) || (!WIFSIGNALED(status) && !WIFEXITED(status)) ||
            (npid != pid));

   if (WIFSIGNALED(status))
      shepherd_trace("clean command died through signal");
}

/****************************************************************
 Special version of signal for the shepherd.
 Should be used to signal the job.
 We have special handling for architectures which have a reliable
 grouping mechanism like sgi or cray. This version reads the osjobid
 and uses it instead of the pid. If reading or killing fails, the normal
 mechanism is used.

 Returns true if the signal reached the job, false if delivery failed - which
 for SIGSTOP/SIGCONT usually means the job child has not created its process
 group / systemd scope yet, see deliver_signal_or_method_with_retry().
 ****************************************************************/
/** @brief Deliver a signal to the job, by whichever route reaches all of it
 *
 * Prefers the systemd scope or the additional group id over the process group,
 * because a job that changed its process group would otherwise escape.
 *
 * @param pid the job process
 * @param sig the signal
 * @return true when the signal was delivered
 */
bool
shepherd_signal_job(pid_t pid, int sig) {
   /*
    * Normal signaling for OSes without reliable grouping mechanisms and if
    * special signaling fails (e.g., not running as root)
    */

   /*
    * if the child is a qrsh job (config rsh_daemon exists), get pid of started command
    * and pass signal to that one,
    * if the signal is the kill signal, we first kill the pid of the started command.
    * subsequent kills are passed to the shepherd's child.
    * In this case (first_kill && sig == SIGKILL) we do not kill via systemd.
    */
   static int first_kill = 1;       // first time we signal with SIGKILL
   static time_t first_kill_ts = 0;
   static bool is_qrsh = false;
   bool delivered = true;           // did the signal reach the job?

   if (first_kill == 1 || sig != SIGKILL) {
      if (search_conf_val("qrsh_pid_file") != nullptr) {
         char *pid_file_name = nullptr;
         pid_t qrsh_pid = 0;

         pid_file_name = get_conf_val("qrsh_pid_file");

         sge_switch2start_user();
         bool read_qrsh_file = shepherd_read_qrsh_file(pid_file_name, &qrsh_pid);
         sge_switch2admin_user();

         if (read_qrsh_file) {
            is_qrsh = true;
            pid = -qrsh_pid;
            shepherd_trace("found pid of qrsh client command: " pid_t_fmt, pid);
         }
      }
   }

  /*
   * It is possible that one signal requests from qmaster contains several
   * kills for the same process. If this process is a tightly integrated job,
   * the master task can be killed twice. For the slave tasks, this means the
   * qrsh -inherit is killed at the same time as the qrsh_starter child and so no
   * qrsh_exit_code file is written (see Issue: 1679)
   */
   if (first_kill == 1 || time(nullptr) - first_kill_ts > 10 || sig != SIGKILL) {
      // We always signal the pid / process group first via the kill method.
      // In addition, we might signal with systemd or via additional group id.
     shepherd_trace("now sending signal %s to pid " pid_t_fmt, sge_sys_sig2str(sig), pid);
     sge_switch2start_user();
     int kill_ret = kill(pid, sig);
     int kill_errno = errno;
     sge_switch2admin_user();

     /* ESRCH here means the target process group does not exist (yet) - the
      * job child creates it itself right after the fork. Report it so the
      * caller can retry instead of silently dropping the signal. */
     delivered = (kill_ret == 0);
     if (!delivered) {
        shepherd_trace("kill(" pid_t_fmt ", %s) failed: %s", pid,
                       sge_sys_sig2str(sig), ocs_strerror(kill_errno));
     }

#if defined(SOLARIS) || defined(LINUX) || defined(FREEBSD) || defined(DARWIN)
     if (first_kill == 0 || sig != SIGKILL || !is_qrsh) {
        if (ocs::g_use_systemd) {
           pid_t systemd_pid = pid;
           // for all the nofify signals we only signal the main process (usually: the job script)
           // it will handle e.g., a SIGUSR1, child processes usually not
           if (sig != SIGKILL && sig != SIGSTOP && sig != SIGCONT) {
              systemd_pid = abs(systemd_pid);
           }
            /* On systemd hosts freeze/thaw of the job scope is the primary
             * suspend mechanism - but the plain kill(-pgid) above stops the
             * job just as well. The signal counts as delivered if either of
             * the two worked. */
            if (ocs::shepherd_systemd_signal_job(sig, systemd_pid > 0)) {
               delivered = true;
            }
        } else {
#  ifdef COMPILE_DC
           if (get_conf_number<int>("enable_addgrp_kill") == 1) {
              gid_t add_grp_id = 0;
              // strict (CS-3438): a broken value is traced and skips the kill, as a missing one does
              const char *cp = search_conf_val("add_grp_id");
              if (cp != nullptr && !ocs::uti::parse_number(cp, add_grp_id)) {
                 shepherd_trace("add_grp_id \"%s\" is no group id", cp);
              }
              if (add_grp_id == 0) {
                 shepherd_trace("add_grp_id is 0, not calling pdc_kill_addgrpid");
              } else {
                 shepherd_trace("pdc_kill_addgrpid: %d %d", (int) add_grp_id, sig);
                 sge_switch2start_user();
                 pdc_kill_addgrpid(add_grp_id, sig, shepherd_trace);
                 sge_switch2admin_user();
              }
           }
#  endif
        }
     }
# endif
   } else {
     /* deliberately suppressed duplicate kill - not a delivery failure */
     shepherd_trace("ignored signal %s to pid " pid_t_fmt, sge_sys_sig2str(sig), pid);
   }

   if (sig == SIGKILL) {
     first_kill = 0;
     first_kill_ts = time(nullptr);
   }

   return delivered;
}

/**
 * @brief Notify a PVM tasker that the job has finished
 *
 * Reads PVM_TASKER_PID, SIG_INFO_FILE and PVM_TASK_ID from the environment
 * file of the job. If all three are set, writes the signal info file, hands it
 * over to the job owner and sends SIGCHLD (and SIGCLD) to the tasker. Exits the
 * shepherd on errors.
 *
 * @param exit_status the exit status of the job, written into the signal info file
 *
 * The pid of the tasker is parsed strictly with ocs::uti::parse_number() (CS-3409): text after it is an
 * error now.
 *
 * @return 0 if the tasker was notified or there is none, 1 on error
 */
static int notify_tasker(uint32_t exit_status) {
   const char *const filename = "environment";
   FILE *fp;
   std::string buf;
   int line=0;
   pid_t tasker_pid;
   // CS-873: the lines and the values have any length; a value of more than 999 characters overflowed the
   // former fixed buffers, and the rest of a line longer than 9999 characters was read as a line of its own
   std::string pvm_tasker_pid, sig_info_file, pvm_task_id;

   if (!(fp = fopen(filename, "r"))) {
      shepherd_error(1, "can't open environment file: %s", ocs_strerror(errno));
      return 1;
   }

   while (ocs_shepherd_read_env_line(fp, buf)) {
      line++;

      if (buf.empty())     /* empty line */
         continue;

      ocs::uti::Tokenizer tok{buf, "="};
      const auto name = tok.next();
      if (!name) {
         shepherd_error(1, "error reading environment file: line=%d, "
                        "contents:%s", line, buf.c_str());
         FCLOSE(fp);
         return 1;
      }
      const std::string value = tok.next_string("\n").value_or("");

      // CS-3319: the values are escaped like all values of the file
      if (*name == "PVM_TASKER_PID")
         pvm_tasker_pid = ocs_env_file_decode_value(value.c_str());
      if (*name == "SIG_INFO_FILE")
         sig_info_file = ocs_env_file_decode_value(value.c_str());
      if (*name == "PVM_TASK_ID")
         pvm_task_id = ocs_env_file_decode_value(value.c_str());

      /*
       * CS-2764: this used to call sge_set_env_value(name, value) here, which put the whole
       * environment of the job into the environment of the shepherd itself - a side effect
       * nothing here needs, the three values above are read into their own buffers. The
       * procedures which run after the job, epilog and pe_stop, are forked from this process
       * and inherited it, so they saw the loader and interpreter variables of the submission
       * even where they do not run as the job owner. Their environment comes from
       * sge_set_environment(), which reads the same file.
       */
   }

   FCLOSE(fp);

   if (pvm_tasker_pid.empty() || sig_info_file.empty() || pvm_task_id.empty()) {
      shepherd_trace("no tasker to notify");
      return 0;
   }

   // strict (CS-3423): the line holds the pid and nothing else
   if (!ocs::uti::parse_number(pvm_tasker_pid, tasker_pid)) {
      shepherd_error(1, "unable to parse pvm tasker pid from \"%s\"",
                     pvm_tasker_pid.c_str());
      return 1;
   }

   if (shepherd_write_sig_info_file(sig_info_file.c_str(), pvm_task_id.c_str(), exit_status)) {
      struct passwd pw_struct;

      /* sig_info_file has to be removed by tasker
       * and tasker runs in user mode
       */
      const char *job_owner = get_conf_val("job_owner");
      std::vector<char> buffer(get_pw_buffer_size());
      int lookup_error = 0;
      const struct passwd *pw = sge_getpwnam_r(job_owner, &pw_struct, buffer.data(), buffer.size(),
                                               &lookup_error);
      if (pw == nullptr) {
         shepherd_error_user_lookup(job_owner, lookup_error);
      }
      if (chown(sig_info_file.c_str(), pw->pw_uid, -1) != 0) {
         shepherd_error(1, "can't chown sig_info_file %s to user %s: %s",
                        sig_info_file.c_str(), job_owner, ocs_strerror(errno));
      }
   }

   shepherd_trace("signalling tasker with pid #" pid_t_fmt, tasker_pid);

   sge_switch2start_user();
   kill(tasker_pid, SIGCHLD);
#ifdef SIGCLD
   kill(tasker_pid, SIGCLD);
#endif
   sge_switch2admin_user();

   return 0;
FCLOSE_ERROR:
   shepherd_error(1, MSG_FILE_ERRORCLOSEINGXY_SS, filename, ocs_strerror(errno));
   return 1;
}

/*-------------------------------------------------------------------
 * set_sig_handler
 * define a signal handler for SIGPIPE
 * to avoid that unblocked signal will kill us
 *-------------------------------------------------------------------*/
static void set_sig_handler(int sig_num) {
   struct sigaction sa;

   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = shepherd_signal_handler;
   sigemptyset(&sa.sa_mask);

#ifdef SA_RESTART
   sa.sa_flags = SA_RESTART;
#endif

   sigaction(sig_num, &sa, nullptr);
}

/*-------------------------------------------------------------------*/
static void shepherd_signal_handler(int dummy) {
   /* may not log in signal handler
      as long as Async-Signal-Safe functions such as fopen() are used in
      shepherd logging code */
#if 0
   shepherd_trace("SIGPIPE received");
#endif
}
