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
 *   Copyright: 2003 by Sun Microsystems, Inc.
 * 
 *   All Rights Reserved.
 * 
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief A test program for signal delivery to threads
 *
 * Not installed; it exists so the behaviour can be checked on a new platform,
 * where signal-to-thread delivery is the part most likely to differ.
 */

#include <csignal>
#include <pthread.h>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

#include <cinttypes>
#include "uti/ocs_cond.h"

#undef FALSE
#undef TRUE

enum { FALSE = 0,/**< Boolean false; redefined here because the platform macros were undefined above */TRUE = 1,/**< Boolean true */NUM_THRDS = 3/**< How many worker threads the test starts */};

/** @brief What the worker threads and the main thread share */
struct control_block_t {
   pthread_mutex_t  mtx;      ///< Guards the fields below
   pthread_cond_t   cndvar;   ///< Signalled when #quit or #cntr changes
   int              quit;  ///< should we quit
   int              cntr;  ///< number of threads (except main thread)
};

static control_block_t cb = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0 };


static void  incr_thrd_cnt();
static void* signal_emitter(void*);
static void* signal_waiter(void*);
static void  ignore_signals();
static void  reap_thrds();
static int   should_quit();


/**
 * @brief Test pthread signal handling
 *
 * Creates a signal handling thread and multiple threads which emit signals and shuts down when
 * SIGINT is received. All signals are sent to the process, not to a particular thread.
 *
 * @param argc not used
 * @param argv not used
 * @return 0
 */
int main(int argc, char *argv[]) {
   sigset_t sig_set;
   pthread_t id[NUM_THRDS];
   int i;

   ocs::uti::condition_initialize(&cb.cndvar);

   sigfillset(&sig_set);
   pthread_sigmask(SIG_SETMASK, &sig_set, nullptr);
   
   printf("main: creating threads\n");

   pthread_create(&(id[0]), nullptr, signal_waiter, nullptr);
   incr_thrd_cnt();

   for (i = 1; i < NUM_THRDS; i++) {
      pthread_create(&(id[i]), nullptr, signal_emitter, nullptr);
      incr_thrd_cnt();
   }

   printf("main: startig to join threads\n");

   for (i = 0; i < NUM_THRDS; i++) {
      pthread_join(id[i], nullptr);
   }

   printf("main: all threads joined - quit\n");
   return 0;
} /* main() */

/**
 * @brief Increment the number of active threads
 *
 * The main thread is not counted. The number of active threads coordinates the shutdown.
 *
 * @note MT-NOTE: incr_thrd_cnt() is MT safe.
 * @see should_quit(), reap_thrds()
 */
static void incr_thrd_cnt() {
   pthread_mutex_lock(&cb.mtx);
   cb.cntr++;
   pthread_mutex_unlock(&cb.mtx);

   return;
} /* incr_thrd_cnt() */

/**
 * @brief Thread function: emit signals until the test quits
 *
 * Sends signals, randomly selected from a fixed set, to the process and checks for termination
 * after each iteration.
 *
 * @param anArg not used
 * @return nullptr
 *
 * @note MT-NOTE: signal_emitter() is a thread function.
 */
static void *signal_emitter(void *anArg) {
   int sig[3] = {SIGPIPE, SIGUSR1, SIGUSR2};
   unsigned int i = (unsigned int)pthread_self(); /* seed */
   bool done = false;

   while (!done) {
      int j = (rand_r(&i) % 3);

      if (should_quit() == TRUE) {
         printf("signal_emitter: will terminate\n");
         done = true;
         break;
      }

      printf("signal_emitter %d will raise: %d\n", (int)pthread_self(), sig[j]);
      kill(getpid(), sig[j]);
      sleep(4);
   }

   return nullptr;
} /* signal_emitter() */

