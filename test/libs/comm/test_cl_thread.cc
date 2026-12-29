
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
 * CS-3760 step 1 pins what the conversion of the thread layer into classes must keep:
 *   - THREAD-09 creator settings (no start routine) and the main thread registration of the interactive job support;
 *   - THREAD-10 cl_thread_set_thread_config() and cl_thread_func_startup() disable cancellation, and a cancel sent
 *     during cl_thread_wait_for_event() takes effect only at the next cl_thread_func_testcancel();
 *   - THREAD-11 the order of the cleanup handlers on a cancel;
 *   - THREAD-12 cl_thread_join() triggers the event itself;
 *   - THREAD-13 the component thread name and id of a commlib thread and of an application thread;
 *   - THREAD-14 the OS thread name (Linux);
 *   - THREAD-15 used settings set up again without cl_thread_cleanup();
 *   - THREAD-16 the thread config is gone after cl_com_cleanup_commlib() deleted its key;
 *   - THREAD-17 the commlib threads block all signals (Linux, read from /proc/self/task/<tid>/status).
 * The pins call the cl_thread_* functions; where one reads a field of the settings directly, a comment says so,
 * because the fields become private in the lifecycle step of CS-3760.
 *
 * Every wait is bounded: a thread that misses its event ends after a few seconds and fails the check.
 */

#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <dirent.h>
#include <pthread.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif

#include "comm/cl_commlib.h"
#include "comm/lists/cl_lists.h"
#include "uti/sge_component.h"

#include "ocs_module_test.h"

using ocs::comm::ThreadState;
using ocs::comm::ThreadType;

namespace ocs::comm {
   /** @brief Module test access to the internals of a ThreadCondition: its trigger counter and its primitives */
   struct ThreadConditionTestAccess {
      /**
       * @brief The pending triggers of a condition, read without its mutex
       * @param condition the condition
       * @return the trigger counter
       */
      static unsigned long
      trigger_count(const ThreadCondition &condition) {
         return condition.trigger_count_;
      }

      /**
       * @brief The mutex of a condition
       * @param condition the condition
       * @return the mutex
       */
      static pthread_mutex_t *
      mutex(ThreadCondition &condition) {
         return &condition.mutex_;
      }

      /**
       * @brief The condition variable of a condition
       * @param condition the condition
       * @return the condition variable
       */
      static pthread_cond_t *
      cond(ThreadCondition &condition) {
         return &condition.cond_;
      }
   };
}

namespace {
   using ocs::comm::ThreadCondition;
   using ConditionAccess = ocs::comm::ThreadConditionTestAccess;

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
      cl_thread_default_cleanup_function(static_cast<ocs::comm::Thread *>(config));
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
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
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
   user_cleanup(ocs::comm::Thread *config) {
      static_cast<ThreadReport *>(config->thread_user_data)->user_cleanup = true;
   }

   /**
    * @brief Thread body of THREAD-03: test for a cancel every 10 ms, give up after about 5 s
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   cancel_thread_main(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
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
      std::array<ocs::comm::Thread, THREAD_COUNT> threads{};
      std::array<ThreadReport, THREAD_COUNT> reports;
      bool all_ok = true;
      bool all_running = true;
      bool all_copied = true;
      for (int i = 0; i < THREAD_COUNT; ++i) {
         const std::string name = "thread_" + std::to_string(i);
         all_ok = all_ok && cl_thread_setup(&threads[i], name.c_str(), i, event_thread_main, nullptr,
                                            &reports[i], ThreadType::USER1) == CL_RETVAL_OK;
         // the creator waits on the startup condition, so the thread cannot still be starting
         all_running = all_running && reports[i].started && threads[i].thread_state != ThreadState::STARTING;
         all_copied = all_copied && threads[i].thread_name == name && threads[i].thread_id == i &&
                      threads[i].thread_type == ThreadType::USER1 &&
                      threads[i].thread_pointer != nullptr;
      }
      CHECK(1, "cl_thread_setup() succeeds for every thread", all_ok);
      CHECK(2, "every thread is past its startup when cl_thread_setup() returns", all_running);
      CHECK(3, "name, id and type are stored in the settings", all_copied);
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
         all_exited = all_exited && threads[i].thread_state == ThreadState::EXIT;
      }
      CHECK(5, "every thread is triggered and joined", all_triggered && all_joined);
      CHECK(6, "inside the thread cl_thread_get_thread_config() returns the thread's settings", all_own);
      CHECK(7, "every thread ends in state ThreadState::EXIT", all_exited);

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
      ocs::comm::Thread thread;
      ThreadReport report;
      const auto start = std::chrono::steady_clock::now();
      cl_thread_setup(&thread, "event thread", 1, event_thread_main, nullptr, &report, ThreadType::USER1);
      const bool first_done = wait_for(report.first_wait_done);
      CHECK(11, "a wait without a trigger ends with CL_RETVAL_CONDITION_WAIT_TIMEOUT",
            first_done && report.first_wait == CL_RETVAL_CONDITION_WAIT_TIMEOUT);
      cl_thread_trigger_event(&thread);
      cl_thread_join(&thread);
      const auto elapsed = std::chrono::steady_clock::now() - start;
      CHECK(12, "a triggered event ends the second wait with CL_RETVAL_OK well before its timeout",
            report.second_wait == CL_RETVAL_OK && elapsed < std::chrono::seconds(4));
      CHECK(13, "each wait counts as an event call", thread.thread_event_count == 2);
      CHECK(14, "the thread ends in state ThreadState::EXIT, shown as \"d\"",
            thread.thread_state == ThreadState::EXIT && strcmp(cl_thread_get_state(&thread), "d") == 0);
      cl_thread_cleanup(&thread);
   }

   /**
    * @brief THREAD-03: shutdown cancels the thread at its cancel test
    * @return nothing
    */
   void
   test_shutdown() {
      ocs::comm::Thread thread;
      ThreadReport report;
      CHECK(21, "the thread starts", cl_thread_setup(&thread, "cancel thread", 1, cancel_thread_main,
                                                     user_cleanup, &report, ThreadType::USER1) == CL_RETVAL_OK);
      CHECK(22, "cl_thread_shutdown() succeeds", cl_thread_shutdown(&thread) == CL_RETVAL_OK);
      CHECK(23, "the thread can be joined", cl_thread_join(&thread) == CL_RETVAL_OK);
      CHECK(24, "the thread was cancelled before its loop ran out", report.loops < 500);
      CHECK(25, "the default cleanup function set state ThreadState::CANCELED, shown as \"c\"",
            thread.thread_state == ThreadState::CANCELED && strcmp(cl_thread_get_state(&thread), "c") == 0);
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
      ThreadCondition::Ptr condition;
      CHECK(31, "a condition is created", ThreadCondition::create(&condition) == CL_RETVAL_OK &&
                                          condition != nullptr && ConditionAccess::trigger_count(*condition) == 0);
      condition->trigger(false);
      condition->trigger(true);
      CHECK(32, "two triggers before the wait are counted", ConditionAccess::trigger_count(*condition) == 2);
      CHECK(33, "each pending trigger ends one wait at once",
            condition->wait(0, 1000) == CL_RETVAL_OK && condition->wait(0, 1000) == CL_RETVAL_OK &&
            ConditionAccess::trigger_count(*condition) == 0);
      CHECK(34, "without a pending trigger the wait times out",
            condition->wait(0, 1000) == CL_RETVAL_CONDITION_WAIT_TIMEOUT);
      condition->trigger(false);
      CHECK(35, "clearing drops a pending trigger",
            condition->clear() == CL_RETVAL_OK && ConditionAccess::trigger_count(*condition) == 0 &&
            condition->wait(0, 1000) == CL_RETVAL_CONDITION_WAIT_TIMEOUT);
      const ThreadCondition *kept = condition.get();
      CHECK(36, "creating into a set pointer is CL_RETVAL_PARAMS",
            ThreadCondition::create(&condition) == CL_RETVAL_PARAMS && condition.get() == kept);
      CHECK(37, "the condition is destroyed and the pointer left empty",
            ThreadCondition::destroy(&condition) == CL_RETVAL_OK && condition == nullptr);
      // the wait, trigger and clear of a missing condition are refused by the thread functions that use it
      ocs::comm::Thread no_conditions;
      CHECK(38, "empty or missing conditions are CL_RETVAL_PARAMS",
            ThreadCondition::destroy(&condition) == CL_RETVAL_PARAMS &&
            ThreadCondition::destroy(nullptr) == CL_RETVAL_PARAMS &&
            ThreadCondition::create(nullptr) == CL_RETVAL_PARAMS &&
            cl_thread_wait_for_event(&no_conditions, 0, 1000) == CL_RETVAL_PARAMS &&
            cl_thread_trigger_event(&no_conditions) == CL_RETVAL_PARAMS &&
            cl_thread_clear_events(&no_conditions) == CL_RETVAL_PARAMS);
   }

