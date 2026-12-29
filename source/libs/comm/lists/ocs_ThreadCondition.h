#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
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
 * @brief The condition of the commlib thread layer: a condition variable with its mutex and a trigger counter
 *        (CS-3760)
 */

#include <memory>

#include <pthread.h>

namespace ocs::comm {
   struct ThreadConditionTestAccess;

   /** @brief A condition variable with its mutex and a trigger counter
    *
    * The counter is what makes a wake-up that arrives before the wait not get lost: wait() returns at once when
    * triggers are pending rather than sleeping through them. A broadcast ends every wait that began before it.
    *
    * The primitives are pthread ones on purpose: the wait is a cancellation point for threads that have
    * cancellation enabled, and a std::condition_variable wait cannot be cancelled safely (see ocs_TaskQueue.cc).
    * The timed wait goes through ocs::uti::condition_initialize() and ocs::uti::condition_timedwait().
    *
    * A condition is made only by create() and held by a ThreadCondition::Ptr. destroy() releases it and reports a
    * condition that is still in use (the object is kept then); the deleter of the Ptr is the silent fallback for an
    * owner that does not need the result, and keeps a condition that is still in use as well (CS-3468).
    */
   class ThreadCondition {
   public:
      /** @brief Deleter of a ThreadCondition::Ptr: releases the primitives and frees the condition, keeps a
       *         condition still in use, without reporting it */
      struct Deleter {
         /**
          * @brief Release and free a condition, keep it when its mutex or condition variable is still in use
          * @param condition the condition, never nullptr (std::unique_ptr does not call a deleter for nullptr)
          * @return nothing
          */
         void operator()(ThreadCondition *condition) const;
      };

      /// The owning pointer to a condition
      using Ptr = std::unique_ptr<ThreadCondition, Deleter>;

      ThreadCondition(const ThreadCondition &) = delete;
      ThreadCondition &operator=(const ThreadCondition &) = delete;
      ThreadCondition(ThreadCondition &&) = delete;
      ThreadCondition &operator=(ThreadCondition &&) = delete;

      static int create(Ptr *condition);
      static int destroy(Ptr *condition);

      int wait(long sec, long micro_sec);
      int trigger(bool broadcast);
      int clear();

   private:
      friend struct ThreadConditionTestAccess;   ///< module tests look at the counter and the mutex

      ThreadCondition() = default;
      ~ThreadCondition() = default;

      int release_primitives();
      static void unlock_mutex(void *mutex);

      pthread_mutex_t mutex_{};   ///< Guards the condition variable and both counters
      bool mutex_released_{false};   ///< The mutex is destroyed already, release_primitives() failed on the cond
      pthread_cond_t cond_{};     ///< What a waiting thread sleeps on

      // both counters are guarded by mutex_ since CS-3262 step 8i; before, the trigger count had a mutex of its own
      // and a clear could slip in between the check of a waiter and its wait
      unsigned long trigger_count_{0};     ///< Pending trigger() calls
      unsigned long broadcast_count_{0};   ///< Broadcasts so far; a change ends every wait that began before it
   };
}
