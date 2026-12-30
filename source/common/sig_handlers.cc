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
 * @brief The signal handlers every client and daemon installs at startup
 */
#include <cerrno>
#include <cstdio>
#include <csignal>
#include <cstdlib>
#include <unistd.h>

#include "uti/sge_rmon_macros.h"

#include "comm/cl_commlib.h"

#include "sig_handlers.h"

#if defined(SOLARIS)
#   include "uti/sge_smf.h"
#   include "uti/sge_string.h"
#endif

static void sge_terminate(int);
static void sge_sigpipe_handler(int);
static void sge_alarmclock(int dummy);

sigset_t default_mask;   ///< the mask installed by #sge_setup_sig_handlers
sigset_t omask;          ///< the mask that was in effect before, so it can be restored
sigset_t io_mask;        ///< the mask to block under while doing I/O that must not be interrupted
struct sigaction sigterm_vec, sigterm_ovec;   ///< the `SIGTERM`/`SIGINT` handler and the one it replaced
struct sigaction sigalrm_vec, sigalrm_ovec;   ///< the `SIGALRM` handler and the one it replaced
struct sigaction sigcld_pipe_vec, sigcld_pipe_ovec;   ///< the `SIGCHLD`/`SIGPIPE` handler and the one it replaced
volatile int shut_me_down                     = 0;   ///< a termination signal arrived; the main loop should wind up
volatile int sge_sig_handler_dead_children    = 0;   ///< a `SIGCHLD` arrived; someone should reap
volatile int sge_sig_handler_in_main_loop     = 1;   ///< the process is in its main loop, so a signal can be handled by setting a flag rather than by exiting
volatile int sge_sig_handler_sigpipe_received = 0;   ///< a `SIGPIPE` arrived; the write that caused it failed

// write end of the pipe sge_reap() wakes the main loop through, -1 while there is none
static volatile sig_atomic_t sge_sig_handler_reap_wakeup_fd = -1;

/********************************************************/
/** @brief Install the signal handlers and the signal mask for this program
 *
 * Which handlers are installed depends on the program: a daemon wants `SIGCHLD`
 * for reaping shepherds, a client does not.
 *
 * @param me_who the `prog_number` of the calling program
 */
void sge_setup_sig_handlers(
int me_who 
) {
   DENTER(TOP_LAYER);

   /******* set default signal mask *******/
   sigfillset(&default_mask);   /* default mask */
   sigdelset(&default_mask, SIGINT);
   sigdelset(&default_mask, SIGQUIT);
   sigdelset(&default_mask, SIGALRM);
   sigdelset(&default_mask, SIGTERM);
   sigdelset(&default_mask, SIGURG);
   sigdelset(&default_mask, SIGIO);
   sigdelset(&default_mask, SIGABRT);
   sigdelset(&default_mask, SIGILL);
#ifdef SIGBUS
   sigdelset(&default_mask, SIGBUS);
#endif
   sigdelset(&default_mask, SIGSEGV);
   sigdelset(&default_mask, SIGTTIN);
   sigdelset(&default_mask, SIGTTOU);
   sigdelset(&default_mask, SIGFPE);
/* Allow SIGTRAP for debuggin purpose */
   sigdelset(&default_mask, SIGTRAP); 
   sigdelset(&default_mask, SIGVTALRM);
   sigdelset(&default_mask, SIGPROF);

   if ((me_who == QCONF) || 
       (me_who == EXECD) || 
       (me_who == QMASTER) || 
       (me_who == SCHEDD)) {
      sigdelset(&default_mask, SIGCHLD);
#ifdef SIGCLD
      sigdelset(&default_mask, SIGCLD);
#endif
      sigdelset(&default_mask, SIGPIPE);
   }

   sigprocmask(SIG_SETMASK, &default_mask, &omask);
   
   
   /******* define signal mask for io operations *******/
   sigfillset(&io_mask);        
   sigdelset(&io_mask, SIGINT);
   sigdelset(&io_mask, SIGQUIT);
   sigdelset(&io_mask, SIGALRM);
   sigdelset(&io_mask, SIGURG);
   sigdelset(&io_mask, SIGIO);
   sigdelset(&io_mask, SIGABRT);
   sigdelset(&io_mask, SIGILL);
#ifdef SIGBUS
   sigdelset(&io_mask, SIGBUS);
#endif
   sigdelset(&io_mask, SIGSEGV);
   sigdelset(&io_mask, SIGTTIN);
   sigdelset(&io_mask, SIGTTOU);
   sigdelset(&io_mask, SIGFPE);
/* Allow SIGTRAP for debuggin purpose */
   sigdelset(&io_mask, SIGTRAP);
   sigdelset(&io_mask, SIGVTALRM);
   sigdelset(&io_mask, SIGPROF);


   /******* setup signal handler for SIGALRM *******/
   sigalrm_vec.sa_handler = sge_alarmclock;
   sigfillset(&sigalrm_vec.sa_mask);
   sigdelset(&sigalrm_vec.sa_mask, SIGQUIT);
   sigdelset(&sigalrm_vec.sa_mask, SIGABRT);
   sigdelset(&sigalrm_vec.sa_mask, SIGILL);
   sigalrm_vec.sa_flags = 0;
   sigaction(SIGALRM, &sigalrm_vec, &sigalrm_ovec);


   /******** signal handler for SIGTERM and SIGINT *******/
   sigterm_vec.sa_handler = sge_terminate;

   /* block virtually all signals during execution of handler */
   sigfillset(&sigterm_vec.sa_mask);
   sigdelset(&sigterm_vec.sa_mask, SIGABRT);
   sigdelset(&sigterm_vec.sa_mask, SIGILL);

   // no SA_RESTART: a termination signal interrupts a blocking system call with EINTR, so the
   // caller gets back to its loop and sees shut_me_down. The SA_RESTART that used to follow here
   // was written to sigcld_pipe_vec by mistake and never took effect for this handler.
   sigterm_vec.sa_flags = 0;

   sigaction(SIGTERM, &sigterm_vec, &sigterm_ovec);
   sigaction(SIGINT, &sigterm_vec, nullptr);


   /******** signal handler for SIGCHLD AND SIGPIPE *******/
   if ((me_who == QCONF) ||
       (me_who == EXECD) || 
       (me_who == QMASTER) ||
       (me_who == SCHEDD)) {
      sigcld_pipe_vec.sa_handler = sge_reap;
      sigfillset(&sigcld_pipe_vec.sa_mask);
      sigdelset(&sigcld_pipe_vec.sa_mask, SIGQUIT);
      sigdelset(&sigcld_pipe_vec.sa_mask, SIGALRM);
      sigdelset(&sigcld_pipe_vec.sa_mask, SIGURG);
      sigdelset(&sigcld_pipe_vec.sa_mask, SIGIO);
      sigdelset(&sigcld_pipe_vec.sa_mask, SIGABRT);
      sigdelset(&sigcld_pipe_vec.sa_mask, SIGILL);

      /* restart interupted system call */
      sigcld_pipe_vec.sa_flags = 0;
#ifdef SA_RESTART
      sigcld_pipe_vec.sa_flags = SA_RESTART;
#endif
      sigaction(SIGCHLD, &sigcld_pipe_vec, &sigcld_pipe_ovec);
      
      sigcld_pipe_vec.sa_handler = sge_sigpipe_handler;
      sigaction(SIGPIPE, &sigcld_pipe_vec, &sigcld_pipe_ovec);
   }

   DRETURN_VOID;
}

