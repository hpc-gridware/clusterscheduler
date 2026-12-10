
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
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Module test of the commlib thread wrapper (CS-3262)
 *
 * Pins the behaviour of cl_thread.cc before step 8b of the commlib redesign replaces the thread list around it:
 *   - THREAD-01 cl_thread_setup() returns only after the new thread passed cl_thread_func_startup(), with the
 *     settings copied and made the thread's own;
 *   - THREAD-02 a wait for an event times out, a triggered event ends the wait, cl_thread_func_cleanup() marks
 *     the thread as exited;
 *   - THREAD-03 cl_thread_shutdown() cancels a thread at its next cl_thread_func_testcancel(), and both cleanup
 *     functions run;
 *   - THREAD-04 a condition counts triggers that arrive before the wait, and clearing drops them;
 *   - THREAD-05 the state letters and the rejected arguments;
 *   - THREAD-06 a wake-up without a trigger does not end a condition wait early;
 *   - THREAD-07 a broadcast ends the wait of every waiter;
 *   - THREAD-08 both trigger counters are guarded by the condition mutex (since step 8i).
 *
 * Every wait is bounded: a thread that misses its event ends after a few seconds and fails the check.
 */

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <pthread.h>

#include "comm/lists/cl_lists.h"

#include "ocs_module_test.h"

namespace {

   /** @brief How many threads THREAD-01 starts */
   constexpr int THREAD_COUNT = 10;

   /** @brief What a test thread reports back; handed to it as user data */
   struct ThreadReport {
      std::atomic<bool> started{false};                 ///< the thread body ran
      std::atomic<bool> own_config{false};              ///< cl_thread_get_thread_config() returned its settings
      std::atomic<bool> first_wait_done{false};         ///< the first, short wait has returned
      std::atomic<int> first_wait{CL_RETVAL_UNKNOWN};   ///< result of the first, short wait
      std::atomic<int> second_wait{CL_RETVAL_UNKNOWN};  ///< result of the second, long wait
      std::atomic<int> loops{0};                        ///< rounds of the cancel loop
      std::atomic<bool> user_cleanup{false};            ///< the user cleanup function ran
   };

