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
 * Module test of three lock paths of the commlib (CS-3341):
 *   - cl_application_error_list_setup() returns, and leaves no list behind, when the setup of its
 *     second list fails; before the fix it locked the first list a second time and hung;
 *   - application threads logging and flushing while the log list is cleaned up never use the freed
 *     list; before the fix cl_log_list_flush() read the global log list without its mutex;
 *   - a thread cancelled while it waits in cl_thread_wait_for_thread_condition() leaves the mutex of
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

#include "comm/cl_application_error_list.h"
#include "comm/cl_commlib.h"
#include "comm/lists/cl_lists.h"
#include "comm/lists/cl_raw_list_lock.h"

#include "ocs_module_test.h"

namespace {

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

   // ---------------------------------------------------------------------------------------------
   // ELIST: setup failure of the application error list

   /** @brief Fault hook that fails the setup of the "already logged data" list
    * @param list_name name of the list that is being created
    * @return true for the second list of the application error list
    */
   bool
   fail_logged_data_list(const char *list_name) {
      return list_name != nullptr && strcmp(list_name, "already logged data") == 0;
   }

   /** @brief Fault hook that fails the setup of every list
    * @param list_name name of the list that is being created
    * @return always true
    */
   bool
   fail_every_list([[maybe_unused]] const char *list_name) {
      return true;
   }

   /** @brief State shared with the thread that runs cl_application_error_list_setup() */
   struct ErrorListSetup {
      cl_raw_list_t *list{nullptr};  ///< the list the setup creates
      int ret{CL_RETVAL_OK};         ///< what the setup returned
      std::atomic<bool> done{false}; ///< set when the setup returned
   };

   /** @brief Thread body: run cl_application_error_list_setup()
    * @param arg the ErrorListSetup
    * @return nullptr
    */
   void *
   run_error_list_setup(void *arg) {
      auto *setup = static_cast<ErrorListSetup *>(arg);
      setup->ret = cl_application_error_list_setup(&setup->list, "test error list");
      setup->done.store(true);
      return nullptr;
   }

   /**
    * @brief A failing setup of the second list returns an error and leaves no list behind
    * @return nothing; CHECK records the results
    */
   void
   test_error_list_setup_failure() {
      printf("\n--- ELIST: setup of the application error list fails ---\n");

      // the setup runs in a thread of its own: before the fix it hangs in a self-deadlock
      ocs_cl_raw_list_set_setup_fault(fail_logged_data_list);
      auto *setup = new ErrorListSetup;
      pthread_t thread;
      const bool started = pthread_create(&thread, nullptr, run_error_list_setup, setup) == 0;
      const bool returned = started && wait_for(setup->done, 5000);
      ocs_cl_raw_list_set_setup_fault(nullptr);
      CHECK(1, "ELIST: the setup returns although the second list cannot be created", returned);
      if (!returned) {
         // the thread hangs on the list mutex for good, leave it and its state alone
         printf("      the setup did not return within 5 seconds - self-deadlock\n");
         CHECK(2, "ELIST: the setup reports the failure", false);
         CHECK(3, "ELIST: the setup leaves no list behind", false);
      } else {
         pthread_join(thread, nullptr);
         CHECK(2, "ELIST: the setup reports the failure", setup->ret == CL_RETVAL_MALLOC);
         CHECK(3, "ELIST: the setup leaves no list behind", setup->list == nullptr);
         delete setup;
      }

      // the first list failing as well
      ocs_cl_raw_list_set_setup_fault(fail_every_list);
      cl_raw_list_t *list = nullptr;
      int ret = cl_application_error_list_setup(&list, "test error list");
      ocs_cl_raw_list_set_setup_fault(nullptr);
      CHECK(4, "ELIST: a failing first list is reported, no list is left",
            ret == CL_RETVAL_MALLOC && list == nullptr);

      // and without a fault: both lists are created and freed again
      ret = cl_application_error_list_setup(&list, "test error list");
      const bool created = ret == CL_RETVAL_OK && list != nullptr && list->list_data != nullptr;
      CHECK(5, "ELIST: without a fault the list and its logged data list are created", created);
      if (created) {
         CHECK(6, "ELIST: the list is freed again",
               cl_application_error_list_cleanup(&list) == CL_RETVAL_OK && list == nullptr);
      } else {
         CHECK(6, "ELIST: the list is freed again", false);
      }
   }

