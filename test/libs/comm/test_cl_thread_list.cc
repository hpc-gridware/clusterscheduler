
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
 * @brief Module test of the commlib thread list (CS-3262)
 *
 * Pinned the behaviour of cl_thread_list.cc before step 8b of the commlib redesign; since step 8i the list is an
 * ocs::comm::ThreadList on a std::list of std::unique_ptr:
 *   - TLIST-01 threads created through the list are found by id and by name, in creation order;
 *   - TLIST-02 two threads find each other through the list, one wakes the other;
 *   - TLIST-03 deleting a thread by id shuts it down and joins it, and a new thread can take its id;
 *   - TLIST-04 the rejected arguments, and remove() handing a thread over to the caller;
 *   - TLIST-05 deleting every thread empties the list, which can then be freed;
 *   - TLIST-06 a thread is found by its pthread (runs right after TLIST-02, while both threads live).
 *
 * CS-3760 step 1 pins what the conversion of the thread layer into classes must keep:
 *   - TLIST-07 a thread that never calls cl_thread_func_startup() times out after about 6 s, and create_thread()
 *     cancels and joins it;
 *   - TLIST-08 the scheduler pattern: the thread takes itself out of the list and frees its settings and the list
 *     from a cleanup handler while its creator joins a copy of its pthread.
 *
 * Every thread ends after about 5 s at the latest, so a missed shutdown fails a check instead of hanging.
 */

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include <pthread.h>
#include <unistd.h>

#include "comm/lists/cl_lists.h"

#include "ocs_module_test.h"

using ocs::comm::ThreadState;
using ocs::comm::ThreadType;

namespace {

   /** @brief Upper bound of the rounds of a test thread, about 5 s at 10 ms each */
   constexpr int MAX_ROUNDS = 500;

   /** @brief Thread 1 looks thread 2 up and triggers it only while this is set, in TLIST-02 and TLIST-06 */
   std::atomic<bool> partner_phase{true};

   /** @brief How many threads the test creates over all scenarios at most */
   constexpr int MAX_THREADS = 32;

   /** @brief What a test thread reports back; handed to it as user data */
   struct ThreadReport {
      std::atomic<int> rounds{0};          ///< rounds of the thread's loop
      std::atomic<int> triggered{0};       ///< events this thread triggered at its partner
      std::atomic<int> woken{0};           ///< waits that ended with a trigger
      std::atomic<bool> cleaned{false};    ///< the user cleanup function ran
      std::atomic<bool> found_self{false}; ///< ocs::comm::ThreadList::find_by_self() found the thread's own settings
   };

   /** @brief The list the test threads look each other up in */
   ocs::comm::ThreadList *thread_list = nullptr;

   /** @brief One report per created thread, handed out in creation order */
   std::array<ThreadReport, MAX_THREADS> reports;

   /** @brief The next unused entry of reports */
   int next_report = 0;

