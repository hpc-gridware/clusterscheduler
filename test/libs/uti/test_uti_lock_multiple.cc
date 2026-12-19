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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Unit tests for lock multiple in `libs/uti`
 */

#include <sys/time.h>
#include <cstdio>
#include <pthread.h>
#include <cstdlib>
#include <cerrno>
#include <cstring>

#include "uti/sge_lock.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_time.h"
#include "uti/ocs_Alloc.h"

#include "test_uti_lock_main.h"

#define MAX_THREADS 6   ///< how many threads contend for the lock

/** @brief Iterations of each measured loop
 *
 * The LOCK_GLOBAL write lock is a strict FIFO lock: with waiters present every unlock hands the lock to the next
 * thread in the queue, so each iteration costs a thread wakeup. On a loaded test host one wakeup can take tens of
 * microseconds, and 1000000 iterations per thread made the write lock part alone run for more than 500 seconds.
 */
static constexpr int LOOP_COUNT = 100000;

/*-------------------------*/
/* part for the mutex test */
/*-------------------------*/

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t log_once = PTHREAD_ONCE_INIT;

/*--------------------------------*/
/* part for the thread local test */
/*--------------------------------*/
static pthread_key_t state_key;

/** @brief The per-thread state the thread-local storage test stores
 *
 * Two fields rather than one so that a thread writing its own copy cannot be
 * confused with a thread writing past it.
 */
struct state_t {
   int value;    ///< set to a known value at thread start
   int value2;   ///< counted up by the thread, to show the copy is its own
};

static void *thread_function(void *anArg);

/**
 * @brief Release the state of an exiting thread
 *
 * Registered with `pthread_key_create()`; the state was made with ocs::uti::create() by GET_SPECIFIC.
 *
 * @param state the thread's state_t
 */
static void state_destroy(void *state) {
   auto *st = static_cast<state_t *>(state);
   ocs::uti::destroy(st);
}

static void state_init(state_t *state) {
   state->value = 258;
   state->value2 = 0;
}

/*---------------------------*/
/* sync part between threads */
/*---------------------------*/

/** @brief How the threads tell the main thread they have finished
 *
 * The main thread waits on `cond_var` until `working` reaches zero, rather
 * than joining, so that the elapsed time it reports is the time all threads
 * took together and not the time the slowest one took to be joined.
 */
struct sge_control_t {
   pthread_mutex_t mutex;   ///< guards the other members
   int working;             ///< threads not yet finished
   double time;             ///< the total time they spent
   pthread_cond_t cond_var; ///< broadcast when the last thread of a step has finished
   unsigned generation;     ///< counts the completed steps, the predicate the waiting threads check
};

static int threads = MAX_THREADS;

static sge_control_t Control = {PTHREAD_MUTEX_INITIALIZER, MAX_THREADS, 0.0, PTHREAD_COND_INITIALIZER, 0};

/**
 * @brief Barrier at the end of each measured step: add this thread's time and wait for the other threads
 *
 * The last thread to arrive prints the average time of the step, resets the counters for the next step and wakes
 * the others. The waiting threads loop on the step generation, so that a spurious wakeup cannot let a thread run
 * ahead into the next step and corrupt its count. The wait is bounded by 180 seconds so that a broken test ends.
 *
 * @param str name of the step, printed with the average time
 * @param time_in time this thread spent in the step, in seconds
 */
static void has_finished(const char *str, double time_in) {
   DENTER(TOP_LAYER);

   sge_mutex_lock("has_finished", __func__, __LINE__, &Control.mutex);
   Control.working--;
   Control.time += time_in;

   if (Control.working == 0) {
      Control.working = threads;
      Control.time /= threads;
      printf("%s : %fs\n", str, Control.time);
      Control.time = 0.0;
      Control.generation++;
      pthread_cond_broadcast(&Control.cond_var);
   } else {
      const unsigned my_generation = Control.generation;
      struct timespec ts;
      ts.tv_sec = time(nullptr) + 180;
      ts.tv_nsec = 0;
      int ret = 0;
      while (Control.generation == my_generation && ret != ETIMEDOUT) {
         ret = pthread_cond_timedwait(&Control.cond_var, &Control.mutex, &ts);
      }
   }

   sge_mutex_unlock("has_finished", __func__, __LINE__, &Control.mutex);
   DRETURN_VOID;
}