   /**
    * @brief THREAD-05: state letters and rejected arguments
    * @return nothing
    */
   void
   test_states_and_arguments() {
      CHECK(41, "the state letters are r, w, d, s, c, m and ? for anything else",
            strcmp(cl_thread_convert_state_id(ThreadState::RUNNING), "r") == 0 &&
            strcmp(cl_thread_convert_state_id(ThreadState::WAITING), "w") == 0 &&
            strcmp(cl_thread_convert_state_id(ThreadState::EXIT), "d") == 0 &&
            strcmp(cl_thread_convert_state_id(ThreadState::STARTING), "s") == 0 &&
            strcmp(cl_thread_convert_state_id(ThreadState::CANCELED), "c") == 0 &&
            strcmp(cl_thread_convert_state_id(ThreadState::CREATOR), "m") == 0 &&
            strcmp(cl_thread_convert_state_id(static_cast<ThreadState>(0)), "?") == 0);
      CHECK(42, "the state of nullptr settings is a message, not a letter",
            strcmp(cl_thread_get_state(nullptr), "got no thread config") == 0);
      ocs::comm::Thread thread;
      CHECK(43, "setup without settings or name is CL_RETVAL_PARAMS",
            cl_thread_setup(nullptr, "x", 1, event_thread_main, nullptr, nullptr, ThreadType::USER1) ==
            CL_RETVAL_PARAMS &&
            cl_thread_setup(&thread, nullptr, 1, event_thread_main, nullptr, nullptr, ThreadType::USER1) ==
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
   fake_wakeup(ThreadCondition *condition) {
      pthread_mutex_lock(ConditionAccess::mutex(*condition));
      pthread_cond_broadcast(ConditionAccess::cond(*condition));
      pthread_mutex_unlock(ConditionAccess::mutex(*condition));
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
   wait_and_record(ThreadCondition *condition, const long sec, const long micro_sec, WaitResult &wait) {
      const auto start = std::chrono::steady_clock::now();
      wait.about_to_wait = true;
      wait.result = condition->wait(sec, micro_sec);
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
      ThreadCondition::Ptr condition_owner;
      ThreadCondition::create(&condition_owner);
      ThreadCondition *condition = condition_owner.get();

      WaitResult long_wait;
      std::thread waiter([condition, &long_wait] { wait_and_record(condition, 3, 0, long_wait); });
      wait_for(long_wait.about_to_wait);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      fake_wakeup(condition);
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      CHECK(51, "a wake-up without a trigger does not end a wait of 3 s", !long_wait.done);
      condition->trigger(false);
      waiter.join();
      CHECK(52, "the trigger that follows ends the wait with CL_RETVAL_OK",
            long_wait.result == CL_RETVAL_OK && long_wait.millis < 2500 &&
            ConditionAccess::trigger_count(*condition) == 0);

      WaitResult short_wait;
      std::thread short_waiter([condition, &short_wait] { wait_and_record(condition, 0, 500 * 1000, short_wait); });
      wait_for(short_wait.about_to_wait);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      fake_wakeup(condition);
      short_waiter.join();
      CHECK(53, "after a wake-up without a trigger the wait times out at its original end, not earlier",
            short_wait.result == CL_RETVAL_CONDITION_WAIT_TIMEOUT && short_wait.millis >= 450);
      ThreadCondition::destroy(&condition_owner);
   }

   /**
    * @brief THREAD-07: a broadcast ends every wait
    * @return nothing
    */
   void
   test_broadcast() {
      ThreadCondition::Ptr condition_owner;
      ThreadCondition::create(&condition_owner);
      ThreadCondition *condition = condition_owner.get();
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
      CHECK(61, "the broadcast trigger succeeds", condition->trigger(true) == CL_RETVAL_OK);
      for (std::thread &waiter : waiters) {
         waiter.join();
      }
      bool all_woken = true;
      for (const WaitResult &wait : waits) {
         all_woken = all_woken && wait.result == CL_RETVAL_OK && wait.millis < 4000;
      }
      CHECK(62, "one broadcast ends all three waits with CL_RETVAL_OK", all_woken);
      CHECK(63, "the broadcast's trigger is used up, a later wait times out",
            ConditionAccess::trigger_count(*condition) == 0 &&
            condition->wait(0, 1000) == CL_RETVAL_CONDITION_WAIT_TIMEOUT);
      ThreadCondition::destroy(&condition_owner);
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
      ThreadCondition::Ptr condition_owner;
      ThreadCondition::create(&condition_owner);
      ThreadCondition *condition = condition_owner.get();
      condition->trigger(false);

      std::atomic<bool> cleared{false};
      pthread_mutex_lock(ConditionAccess::mutex(*condition));
      std::thread clearer([condition, &cleared] {
         condition->clear();
         cleared = true;
      });
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      const bool cleared_while_held = cleared;
      const unsigned long count_while_held = ConditionAccess::trigger_count(*condition);
      pthread_mutex_unlock(ConditionAccess::mutex(*condition));
      clearer.join();
      CHECK(71, "clearing waits for the condition mutex", !cleared_while_held && count_while_held == 1);
      CHECK(72, "and then drops the pending trigger", cleared && ConditionAccess::trigger_count(*condition) == 0);

      // many triggers and clears against one waiter: every wait ends, nothing deadlocks
      std::atomic<bool> stop{false};
      std::atomic<int> waits_triggered{0};
      // the waiter ends only after a wait that a trigger ended: the trigger thread may be done before the waiter
      // waits at all, or while the waiter is between a timed out wait and the next one; the trigger after stop is
      // still pending then, so the wait after stop ends at once
      std::thread waiter([condition, &stop, &waits_triggered] {
         while (!stop || waits_triggered == 0) {
            if (condition->wait(0, 20000) == CL_RETVAL_OK) {
               ++waits_triggered;
            }
         }
      });
      std::thread trigger([condition, &stop] {
         for (int i = 0; i < 2000; ++i) {
            condition->trigger(i % 10 == 0);
            if (i % 3 == 0) {
               condition->clear();
            }
         }
         stop = true;
         condition->trigger(true);
      });
      trigger.join();
      waiter.join();
      condition->clear();
      std::thread late_trigger([condition] {
         std::this_thread::sleep_for(std::chrono::milliseconds(100));
         condition->trigger(false);
      });
      const int late_wait = condition->wait(2, 0);
      late_trigger.join();
      CHECK(73, "triggers from another thread end waits, and a trigger after them ends a wait without timing out",
            waits_triggered > 0 && late_wait == CL_RETVAL_OK);
      ThreadCondition::destroy(&condition_owner);
   }

   // ---------------------------------------------------------------------------------------------------------------
   // CS-3760 step 1: pins of the thread layer before it is converted into classes
   // ---------------------------------------------------------------------------------------------------------------

   /** @brief How long the event waits of the CS-3760 pins last at most, in seconds; a trigger ends them early */
   constexpr long LONG_WAIT_SECONDS = 30;

   /** @brief Rounds of the cancel loop of THREAD-11; each waits up to 5 s for an event */
   constexpr int MAX_PIN_ROUNDS = 4;

   /** @brief What a thread of the CS-3760 pins reports back; strings are read only after the thread is joined */
   struct PinReport {
      std::atomic<int> cancel_state_before{-1};          ///< cancel state before cl_thread_func_startup()
      std::atomic<int> cancel_state_after{-1};           ///< cancel state after cl_thread_func_startup()
      std::atomic<int> cancel_type_after{-1};            ///< cancel type after cl_thread_func_startup()
      std::atomic<bool> own_config{false};               ///< cl_thread_get_thread_config() returned the own settings
      std::atomic<bool> no_config_at_end{false};         ///< no thread config after cl_thread_func_cleanup()
      std::atomic<int> wait_result{CL_RETVAL_UNKNOWN};   ///< result of the event wait
      std::atomic<bool> after_wait{false};               ///< the event wait returned
      std::atomic<bool> passed_testcancel{false};        ///< cl_thread_func_testcancel() returned
      std::atomic<int> rounds{0};                        ///< rounds of a cancel loop
      std::atomic<int> sequence{0};                      ///< orders the cleanup handlers
      std::atomic<int> user_cleanup_seq{0};              ///< position of the user cleanup function, 0: did not run
      std::atomic<int> outer_cleanup_seq{0};             ///< position of the handler around the cancel test
      std::atomic<bool> user_saw_canceled{false};        ///< the user cleanup function saw state "c"
      std::atomic<bool> outer_saw_canceled{false};       ///< the handler around the cancel test saw state "c"
      std::atomic<int> component_id_before{-1};          ///< component thread id before cl_thread_func_startup()
      std::atomic<int> component_id_after{-1};           ///< component thread id after cl_thread_func_startup()
      std::string component_name_before;                 ///< component thread name before cl_thread_func_startup()
      std::string component_name_after;                  ///< component thread name after cl_thread_func_startup()
      std::string os_name;                               ///< OS thread name after cl_thread_func_startup(), Linux
   };

   /** @brief The report of the thread a CS-3760 pin starts next
    *
    * Set before cl_thread_setup(), which publishes it to the new thread; the thread copies it before it calls
    * cl_thread_func_startup(), so the creator may set it for the next thread once the setup has returned. Used
    * instead of the user data, which the thread could only read as a field of its settings.
    */
   PinReport *pin = nullptr;

   /**
    * @brief Wait until a condition holds, polling every 5 ms
    * @param pred the condition
    * @param timeout_ms how long to wait at most; generous, the host may be loaded or run an ASAN build
    * @return true if the condition held in time
    */
   bool
   wait_until(const std::function<bool()> &pred, const int timeout_ms = 20000) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
      while (!pred()) {
         if (std::chrono::steady_clock::now() > deadline) {
            return false;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      return true;
   }

   /**
    * @brief Whether a thread shows a state letter
    * @param thread the settings of the thread
    * @param letter the letter, see cl_thread_convert_state_id()
    * @return true if cl_thread_get_state() returns the letter
    */
   bool
   state_is(ocs::comm::Thread *thread, const char *letter) {
      return strcmp(cl_thread_get_state(thread), letter) == 0;
   }

   /**
    * @brief The cancel state of the calling thread, read by setting it and setting it back
    * @return PTHREAD_CANCEL_ENABLE or PTHREAD_CANCEL_DISABLE
    */
   int
   cancel_state_now() {
      int old_state = -1;
      pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old_state);
      pthread_setcancelstate(old_state, nullptr);
      return old_state;
   }

   /**
    * @brief The cancel type of the calling thread, read by setting it and setting it back
    * @return PTHREAD_CANCEL_DEFERRED or PTHREAD_CANCEL_ASYNCHRONOUS
    */
   int
   cancel_type_now() {
      int old_type = -1;
      pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, &old_type);
      pthread_setcanceltype(old_type, nullptr);
      return old_type;
   }

   /**
    * @brief THREAD-09: creator settings and the main thread registration of the interactive job support
    * @return nothing
    */
   void
   test_creator_settings() {
      ocs::comm::Thread creator;
      int setup_ret = CL_RETVAL_UNKNOWN;
      int startup_ret = CL_RETVAL_UNKNOWN;
      int func_cleanup_ret = CL_RETVAL_UNKNOWN;
      int cancel_after = -1;
      bool creator_state = false;
      bool own_after_setup = false;
      bool no_pthread = false;
      bool running_after_startup = false;
      bool own_after_startup = false;
      bool exited = false;
      bool no_config_after_cleanup = false;
      // in a thread of its own, so that the main thread of the test keeps no thread config
      std::thread owner([&] {
         setup_ret = cl_thread_setup(&creator, "creator", 0, nullptr, nullptr, nullptr, ThreadType::IJS_REGISTER);
         creator_state = state_is(&creator, "m");
         own_after_setup = cl_thread_get_thread_config() == &creator;
         no_pthread = cl_thread_shutdown(&creator) == CL_RETVAL_THREAD_NOT_FOUND &&
                      cl_thread_join(&creator) == CL_RETVAL_THREAD_NOT_FOUND;
         // main thread registration of the interactive job support: cl_thread_func_startup() on creator settings;
         // cl_thread_setup() already disabled cancellation, enable it again so that check 85 shows what
         // cl_thread_func_startup() itself does
         pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
         pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, nullptr);
         startup_ret = cl_thread_func_startup(&creator);
         running_after_startup = state_is(&creator, "r");
         own_after_startup = cl_thread_get_thread_config() == &creator;
         cancel_after = cancel_state_now();
         func_cleanup_ret = cl_thread_func_cleanup(&creator);
         exited = state_is(&creator, "d");
         no_config_after_cleanup = cl_thread_get_thread_config() == nullptr;
      });
      owner.join();
      CHECK(81, "cl_thread_setup() without a start routine fills creator settings, state \"m\"",
            setup_ret == CL_RETVAL_OK && creator_state);
      CHECK(82, "the creator settings become the thread config of the calling thread", own_after_setup);
      CHECK(83, "creator settings have no pthread: shutdown and join are CL_RETVAL_THREAD_NOT_FOUND", no_pthread);
      CHECK(84, "cl_thread_func_startup() on creator settings succeeds, state \"r\", the thread config is kept",
            startup_ret == CL_RETVAL_OK && running_after_startup && own_after_startup);
      CHECK(85, "cl_thread_func_startup() disables cancellation of the calling thread",
            cancel_after == PTHREAD_CANCEL_DISABLE);
      CHECK(86, "cl_thread_func_cleanup() sets state \"d\" and unsets the thread config",
            func_cleanup_ret == CL_RETVAL_OK && exited && no_config_after_cleanup);
      CHECK(87, "the creator settings are cleaned up", cl_thread_cleanup(&creator) == CL_RETVAL_OK);
   }

   /**
    * @brief Thread body of THREAD-10: records the cancel state around its startup, waits for an event, tests for a
    *        cancel
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   cancel_state_main(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      PinReport *report = pin;
      pthread_cleanup_push(default_cleanup, config);
         report->cancel_state_before = cancel_state_now();
         cl_thread_func_startup(config);
         report->cancel_state_after = cancel_state_now();
         report->cancel_type_after = cancel_type_now();
         report->wait_result = cl_thread_wait_for_event(config, LONG_WAIT_SECONDS, 0);
         report->after_wait = true;
         cl_thread_func_testcancel(config);
         report->passed_testcancel = true;
         cl_thread_func_cleanup(config);
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief THREAD-10: cancellation is disabled outside of cl_thread_func_testcancel()
    * @return nothing
    */
   void
   test_cancel_state() {
      // cl_thread_set_thread_config() alone, called by a fresh thread with settings made by another one
      ocs::comm::Thread creator;
      int before = -1;
      int after = -1;
      int type_after = -1;
      int set_ret = CL_RETVAL_UNKNOWN;
      bool own = false;
      std::thread owner([&creator] {
         cl_thread_setup(&creator, "config owner", 0, nullptr, nullptr, nullptr, ThreadType::USER1);
         cl_thread_unset_thread_config();
      });
      owner.join();
      std::thread fresh([&] {
         before = cancel_state_now();
         // a new thread is deferred already: switch to asynchronous so that check 92 can fail
         pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, nullptr);
         set_ret = cl_thread_set_thread_config(&creator);
         after = cancel_state_now();
         type_after = cancel_type_now();
         own = cl_thread_get_thread_config() == &creator;
         cl_thread_unset_thread_config();
      });
      fresh.join();
      cl_thread_cleanup(&creator);
      CHECK(91, "a new thread starts with cancellation enabled", before == PTHREAD_CANCEL_ENABLE);
      CHECK(92, "cl_thread_set_thread_config() stores the settings and disables cancellation, deferred",
            set_ret == CL_RETVAL_OK && own && after == PTHREAD_CANCEL_DISABLE &&
            type_after == PTHREAD_CANCEL_DEFERRED);

      ocs::comm::Thread thread;
      PinReport report;
      pin = &report;
      const int setup_ret = cl_thread_setup(&thread, "cancel state", 1, cancel_state_main, nullptr, nullptr,
                                            ThreadType::USER1);
      CHECK(93, "a thread of cl_thread_setup() has cancellation enabled until cl_thread_func_startup()",
            setup_ret == CL_RETVAL_OK && report.cancel_state_before == PTHREAD_CANCEL_ENABLE);
      CHECK(94, "after cl_thread_func_startup() cancellation is disabled and deferred",
            report.cancel_state_after == PTHREAD_CANCEL_DISABLE && report.cancel_type_after == PTHREAD_CANCEL_DEFERRED);
      // the thread shows "w" from just before its wait: a cancel sent now arrives before or during the wait, with
      // cancellation disabled either way
      const bool waiting = setup_ret == CL_RETVAL_OK && wait_until([&thread] { return state_is(&thread, "w"); });
      const int shutdown_ret = cl_thread_shutdown(&thread);
      cl_thread_trigger_event(&thread);
      cl_thread_join(&thread);
      CHECK(95, "a cancel sent while the thread waits for an event is accepted",
            waiting && shutdown_ret == CL_RETVAL_OK);
      CHECK(96, "the cancel does not end the wait, the trigger does with CL_RETVAL_OK",
            report.after_wait && report.wait_result == CL_RETVAL_OK);
      CHECK(97, "the cancel takes effect at the next cl_thread_func_testcancel(), state \"c\"",
            report.after_wait && !report.passed_testcancel && state_is(&thread, "c"));
      cl_thread_cleanup(&thread);
   }