   // ---------------------------------------------------------------------------------------------
   // LOGLIST: logging and flushing while the log list is cleaned up

   std::atomic<bool> log_list_live{false};   ///< false from the end of a cleanup to the next setup
   std::atomic<bool> loggers_stop{false};    ///< ends the logging threads
   std::atomic<long> flushes_on_freed{0};    ///< flush function calls on a list already freed
   std::atomic<long> flushes{0};             ///< flush function calls

   /** @brief Flush function of the test log list
    *
    * Takes its time before it touches the list, as a flush function writing to a file does. A call
    * that finds the list freed when it starts, or freed while it waited, is counted; it then returns
    * without touching the list.
    *
    * @param list_p the log list
    * @return #CL_RETVAL_OK, or the lock error if the list cannot be locked
    */
   int
   slow_flush(cl_raw_list_t *list_p) {
      flushes++;
      if (!log_list_live.load()) {
         flushes_on_freed++;
         return CL_RETVAL_OK;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(200));
      if (!log_list_live.load()) {
         flushes_on_freed++;
         return CL_RETVAL_OK;
      }
      cl::RawListLock list_lock(list_p);
      if (!list_lock.ok()) {
         return list_lock.error();
      }
      while (cl_log_list_get_first_elem(list_p) != nullptr) {
         cl_log_list_del_log(list_p);
      }
      return CL_RETVAL_OK;
   }

   /** @brief Thread body: log below the log level and flush, until told to stop
    *
    * The thread is no commlib thread, so the commlib takes the global log list for it. Every 16th round it
    * flushes and then pauses, so that the setup and cleanup get the global log list mutex in between.
    *
    * @param arg unused
    * @return nullptr
    */
   void *
   log_and_flush([[maybe_unused]] void *arg) {
      for (unsigned round = 1; !loggers_stop.load(); round++) {
         cl_log_list_log_int(CL_LOG_DEBUG, __LINE__, __func__, __FILE__, "test message", 1);
         cl_log_list_log_ssi(CL_LOG_DEBUG, __LINE__, __func__, __FILE__, "test message", "a", "b", 2);
         if (round % 16 == 0) {
            cl_log_list_flush();
            std::this_thread::sleep_for(std::chrono::microseconds(500));
         }
      }
      return nullptr;
   }

   /**
    * @brief Application threads never use a log list that was cleaned up
    * @return nothing; CHECK records the results
    */
   void
   test_log_list_cleanup_race() {
      printf("\n--- LOGLIST: logging while the log list is cleaned up ---\n");
      unsetenv("SGE_COMMLIB_DEBUG");

      int seconds = 3;
      if (const char *env = getenv("OCS_TEST_LOG_LIST_SECONDS"); env != nullptr && atoi(env) > 0) {
         seconds = atoi(env);
      }

      int n_loggers = 8;
      if (const char *env = getenv("OCS_TEST_LOG_LIST_THREADS"); env != nullptr && atoi(env) > 0) {
         n_loggers = atoi(env);
      }
      std::vector<pthread_t> loggers;
      loggers_stop.store(false);
      bool started = true;
      for (int i = 0; i < n_loggers; i++) {
         pthread_t thread;
         if (pthread_create(&thread, nullptr, log_and_flush, nullptr) != 0) {
            started = false;
            break;
         }
         loggers.push_back(thread);
      }

      long cycles = 0;
      bool setup_ok = true;
      bool config_set = true;
      bool config_cleared = true;
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
      while (started && setup_ok && std::chrono::steady_clock::now() < end) {
         cl_raw_list_t *log_list = nullptr;
         // live before the setup publishes the list, dead only after the cleanup returned
         log_list_live.store(true);
         if (cl_log_list_setup(&log_list, "test", 0, CL_LOG_FLUSHED, slow_flush) != CL_RETVAL_OK) {
            setup_ok = false;
            break;
         }
         // the setup makes its creator settings this thread's thread config
         const cl_thread_settings_t *creator = cl_thread_get_thread_config();
         config_set = config_set && creator != nullptr && creator->thread_log_list == log_list;
         std::this_thread::sleep_for(std::chrono::microseconds(500));
         cl_log_list_cleanup(&log_list);
         log_list_live.store(false);
         // the cleanup freed the creator settings, the entry must not point to them any more
         config_cleared = config_cleared && cl_thread_get_thread_config() == nullptr;
         cycles++;
         std::this_thread::sleep_for(std::chrono::microseconds(300));
      }

      loggers_stop.store(true);
      for (const pthread_t &thread : loggers) {
         pthread_join(thread, nullptr);
      }

      printf("      %ld setup/cleanup cycles, %ld flushes, %ld on a freed list\n", cycles, flushes.load(),
             flushes_on_freed.load());
      CHECK(11, "LOGLIST: the logging threads and at least 20 setup/cleanup cycles ran",
            started && setup_ok && cycles >= 20 && flushes.load() > 0);
      CHECK(12, "LOGLIST: no flush ran on a log list that was cleaned up", flushes_on_freed.load() == 0);
      CHECK(13, "LOGLIST: the cleanup clears the thread config entry the setup made",
            cycles > 0 && config_set && config_cleared);
   }

