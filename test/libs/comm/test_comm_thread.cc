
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
 * Pins the behaviour of the thread layer (then cl_thread.cc) before step 8b of the commlib redesign replaces the
 * thread list around it:
 *   - THREAD-01 Thread::start() returns only after the new thread passed Thread::announce_startup(), with the
 *     settings copied and made the thread's own;
 *   - THREAD-02 a wait for an event times out, a triggered event ends the wait, Thread::announce_exit() marks
 *     the thread as exited;
 *   - THREAD-03 Thread::cancel() cancels a thread at its next Thread::test_cancel(), and both cleanup
 *     functions run;
 *   - THREAD-04 a condition counts triggers that arrive before the wait, and clearing drops them;
 *   - THREAD-05 the state letters and the rejected arguments;
 *   - THREAD-06 a wake-up without a trigger does not end a condition wait early;
 *   - THREAD-07 a broadcast ends the wait of every waiter;
 *   - THREAD-08 both trigger counters are guarded by the condition mutex (since step 8i).
 *
 * CS-3760 step 1 pins what the conversion of the thread layer into classes must keep:
 *   - THREAD-09 creator settings (no start routine) and the main thread registration of the interactive job support;
 *   - THREAD-10 Thread::set_current() and Thread::announce_startup() disable cancellation, and a cancel sent
 *     during Thread::wait_for_event() takes effect only at the next Thread::test_cancel();
 *   - THREAD-11 the order of the cleanup handlers on a cancel;
 *   - THREAD-12 Thread::join() triggers the event itself;
 *   - THREAD-13 the component thread name and id of a commlib thread and of an application thread;
 *   - THREAD-14 the OS thread name (Linux);
 *   - THREAD-15 used settings set up again without Thread::release();
 *   - THREAD-16 the thread config is gone after cl_com_cleanup_commlib() deleted its key;
 *   - THREAD-17 the commlib threads block all signals (Linux, read from /proc/self/task/<tid>/status).
 * The pins call the thread functions and methods; where one reads a field of the settings directly, a comment says
 * so, because the fields become private in the lifecycle step of CS-3760.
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
#include "comm/lists/ocs_Errors.h"
#include "comm/lists/ocs_Thread.h"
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

namespace ocs::comm {
   /** @brief Module test access to the internals of a Thread: its event counter and its conditions */
   struct ThreadTestAccess {
      /**
       * @brief How often a thread has returned from Thread::wait_for_event()
       * @param thread the thread
       * @return the event counter
       */
      static unsigned long
      event_count(const Thread &thread) {
         return thread.event_count_;
      }

      /**
       * @brief The event condition of a thread
       * @param thread the thread
       * @return the condition, nullptr if there is none
       */
      static const ThreadCondition *
      event_condition(const Thread &thread) {
         return thread.event_condition_.get();
      }

      /**
       * @brief The startup condition of a thread
       * @param thread the thread
       * @return the condition, nullptr if there is none
       */
      static const ThreadCondition *
      startup_condition(const Thread &thread) {
         return thread.startup_condition_.get();
      }
   };
}

namespace {
   using ocs::comm::ThreadCondition;
   using ConditionAccess = ocs::comm::ThreadConditionTestAccess;
   using ThreadAccess = ocs::comm::ThreadTestAccess;

   /** @brief How many threads THREAD-01 starts */
   constexpr int THREAD_COUNT = 10;

   /** @brief What a test thread reports back; handed to it as user data */
   struct ThreadReport {
      std::atomic<bool> started{false};                 ///< the thread body ran
      std::atomic<bool> own_config{false};              ///< Thread::current() returned its settings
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
      ocs::comm::Thread::on_cancel(config);
   }