   /**
    * @brief The user cleanup function of THREAD-11: records its position and the state it sees
    * @param config the settings of the ending thread
    * @return nothing
    */
   void
   order_user_cleanup(ocs::comm::Thread *config) {
      pin->user_cleanup_seq = ++pin->sequence;
      pin->user_saw_canceled = state_is(config, "c");
   }

   /**
    * @brief The handler THREAD-11 pushes around cl_thread_func_testcancel(): records its position and the state
    * @param t_conf the settings of the ending thread
    * @return nothing
    */
   void
   order_outer_cleanup(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      pin->outer_cleanup_seq = ++pin->sequence;
      pin->outer_saw_canceled = state_is(config, "c");
   }

   /**
    * @brief Thread body of THREAD-11: a cancel loop with a handler of its own around the cancel test, as the
    *        qmaster threads have
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   order_main(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      PinReport *report = pin;
      pthread_cleanup_push(default_cleanup, config);
         cl_thread_func_startup(config);
         while (report->rounds < MAX_PIN_ROUNDS) {
            pthread_cleanup_push(order_outer_cleanup, config);
               cl_thread_func_testcancel(config);
            pthread_cleanup_pop(0);
            ++report->rounds;
            cl_thread_wait_for_event(config, 5, 0);
         }
         cl_thread_func_cleanup(config);
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief THREAD-11: the order of the cleanup handlers on a cancel
    * @return nothing
    */
   void
   test_cleanup_order() {
      ocs::comm::Thread thread;
      PinReport report;
      pin = &report;
      const int setup_ret = cl_thread_setup(&thread, "cleanup order", 1, order_main, order_user_cleanup, nullptr,
                                            ThreadType::USER1);
      // cl_thread_join() triggers the event, so a thread in its wait reaches the cancel test at once
      const int shutdown_ret = cl_thread_shutdown(&thread);
      const int join_ret = cl_thread_join(&thread);
      CHECK(101, "the thread starts, is shut down and joined",
            setup_ret == CL_RETVAL_OK && shutdown_ret == CL_RETVAL_OK && join_ret == CL_RETVAL_OK);
      CHECK(102, "the user cleanup function runs first of the two and once; the default one ran before it: state \"c\"",
            report.user_cleanup_seq == 1 && report.user_saw_canceled);
      CHECK(103, "a handler pushed around cl_thread_func_testcancel() runs after the user cleanup function",
            report.outer_cleanup_seq == 2 && report.outer_saw_canceled && report.sequence == 2);
      CHECK(104, "the thread was cancelled before its loop ran out and stays in state \"c\"",
            report.rounds < MAX_PIN_ROUNDS && state_is(&thread, "c"));
      cl_thread_cleanup(&thread);
   }