/**
 * @brief Determine whether the calling thread should quit
 *
 * Inspects the quit flag under the control block mutex; a quitting thread decrements the thread
 * counter and signals the waiters of the control block condition variable.
 *
 * @return TRUE if the thread should quit, FALSE to continue
 *
 * @note MT-NOTE: should_quit() is MT safe.
 */
static int should_quit() {
   int res = FALSE;

   printf("should_quit: check termination\n");
   pthread_mutex_lock(&cb.mtx);

   if (cb.quit == TRUE) {
      printf("should_quit: do quit\n");
      cb.cntr--;
      pthread_cond_signal(&cb.cndvar);
      res = TRUE;
   }

   pthread_mutex_unlock(&cb.mtx);
   return res;
} /* should_quit() */

/**
 * @brief Thread function: wait for signals and announce them
 *
 * On SIGINT it waits for all other threads (except the main thread) to terminate and then
 * terminates.
 *
 * @param anArg not used
 * @return nullptr
 *
 * @note MT-NOTE: signal_waiter() is a thread function.
 */
static void *signal_waiter(void *anArg) {
   sigset_t set;
   int num;
   bool exit = false;


   printf("signal_waiter started\n");

   ignore_signals();

   sigemptyset(&set);
   sigaddset(&set, SIGINT);
   sigaddset(&set, SIGALRM);
   sigaddset(&set, SIGPIPE);
   sigaddset(&set, SIGUSR1);
   sigaddset(&set, SIGUSR2);

   while (!exit)
   {
      printf("signal_waiter is waiting for signal\n");

      sigwait(&set, &num);

      switch (num) {
         case SIGINT:
            printf("signal_waiter: got signal SIGINT\n");
            reap_thrds();
            exit = true;
            break;
         case SIGALRM:
            printf("signal_waiter: got signal SIGALRM\n");
            break;
         case SIGPIPE:
            printf("signal_waiter: got signal SIGPIPE\n");
            break;
         case SIGUSR1:
            printf("signal_waiter: got signal SIGUSR1\n");
            break;
         case SIGUSR2:
            printf("signal_waiter: got signal SIGUSR2\n");
            break;
         default:
            printf("signal_waiter: got signal %d\n", num);
            break;
      }
   }

   return nullptr;
} /* signal_waiter() */

/**
 * @brief Ignore all signals that signal_waiter() should not recognize
 *
 * @note MT-NOTE: ignore_signals() is NOT MT safe.
 */
static void ignore_signals() {
   struct sigaction act;


   act.sa_handler = SIG_IGN;
   sigaction(SIGABRT, &act, nullptr);
   sigaction(SIGCHLD, &act, nullptr);
   sigaction(SIGCONT, &act, nullptr);
   sigaction(SIGHUP, &act, nullptr);
   sigaction(SIGQUIT, &act, nullptr);
   sigaction(SIGTERM, &act, nullptr);
   sigaction(SIGTSTP, &act, nullptr);
   sigaction(SIGTTIN, &act, nullptr);
   sigaction(SIGTTOU, &act, nullptr);
   sigaction(SIGURG, &act, nullptr);
   sigaction(SIGVTALRM, &act, nullptr);

#if !defined(DARWIN) && !defined(FREEBSD) && !defined(NETBSD)
   sigaction(SIGPOLL, &act, nullptr);
#endif

   return;
} /* ignore_signals() */

/**
 * @brief Reap the threads
 *
 * Sets the quit flag under the control block mutex and, while more than one thread remains,
 * waits on the control block condition variable.
 *
 * @note MT-NOTE: reap_thrds() must be called from within a single thread only.
 */
static void reap_thrds() {
   printf("reap_thrds: start to reap threads\n");

   pthread_mutex_lock(&cb.mtx);
   cb.quit = TRUE;

   while(cb.cntr > 1) {
      pthread_cond_wait(&cb.cndvar, &cb.mtx);
   }
   
   printf("reap_thrds: all threads harvested\n");
   pthread_mutex_unlock(&cb.mtx);
   return;
} /* reap_thrds() */