   /**
    * @brief Thread body of THREAD-01 and THREAD-02: wait 50 ms, then up to 5 s for an event, and end
    *
    * Written the way ocs_Thread.h prescribes: cleanup handler pushed, Thread::announce_startup() first,
    * Thread::announce_exit() last.
    *
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   event_thread_main(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      auto *report = static_cast<ThreadReport *>(config->user_data());
      pthread_cleanup_push(default_cleanup, config);
         report->started = true;
         config->announce_startup();
         report->own_config = ocs::comm::Thread::current() == config;
         report->first_wait = config->wait_for_event(0, 50 * 1000);
         report->first_wait_done = true;
         report->second_wait = config->wait_for_event(5, 0);
         config->announce_exit();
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
      static_cast<ThreadReport *>(config->user_data())->user_cleanup = true;
   }

   /**
    * @brief Thread body of THREAD-03: test for a cancel every 10 ms, give up after about 5 s
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   cancel_thread_main(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      auto *report = static_cast<ThreadReport *>(config->user_data());
      pthread_cleanup_push(default_cleanup, config);
         report->started = true;
         config->announce_startup();
         while (report->loops < 500) {
            config->test_cancel();
            ++report->loops;
            config->wait_for_event(0, 10 * 1000);
         }
         config->announce_exit();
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
         all_ok = all_ok && threads[i].start(name.c_str(), i, event_thread_main, nullptr,
                                             &reports[i], ThreadType::USER1) == CL_RETVAL_OK;
         // the creator waits on the startup condition, so the thread cannot still be starting
         all_running = all_running && reports[i].started && threads[i].state() != ThreadState::STARTING;
         all_copied = all_copied && threads[i].name() == name && threads[i].id() == i &&
                      threads[i].type() == ThreadType::USER1 &&
                      threads[i].has_pthread();
      }
      CHECK(1, "Thread::start() succeeds for every thread", all_ok);
      CHECK(2, "every thread is past its startup when Thread::start() returns", all_running);
      CHECK(3, "name, id and type are stored in the settings", all_copied);
      CHECK(4, "the calling thread has no thread config of its own", ocs::comm::Thread::current() == nullptr);

      bool all_triggered = true;
      bool all_joined = true;
      bool all_own = true;
      bool all_exited = true;
      for (int i = 0; i < THREAD_COUNT; ++i) {
         wait_for(reports[i].first_wait_done);
         all_triggered = all_triggered && threads[i].trigger_event() == CL_RETVAL_OK;
         all_joined = all_joined && threads[i].join() == CL_RETVAL_OK;
         all_own = all_own && reports[i].own_config;
         all_exited = all_exited && threads[i].state() == ThreadState::EXIT;
      }
      CHECK(5, "every thread is triggered and joined", all_triggered && all_joined);
      CHECK(6, "inside the thread Thread::current() returns the thread's settings", all_own);
      CHECK(7, "every thread ends in state ThreadState::EXIT", all_exited);

      bool all_clean = true;
      for (int i = 0; i < THREAD_COUNT; ++i) {
         all_clean = all_clean && threads[i].release() == CL_RETVAL_OK && threads[i].name().empty() &&
                     !threads[i].has_pthread() && ThreadAccess::event_condition(threads[i]) == nullptr &&
                     ThreadAccess::startup_condition(threads[i]) == nullptr;
      }
      CHECK(8, "Thread::release() clears the name, frees pthread and conditions of every thread", all_clean);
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
      thread.start("event thread", 1, event_thread_main, nullptr, &report, ThreadType::USER1);
      const bool first_done = wait_for(report.first_wait_done);
      CHECK(11, "a wait without a trigger ends with CL_RETVAL_CONDITION_WAIT_TIMEOUT",
            first_done && report.first_wait == CL_RETVAL_CONDITION_WAIT_TIMEOUT);
      thread.trigger_event();
      thread.join();
      const auto elapsed = std::chrono::steady_clock::now() - start;
      CHECK(12, "a triggered event ends the second wait with CL_RETVAL_OK well before its timeout",
            report.second_wait == CL_RETVAL_OK && elapsed < std::chrono::seconds(4));
      CHECK(13, "each wait counts as an event call", ThreadAccess::event_count(thread) == 2);
      CHECK(14, "the thread ends in state ThreadState::EXIT, shown as \"d\"",
            thread.state() == ThreadState::EXIT && strcmp(thread.state_letter(), "d") == 0);
      thread.release();
   }

   /**
    * @brief THREAD-03: shutdown cancels the thread at its cancel test
    * @return nothing
    */
   void
   test_shutdown() {
      ocs::comm::Thread thread;
      ThreadReport report;
      CHECK(21, "the thread starts", thread.start("cancel thread", 1, cancel_thread_main,
                                                  user_cleanup, &report, ThreadType::USER1) == CL_RETVAL_OK);
      CHECK(22, "Thread::cancel() succeeds", thread.cancel() == CL_RETVAL_OK);
      CHECK(23, "the thread can be joined", thread.join() == CL_RETVAL_OK);
      CHECK(24, "the thread was cancelled before its loop ran out", report.loops < 500);
      CHECK(25, "the default cleanup function set state ThreadState::CANCELED, shown as \"c\"",
            thread.state() == ThreadState::CANCELED && strcmp(thread.state_letter(), "c") == 0);
      CHECK(26, "the user cleanup function ran", report.user_cleanup);
      CHECK(27, "the settings of the cancelled thread are cleaned up",
            thread.release() == CL_RETVAL_OK);
      // settings without a pthread: neither cancelled nor joined (CS-3262; before, both dereferenced nullptr)
      CHECK(28, "settings without a pthread are not shut down or joined",
            thread.cancel() == CL_RETVAL_THREAD_NOT_FOUND &&
            thread.join() == CL_RETVAL_THREAD_NOT_FOUND);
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
            no_conditions.wait_for_event(0, 1000) == CL_RETVAL_PARAMS &&
            no_conditions.trigger_event() == CL_RETVAL_PARAMS &&
            no_conditions.clear_events() == CL_RETVAL_PARAMS);
   }

   /**
    * @brief THREAD-05: state letters and rejected arguments
    * @return nothing
    */
   void
   test_states_and_arguments() {
      CHECK(41, "the state letters are r, w, d, s, c, m and ? for anything else",
            strcmp(ocs::comm::Thread::state_letter(ThreadState::RUNNING), "r") == 0 &&
            strcmp(ocs::comm::Thread::state_letter(ThreadState::WAITING), "w") == 0 &&
            strcmp(ocs::comm::Thread::state_letter(ThreadState::EXIT), "d") == 0 &&
            strcmp(ocs::comm::Thread::state_letter(ThreadState::STARTING), "s") == 0 &&
            strcmp(ocs::comm::Thread::state_letter(ThreadState::CANCELED), "c") == 0 &&
            strcmp(ocs::comm::Thread::state_letter(ThreadState::CREATOR), "m") == 0 &&
            strcmp(ocs::comm::Thread::state_letter(static_cast<ThreadState>(0)), "?") == 0);
      // the lifecycle is made of methods of ocs::comm::Thread now, which have no nullptr settings: checks 42 and 44
      // look at settings that were never set up instead, as the free functions did for them
      ocs::comm::Thread thread;
      CHECK(42, "settings that were never set up show \"?\"", strcmp(thread.state_letter(), "?") == 0);
      CHECK(43, "setup without a name is CL_RETVAL_PARAMS",
            thread.start(nullptr, 1, event_thread_main, nullptr, nullptr, ThreadType::USER1) == CL_RETVAL_PARAMS &&
            thread.adopt_calling_thread(nullptr, 1, ThreadType::USER1) == CL_RETVAL_PARAMS);
      CHECK(44, "settings that were never set up are not shut down or joined, and are cleaned up",
            thread.cancel() == CL_RETVAL_THREAD_NOT_FOUND && thread.join() == CL_RETVAL_THREAD_NOT_FOUND &&
            thread.release() == CL_RETVAL_OK);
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
      std::atomic<int> cancel_state_before{-1};          ///< cancel state before Thread::announce_startup()
      std::atomic<int> cancel_state_after{-1};           ///< cancel state after Thread::announce_startup()
      std::atomic<int> cancel_type_after{-1};            ///< cancel type after Thread::announce_startup()
      std::atomic<bool> own_config{false};               ///< Thread::current() returned the own settings
      std::atomic<bool> no_config_at_end{false};         ///< no thread config after Thread::announce_exit()
      std::atomic<int> wait_result{CL_RETVAL_UNKNOWN};   ///< result of the event wait
      std::atomic<bool> after_wait{false};               ///< the event wait returned
      std::atomic<bool> passed_testcancel{false};        ///< Thread::test_cancel() returned
      std::atomic<int> rounds{0};                        ///< rounds of a cancel loop
      std::atomic<int> sequence{0};                      ///< orders the cleanup handlers
      std::atomic<int> user_cleanup_seq{0};              ///< position of the user cleanup function, 0: did not run
      std::atomic<int> outer_cleanup_seq{0};             ///< position of the handler around the cancel test
      std::atomic<bool> user_saw_canceled{false};        ///< the user cleanup function saw state "c"
      std::atomic<bool> outer_saw_canceled{false};       ///< the handler around the cancel test saw state "c"
      std::atomic<int> component_id_before{-1};          ///< component thread id before Thread::announce_startup()
      std::atomic<int> component_id_after{-1};           ///< component thread id after Thread::announce_startup()
      std::string component_name_before;                 ///< component thread name before Thread::announce_startup()
      std::string component_name_after;                  ///< component thread name after Thread::announce_startup()
      std::string os_name;                               ///< OS thread name after Thread::announce_startup(), Linux
   };

   /** @brief The report of the thread a CS-3760 pin starts next
    *
    * Set before Thread::start(), which publishes it to the new thread; the thread copies it before it calls
    * Thread::announce_startup(), so the creator may set it for the next thread once the setup has returned. Used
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
    * @param letter the letter, see ocs::comm::Thread::state_letter()
    * @return true if Thread::state_letter() returns the letter
    */
   bool
   state_is(ocs::comm::Thread *thread, const char *letter) {
      return strcmp(thread->state_letter(), letter) == 0;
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
         setup_ret = creator.adopt_calling_thread("creator", 0, ThreadType::IJS_REGISTER);
         creator_state = state_is(&creator, "m");
         own_after_setup = ocs::comm::Thread::current() == &creator;
         no_pthread = creator.cancel() == CL_RETVAL_THREAD_NOT_FOUND &&
                      creator.join() == CL_RETVAL_THREAD_NOT_FOUND;
         // main thread registration of the interactive job support: Thread::announce_startup() on creator settings;
         // Thread::adopt_calling_thread() already disabled cancellation, enable it again so that check 85 shows what
         // Thread::announce_startup() itself does
         pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
         pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, nullptr);
         startup_ret = creator.announce_startup();
         running_after_startup = state_is(&creator, "r");
         own_after_startup = ocs::comm::Thread::current() == &creator;
         cancel_after = cancel_state_now();
         func_cleanup_ret = creator.announce_exit();
         exited = state_is(&creator, "d");
         no_config_after_cleanup = ocs::comm::Thread::current() == nullptr;
      });
      owner.join();
      CHECK(81, "Thread::adopt_calling_thread() fills creator settings, state \"m\"",
            setup_ret == CL_RETVAL_OK && creator_state);
      CHECK(82, "the creator settings become the thread config of the calling thread", own_after_setup);
      CHECK(83, "creator settings have no pthread: shutdown and join are CL_RETVAL_THREAD_NOT_FOUND", no_pthread);
      CHECK(84, "Thread::announce_startup() on creator settings succeeds, state \"r\", the thread config is kept",
            startup_ret == CL_RETVAL_OK && running_after_startup && own_after_startup);
      CHECK(85, "Thread::announce_startup() disables cancellation of the calling thread",
            cancel_after == PTHREAD_CANCEL_DISABLE);
      CHECK(86, "Thread::announce_exit() sets state \"d\" and unsets the thread config",
            func_cleanup_ret == CL_RETVAL_OK && exited && no_config_after_cleanup);
      CHECK(87, "the creator settings are cleaned up", creator.release() == CL_RETVAL_OK);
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
         config->announce_startup();
         report->cancel_state_after = cancel_state_now();
         report->cancel_type_after = cancel_type_now();
         report->wait_result = config->wait_for_event(LONG_WAIT_SECONDS, 0);
         report->after_wait = true;
         config->test_cancel();
         report->passed_testcancel = true;
         config->announce_exit();
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief THREAD-10: cancellation is disabled outside of Thread::test_cancel()
    * @return nothing
    */
   void
   test_cancel_state() {
      // Thread::set_current() alone, called by a fresh thread with settings made by another one
      ocs::comm::Thread creator;
      int before = -1;
      int after = -1;
      int type_after = -1;
      int set_ret = CL_RETVAL_UNKNOWN;
      bool own = false;
      std::thread owner([&creator] {
         creator.adopt_calling_thread("config owner", 0, ThreadType::USER1);
         ocs::comm::Thread::unset_current();
      });
      owner.join();
      std::thread fresh([&] {
         before = cancel_state_now();
         // a new thread is deferred already: switch to asynchronous so that check 92 can fail
         pthread_setcanceltype(PTHREAD_CANCEL_ASYNCHRONOUS, nullptr);
         set_ret = ocs::comm::Thread::set_current(&creator);
         after = cancel_state_now();
         type_after = cancel_type_now();
         own = ocs::comm::Thread::current() == &creator;
         ocs::comm::Thread::unset_current();
      });
      fresh.join();
      creator.release();
      CHECK(91, "a new thread starts with cancellation enabled", before == PTHREAD_CANCEL_ENABLE);
      CHECK(92, "Thread::set_current() stores the settings and disables cancellation, deferred",
            set_ret == CL_RETVAL_OK && own && after == PTHREAD_CANCEL_DISABLE &&
            type_after == PTHREAD_CANCEL_DEFERRED);

      ocs::comm::Thread thread;
      PinReport report;
      pin = &report;
      const int setup_ret = thread.start("cancel state", 1, cancel_state_main, nullptr, nullptr, ThreadType::USER1);
      CHECK(93, "a thread of Thread::start() has cancellation enabled until Thread::announce_startup()",
            setup_ret == CL_RETVAL_OK && report.cancel_state_before == PTHREAD_CANCEL_ENABLE);
      CHECK(94, "after Thread::announce_startup() cancellation is disabled and deferred",
            report.cancel_state_after == PTHREAD_CANCEL_DISABLE && report.cancel_type_after == PTHREAD_CANCEL_DEFERRED);
      // the thread shows "w" from just before its wait: a cancel sent now arrives before or during the wait, with
      // cancellation disabled either way
      const bool waiting = setup_ret == CL_RETVAL_OK && wait_until([&thread] { return state_is(&thread, "w"); });
      const int shutdown_ret = thread.cancel();
      thread.trigger_event();
      thread.join();
      CHECK(95, "a cancel sent while the thread waits for an event is accepted",
            waiting && shutdown_ret == CL_RETVAL_OK);
      CHECK(96, "the cancel does not end the wait, the trigger does with CL_RETVAL_OK",
            report.after_wait && report.wait_result == CL_RETVAL_OK);
      CHECK(97, "the cancel takes effect at the next Thread::test_cancel(), state \"c\"",
            report.after_wait && !report.passed_testcancel && state_is(&thread, "c"));
      thread.release();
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
    * @brief The handler THREAD-11 pushes around Thread::test_cancel(): records its position and the state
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
         config->announce_startup();
         while (report->rounds < MAX_PIN_ROUNDS) {
            pthread_cleanup_push(order_outer_cleanup, config);
               config->test_cancel();
            pthread_cleanup_pop(0);
            ++report->rounds;
            config->wait_for_event(5, 0);
         }
         config->announce_exit();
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
      const int setup_ret = thread.start("cleanup order", 1, order_main, order_user_cleanup, nullptr,
                                         ThreadType::USER1);
      // Thread::join() triggers the event, so a thread in its wait reaches the cancel test at once
      const int shutdown_ret = thread.cancel();
      const int join_ret = thread.join();
      CHECK(101, "the thread starts, is shut down and joined",
            setup_ret == CL_RETVAL_OK && shutdown_ret == CL_RETVAL_OK && join_ret == CL_RETVAL_OK);
      CHECK(102, "the user cleanup function runs first of the two and once; the default one ran before it: state \"c\"",
            report.user_cleanup_seq == 1 && report.user_saw_canceled);
      CHECK(103, "a handler pushed around Thread::test_cancel() runs after the user cleanup function",
            report.outer_cleanup_seq == 2 && report.outer_saw_canceled && report.sequence == 2);
      CHECK(104, "the thread was cancelled before its loop ran out and stays in state \"c\"",
            report.rounds < MAX_PIN_ROUNDS && state_is(&thread, "c"));
      thread.release();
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
         config->announce_startup();
         report->wait_result = config->wait_for_event(LONG_WAIT_SECONDS, 0);
         report->after_wait = true;
         config->announce_exit();
         report->no_config_at_end = ocs::comm::Thread::current() == nullptr;
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief THREAD-12: Thread::join() triggers the event itself
    * @return nothing
    */
   void
   test_join_triggers() {
      ocs::comm::Thread thread;
      PinReport report;
      pin = &report;
      const int setup_ret = thread.start("long wait", 1, long_wait_main, nullptr, nullptr, ThreadType::USER1);
      const bool waiting = setup_ret == CL_RETVAL_OK && wait_until([&thread] { return state_is(&thread, "w"); });
      const auto start = std::chrono::steady_clock::now();
      const int join_ret = thread.join();
      const auto elapsed = std::chrono::steady_clock::now() - start;
      CHECK(111, "the thread starts and waits for an event of up to 30 s", setup_ret == CL_RETVAL_OK && waiting);
      CHECK(112, "Thread::join() without a trigger or a shutdown returns long before the wait would time out",
            join_ret == CL_RETVAL_OK && elapsed < std::chrono::seconds(10));
      CHECK(113, "the join's own trigger ended the wait with CL_RETVAL_OK, the thread ended normally, state \"d\"",
            report.after_wait && report.wait_result == CL_RETVAL_OK && state_is(&thread, "d"));
      CHECK(114, "after Thread::announce_exit() the thread has no thread config", report.no_config_at_end);
      thread.release();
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
         config->announce_startup();
         report->component_name_after = component_get_thread_name();
         report->component_id_after = component_get_thread_id();
#if defined(__linux__)
         std::array<char, 32> os_name{};
         if (pthread_getname_np(pthread_self(), os_name.data(), os_name.size()) == 0) {
            report->os_name = os_name.data();
         }
#endif
         report->own_config = ocs::comm::Thread::current() == config;
         config->wait_for_event(LONG_WAIT_SECONDS, 0);
         config->announce_exit();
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
      const int setup_ret = thread.start(name, id, names_main, nullptr, nullptr, type);
      // without a pthread the join is CL_RETVAL_THREAD_NOT_FOUND and does nothing
      const int join_ret = thread.join();
      thread.release();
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
      CHECK(122, "Thread::announce_startup() gives a ThreadType::COMMLIB thread its name as component thread name",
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
         config->announce_startup();
         report->component_name_after = component_get_thread_name();
         report->component_id_after = component_get_thread_id();
         report->own_config = ocs::comm::Thread::current() == config;
         report->wait_result = config->wait_for_event(LONG_WAIT_SECONDS, 0);
         report->after_wait = true;
         config->test_cancel();
         report->passed_testcancel = true;
         config->announce_exit();
         report->no_config_at_end = ocs::comm::Thread::current() == nullptr;
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief THREAD-15: used settings set up again without Thread::release()
    * @return nothing
    */
   void
   test_resetup() {
      ocs::comm::Thread thread;
      PinReport first;
      PinReport second;
      pin = &first;
      const int first_setup = thread.start("pin_first", 1, resetup_main, resetup_user_cleanup, nullptr,
                                           ThreadType::COMMLIB);
      // a join without a shutdown: the thread passes its cancel test and ends normally
      const int first_join = thread.join();
      CHECK(141, "the first thread runs and ends normally in state \"d\", its user cleanup function does not run",
            first_setup == CL_RETVAL_OK && first_join == CL_RETVAL_OK && first.passed_testcancel &&
            state_is(&thread, "d") && resetup_user_cleanups == 0);
      CHECK(142, "after Thread::announce_exit() it has no thread config", first.no_config_at_end);

      // the used settings are set up again without Thread::release(): the setup replaces what they held
      pin = &second;
      const int second_setup = thread.start("pin_second", 2, resetup_main, nullptr, nullptr, ThreadType::COMMLIB);
      const bool second_started = second_setup == CL_RETVAL_OK && !state_is(&thread, "s");
      const int shutdown_ret = thread.cancel();
      const int join_ret = thread.join();
      CHECK(143, "the used settings are set up again without Thread::release()", second_started);
      CHECK(144, "the new thread runs with the new name and id and sees its settings as its thread config",
            second.component_name_after == "pin_second" && second.component_id_after == 2 && second.own_config);
      CHECK(145, "it is cancelled at its cancel test, the cleanup function of the first setup is gone",
            shutdown_ret == CL_RETVAL_OK && join_ret == CL_RETVAL_OK && second.after_wait &&
            !second.passed_testcancel && state_is(&thread, "c") && resetup_user_cleanups == 0);
      CHECK(146, "the settings are cleaned up", thread.release() == CL_RETVAL_OK);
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
         never = ocs::comm::Thread::current() == nullptr;
         own = first.adopt_calling_thread("key owner", 0, ThreadType::USER1) == CL_RETVAL_OK &&
               ocs::comm::Thread::current() == &first;
         // cl_com_cleanup_commlib() deletes the key of the thread configs at its end
         commlib_up = cl_com_setup_commlib(CL_NO_THREAD) == CL_RETVAL_OK;
         cl_com_cleanup_commlib();
         gone = ocs::comm::Thread::current() == nullptr;
         unset_ret = ocs::comm::Thread::unset_current();
         set_ret = ocs::comm::Thread::set_current(&first);
         // the next Thread::adopt_calling_thread() creates the key again
         again = second.adopt_calling_thread("key owner 2", 0, ThreadType::USER1) == CL_RETVAL_OK &&
                 ocs::comm::Thread::current() == &second;
         ocs::comm::Thread::unset_current();
      });
      owner.join();
      CHECK(151, "a thread that was never set up has no thread config", never);
      CHECK(152, "creator settings become the thread config of their thread", own);
      CHECK(153, "after cl_com_setup_commlib() and cl_com_cleanup_commlib() the thread has no thread config",
            commlib_up && gone);
      CHECK(154, "without the key, unset and set are CL_RETVAL_NOT_THREAD_SPECIFIC_INIT",
            unset_ret == CL_RETVAL_NOT_THREAD_SPECIFIC_INIT && set_ret == CL_RETVAL_NOT_THREAD_SPECIFIC_INIT);
      CHECK(155, "the next Thread::adopt_calling_thread() creates the key again", again);
      CHECK(156, "both settings are cleaned up",
            first.release() == CL_RETVAL_OK && second.release() == CL_RETVAL_OK);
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
       "Thread::start() starts the thread and returns only after it called Thread::announce_startup(); the settings "
       "hold a copy of the name and become the thread's own thread config",
       {"start ten threads", "trigger and join each", "clean up each"},
       "every thread is past its startup when setup returns, sees its own settings, ends in ThreadState::EXIT and is "
       "cleaned up",
       {}, {1, 2, 3, 4, 5, 6, 7, 8}, test_setup},
      {"THREAD-02", "waiting for a thread event (CS-3262)",
       "Thread::wait_for_event() times out without a trigger, returns at once on Thread::trigger_event(), and "
       "counts each call",
       {"start a thread that waits 50 ms, then up to 5 s", "trigger it after the first wait", "join it"},
       "the first wait times out, the second ends with CL_RETVAL_OK in less than 4 s, two event calls, state \"d\"",
       {}, {11, 12, 13, 14}, test_event},
      {"THREAD-03", "thread shutdown (CS-3262)",
       "Thread::cancel() cancels a thread at its next Thread::test_cancel(); the default and the user "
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
       "ocs::comm::Thread::state_letter() gives the state letters, and settings never set up or without a name "
       "are refused",
       {"convert every state", "set up without a name, call join, cleanup and shutdown on settings never set up"},
       "the letters are exact, no name is CL_RETVAL_PARAMS, settings never set up have no pthread",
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
       "Thread::adopt_calling_thread() fills settings for the calling thread, which the interactive job "
       "support then announces with Thread::announce_startup()",
       {"in a thread of its own: set up creator settings", "shut down and join them",
        "call Thread::announce_startup() and Thread::announce_exit() on them", "clean them up"},
       "state \"m\", thread config set, CL_RETVAL_THREAD_NOT_FOUND for shutdown and join, then \"r\" with "
       "cancellation disabled, then \"d\" without thread config",
       {}, {81, 82, 83, 84, 85, 86, 87}, test_creator_settings},
      {"THREAD-10", "cancellation outside of the cancel test (CS-3760)",
       "Thread::set_current() and Thread::announce_startup() disable cancellation; a cancel sent while the "
       "thread waits in Thread::wait_for_event() takes effect only at Thread::test_cancel()",
       {"set the thread config in a fresh thread", "start a thread that records its cancel state around its startup",
        "shut it down while it waits for an event, trigger it, join it"},
       "enabled before, disabled and deferred after; the wait ends by the trigger, the cancel test ends the thread",
       {}, {91, 92, 93, 94, 95, 96, 97}, test_cancel_state},
      {"THREAD-11", "order of the cleanup handlers on a cancel (CS-3760)",
       "on a cancel at Thread::test_cancel() the default cleanup function runs first, then the user cleanup "
       "function, then the handlers the thread pushed around the cancel test",
       {"start a thread with a user cleanup function and a handler around its cancel test", "shut it down and join it"},
       "the user cleanup function sees state \"c\" and runs before the outer handler, each once",
       {}, {101, 102, 103, 104}, test_cleanup_order},
      {"THREAD-12", "join triggers the event (CS-3760)",
       "Thread::join() triggers the thread's event before it joins, so a thread in a long wait ends without an "
       "explicit trigger",
       {"start a thread that waits up to 30 s for an event", "join it without trigger or shutdown"},
       "the join returns in less than 10 s, the wait ended with CL_RETVAL_OK, state \"d\", no thread config left",
       {}, {111, 112, 113, 114}, test_join_triggers},
      {"THREAD-13", "component thread name and id (CS-3760)",
       "Thread::announce_startup() sets name and id of a ThreadType::COMMLIB thread as its component thread name "
       "and id and leaves those of an application thread alone",
       {"start, join and clean up a ThreadType::COMMLIB thread", "the same for a ThreadType::USER1 thread"},
       "the commlib thread has the new name and id, the application thread the ones it had",
       {}, {121, 122, 123, 124}, test_component_names},
      {"THREAD-14", "OS thread name (CS-3760)",
       "Thread::announce_startup() sets the thread name, cut to 15 characters, as OS thread name (Linux only)",
       {"start a ThreadType::COMMLIB and a ThreadType::USER1 thread with names longer than 15 characters",
        "read the OS name in the thread"},
       "both OS names are the first 15 characters of the thread name",
       {}, {131, 132, 133}, test_os_thread_names},
      {"THREAD-15", "used settings set up again (CS-3760)",
       "Thread::start() on settings of an ended thread, without Thread::release(), replaces everything they held, "
       "the cleanup function included; Thread::announce_exit() unsets the thread config",
       {"start a thread with a user cleanup function, join it", "set the same settings up again without one",
        "shut the new thread down and join it", "clean the settings up"},
       "the second thread has the new name and id and is cancelled without running the old cleanup function",
       {}, {141, 142, 143, 144, 145, 146}, test_resetup},
      {"THREAD-16", "thread config after the commlib cleanup (CS-3760)",
       "Thread::current() is nullptr in a thread never set up and after cl_com_cleanup_commlib() deleted "
       "the key; the next Thread::adopt_calling_thread() creates the key again",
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