   /**
    * @brief Thread body of THREAD-12: waits up to 30 s for an event, then ends normally
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   long_wait_main(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      PinReport *report = pin;
      pthread_cleanup_push(default_cleanup, config);
         cl_thread_func_startup(config);
         report->wait_result = cl_thread_wait_for_event(config, LONG_WAIT_SECONDS, 0);
         report->after_wait = true;
         cl_thread_func_cleanup(config);
         report->no_config_at_end = cl_thread_get_thread_config() == nullptr;
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief THREAD-12: cl_thread_join() triggers the event itself
    * @return nothing
    */
   void
   test_join_triggers() {
      ocs::comm::Thread thread;
      PinReport report;
      pin = &report;
      const int setup_ret = cl_thread_setup(&thread, "long wait", 1, long_wait_main, nullptr, nullptr,
                                            ThreadType::USER1);
      const bool waiting = setup_ret == CL_RETVAL_OK && wait_until([&thread] { return state_is(&thread, "w"); });
      const auto start = std::chrono::steady_clock::now();
      const int join_ret = cl_thread_join(&thread);
      const auto elapsed = std::chrono::steady_clock::now() - start;
      CHECK(111, "the thread starts and waits for an event of up to 30 s", setup_ret == CL_RETVAL_OK && waiting);
      CHECK(112, "cl_thread_join() without a trigger or a shutdown returns long before the wait would time out",
            join_ret == CL_RETVAL_OK && elapsed < std::chrono::seconds(10));
      CHECK(113, "the join's own trigger ended the wait with CL_RETVAL_OK, the thread ended normally, state \"d\"",
            report.after_wait && report.wait_result == CL_RETVAL_OK && state_is(&thread, "d"));
      CHECK(114, "after cl_thread_func_cleanup() the thread has no thread config", report.no_config_at_end);
      cl_thread_cleanup(&thread);
   }

