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
 * @brief Unit tests for lock fifo in `libs/uti`
 */


#include <atomic>
#include <cstdio>
#include <unistd.h>

#include "test_uti_lock_main.h"

#include "uti/sge_lock.h"
#include "uti/sge_time.h"

#define THREAD_COUNT 8      ///< how many threads contend for the lock
#define THREAD_RUN_TIME 15   ///< how long they keep at it, in seconds

static std::atomic<int> thread_count{0};   ///< hands out the thread ids of one round
static uint32_t maxlocks;
static uint32_t results[THREAD_COUNT];

static void *thread_function(void *anArg);

/** @brief Prepare a new round of threads
 *
 * Resets the thread id counter and the per-thread results, so that a slot no thread wrote in this round reads 0
 * instead of the value of an earlier round.
 *
 * @param count number of threads of the round (unused)
 */
void set_thread_count([[maybe_unused]] const int count) {
   thread_count = 0;
   for (auto &result : results) {
      result = 0;
   }
}


int get_thread_demand() {
   long p = THREAD_COUNT;  /* max num of threads */

   return (int) p;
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

/** @brief Thread function: take the global lock as often as possible for THREAD_RUN_TIME seconds
 *
 * The thread id is drawn atomically: the threads of a round start concurrently, and a plain `thread_count++` let two
 * of them draw the same id, which left another id's result at 0.
 *
 * @param anArg unused
 * @return always nullptr
 */
static void *thread_function([[maybe_unused]] void *anArg) {
   DENTER(TOP_LAYER);

   const uint64_t start = sge_get_gmt64();
   uint32_t count = 0;
   const int thread_id = thread_count.fetch_add(1);
   bool read_thread = true;
   bool do_loop = true;

   while (do_loop) {
      /*
         only the first thread is a write thread. We want to see if it starves from lock
         with some other competing read threads
       */
      if (thread_id == 0) {
         read_thread = false;
         SGE_LOCK(LOCK_GLOBAL, LOCK_WRITE);
         usleep(1);
         SGE_UNLOCK(LOCK_GLOBAL, LOCK_WRITE);
      } else {
         SGE_LOCK(LOCK_GLOBAL, LOCK_READ);
         usleep(1);
         SGE_UNLOCK(LOCK_GLOBAL, LOCK_READ);
      }
      count++;

      if (sge_get_gmt64() - start >= sge_gmt32_to_gmt64(THREAD_RUN_TIME)) {
         break;
      }
   }

   results[thread_id] = count;

   printf("%s thread %d got " sge_u32 " times the lock\n", read_thread ? "read" : "write", thread_id, count);

   DRETURN(nullptr);
}

/** @brief Check whether the larger of two values is at most accepted_tolerance times the smaller one
 *
 * A smaller value of 0 is always out of tolerance: a thread that never got the lock starved.
 *
 * @param value1 first value
 * @param value2 second value
 * @param accepted_tolerance maximum accepted ratio between the larger and the smaller value
 * @return 0 if the values are within the tolerance, 1 otherwise
 */
static int is_in_tolerance(const uint32_t value1, const uint32_t value2, const u_int accepted_tolerance) {
   uint32_t first, second;
   int ret = 0;

   if (value1 > value2) {
      first = value1;
      second = value2;
   } else {
      first = value2;
      second = value1;
   }
   if (second == 0) {
      printf("error: compared value is 0 (other value %u), expected was a max. tolerance of %u\n", first,
             accepted_tolerance);
      ret = 1;
   } else if (first / second > accepted_tolerance) {
      printf("error: tolerance is %d, expected was a max. of %d\n", (int) (first / second), accepted_tolerance);
      ret = 1;
   }
   return ret;
}

/** @brief Validate the results of one round
 *
 * Every thread must have got the lock about as often as the mean of the round, and in a round with more than one
 * thread every thread must have got at least about half as many locks as the single thread of the first round.
 *
 * @param count number of threads of the round
 * @return 0 if the round is valid, 1 otherwise
 */
int validate(const int count) {
   uint32_t sum = 0;
   uint32_t mean;
   int i;
   int ret = 0;

   if (count <= 0 || count > THREAD_COUNT) {
      printf("error: invalid thread count %d\n", count);
      return 1;
   }

   /* compute mean value */
   for (i = 0; i < count; i++) {
      sum += results[i];
   }
   mean = sum / count;

   /* every thread should got the same lock amount. We accept a tolerance of 50% */
   for (i = 0; i < count; i++) {
      if (is_in_tolerance(results[i], mean, 50) != 0) {
         ret = 1;
         break;
      }
   }

   /* for more than one thread we expact every thread had half of the locks then
      the run with just one thread */
   if (ret == 0) {
      if (count == 1) {
         printf("set max locks to " sge_u32 "\n", mean);
         maxlocks = mean;
      } else {
         for (i = 0; i < count; i++) {
            if (is_in_tolerance(results[i] * 2, maxlocks, 50) != 0) {
#if !defined(DARWIN)
               /* pthreads on darwin scales very bad and this test fail */
               ret = 1;
               break;
#endif
            }
         }
      }
   }

   return ret;
}
