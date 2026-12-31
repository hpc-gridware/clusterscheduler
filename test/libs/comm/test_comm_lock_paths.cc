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

/*
 * Module test of lock paths of the commlib (CS-3341):
 *   - a thread cancelled while it waits in ocs::comm::ThreadCondition::wait() leaves the mutex of
 *     the condition free; before the fix it stayed locked by the dead thread.
 *
 * Each scenario runs the critical call in a thread of its own and waits for it with a deadline, so
 * that a hang is reported as a failure instead of hanging the test.
 */

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include <pthread.h>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/lists/ocs_Errors.h"

#include "ocs_module_test.h"
#include "uti/ocs_strerror.h"
#include "ocs_test_number.h"

namespace ocs::comm {
   /** @brief Module test access to the internals of a ThreadCondition: its mutex */
   struct ThreadConditionTestAccess {
      /**
       * @brief The mutex of a condition
       * @param condition the condition
       * @return the mutex
       */
      static pthread_mutex_t *
      mutex(ThreadCondition &condition) {
         return &condition.mutex_;
      }
   };
}

namespace {
   using ocs::comm::ThreadCondition;
   using ConditionAccess = ocs::comm::ThreadConditionTestAccess;

   /** @brief Wait until a flag is set or a deadline passes
    * @param flag the flag
    * @param timeout_ms the deadline in milliseconds
    * @return true if the flag was set in time
    */
   bool
   wait_for(const std::atomic<bool> &flag, const int timeout_ms) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
      while (!flag.load()) {
         if (std::chrono::steady_clock::now() > deadline) {
            return false;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      return true;
   }

   // CLOCK-01 (setup failure of the application error list, checks 1 to 6) went with that list, which is an
   // ocs::comm::ApplicationErrorList without a second raw list since CS-3262 step 8e

   // CLOCK-02 (logging while the log list is cleaned up, checks 11 to 13) went with the log list, the commlib
   // writes into the debug trace of libuti since CS-3534

   // ---------------------------------------------------------------------------------------------
   // CANCEL: a thread cancelled in a condition wait

   /** @brief State shared with the thread that waits on the condition */
   struct ConditionWait {
      ThreadCondition::Ptr condition;            ///< the condition
      long sec{0};                               ///< wait time, 0 for a wait without a timeout
      std::atomic<bool> entered{false};          ///< set right before the wait
   };

   /** @brief Thread body: wait on the condition, with cancellation enabled as in an application thread
    * @param arg the ConditionWait
    * @return nullptr; a cancelled thread returns PTHREAD_CANCELED
    */
   void *
   wait_on_condition(void *arg) {
      auto *wait = static_cast<ConditionWait *>(arg);
      pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
      pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, nullptr);
      wait->entered.store(true);
      wait->condition->wait(wait->sec, 0);
      return nullptr;
   }

   /** @brief Cancel a thread waiting on a condition and look at the condition's mutex afterwards
    * @param sec wait time of the thread, 0 for a wait without a timeout
    * @param first_check id of the first of the three CHECKs
    * @param label how the wait is named in the CHECK labels
    */
   void
   cancel_waiting_thread(const long sec, const int first_check, const char *label) {
      ConditionWait wait;
      wait.sec = sec;
      char text[256];

      bool ok = ThreadCondition::create(&wait.condition) == CL_RETVAL_OK;
      pthread_t thread;
      ok = ok && pthread_create(&thread, nullptr, wait_on_condition, &wait) == 0;
      ok = ok && wait_for(wait.entered, 5000);
      void *result = nullptr;
      if (ok) {
         // give the thread the time to block in the wait
         std::this_thread::sleep_for(std::chrono::milliseconds(200));
         ok = pthread_cancel(thread) == 0 && pthread_join(thread, &result) == 0;
      }
      snprintf(text, sizeof(text), "CANCEL: the thread in the %s is cancelled", label);
      CHECK(first_check, text, ok && result == PTHREAD_CANCELED);

      int trylock = -1;
      if (ok) {
         trylock = pthread_mutex_trylock(ConditionAccess::mutex(*wait.condition));
         if (trylock == 0) {
            pthread_mutex_unlock(ConditionAccess::mutex(*wait.condition));
         }
      }
      snprintf(text, sizeof(text), "CANCEL: the mutex of the condition is free after the %s", label);
      CHECK(first_check + 1, text, trylock == 0);
      if (trylock != 0) {
         printf("      pthread_mutex_trylock() returned %d (%s)\n", trylock, ocs_strerror(trylock));
      }

      // a further waiter is woken by a trigger, which needs the mutex
      bool woken = false;
      if (trylock == 0) {
         woken = wait.condition->trigger(false) == CL_RETVAL_OK && wait.condition->wait(1, 0) == CL_RETVAL_OK &&
                 ThreadCondition::destroy(&wait.condition) == CL_RETVAL_OK;
      }
      snprintf(text, sizeof(text), "CANCEL: the condition works and is freed after the %s", label);
      CHECK(first_check + 2, text, woken);
   }

   /**
    * @brief Cancelling a thread in a condition wait leaves the mutex of the condition free
    * @return nothing; CHECK records the results
    */
   void
   test_cancel_in_condition_wait() {
      printf("\n--- CANCEL: thread cancelled in a condition wait ---\n");
      cancel_waiting_thread(0, 21, "wait without a timeout");
      cancel_waiting_thread(30, 24, "timed wait");
   }

} // namespace

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   const int ret = ocs::module_test::run(argc, argv, {
      {"CLOCK-03", "thread cancelled in a condition wait (CS-3341)",
       "a thread cancelled in ocs::comm::ThreadCondition::wait() leaves the mutex of the condition free",
       {"let a thread with deferred cancellation wait on a condition, without and with a timeout",
        "cancel and join it", "try the mutex of the condition, trigger, wait and free the condition"},
       "the mutex is free and the condition can be used and freed",
       {}, {21, 22, 23, 24, 25, 26}, test_cancel_in_condition_wait},
   });
   return ret;
}