   /**
    * @brief Wait until a flag is set, at most a few seconds
    * @param flag the flag
    * @return true if the flag was set in time
    */
   bool
   wait_for(const std::atomic<bool> &flag) {
      for (int i = 0; i < 500 && !flag; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      return flag;
   }

   /**
    * @brief The commlib's default cleanup handler with the signature pthread_cleanup_push() expects
    * @param config the settings of the ending thread
    * @return nothing
    */
   void
   default_cleanup(void *config) {
      cl_thread_default_cleanup_function(static_cast<cl_thread_settings_t *>(config));
   }

   /**
    * @brief Thread body of THREAD-01 and THREAD-02: wait 50 ms, then up to 5 s for an event, and end
    *
    * Written the way cl_thread.h prescribes: cleanup handler pushed, cl_thread_func_startup() first,
    * cl_thread_func_cleanup() last.
    *
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   event_thread_main(void *t_conf) {
      auto *config = static_cast<cl_thread_settings_t *>(t_conf);
      auto *report = static_cast<ThreadReport *>(config->thread_user_data);
      pthread_cleanup_push(default_cleanup, config);
         report->started = true;
         cl_thread_func_startup(config);
         report->own_config = cl_thread_get_thread_config() == config;
         report->first_wait = cl_thread_wait_for_event(config, 0, 50 * 1000);
         report->first_wait_done = true;
         report->second_wait = cl_thread_wait_for_event(config, 5, 0);
         cl_thread_func_cleanup(config);
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief The user cleanup function of THREAD-03
    * @param config the settings of the ending thread
    * @return nothing
    */
   void
   user_cleanup(cl_thread_settings_t *config) {
      static_cast<ThreadReport *>(config->thread_user_data)->user_cleanup = true;
   }

   /**
    * @brief Thread body of THREAD-03: test for a cancel every 10 ms, give up after about 5 s
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   cancel_thread_main(void *t_conf) {
      auto *config = static_cast<cl_thread_settings_t *>(t_conf);
      auto *report = static_cast<ThreadReport *>(config->thread_user_data);
      pthread_cleanup_push(default_cleanup, config);
         report->started = true;
         cl_thread_func_startup(config);
         while (report->loops < 500) {
            cl_thread_func_testcancel(config);
            ++report->loops;
            cl_thread_wait_for_event(config, 0, 10 * 1000);
         }
         cl_thread_func_cleanup(config);
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief THREAD-01: the startup handshake
    * @return nothing
    */
   void
   test_setup() {
      std::array<cl_thread_settings_t, THREAD_COUNT> threads{};
      std::array<ThreadReport, THREAD_COUNT> reports;
      bool all_ok = true;
      bool all_running = true;
      bool all_copied = true;
      for (int i = 0; i < THREAD_COUNT; ++i) {
         const std::string name = "thread_" + std::to_string(i);
         all_ok = all_ok && cl_thread_setup(&threads[i], nullptr, name.c_str(), i, event_thread_main, nullptr,
                                            &reports[i], CL_TT_USER1) == CL_RETVAL_OK;
         // the creator waits on the startup condition, so the thread cannot still be starting
         all_running = all_running && reports[i].started && threads[i].thread_state != CL_THREAD_STARTING;
         all_copied = all_copied && threads[i].thread_name == name && threads[i].thread_id == i &&
                      threads[i].thread_type == CL_TT_USER1 && threads[i].thread_log_list == nullptr &&
                      threads[i].thread_pointer != nullptr;
      }
      CHECK(1, "cl_thread_setup() succeeds for every thread", all_ok);
      CHECK(2, "every thread is past its startup when cl_thread_setup() returns", all_running);
      CHECK(3, "name, id, type and log list are stored in the settings", all_copied);
      CHECK(4, "the calling thread has no thread config of its own", cl_thread_get_thread_config() == nullptr);

      bool all_triggered = true;
      bool all_joined = true;
      bool all_own = true;
      bool all_exited = true;
      for (int i = 0; i < THREAD_COUNT; ++i) {
         wait_for(reports[i].first_wait_done);
         all_triggered = all_triggered && cl_thread_trigger_event(&threads[i]) == CL_RETVAL_OK;
         all_joined = all_joined && cl_thread_join(&threads[i]) == CL_RETVAL_OK;
         all_own = all_own && reports[i].own_config;
         all_exited = all_exited && threads[i].thread_state == CL_THREAD_EXIT;
      }
      CHECK(5, "every thread is triggered and joined", all_triggered && all_joined);
      CHECK(6, "inside the thread cl_thread_get_thread_config() returns the thread's settings", all_own);
      CHECK(7, "every thread ends in state CL_THREAD_EXIT", all_exited);

      bool all_clean = true;
      for (int i = 0; i < THREAD_COUNT; ++i) {
         all_clean = all_clean && cl_thread_cleanup(&threads[i]) == CL_RETVAL_OK && threads[i].thread_name.empty() &&
                     threads[i].thread_pointer == nullptr && threads[i].thread_event_condition == nullptr &&
                     threads[i].thread_startup_condition == nullptr;
      }
      CHECK(8, "cl_thread_cleanup() clears the name, frees pthread and conditions of every thread", all_clean);
   }

   /**
    * @brief THREAD-02: waiting for an event
    * @return nothing
    */
   void
   test_event() {
      cl_thread_settings_t thread;
      ThreadReport report;
      const auto start = std::chrono::steady_clock::now();
      cl_thread_setup(&thread, nullptr, "event thread", 1, event_thread_main, nullptr, &report, CL_TT_USER1);
      const bool first_done = wait_for(report.first_wait_done);
      CHECK(11, "a wait without a trigger ends with CL_RETVAL_CONDITION_WAIT_TIMEOUT",
            first_done && report.first_wait == CL_RETVAL_CONDITION_WAIT_TIMEOUT);
      cl_thread_trigger_event(&thread);
      cl_thread_join(&thread);
      const auto elapsed = std::chrono::steady_clock::now() - start;
      CHECK(12, "a triggered event ends the second wait with CL_RETVAL_OK well before its timeout",
            report.second_wait == CL_RETVAL_OK && elapsed < std::chrono::seconds(4));
      CHECK(13, "each wait counts as an event call", thread.thread_event_count == 2);
      CHECK(14, "the thread ends in state CL_THREAD_EXIT, shown as \"d\"",
            thread.thread_state == CL_THREAD_EXIT && strcmp(cl_thread_get_state(&thread), "d") == 0);
      cl_thread_cleanup(&thread);
   }

   /**
    * @brief THREAD-03: shutdown cancels the thread at its cancel test
    * @return nothing
    */
   void
   test_shutdown() {
      cl_thread_settings_t thread;
      ThreadReport report;
      CHECK(21, "the thread starts", cl_thread_setup(&thread, nullptr, "cancel thread", 1, cancel_thread_main,
                                                     user_cleanup, &report, CL_TT_USER1) == CL_RETVAL_OK);
      CHECK(22, "cl_thread_shutdown() succeeds", cl_thread_shutdown(&thread) == CL_RETVAL_OK);
      CHECK(23, "the thread can be joined", cl_thread_join(&thread) == CL_RETVAL_OK);
      CHECK(24, "the thread was cancelled before its loop ran out", report.loops < 500);
      CHECK(25, "the default cleanup function set state CL_THREAD_CANCELED, shown as \"c\"",
            thread.thread_state == CL_THREAD_CANCELED && strcmp(cl_thread_get_state(&thread), "c") == 0);
      CHECK(26, "the user cleanup function ran", report.user_cleanup);
      CHECK(27, "the settings of the cancelled thread are cleaned up",
            cl_thread_cleanup(&thread) == CL_RETVAL_OK);
      // settings without a pthread: neither cancelled nor joined (CS-3262; before, both dereferenced nullptr)
      CHECK(28, "settings without a pthread are not shut down or joined",
            cl_thread_shutdown(&thread) == CL_RETVAL_THREAD_NOT_FOUND &&
            cl_thread_join(&thread) == CL_RETVAL_THREAD_NOT_FOUND);
   }

   /**
    * @brief THREAD-04: triggers that arrive before the wait
    * @return nothing
    */
   void
   test_condition() {
      cl_thread_condition_t *condition = nullptr;
      CHECK(31, "a condition is created", cl_thread_create_thread_condition(&condition) == CL_RETVAL_OK &&
                                          condition != nullptr && condition->trigger_count == 0);
      cl_thread_trigger_thread_condition(condition, 0);
      cl_thread_trigger_thread_condition(condition, 1);
      CHECK(32, "two triggers before the wait are counted", condition->trigger_count == 2);
      CHECK(33, "each pending trigger ends one wait at once",
            cl_thread_wait_for_thread_condition(condition, 0, 1000) == CL_RETVAL_OK &&
            cl_thread_wait_for_thread_condition(condition, 0, 1000) == CL_RETVAL_OK && condition->trigger_count == 0);
      CHECK(34, "without a pending trigger the wait times out",
            cl_thread_wait_for_thread_condition(condition, 0, 1000) == CL_RETVAL_CONDITION_WAIT_TIMEOUT);
      cl_thread_trigger_thread_condition(condition, 0);
      CHECK(35, "clearing drops a pending trigger",
            cl_thread_clear_triggered_conditions(condition) == CL_RETVAL_OK && condition->trigger_count == 0 &&
            cl_thread_wait_for_thread_condition(condition, 0, 1000) == CL_RETVAL_CONDITION_WAIT_TIMEOUT);
      cl_thread_condition_t *kept = condition;
      CHECK(36, "creating into a set pointer is CL_RETVAL_PARAMS",
            cl_thread_create_thread_condition(&condition) == CL_RETVAL_PARAMS && condition == kept);
      CHECK(37, "the condition is deleted and the pointer set to nullptr",
            cl_thread_delete_thread_condition(&condition) == CL_RETVAL_OK && condition == nullptr);
      CHECK(38, "nullptr conditions are CL_RETVAL_PARAMS",
            cl_thread_delete_thread_condition(&condition) == CL_RETVAL_PARAMS &&
            cl_thread_wait_for_thread_condition(nullptr, 0, 1000) == CL_RETVAL_PARAMS &&
            cl_thread_trigger_thread_condition(nullptr, 0) == CL_RETVAL_PARAMS &&
            cl_thread_clear_triggered_conditions(nullptr) == CL_RETVAL_PARAMS);
   }

   /**
    * @brief THREAD-05: state letters and rejected arguments
    * @return nothing
    */
   void
   test_states_and_arguments() {
      CHECK(41, "the state letters are r, w, d, s, c, m and ? for anything else",
            strcmp(cl_thread_convert_state_id(CL_THREAD_RUNNING), "r") == 0 &&
            strcmp(cl_thread_convert_state_id(CL_THREAD_WAITING), "w") == 0 &&
            strcmp(cl_thread_convert_state_id(CL_THREAD_EXIT), "d") == 0 &&
            strcmp(cl_thread_convert_state_id(CL_THREAD_STARTING), "s") == 0 &&
            strcmp(cl_thread_convert_state_id(CL_THREAD_CANCELED), "c") == 0 &&
            strcmp(cl_thread_convert_state_id(CL_THREAD_CREATOR), "m") == 0 &&
            strcmp(cl_thread_convert_state_id(0), "?") == 0);
      CHECK(42, "the state of nullptr settings is a message, not a letter",
            strcmp(cl_thread_get_state(nullptr), "got no thread config") == 0);
      cl_thread_settings_t thread;
      CHECK(43, "setup without settings or name is CL_RETVAL_PARAMS",
            cl_thread_setup(nullptr, nullptr, "x", 1, event_thread_main, nullptr, nullptr, CL_TT_USER1) ==
            CL_RETVAL_PARAMS &&
            cl_thread_setup(&thread, nullptr, nullptr, 1, event_thread_main, nullptr, nullptr, CL_TT_USER1) ==
            CL_RETVAL_PARAMS);
      CHECK(44, "the thread functions reject nullptr settings",
            cl_thread_join(nullptr) == CL_RETVAL_PARAMS && cl_thread_cleanup(nullptr) == CL_RETVAL_PARAMS &&
            cl_thread_shutdown(nullptr) == CL_RETVAL_PARAMS && cl_thread_trigger_event(nullptr) == CL_RETVAL_PARAMS &&
            cl_thread_clear_events(nullptr) == CL_RETVAL_PARAMS &&
            cl_thread_wait_for_event(nullptr, 0, 1000) == CL_RETVAL_PARAMS &&
            cl_thread_func_startup(nullptr) == CL_RETVAL_PARAMS &&
            cl_thread_func_cleanup(nullptr) == CL_RETVAL_PARAMS &&
            cl_thread_func_testcancel(nullptr) == CL_RETVAL_THREAD_CANCELSTATE_ERROR);
   }

   /**
    * @brief Wake every waiter of a condition without a trigger, as a spurious wake-up would
    * @param condition the condition
    * @return nothing
    */
   void
   fake_wakeup(cl_thread_condition_t *condition) {
      pthread_mutex_lock(&condition->thread_mutex_lock);
      pthread_cond_broadcast(&condition->thread_cond_var);
      pthread_mutex_unlock(&condition->thread_mutex_lock);
   }

   /** @brief The result of a wait in another thread, and how long it took */
   struct WaitResult {
      std::atomic<bool> about_to_wait{false};         ///< the thread is about to call the wait
      std::atomic<bool> done{false};                  ///< the wait returned
      std::atomic<int> result{CL_RETVAL_UNKNOWN};     ///< what it returned
      std::atomic<long> millis{0};                    ///< how long it waited
   };

   /**
    * @brief Wait on a condition in the calling thread and record the result
    * @param condition the condition
    * @param sec seconds to wait at most
    * @param micro_sec microseconds to add
    * @param wait receives the result
    * @return nothing
    */
   void
   wait_and_record(cl_thread_condition_t *condition, const long sec, const long micro_sec, WaitResult &wait) {
      const auto start = std::chrono::steady_clock::now();
      wait.about_to_wait = true;
      wait.result = cl_thread_wait_for_thread_condition(condition, sec, micro_sec);
      wait.millis = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - start).count());
      wait.done = true;
   }

   /**
    * @brief THREAD-06: a wake-up without a trigger does not end the wait
    * @return nothing
    */
   void
   test_spurious_wakeup() {
      cl_thread_condition_t *condition = nullptr;
      cl_thread_create_thread_condition(&condition);

      WaitResult long_wait;
      std::thread waiter([condition, &long_wait] { wait_and_record(condition, 3, 0, long_wait); });
      wait_for(long_wait.about_to_wait);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      fake_wakeup(condition);
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      CHECK(51, "a wake-up without a trigger does not end a wait of 3 s", !long_wait.done);
      cl_thread_trigger_thread_condition(condition, 0);
      waiter.join();
      CHECK(52, "the trigger that follows ends the wait with CL_RETVAL_OK",
            long_wait.result == CL_RETVAL_OK && long_wait.millis < 2500 && condition->trigger_count == 0);

      WaitResult short_wait;
      std::thread short_waiter([condition, &short_wait] { wait_and_record(condition, 0, 500 * 1000, short_wait); });
      wait_for(short_wait.about_to_wait);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      fake_wakeup(condition);
      short_waiter.join();
      CHECK(53, "after a wake-up without a trigger the wait times out at its original end, not earlier",
            short_wait.result == CL_RETVAL_CONDITION_WAIT_TIMEOUT && short_wait.millis >= 450);
      cl_thread_delete_thread_condition(&condition);
   }

   /**
    * @brief THREAD-07: a broadcast ends every wait
    * @return nothing
    */
   void
   test_broadcast() {
      cl_thread_condition_t *condition = nullptr;
      cl_thread_create_thread_condition(&condition);
      std::array<WaitResult, 3> waits;
      std::vector<std::thread> waiters;
      for (WaitResult &wait : waits) {
         waiters.emplace_back([condition, &wait] { wait_and_record(condition, 5, 0, wait); });
      }
      for (WaitResult &wait : waits) {
         wait_for(wait.about_to_wait);
      }
      // a waiter that reaches the wait only after the broadcast would sleep its full 5 s: give them ample time
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      CHECK(61, "the broadcast trigger succeeds", cl_thread_trigger_thread_condition(condition, 1) == CL_RETVAL_OK);
      for (std::thread &waiter : waiters) {
         waiter.join();
      }
      bool all_woken = true;
      for (const WaitResult &wait : waits) {
         all_woken = all_woken && wait.result == CL_RETVAL_OK && wait.millis < 4000;
      }
      CHECK(62, "one broadcast ends all three waits with CL_RETVAL_OK", all_woken);
      CHECK(63, "the broadcast's trigger is used up, a later wait times out",
            condition->trigger_count == 0 &&
            cl_thread_wait_for_thread_condition(condition, 0, 1000) == CL_RETVAL_CONDITION_WAIT_TIMEOUT);
      cl_thread_delete_thread_condition(&condition);
   }

   /**
    * @brief THREAD-08: the trigger counters are guarded by the condition mutex
    *
    * Before step 8i clearing took a mutex of its own, so it could run between the check of a waiter and its wait.
    *
    * @return nothing
    */
   void
   test_counter_mutex() {
      cl_thread_condition_t *condition = nullptr;
      cl_thread_create_thread_condition(&condition);
      cl_thread_trigger_thread_condition(condition, 0);

      std::atomic<bool> cleared{false};
      pthread_mutex_lock(&condition->thread_mutex_lock);
      std::thread clearer([condition, &cleared] {
         cl_thread_clear_triggered_conditions(condition);
         cleared = true;
      });
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      const bool cleared_while_held = cleared;
      const unsigned long count_while_held = condition->trigger_count;
      pthread_mutex_unlock(&condition->thread_mutex_lock);
      clearer.join();
      CHECK(71, "clearing waits for the condition mutex", !cleared_while_held && count_while_held == 1);
      CHECK(72, "and then drops the pending trigger", cleared && condition->trigger_count == 0);

      // many triggers and clears against one waiter: every wait ends, nothing deadlocks
      std::atomic<bool> stop{false};
      std::atomic<int> waits_triggered{0};
      // the waiter ends only after a wait that a trigger ended: the trigger thread may be done before the waiter
      // waits at all, or while the waiter is between a timed out wait and the next one; the trigger after stop is
      // still pending then, so the wait after stop ends at once
      std::thread waiter([condition, &stop, &waits_triggered] {
         while (!stop || waits_triggered == 0) {
            if (cl_thread_wait_for_thread_condition(condition, 0, 20000) == CL_RETVAL_OK) {
               ++waits_triggered;
            }
         }
      });
      std::thread trigger([condition, &stop] {
         for (int i = 0; i < 2000; ++i) {
            cl_thread_trigger_thread_condition(condition, i % 10 == 0 ? 1 : 0);
            if (i % 3 == 0) {
               cl_thread_clear_triggered_conditions(condition);
            }
         }
         stop = true;
         cl_thread_trigger_thread_condition(condition, 1);
      });
      trigger.join();
      waiter.join();
      cl_thread_clear_triggered_conditions(condition);
      std::thread late_trigger([condition] {
         std::this_thread::sleep_for(std::chrono::milliseconds(100));
         cl_thread_trigger_thread_condition(condition, 0);
      });
      const int late_wait = cl_thread_wait_for_thread_condition(condition, 2, 0);
      late_trigger.join();
      CHECK(73, "triggers from another thread end waits, and a trigger after them ends a wait without timing out",
            waits_triggered > 0 && late_wait == CL_RETVAL_OK);
      cl_thread_delete_thread_condition(&condition);
   }

} // namespace