   /**
    * @brief Thread body of THREAD-13 and THREAD-14: records the component and OS thread names around its startup,
    *        then waits for the event of the join
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   names_main(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      PinReport *report = pin;
      pthread_cleanup_push(default_cleanup, config);
         report->component_name_before = component_get_thread_name();
         report->component_id_before = component_get_thread_id();
         cl_thread_func_startup(config);
         report->component_name_after = component_get_thread_name();
         report->component_id_after = component_get_thread_id();
#if defined(__linux__)
         std::array<char, 32> os_name{};
         if (pthread_getname_np(pthread_self(), os_name.data(), os_name.size()) == 0) {
            report->os_name = os_name.data();
         }
#endif
         report->own_config = cl_thread_get_thread_config() == config;
         cl_thread_wait_for_event(config, LONG_WAIT_SECONDS, 0);
         cl_thread_func_cleanup(config);
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief Start a names_main() thread, join it and clean it up
    * @param name the thread name
    * @param id the thread id
    * @param type the thread type
    * @param report receives what the thread saw
    * @return true if the thread started and was joined
    */
   bool
   run_names_thread(const char *name, const int id, const ocs::comm::ThreadType type, PinReport &report) {
      ocs::comm::Thread thread;
      pin = &report;
      const int setup_ret = cl_thread_setup(&thread, name, id, names_main, nullptr, nullptr, type);
      // without a pthread the join is CL_RETVAL_THREAD_NOT_FOUND and does nothing
      const int join_ret = cl_thread_join(&thread);
      cl_thread_cleanup(&thread);
      return setup_ret == CL_RETVAL_OK && join_ret == CL_RETVAL_OK && report.own_config;
   }