   /**
    * @brief The user cleanup function of every test thread
    * @param config the settings of the ending thread
    * @return nothing
    */
   void
   mark_cleaned(ocs::comm::Thread *config) {
      static_cast<ThreadReport *>(config->thread_user_data)->cleaned = true;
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
    * @brief Thread body: thread 1 wakes thread 2 through the list in each round, thread 2 counts the wake-ups
    *
    * Tests for a cancel at the top of each round and ends by itself after MAX_ROUNDS rounds.
    *
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   list_thread_main(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      auto *report = static_cast<ThreadReport *>(config->thread_user_data);
      pthread_cleanup_push(default_cleanup, config);
         cl_thread_func_startup(config);
         while (report->rounds < MAX_ROUNDS) {
            cl_thread_func_testcancel(config);
            ++report->rounds;
            if (!report->found_self) {
               pthread_t self = pthread_self();
               report->found_self = thread_list->find_by_self(&self) == config;
            }
            if (config->thread_id == 1 && partner_phase) {
               // no thread is deleted while partner_phase is set, so the pointer stays valid while it is used
               if (ocs::comm::Thread *partner = thread_list->find_by_id(2)) {
                  if (cl_thread_trigger_event(partner) == CL_RETVAL_OK) {
                     ++report->triggered;
                  }
               }
            }
            if (cl_thread_wait_for_event(config, 0, 10 * 1000) == CL_RETVAL_OK) {
               ++report->woken;
            }
         }
         cl_thread_func_cleanup(config);
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief Create a test thread in thread_list with the next free report
    * @param name the thread's name
    * @param id the thread's id
    * @param report receives the report of the thread, nullptr when none is left
    * @param settings receives the settings of the thread
    * @return the result of ocs::comm::ThreadList::create_thread(), CL_RETVAL_MALLOC when no report is left
    */
   int
   create_thread(const char *name, const int id, ThreadReport **report, ocs::comm::Thread **settings) {
      *report = nullptr;
      *settings = nullptr;
      if (next_report >= MAX_THREADS) {
         return CL_RETVAL_MALLOC;
      }
      *report = &reports[next_report++];
      return thread_list->create_thread(settings, name, id, list_thread_main, mark_cleaned,
                                        *report, ThreadType::USER1);
   }

   /**
    * @brief The ids of the threads in the list, in list order
    * @return the ids
    */
   std::vector<int>
   ids_in_list() {
      std::vector<int> ids;
      for (const ocs::comm::Thread *thread : thread_list->threads()) {
         ids.push_back(thread->thread_id);
      }
      return ids;
   }

   /** @brief The report of thread 1 as created in TLIST-01 */
   ThreadReport *first_report = nullptr;

   /** @brief The report of thread 2 as created in TLIST-01 */
   ThreadReport *second_report = nullptr;

   /**
    * @brief TLIST-01: create and look up
    * @return nothing
    */
   void
   test_create_and_lookup() {
      thread_list = new ocs::comm::ThreadList();
      CHECK(1, "a new list is empty", thread_list->size() == 0 && thread_list->first() == nullptr &&
                                      thread_list->threads().empty());
      ocs::comm::Thread *settings = nullptr;
      const int ret = create_thread("1st thread", 1, &first_report, &settings);
      CHECK(2, "create hands out the settings of the running thread",
            ret == CL_RETVAL_OK && settings != nullptr && settings->thread_id == 1 &&
            settings->thread_state != ThreadState::STARTING);
      ocs::comm::Thread *second = nullptr;
      CHECK(3, "a second thread is created", create_thread("2nd thread", 2, &second_report, &second) == CL_RETVAL_OK);
      CHECK(4, "the list holds both threads in creation order",
            thread_list->size() == 2 && (ids_in_list() == std::vector<int>{1, 2}) &&
            thread_list->first() == settings);

      ocs::comm::Thread *by_id = thread_list->find_by_id(1);
      char second_name[] = "2nd thread";
      ocs::comm::Thread *by_name = thread_list->find_by_name(second_name);
      char missing_name[] = "no thread";
      const bool none_found = thread_list->find_by_id(99) == nullptr &&
                              thread_list->find_by_name(missing_name) == nullptr &&
                              thread_list->find_by_name(nullptr) == nullptr;
      CHECK(5, "a thread is found by its id", by_id == settings && by_id->thread_name == "1st thread");
      CHECK(6, "a thread is found by its name", by_name != nullptr && by_name->thread_id == 2);
      CHECK(7, "an unknown id or name, and a nullptr name, find nothing", none_found);
   }

   /**
    * @brief TLIST-02: the threads find each other through the list
    * @return nothing
    */
   void
   test_partner_wakeup() {
      for (int i = 0; i < 500 && second_report->woken < 5; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(11, "thread 1 found thread 2 in the list and triggered it", first_report->triggered >= 5);
      CHECK(12, "thread 2 was woken by the triggers", second_report->woken >= 5);
   }

   /**
    * @brief TLIST-06: look a thread up by its pthread
    * @return nothing
    */
   void
   test_lookup_by_self() {
      if (first_report == nullptr || second_report == nullptr) {
         // TLIST-01 could not create the threads: the checks fail instead of reading through nullptr
         CHECK(51, "each thread finds its own settings by pthread_self()", false);
         CHECK(52, "the pthread of each listed thread leads to that thread's settings", false);
         CHECK(53, "the test thread, which is not in the list, finds nothing", false);
         CHECK(54, "a nullptr pthread finds nothing", false);
         return;
      }
      for (int i = 0; i < 500 && !(first_report->found_self && second_report->found_self); ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      CHECK(51, "each thread finds its own settings by pthread_self()",
            first_report->found_self && second_report->found_self);

      bool each_found = thread_list->size() == 2;
      for (ocs::comm::Thread *thread : thread_list->threads()) {
         each_found = each_found && thread_list->find_by_self(thread->thread_pointer.get()) == thread;
      }
      pthread_t self = pthread_self();
      ocs::comm::Thread *for_main = thread_list->find_by_self(&self);
      ocs::comm::Thread *for_nullptr = thread_list->find_by_self(nullptr);
      CHECK(52, "the pthread of each listed thread leads to that thread's settings", each_found);
      CHECK(53, "the test thread, which is not in the list, finds nothing", for_main == nullptr);
      CHECK(54, "a nullptr pthread finds nothing", for_nullptr == nullptr);
   }

   /**
    * @brief End the phase in which thread 1 triggers thread 2, before the first thread is deleted
    *
    * Thread 1 must not hold a pointer to thread 2 any more when that is deleted; two more rounds of thread 1 make
    * sure a lookup in flight has ended. Called before each scenario that deletes threads, a second call is cheap.
    *
    * @return nothing
    */
   void
   end_partner_phase() {
      if (!partner_phase.exchange(false) || first_report == nullptr) {
         return;
      }
      const int rounds = first_report->rounds;
      for (int i = 0; i < 500 && first_report->rounds < rounds + 2 && first_report->rounds < MAX_ROUNDS &&
                      !first_report->cleaned; ++i) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
   }

   /**
    * @brief TLIST-03: delete by id and create again
    * @return nothing
    */
   void
   test_delete_and_recreate() {
      end_partner_phase();
      bool all_deleted = true;
      bool all_cleaned = true;
      bool all_created = true;
      bool count_kept = true;
      for (int round = 0; round < 10; ++round) {
         ocs::comm::Thread *first = thread_list->first();
         const int id = first->thread_id;
         auto *report = static_cast<ThreadReport *>(first->thread_user_data);
         all_deleted = all_deleted && thread_list->delete_thread_by_id(id) == CL_RETVAL_OK;
         // the delete joins the thread, so its cleanup functions have run when it returns
         all_cleaned = all_cleaned && report->cleaned && report->rounds < MAX_ROUNDS;
         count_kept = count_kept && thread_list->size() == 1;
         ThreadReport *new_report = nullptr;
         ocs::comm::Thread *new_settings = nullptr;
         all_created = all_created && create_thread("new thread", id, &new_report, &new_settings) == CL_RETVAL_OK;
         count_kept = count_kept && thread_list->size() == 2;
      }
      CHECK(21, "every delete by id succeeds", all_deleted);
      CHECK(22, "every deleted thread was cancelled and joined before the delete returned", all_cleaned);
      CHECK(23, "every thread created in its place starts", all_created);
      CHECK(24, "the list holds one thread after each delete and two after each create", count_kept);
      const std::vector<int> ids = ids_in_list();
      CHECK(25, "each recreated thread goes to the end of the list, so ten rounds end in the order 1, 2",
            (ids == std::vector<int>{1, 2}));
   }

   /**
    * @brief TLIST-04: rejected arguments and a cleanup of a list that holds threads
    * @return nothing
    */
   void
   test_arguments() {
      end_partner_phase();
      CHECK(31, "deleting an unknown id is CL_RETVAL_PARAMS and changes nothing",
            thread_list->delete_thread_by_id(99) == CL_RETVAL_PARAMS &&
            thread_list->size() == 2);
      ocs::comm::Thread not_in_list{};
      CHECK(32, "removing or deleting settings the list does not hold finds nothing",
            thread_list->remove(&not_in_list) == nullptr &&
            thread_list->delete_thread(&not_in_list) == CL_RETVAL_THREAD_NOT_FOUND &&
            thread_list->delete_thread_without_join(&not_in_list) == CL_RETVAL_THREAD_NOT_FOUND &&
            thread_list->size() == 2);
      CHECK(33, "deleting nullptr settings is CL_RETVAL_PARAMS",
            thread_list->delete_thread(nullptr) == CL_RETVAL_PARAMS &&
            thread_list->delete_thread_without_join(nullptr) == CL_RETVAL_PARAMS &&
            thread_list->remove(nullptr) == nullptr);
      ocs::comm::Thread *settings = nullptr;
      CHECK(34, "create without settings pointer, name or start routine is CL_RETVAL_PARAMS",
            thread_list->create_thread(nullptr, "x", 9, list_thread_main, nullptr, nullptr,
                                       ThreadType::USER1) == CL_RETVAL_PARAMS &&
            thread_list->create_thread(&settings, nullptr, 9, list_thread_main, nullptr,
                                       nullptr, ThreadType::USER1) == CL_RETVAL_PARAMS &&
            thread_list->create_thread(&settings, "x", 9, nullptr, nullptr, nullptr,
                                       ThreadType::USER1) == CL_RETVAL_PARAMS &&
            settings == nullptr && thread_list->size() == 2);

      // remove() hands the settings over without stopping the thread; the test then ends it and starts a new one
      ocs::comm::Thread *last = thread_list->threads().back();
      const int last_id = last->thread_id;
      auto *last_report = static_cast<ThreadReport *>(last->thread_user_data);
      std::unique_ptr<ocs::comm::Thread> owned = thread_list->remove(last);
      const bool removed =
              owned.get() == last && thread_list->size() == 1 && thread_list->find_by_id(last_id) == nullptr;
      const bool still_running = !last_report->cleaned;
      cl_thread_shutdown(owned.get());
      cl_thread_join(owned.get());
      cl_thread_cleanup(owned.get());
      owned.reset();
      ThreadReport *new_report = nullptr;
      ocs::comm::Thread *new_settings = nullptr;
      const bool recreated = create_thread("new thread", last_id, &new_report, &new_settings) == CL_RETVAL_OK &&
                             thread_list->size() == 2;
      CHECK(35, "remove() hands a listed thread over to the caller, the thread keeps running",
            removed && still_running && recreated);
   }

   /**
    * @brief TLIST-05: delete every thread and clean up
    * @return nothing
    */
   void
   test_delete_all() {
      end_partner_phase();
      bool all_deleted = true;
      bool all_cleaned = true;
      int deleted = 0;
      while (ocs::comm::Thread *thread = thread_list->first()) {
         auto *report = static_cast<ThreadReport *>(thread->thread_user_data);
         all_deleted = all_deleted && thread_list->delete_thread(thread) == CL_RETVAL_OK;
         all_cleaned = all_cleaned && report->cleaned;
         if (++deleted > 2) {
            break; // the list held two threads, a third would mean a delete did not remove its thread
         }
      }
      CHECK(41, "both threads are deleted, cancelled and joined", all_deleted && all_cleaned && deleted == 2);
      CHECK(42, "the list is empty", thread_list->size() == 0 &&
                                     thread_list->first() == nullptr);
      const bool empty_before = thread_list->size() == 0 && thread_list->threads().empty();
      delete thread_list;
      thread_list = nullptr;
      CHECK(43, "the list is empty when it is freed", empty_before);
   }

   // ---------------------------------------------------------------------------------------------------------------
   // CS-3760 step 1: pins of the thread list before the thread layer is converted into classes
   // ---------------------------------------------------------------------------------------------------------------

   /** @brief What the thread of TLIST-07 reports back */
   struct NeverStartedReport {
      std::atomic<bool> body_ran{false};    ///< the thread body ran
      std::atomic<bool> cancelled{false};   ///< the thread was cancelled, its cleanup handler ran
   };

   /** @brief The report of the thread of TLIST-07 */
   NeverStartedReport never_started;

   /**
    * @brief Cleanup handler of the thread of TLIST-07
    * @param arg unused
    * @return nothing
    */
   void
   mark_never_started_cancelled([[maybe_unused]] void *arg) {
      never_started.cancelled = true;
   }

   /**
    * @brief Thread body of TLIST-07: never calls cl_thread_func_startup() and sleeps at a cancellation point
    *
    * A new pthread has cancellation enabled until cl_thread_func_startup(), so the cancel of
    * ocs::comm::ThreadList::create_thread() ends it in sleep(). Without a cancel it gives up after about 60 s,
    * so a failing check does not hang the test.
    *
    * @param t_conf the thread's settings, unused
    * @return nullptr
    */
   void *
   never_starting_main([[maybe_unused]] void *t_conf) {
      pthread_cleanup_push(mark_never_started_cancelled, nullptr);
         never_started.body_ran = true;
         for (int i = 0; i < 60; ++i) {
            sleep(1);
         }
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief TLIST-07: a thread that never announces its startup
    *
    * Costs about 6 s: cl_thread_setup() polls the startup 60 times for 100 ms before it gives up, and nothing
    * shortens that without reaching into the settings.
    *
    * @return nothing
    */
   void
   test_start_timeout() {
      ocs::comm::ThreadList list;
      ocs::comm::Thread *settings = nullptr;
      const auto start = std::chrono::steady_clock::now();
      const int ret = list.create_thread(&settings, "never started", 1, never_starting_main, nullptr, nullptr,
                                         ThreadType::USER1);
      const auto elapsed = std::chrono::steady_clock::now() - start;
      CHECK(61, "a thread that never calls cl_thread_func_startup() fails with CL_RETVAL_THREAD_START_TIMEOUT",
            ret == CL_RETVAL_THREAD_START_TIMEOUT && never_started.body_ran);
      CHECK(62, "the creator waits about 6 s for it, not less than 5 s",
            elapsed >= std::chrono::seconds(5) && elapsed < std::chrono::seconds(30));
      CHECK(63, "create_thread() cancelled and joined the thread before it returned", never_started.cancelled);
      CHECK(64, "nothing is handed out and the list stays empty", settings == nullptr && list.size() == 0);
   }

   /** @brief Rounds of the thread of TLIST-08, 20 ms each, so that it ends by itself after about 30 s */
   constexpr int SELF_REMOVAL_ROUNDS = 1500;

   /** @brief What the thread of TLIST-08 reports back */
   struct SelfRemovalReport {
      std::atomic<int> rounds{0};                          ///< rounds of the thread's loop
      std::atomic<bool> handler_ran{false};                ///< the self removal handler ran to its end
      std::atomic<bool> saw_canceled{false};               ///< the handler saw state "c"
      std::atomic<bool> config_unset{false};               ///< no thread config after cl_thread_unset_thread_config()
      std::atomic<int> delete_result{CL_RETVAL_UNKNOWN};   ///< result of delete_thread_without_join()
      std::atomic<bool> list_empty{false};                 ///< the list was empty after the delete
   };

   /** @brief The report of the thread of TLIST-08 */
   SelfRemovalReport self_removal;

   /** @brief The list of TLIST-08; the thread frees it from its cleanup handler, as the scheduler frees its pool */
   ocs::comm::ThreadList *self_removal_list = nullptr;

   /**
    * @brief Cleanup handler of TLIST-08, after sge_scheduler_cleanup_thread(): the dying thread unsets its thread
    *        config, takes itself out of the list without join, frees its settings and the list
    * @param t_conf the settings of the dying thread; freed here, not used afterwards
    * @return nothing
    */
   void
   self_removal_cleanup(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      self_removal.saw_canceled = strcmp(cl_thread_get_state(config), "c") == 0;
      cl_thread_unset_thread_config();
      self_removal.config_unset = cl_thread_get_thread_config() == nullptr;
      self_removal.delete_result = self_removal_list->delete_thread_without_join(self_removal_list->first());
      self_removal.list_empty = self_removal_list->size() == 0;
      delete self_removal_list;
      self_removal_list = nullptr;
      self_removal.handler_ran = true;
   }

   /**
    * @brief Thread body of TLIST-08: a cancel loop with the self removal handler around the cancel test
    *
    * No handler is pushed around the whole body: once the self removal handler ran, the settings are gone.
    *
    * @param t_conf the thread's settings
    * @return nullptr
    */
   void *
   self_removal_main(void *t_conf) {
      auto *config = static_cast<ocs::comm::Thread *>(t_conf);
      cl_thread_func_startup(config);
      while (self_removal.rounds < SELF_REMOVAL_ROUNDS) {
         pthread_cleanup_push(self_removal_cleanup, config);
            cl_thread_func_testcancel(config);
         pthread_cleanup_pop(0);
         ++self_removal.rounds;
         cl_thread_wait_for_event(config, 0, 20 * 1000);
      }
      cl_thread_func_cleanup(config);
      return nullptr;
   }

   /**
    * @brief TLIST-08: the scheduler pattern, a thread that removes and frees itself while its creator joins it
    * @return nothing
    */
   void
   test_self_removal() {
      self_removal_list = new ocs::comm::ThreadList();
      ocs::comm::Thread *settings = nullptr;
      const int ret = self_removal_list->create_thread(&settings, "self removal", 1, self_removal_main, nullptr,
                                                       nullptr, ThreadType::SCHEDULER);
      const bool created = ret == CL_RETVAL_OK && settings != nullptr;
      bool cancelled = false;
      bool joined = false;
      void *result = nullptr;
      if (created) {
         // copied before the cancel, as sge_scheduler_terminate() does; direct field access, an accessor once the
         // fields become private in the lifecycle step of CS-3760
         const pthread_t thread = *(settings->thread_pointer);
         cancelled = pthread_cancel(thread) == 0;
         joined = pthread_join(thread, &result) == 0;
      }
      CHECK(71, "the thread is created in a list of its own", created);
      CHECK(72, "its copied pthread is cancelled and joined, it ended by the cancel",
            cancelled && joined && result == PTHREAD_CANCELED);
      CHECK(73, "the handler around cl_thread_func_testcancel() ran after the default cleanup function, state \"c\"",
            self_removal.handler_ran && self_removal.saw_canceled);
      CHECK(74, "cl_thread_unset_thread_config() in the handler leaves the thread without thread config",
            self_removal.config_unset);
      CHECK(75, "the dying thread takes itself out of the list with delete_thread_without_join()",
            self_removal.delete_result == CL_RETVAL_OK && self_removal.list_empty);
      CHECK(76, "the dying thread freed the list", self_removal_list == nullptr);
      if (self_removal_list != nullptr) {
         // the thread did not free the list; it ended or was never started, and is joined if it ran
         if (created) {
            self_removal_list->delete_thread_without_join(settings);
         }
         delete self_removal_list;
         self_removal_list = nullptr;
      }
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
      {"TLIST-01", "thread list create and look up (CS-3262)",
       "ocs::comm::ThreadList::create_thread() starts a thread and appends it; the list finds it by id and by name",
       {"set up the list", "create two threads", "look them up by id and name, and look up unknown ones"},
       "both threads run and are listed in creation order, the lookups find the right one or nothing",
       {}, {1, 2, 3, 4, 5, 6, 7}, test_create_and_lookup},
      {"TLIST-02", "threads find each other through the list (CS-3262)",
       "a thread that looks its partner up in the list can wake it with cl_thread_trigger_event()",
       {"wait up to 5 s until thread 2 was woken five times"},
       "thread 1 triggered and thread 2 was woken at least five times",
       {}, {11, 12}, test_partner_wakeup},
      {"TLIST-06", "thread list look up by pthread (CS-3262)",
       "ocs::comm::ThreadList::find_by_self() returns the settings of the thread whose pthread it is given; before "
       "the fix it returned the first thread that was not that thread",
       {"let each of the two threads look itself up by pthread_self()",
        "look up each listed thread by its pthread, the test thread and nullptr"},
       "each lookup finds the thread itself, the test thread and nullptr find nothing",
       {}, {51, 52, 53, 54}, test_lookup_by_self},
      {"TLIST-03", "thread list delete by id and create again (CS-3262)",
       "ocs::comm::ThreadList::delete_thread_by_id() removes the thread, cancels it and joins it before it returns; "
       "a new thread can take the id",
       {"ten times: delete the first thread by id and create a new thread with that id"},
       "every delete and create succeeds, every deleted thread ran its cleanup early, the list holds ids 1 and 2",
       {}, {21, 22, 23, 24, 25}, test_delete_and_recreate},
      {"TLIST-04", "thread list arguments and cleanup of a full list (CS-3262)",
       "the thread list rejects unknown ids, foreign settings and nullptr arguments; remove() hands a thread over "
       "without shutting it down",
       {"delete an unknown id and foreign settings", "delete and create with nullptr arguments",
        "remove the last thread, end it, create a new one with its id"},
       "CL_RETVAL_PARAMS, CL_RETVAL_THREAD_NOT_FOUND and nullptr, the list is unchanged; the removed thread ran on",
       {}, {31, 32, 33, 34, 35}, test_arguments},
      {"TLIST-05", "thread list delete all and cleanup (CS-3262)",
       "ocs::comm::ThreadList::delete_thread() shuts down and joins each thread; the empty list is freed",
       {"delete the first thread until the list is empty", "clean up the list"},
       "two deletes, every thread cleaned up, the list freed and the pointer nullptr",
       {}, {41, 42, 43}, test_delete_all},
      {"TLIST-07", "thread that never starts (CS-3760)",
       "cl_thread_setup() gives up on a thread that never calls cl_thread_func_startup() after about 6 s; "
       "ocs::comm::ThreadList::create_thread() then cancels and joins it, which works because cancellation is still "
       "enabled before the startup",
       {"create a thread that sleeps at a cancellation point and never announces its startup"},
       "CL_RETVAL_THREAD_START_TIMEOUT after 5 to 30 s, the thread was cancelled and joined, the list is empty",
       {}, {61, 62, 63, 64}, test_start_timeout},
      {"TLIST-08", "thread that frees itself from its cleanup handler (CS-3760)",
       "as the scheduler does, a cancelled thread unsets its thread config, removes and frees its settings with "
       "delete_thread_without_join() and frees the list from its cleanup handler, while the creator joins a copy of "
       "its pthread",
       {"create the thread in a list of its own", "copy its pthread, cancel and join it"},
       "the join succeeds with PTHREAD_CANCELED, the handler ran in state \"c\", removed the thread and freed the list",
       {}, {71, 72, 73, 74, 75, 76}, test_self_removal},
   });
}
