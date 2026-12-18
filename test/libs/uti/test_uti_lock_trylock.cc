/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2024-2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief Unit tests for lock trylock in `libs/uti`
 */

#include <atomic>
#include <random>

#include <unistd.h>
#include <cstdio>

#include "test_uti_lock_main.h"

#include "uti/sge_lock.h"
#include "uti/sge_time.h"
#include "uti/ocs_TerminationManager.h"

//#define THREAD_COUNT 64
//#define THREAD_RUN_TIME 120
#define THREAD_COUNT 8      ///< how many threads contend for the lock
#define THREAD_RUN_TIME 60   ///< how long they keep at it, in seconds

static std::atomic<int> thread_count{0};   ///< hands out the thread ids of one round
static uint32_t results[THREAD_COUNT];

static void *thread_function(void *anArg);

/** @brief Prepare a new round of threads
 * @param count number of threads of the round (unused)
 */
void set_thread_count([[maybe_unused]] const int count) {
   thread_count = 0;
}

int get_thread_demand() {
   return THREAD_COUNT;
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

pthread_mutex_t mutex_lock = PTHREAD_MUTEX_INITIALIZER;   ///< the lock the threads fight over
long lock_counter = 0;   ///< how many times the lock was taken, across all threads

/** @brief Incr counter
 */
void incr_counter() {
   pthread_mutex_lock(&mutex_lock);
   lock_counter++;
   pthread_mutex_unlock(&mutex_lock);
}

/** @brief Decr counter
 */
void decr_counter() {
   pthread_mutex_lock(&mutex_lock);
   lock_counter--;
   pthread_mutex_unlock(&mutex_lock);
}

/** @brief Getrandomnumber
 *
 * @param min smallest value to return
 * @param max largest value to return
 * @return a value between @p min and @p max
 */
int getRandomNumber(const int min = 20, const int max = 1000) {
    std::random_device rd; // Seed for the random number engine
    std::mt19937 gen(rd()); // Mersenne Twister engine
    std::uniform_int_distribution<> dis(min, max); // Define the range

    return dis(gen); // Generate and return the random number
}

/** @brief Thread function: thread 0 takes the global lock for writing, all others for reading, for THREAD_RUN_TIME s
 * @param anArg unused
 * @return always nullptr
 */
static void *thread_function([[maybe_unused]] void *anArg) {
   DENTER(TOP_LAYER);

   const uint64_t start = sge_get_gmt64();
   uint32_t count = 0;
   const int thread_id = thread_count.fetch_add(1);   // atomic: the threads of a round start concurrently
   bool read_thread = true;
   constexpr bool do_loop = true;

   while (do_loop) {
      // first thread is the write thread
      if (thread_id == 0) {
         read_thread = false;

         // try to get the write lock every 20ms for up to 1000ms, then enforce to get the lock
         constexpr long wait_time = 20000;
         constexpr long max_wait_time = 1000 * 1000;
         long remaining_wait_time = max_wait_time;
         bool do_try_lock = (max_wait_time > wait_time);
         bool got_lock = false;
         while (!got_lock) {
            if (do_try_lock) {
               got_lock = SGE_TRY_LOCK(LOCK_GLOBAL, LOCK_WRITE);
            } else {
               SGE_LOCK(LOCK_GLOBAL, LOCK_WRITE);
               got_lock = true;
            }

            if (!got_lock) {
               remaining_wait_time -= wait_time;
               if (remaining_wait_time <= 0) {
                  sge_usleep(wait_time);
                  do_try_lock = false;
               }
            }
         }

         // got the lock, increment the counter and release the lock
         count++;
         incr_counter();
         usleep(getRandomNumber(10, 500));
         if (lock_counter != 1) {
            printf("error: lock_counter in worker should be exactly 1 but it is %ld\n", lock_counter);
            ocs::TerminationManager::trigger_abort();
         }
         decr_counter();
         SGE_UNLOCK(LOCK_GLOBAL, LOCK_WRITE);
      } else {
         SGE_LOCK(LOCK_GLOBAL, LOCK_READ);
         count++;
         incr_counter();
         usleep(getRandomNumber(10, 1000));
         if (lock_counter < 1 || lock_counter > THREAD_COUNT - 1) {
            printf("error: lock_counter in reader should be bigger that 1 but not bigger than the amount of reader threads (%d) but it is %ld\n", THREAD_COUNT - 1, lock_counter);
            ocs::TerminationManager::trigger_abort();
         }
         decr_counter();
         SGE_UNLOCK(LOCK_GLOBAL, LOCK_READ);
      }

      if (sge_get_gmt64() - start >= sge_gmt32_to_gmt64(THREAD_RUN_TIME)) {
         break;
      }
   }

   results[thread_id] = count;

   printf("%s thread %d got " sge_u32 " times the lock\n", read_thread ? "read" : "write", thread_id, count);

   DRETURN(nullptr);
}

/** @brief Is in tolerance
 *
 * @param value1 see the description above
 * @param value2 see the description above
 * @param accepted_tolerance see the description above
 * @return non-zero or true when the case passed
 */
int is_in_tolerance(uint32_t value1, uint32_t value2, u_int accepted_tolerance) {
   return 0;
}

int validate([[maybe_unused]]const int count) {
   return 0;
}