   /**
    * @brief THREAD-13: component thread name and id
    * @return nothing
    */
   void
   test_component_names() {
      PinReport commlib_report;
      PinReport app_report;
      const bool commlib_ran = run_names_thread("pin_commlib", 42, ThreadType::COMMLIB, commlib_report);
      const bool app_ran = run_names_thread("pin_application", 43, ThreadType::USER1, app_report);
      CHECK(121, "both threads start, see their own settings and are joined", commlib_ran && app_ran);
      CHECK(122, "cl_thread_func_startup() gives a ThreadType::COMMLIB thread its name as component thread name",
            commlib_report.component_name_before != "pin_commlib" &&
            commlib_report.component_name_after == "pin_commlib");
      CHECK(123, "and its id as component thread id",
            commlib_report.component_id_before != 42 && commlib_report.component_id_after == 42);
      CHECK(124, "it leaves the component thread name and id of an application thread as they were",
            app_report.component_name_after == app_report.component_name_before &&
            app_report.component_id_after == app_report.component_id_before);
   }

   /**
    * @brief THREAD-14: OS thread name
    * @return nothing
    */
   void
   test_os_thread_names() {
#if !defined(__linux__)
      ocs::module_test::unsupported("Linux only: the OS thread name is read with pthread_getname_np()");
#else
      PinReport commlib_report;
      PinReport app_report;
      const bool commlib_ran = run_names_thread("pin_os_name_commlib", 44, ThreadType::COMMLIB, commlib_report);
      const bool app_ran = run_names_thread("pin_os_name_application", 45, ThreadType::USER1, app_report);
      CHECK(131, "both threads start and are joined", commlib_ran && app_ran);
      CHECK(132, "an application thread gets its name, cut to 15 characters, as OS thread name",
            app_report.os_name == "pin_os_name_app");
      CHECK(133, "a ThreadType::COMMLIB thread as well", commlib_report.os_name == "pin_os_name_com");
#endif
   }

   /** @brief How often the user cleanup function of THREAD-15 ran */
   std::atomic<int> resetup_user_cleanups{0};

   /**
    * @brief The user cleanup function of the first setup of THREAD-15
    * @param config the settings of the ending thread, unused
    * @return nothing
    */
   void
   resetup_user_cleanup([[maybe_unused]] ocs::comm::Thread *config) {
      ++resetup_user_cleanups;
   }

   /**
    * @brief Thread body of THREAD-15: records name, id and config, waits for an event, tests for a cancel, ends
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   resetup_main(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      PinReport *report = pin;
      pthread_cleanup_push(default_cleanup, config);
         cl_thread_func_startup(config);
         report->component_name_after = component_get_thread_name();
         report->component_id_after = component_get_thread_id();
         report->own_config = cl_thread_get_thread_config() == config;
         report->wait_result = cl_thread_wait_for_event(config, LONG_WAIT_SECONDS, 0);
         report->after_wait = true;
         cl_thread_func_testcancel(config);
         report->passed_testcancel = true;
         cl_thread_func_cleanup(config);
         report->no_config_at_end = cl_thread_get_thread_config() == nullptr;
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief THREAD-15: used settings set up again without cl_thread_cleanup()
    * @return nothing
    */
   void
   test_resetup() {
      ocs::comm::Thread thread;
      PinReport first;
      PinReport second;
      pin = &first;
      const int first_setup = cl_thread_setup(&thread, "pin_first", 1, resetup_main, resetup_user_cleanup, nullptr,
                                              ThreadType::COMMLIB);
      // a join without a shutdown: the thread passes its cancel test and ends normally
      const int first_join = cl_thread_join(&thread);
      CHECK(141, "the first thread runs and ends normally in state \"d\", its user cleanup function does not run",
            first_setup == CL_RETVAL_OK && first_join == CL_RETVAL_OK && first.passed_testcancel &&
            state_is(&thread, "d") && resetup_user_cleanups == 0);
      CHECK(142, "after cl_thread_func_cleanup() it has no thread config", first.no_config_at_end);

      // the used settings are set up again without cl_thread_cleanup(): the setup replaces what they held
      pin = &second;
      const int second_setup = cl_thread_setup(&thread, "pin_second", 2, resetup_main, nullptr, nullptr,
                                               ThreadType::COMMLIB);
      const bool second_started = second_setup == CL_RETVAL_OK && !state_is(&thread, "s");
      const int shutdown_ret = cl_thread_shutdown(&thread);
      const int join_ret = cl_thread_join(&thread);
      CHECK(143, "the used settings are set up again without cl_thread_cleanup()", second_started);
      CHECK(144, "the new thread runs with the new name and id and sees its settings as its thread config",
            second.component_name_after == "pin_second" && second.component_id_after == 2 && second.own_config);
      CHECK(145, "it is cancelled at its cancel test, the cleanup function of the first setup is gone",
            shutdown_ret == CL_RETVAL_OK && join_ret == CL_RETVAL_OK && second.after_wait &&
            !second.passed_testcancel && state_is(&thread, "c") && resetup_user_cleanups == 0);
      CHECK(146, "the settings are cleaned up", cl_thread_cleanup(&thread) == CL_RETVAL_OK);
   }