/*---------------------------*/
/* part of the general setup */
/*---------------------------*/

void set_thread_count(int count) {
   threads = count;
   Control.working = count;
}

int get_thread_demand() {
   int p = MAX_THREADS;  /* min num of threads */

   pthread_key_create(&state_key, &state_destroy);

   return (int) p;
}

static void log_once_init() {
   return;
}

/** @brief The function this test's threads run
 * @return a pointer to the thread function
 */
void *(*get_thread_func())(void *anArg) {
   return thread_function;
}

void *get_thread_func_arg() {
   return nullptr;
}

/**
 * @brief Thread function: measure the cost of variable access, thread local data, pthread_once(),
 *        a mutex and the read and write lock of LOCK_GLOBAL, each in a loop, and report the times
 *
 * @param anArg thread function arguments (not used)
 * @return nullptr
 * @see get_thread_func()
 */
static void *thread_function(void *anArg) {
   DENTER(TOP_LAYER);

   struct timeval before;
   struct timeval after;
   double time_new;
   int i;
   const int max = LOOP_COUNT;
   int test = 257;
   int result;

   has_finished("start", 0.0);

   gettimeofday(&before, nullptr);
   for (i = 0; i < max; i++) {
      result = test + 1;
      test = result + 1;
   }
   gettimeofday(&after, nullptr);

   time_new = after.tv_usec - before.tv_usec;
   time_new = after.tv_sec - before.tv_sec + (time_new / 1000000);

   has_finished("variable access", time_new);

   gettimeofday(&before, nullptr);
   for (i = 0; i < max; i++) {
      GET_SPECIFIC(state_t, state, state_init, state_key);
      state->value2 = state->value + 1;
      state->value = state->value2 + 1;
   }
   gettimeofday(&after, nullptr);

   time_new = after.tv_usec - before.tv_usec;
   time_new = after.tv_sec - before.tv_sec + (time_new / 1000000);

   has_finished("thread local   ", time_new);

   gettimeofday(&before, nullptr);
   for (i = 0; i < max; i++) {
      pthread_once(&log_once, log_once_init);
      {
         GET_SPECIFIC(state_t, state, state_init, state_key);
         state->value2 = state->value + 1;
         state->value = state->value2 + 1;
      }
   }
   gettimeofday(&after, nullptr);

   time_new = after.tv_usec - before.tv_usec;
   time_new = after.tv_sec - before.tv_sec + (time_new / 1000000);

   has_finished("thread local once ", time_new);

   gettimeofday(&before, nullptr);
   for (i = 0; i < max; i++) {
      sge_mutex_lock("mutex", __func__, __LINE__, &mutex);
      result = test + 1;
      test = result + 1;
      sge_mutex_unlock("mutex", __func__, __LINE__, &mutex);
   }
   gettimeofday(&after, nullptr);

   time_new = after.tv_usec - before.tv_usec;
   time_new = after.tv_sec - before.tv_sec + (time_new / 1000000);

   has_finished("mutex          ", time_new);

   gettimeofday(&before, nullptr);
   for (i = 0; i < max; i++) {
      SGE_LOCK(LOCK_GLOBAL, LOCK_READ);
      result = test + 1;
      test = result + 1;
      SGE_UNLOCK(LOCK_GLOBAL, LOCK_READ);
   }
   gettimeofday(&after, nullptr);

   time_new = after.tv_usec - before.tv_usec;
   time_new = after.tv_sec - before.tv_sec + (time_new / 1000000);

   has_finished("read lock      ", time_new);

   gettimeofday(&before, nullptr);
   for (i = 0; i < max; i++) {
      SGE_LOCK(LOCK_GLOBAL, LOCK_WRITE);
      result = test + 1;
      test = result + 1;
      SGE_UNLOCK(LOCK_GLOBAL, LOCK_WRITE);
   }
   gettimeofday(&after, nullptr);

   time_new = after.tv_usec - before.tv_usec;
   time_new = after.tv_sec - before.tv_sec + (time_new / 1000000);

   has_finished("write lock     ", time_new);


   DRETURN((void *) nullptr);
} /* thread_function */

int validate(int count) {
   return 0;
}