/** @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"THREAD-01", "thread startup handshake (CS-3262)",
       "cl_thread_setup() starts the thread and returns only after it called cl_thread_func_startup(); the settings "
       "hold a copy of the name and become the thread's own thread config",
       {"start ten threads", "trigger and join each", "clean up each"},
       "every thread is past its startup when setup returns, sees its own settings, ends in CL_THREAD_EXIT and is "
       "cleaned up",
       {}, {1, 2, 3, 4, 5, 6, 7, 8}, test_setup},
      {"THREAD-02", "waiting for a thread event (CS-3262)",
       "cl_thread_wait_for_event() times out without a trigger, returns at once on cl_thread_trigger_event(), and "
       "counts each call",
       {"start a thread that waits 50 ms, then up to 5 s", "trigger it after the first wait", "join it"},
       "the first wait times out, the second ends with CL_RETVAL_OK in less than 4 s, two event calls, state \"d\"",
       {}, {11, 12, 13, 14}, test_event},
      {"THREAD-03", "thread shutdown (CS-3262)",
       "cl_thread_shutdown() cancels a thread at its next cl_thread_func_testcancel(); the default and the user "
       "cleanup function run",
       {"start a thread that tests for a cancel every 10 ms, for at most about 5 s", "shut it down and join it",
        "shut down and join the cleaned up settings"},
       "the thread ends early in state CL_THREAD_CANCELED and its user cleanup function ran; settings without a "
       "pthread are refused with CL_RETVAL_THREAD_NOT_FOUND",
       {}, {21, 22, 23, 24, 25, 26, 27, 28}, test_shutdown},
      {"THREAD-04", "thread condition trigger count (CS-3262)",
       "a trigger that arrives before the wait is counted and ends a later wait at once; clearing drops pending "
       "triggers",
       {"trigger a condition twice, then wait three times", "trigger, clear and wait",
        "create into a set pointer, delete, pass nullptr"},
       "two waits return CL_RETVAL_OK, the third and the one after clearing time out, nullptr is CL_RETVAL_PARAMS",
       {}, {31, 32, 33, 34, 35, 36, 37, 38}, test_condition},
      {"THREAD-05", "thread state letters and arguments (CS-3262)",
       "cl_thread_convert_state_id() gives the letters qping -info shows, and the thread functions reject nullptr",
       {"convert every state", "call the functions with nullptr"},
       "the letters are exact, nullptr is CL_RETVAL_PARAMS (CL_RETVAL_THREAD_CANCELSTATE_ERROR for the cancel test)",
       {}, {41, 42, 43, 44}, test_states_and_arguments},
      {"THREAD-06", "thread condition and spurious wake-ups (CS-3262)",
       "cl_thread_wait_for_thread_condition() ends only for a trigger, a broadcast or its timeout; a wake-up without "
       "a trigger waits again for the rest of the time (before the fix it was reported as a trigger)",
       {"let a thread wait 3 s, wake it without a trigger, then trigger it",
        "let a thread wait 500 ms and wake it without a trigger after 100 ms"},
       "the first wait ends only with the trigger, CL_RETVAL_OK; the second times out after 450 ms or more",
       {}, {51, 52, 53}, test_spurious_wakeup},
      {"THREAD-07", "thread condition broadcast (CS-3262)",
       "a broadcast trigger ends the wait of every waiter, and its one trigger is used up",
       {"let three threads wait 5 s", "trigger the condition with a broadcast", "wait once more without a trigger"},
       "all three waits end with CL_RETVAL_OK in less than 4 s, the later wait times out",
       {}, {61, 62, 63}, test_broadcast},
      {"THREAD-08", "thread condition counters under one mutex (CS-3262)",
       "cl_thread_clear_triggered_conditions() and the trigger take the condition mutex that a waiter holds from "
       "its check of the counters to its wait",
       {"hold the condition mutex while another thread clears", "trigger and clear against a waiting thread"},
       "the clear waits for the mutex and then drops the trigger; every wait ends",
       {}, {71, 72, 73}, test_counter_mutex},
   });
}