   /**
    * @brief THREAD-16: the thread config and the key it is stored under
    * @return nothing
    */
   void
   test_thread_config_key() {
      ocs::comm::Thread first;
      ocs::comm::Thread second;
      bool never = false;
      bool own = false;
      bool commlib_up = false;
      bool gone = false;
      bool again = false;
      int unset_ret = CL_RETVAL_UNKNOWN;
      int set_ret = CL_RETVAL_UNKNOWN;
      // in a thread of its own, so that the main thread of the test keeps no thread config
      std::thread owner([&] {
         never = cl_thread_get_thread_config() == nullptr;
         own = cl_thread_setup(&first, "key owner", 0, nullptr, nullptr, nullptr, ThreadType::USER1) == CL_RETVAL_OK &&
               cl_thread_get_thread_config() == &first;
         // cl_com_cleanup_commlib() deletes the key of the thread configs at its end
         commlib_up = cl_com_setup_commlib(CL_NO_THREAD) == CL_RETVAL_OK;
         cl_com_cleanup_commlib();
         gone = cl_thread_get_thread_config() == nullptr;
         unset_ret = cl_thread_unset_thread_config();
         set_ret = cl_thread_set_thread_config(&first);
         // the next cl_thread_setup() creates the key again
         again = cl_thread_setup(&second, "key owner 2", 0, nullptr, nullptr, nullptr, ThreadType::USER1) ==
                    CL_RETVAL_OK &&
                 cl_thread_get_thread_config() == &second;
         cl_thread_unset_thread_config();
      });
      owner.join();
      CHECK(151, "a thread that was never set up has no thread config", never);
      CHECK(152, "creator settings become the thread config of their thread", own);
      CHECK(153, "after cl_com_setup_commlib() and cl_com_cleanup_commlib() the thread has no thread config",
            commlib_up && gone);
      CHECK(154, "without the key, unset and set are CL_RETVAL_NOT_THREAD_SPECIFIC_INIT",
            unset_ret == CL_RETVAL_NOT_THREAD_SPECIFIC_INIT && set_ret == CL_RETVAL_NOT_THREAD_SPECIFIC_INIT);
      CHECK(155, "the next cl_thread_setup() creates the key again", again);
      CHECK(156, "both settings are cleaned up",
            cl_thread_cleanup(&first) == CL_RETVAL_OK && cl_thread_cleanup(&second) == CL_RETVAL_OK);
   }

#if defined(__linux__)
   /** @brief The signals THREAD-17 expects blocked in every commlib thread */
   constexpr std::array<int, 9> PIN_SIGNALS = {SIGHUP, SIGINT, SIGQUIT, SIGUSR1, SIGUSR2, SIGPIPE, SIGALRM, SIGTERM,
                                               SIGCHLD};

   /**
    * @brief The bits of PIN_SIGNALS in a SigBlk mask of /proc
    * @return the bits, signal n is bit n - 1
    */
   unsigned long long
   pin_signal_bits() {
      unsigned long long bits = 0;
      for (const int sig : PIN_SIGNALS) {
         bits |= 1ULL << (sig - 1);
      }
      return bits;
   }

   /**
    * @brief The blocked signals of a thread of this process, from /proc/self/task/<tid>/status
    * @param tid the thread id
    * @param mask receives the SigBlk mask
    * @return true if the SigBlk line was found
    */
   bool
   blocked_signals(const std::string &tid, unsigned long long &mask) {
      std::ifstream status("/proc/self/task/" + tid + "/status");
      std::string line;
      while (std::getline(status, line)) {
         if (line.rfind("SigBlk:", 0) == 0) {
            mask = std::strtoull(line.c_str() + strlen("SigBlk:"), nullptr, 16);
            return true;
         }
      }
      return false;
   }

   /**
    * @brief The blocked signals of the threads of this process, by OS thread name
    * @return OS thread name to SigBlk mask; for threads of the same name only the signals all of them block
    */
   std::map<std::string, unsigned long long>
   blocked_signals_by_name() {
      std::map<std::string, unsigned long long> result;
      DIR *dir = opendir("/proc/self/task");
      if (dir == nullptr) {
         return result;
      }
      while (const dirent *entry = readdir(dir)) {
         if (entry->d_name[0] == '.') {
            continue;
         }
         std::ifstream comm(std::string("/proc/self/task/") + entry->d_name + "/comm");
         std::string name;
         unsigned long long mask = 0;
         if (std::getline(comm, name) && blocked_signals(entry->d_name, mask)) {
            const auto [found, inserted] = result.emplace(name, mask);
            if (!inserted) {
               found->second &= mask;
            }
         }
      }
      closedir(dir);
      return result;
   }
#endif