/** @brief Do nothing, deliberately
 *
 * `SIGALRM` is used only to interrupt a blocking system call, so that it
 * returns `EINTR` and the caller can notice a timeout. There is nothing for the
 * handler itself to do.
 *
 * @param dummy the signal number, unused
 */
static void sge_alarmclock(int dummy) {
   return;
}

/** @brief Handle `SIGTERM` and `SIGINT`
 *
 * In the main loop this only sets #shut_me_down and tells the commlib to stop
 * waiting, so the process can shut down in its own time. Outside the main loop
 * there is nothing that would notice the flag, so it exits directly.
 *
 * @param dummy the signal number, unused
 * @todo Remove the `exit()`; every application should be checking
 *       #shut_me_down instead.
 */
static void sge_terminate(int dummy) {
   /* set shut-me-down variable */
   shut_me_down = 1;
    
   /* inform commlib to ignore all timeouts */
   cl_com_ignore_timeouts(true);
   
   /* This is not the best way to shut down a process. 
      TODO: remove the exit call, applications should check shut_me_down */
   if (!sge_sig_handler_in_main_loop) {
#if defined(SOLARIS)
      if (sge_smf_used() == 1) {
         /* We don't do disable on svcadm restart */
         if (ocs_smf_instance_online_without_next_state()) {
            sge_smf_temporary_disable_instance();
         }
   }
#endif
      exit(1);
   }
}

/** @brief Handle `SIGCHLD` by noting that there is something to reap
 *
 * The `wait()` happens in the main loop, not here: a signal handler may call
 * almost nothing safely.
 *
 * @param dummy the signal number, unused
 */
void sge_reap(int dummy) {
   sge_sig_handler_dead_children = 1;

   int fd = sge_sig_handler_reap_wakeup_fd;
   if (fd != -1) {
      // write() is async-signal-safe; when the pipe is full, a wakeup is already pending
      int saved_errno = errno;
      char byte = 0;
      ssize_t written = write(fd, &byte, 1);
      (void) written;
      errno = saved_errno;
   }
}

/** @brief Sets the pipe through which a SIGCHLD wakes up the main loop
 *
 * sge_reap() only sets sge_sig_handler_dead_children. A main loop that sleeps
 * until a timeout notices the finished child only after that timeout. When a
 * wakeup fd is set, sge_reap() also writes one byte to it, so the main loop can
 * wait on the read end of the pipe and reap the child right away.
 *
 * @param fd the non-blocking write end of the pipe, or -1 to stop the wakeups
 */
void sge_sig_handler_set_reap_wakeup_fd(int fd) {
   DENTER(TOP_LAYER);
   sge_sig_handler_reap_wakeup_fd = fd;
   DRETURN_VOID;
}

/** @brief Handle `SIGPIPE` by noting that a write failed
 *
 * The handler exists mainly so the default action - killing the process - does
 * not apply: a peer closing a connection must not take the whole process down.
 *
 * @param dummy the signal number, unused
 */
static void sge_sigpipe_handler(int dummy) {
   sge_sig_handler_sigpipe_received = 1;
}