   // ---------------------------------------------------------------------------------------------
   // CANCEL: a thread cancelled in a condition wait

   /** @brief State shared with the thread that waits on the condition */
   struct ConditionWait {
      cl_thread_condition_t *condition{nullptr}; ///< the condition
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
      cl_thread_wait_for_thread_condition(wait->condition, wait->sec, 0);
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

      bool ok = cl_thread_create_thread_condition(&wait.condition) == CL_RETVAL_OK;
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
         trylock = pthread_mutex_trylock(wait.condition->thread_mutex_lock);
         if (trylock == 0) {
            pthread_mutex_unlock(wait.condition->thread_mutex_lock);
         }
      }
      snprintf(text, sizeof(text), "CANCEL: the mutex of the condition is free after the %s", label);
      CHECK(first_check + 1, text, trylock == 0);
      if (trylock != 0) {
         printf("      pthread_mutex_trylock() returned %d (%s)\n", trylock, strerror(trylock));
      }

      // a further waiter is woken by a trigger, which needs the mutex
      bool woken = false;
      if (trylock == 0) {
         woken = cl_thread_trigger_thread_condition(wait.condition, 0) == CL_RETVAL_OK &&
                 cl_thread_wait_for_thread_condition(wait.condition, 1, 0) == CL_RETVAL_OK &&
                 cl_thread_delete_thread_condition(&wait.condition) == CL_RETVAL_OK;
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
      {"CLOCK-01", "setup failure of the application error list (CS-3341)",
       "cl_application_error_list_setup() returns an error and leaves no list behind when one of its "
       "two lists cannot be created",
       {"make the setup of the second list fail through the fault hook of cl_raw_list_setup()",
        "make the setup of every list fail", "set up and clean up without a fault"},
       "the setup returns CL_RETVAL_MALLOC within 5 seconds and leaves nullptr; without a fault both lists "
       "are created and freed",
       {}, {1, 2, 3, 4, 5, 6}, test_error_list_setup_failure},
      {"CLOCK-02", "logging while the log list is cleaned up (CS-3341)",
       "application threads that log and flush never reach a log list that cl_log_list_cleanup() freed",
       {"start 8 threads (OCS_TEST_LOG_LIST_THREADS) that log below the log level and flush the global log "
        "list",
        "set up and clean up the log list in a loop for 3 seconds (OCS_TEST_LOG_LIST_SECONDS)",
        "the flush function waits before it touches the list and counts calls on a freed list",
        "read the thread config of the setting up thread after every setup and every cleanup"},
       "at least 20 cycles ran, no flush function call finds its list freed and after every cleanup the "
       "creating thread has no thread config left",
       {}, {11, 12, 13}, test_log_list_cleanup_race},
      {"CLOCK-03", "thread cancelled in a condition wait (CS-3341)",
       "a thread cancelled in cl_thread_wait_for_thread_condition() leaves the mutex of the condition free",
       {"let a thread with deferred cancellation wait on a condition, without and with a timeout",
        "cancel and join it", "try the mutex of the condition, trigger, wait and free the condition"},
       "the mutex is free and the condition can be used and freed",
       {}, {21, 22, 23, 24, 25, 26}, test_cancel_in_condition_wait},
   });
   return ret;
}