   /**
    * @brief THREAD-17: the commlib starts its threads with all signals blocked
    * @return nothing
    */
   void
   test_commlib_signal_masks() {
#if !defined(__linux__)
      ocs::module_test::unsupported("Linux only: the signal masks are read from /proc/self/task/<tid>/status");
#else
      const unsigned long long bits = pin_signal_bits();
      sigset_t unblock;
      sigset_t saved;
      sigemptyset(&unblock);
      for (const int sig : PIN_SIGNALS) {
         sigaddset(&unblock, sig);
      }
      pthread_sigmask(SIG_UNBLOCK, &unblock, &saved);
      const std::string self = std::to_string(syscall(SYS_gettid));
      unsigned long long before = ~0ULL;
      blocked_signals(self, before);

      const bool commlib_up = cl_com_setup_commlib(CL_RW_THREAD) == CL_RETVAL_OK;
      int error = CL_RETVAL_OK;
      // the service, read and write threads are named <component>_service, _read and _write
      cl_com_handle_t *handle = commlib_up ? cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0,
                                                                  CL_TCP_DEFAULT, "pinsig", 1, 0, 10000)
                                           : nullptr;
      const std::map<std::string, unsigned long long> masks = blocked_signals_by_name();
      unsigned long long after = ~0ULL;
      blocked_signals(self, after);
      const auto blocks_all = [&masks, bits](const char *name) {
         const auto found = masks.find(name);
         return found != masks.end() && (found->second & bits) == bits;
      };
      CHECK(161, "the commlib is set up with threads and a server handle is created",
            commlib_up && handle != nullptr);
      CHECK(162, "the trigger thread blocks the signals", blocks_all("trigger_thread"));
      CHECK(163, "the service thread of the handle blocks them", blocks_all("pinsig_service"));
      CHECK(164, "the read and the write thread of the handle block them",
            blocks_all("pinsig_read") && blocks_all("pinsig_write"));
      CHECK(165, "the creating thread has its signal mask back, the signals stay unblocked there",
            before == after && (after & bits) == 0);
      if (handle != nullptr) {
         cl_commlib_shutdown_handle(handle, false);
      }
      if (commlib_up) {
         cl_com_cleanup_commlib();
      }
      pthread_sigmask(SIG_SETMASK, &saved, nullptr);
#endif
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
       "every thread is past its startup when setup returns, sees its own settings, ends in ThreadState::EXIT and is "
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
       "the thread ends early in state ThreadState::CANCELED and its user cleanup function ran; settings without a "
       "pthread are refused with CL_RETVAL_THREAD_NOT_FOUND",
       {}, {21, 22, 23, 24, 25, 26, 27, 28}, test_shutdown},
      {"THREAD-04", "thread condition trigger count (CS-3262)",
       "a trigger that arrives before the wait is counted and ends a later wait at once; clearing drops pending "
       "triggers",
       {"trigger a condition twice, then wait three times", "trigger, clear and wait",
        "create into a set pointer, destroy, pass nullptr and settings without conditions"},
       "two waits return CL_RETVAL_OK, the third and the one after clearing time out, nullptr is CL_RETVAL_PARAMS",
       {}, {31, 32, 33, 34, 35, 36, 37, 38}, test_condition},
      {"THREAD-05", "thread state letters and arguments (CS-3262)",
       "cl_thread_convert_state_id() gives the state letters, and the thread functions reject nullptr",
       {"convert every state", "call the functions with nullptr"},
       "the letters are exact, nullptr is CL_RETVAL_PARAMS (CL_RETVAL_THREAD_CANCELSTATE_ERROR for the cancel test)",
       {}, {41, 42, 43, 44}, test_states_and_arguments},
      {"THREAD-06", "thread condition and spurious wake-ups (CS-3262)",
       "ThreadCondition::wait() ends only for a trigger, a broadcast or its timeout; a wake-up without "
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
       "ThreadCondition::clear() and the trigger take the condition mutex that a waiter holds from "
       "its check of the counters to its wait",
       {"hold the condition mutex while another thread clears", "trigger and clear against a waiting thread"},
       "the clear waits for the mutex and then drops the trigger; every wait ends",
       {}, {71, 72, 73}, test_counter_mutex},
      {"THREAD-09", "creator settings and IJS main thread registration (CS-3760)",
       "cl_thread_setup() without a start routine fills settings for the calling thread, which the interactive job "
       "support then announces with cl_thread_func_startup()",
       {"in a thread of its own: set up creator settings", "shut down and join them",
        "call cl_thread_func_startup() and cl_thread_func_cleanup() on them", "clean them up"},
       "state \"m\", thread config set, CL_RETVAL_THREAD_NOT_FOUND for shutdown and join, then \"r\" with "
       "cancellation disabled, then \"d\" without thread config",
       {}, {81, 82, 83, 84, 85, 86, 87}, test_creator_settings},
      {"THREAD-10", "cancellation outside of the cancel test (CS-3760)",
       "cl_thread_set_thread_config() and cl_thread_func_startup() disable cancellation; a cancel sent while the "
       "thread waits in cl_thread_wait_for_event() takes effect only at cl_thread_func_testcancel()",
       {"set the thread config in a fresh thread", "start a thread that records its cancel state around its startup",
        "shut it down while it waits for an event, trigger it, join it"},
       "enabled before, disabled and deferred after; the wait ends by the trigger, the cancel test ends the thread",
       {}, {91, 92, 93, 94, 95, 96, 97}, test_cancel_state},
      {"THREAD-11", "order of the cleanup handlers on a cancel (CS-3760)",
       "on a cancel at cl_thread_func_testcancel() the default cleanup function runs first, then the user cleanup "
       "function, then the handlers the thread pushed around the cancel test",
       {"start a thread with a user cleanup function and a handler around its cancel test", "shut it down and join it"},
       "the user cleanup function sees state \"c\" and runs before the outer handler, each once",
       {}, {101, 102, 103, 104}, test_cleanup_order},
      {"THREAD-12", "join triggers the event (CS-3760)",
       "cl_thread_join() triggers the thread's event before it joins, so a thread in a long wait ends without an "
       "explicit trigger",
       {"start a thread that waits up to 30 s for an event", "join it without trigger or shutdown"},
       "the join returns in less than 10 s, the wait ended with CL_RETVAL_OK, state \"d\", no thread config left",
       {}, {111, 112, 113, 114}, test_join_triggers},
      {"THREAD-13", "component thread name and id (CS-3760)",
       "cl_thread_func_startup() sets name and id of a ThreadType::COMMLIB thread as its component thread name and id "
       "and leaves those of an application thread alone",
       {"start, join and clean up a ThreadType::COMMLIB thread", "the same for a ThreadType::USER1 thread"},
       "the commlib thread has the new name and id, the application thread the ones it had",
       {}, {121, 122, 123, 124}, test_component_names},
      {"THREAD-14", "OS thread name (CS-3760)",
       "cl_thread_func_startup() sets the thread name, cut to 15 characters, as OS thread name (Linux only)",
       {"start a ThreadType::COMMLIB and a ThreadType::USER1 thread with names longer than 15 characters",
        "read the OS name in the thread"},
       "both OS names are the first 15 characters of the thread name",
       {}, {131, 132, 133}, test_os_thread_names},
      {"THREAD-15", "used settings set up again (CS-3760)",
       "cl_thread_setup() on settings of an ended thread, without cl_thread_cleanup(), replaces everything they held, "
       "the cleanup function included; cl_thread_func_cleanup() unsets the thread config",
       {"start a thread with a user cleanup function, join it", "set the same settings up again without one",
        "shut the new thread down and join it", "clean the settings up"},
       "the second thread has the new name and id and is cancelled without running the old cleanup function",
       {}, {141, 142, 143, 144, 145, 146}, test_resetup},
      {"THREAD-16", "thread config after the commlib cleanup (CS-3760)",
       "cl_thread_get_thread_config() is nullptr in a thread never set up and after cl_com_cleanup_commlib() deleted "
       "the key; the next cl_thread_setup() creates the key again",
       {"in a thread of its own: read the thread config, set up creator settings",
        "set the commlib up and clean it up", "read, unset and set the thread config", "set up creator settings again"},
       "nullptr before and after the commlib cleanup, CL_RETVAL_NOT_THREAD_SPECIFIC_INIT without key, set again after",
       {}, {151, 152, 153, 154, 155, 156}, test_thread_config_key},
      {"THREAD-17", "signal masks of the commlib threads (CS-3760)",
       "the commlib creates its trigger thread and the service, read and write threads of a handle with all signals "
       "blocked and gives the creating thread its mask back (Linux only)",
       {"unblock nine signals in the test thread", "set the commlib up with threads, create a server handle",
        "read SigBlk of every thread from /proc/self/task/<tid>/status"},
       "the four commlib threads block all nine signals, the test thread blocks none of them",
       {}, {161, 162, 163, 164, 165}, test_commlib_signal_masks},
   });
}
