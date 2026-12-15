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
 * @brief The initial lists of a mirror data store: a failure leads to a resync, the wait for them ends (CS-3550)
 *
 * qmaster waits for the initial lists of every mirror thread before it starts its other threads. An ADD event for
 * a calendar the total update already held failed the initial batch of a mirror, the data store never got ready
 * and qmaster waited forever. The test applies event lists as the mirror thread does, to the global data store,
 * with an event client that is set up but never registered: it needs no cluster.
 */

#include <atomic>
#include <cstdlib>
#include <initializer_list>
#include <string>

#include <pthread.h>
#include <unistd.h>

#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "evc/sge_event_client.h"
#include "mir/ocs_MirrorDataStore.h"
#include "mir/sge_mirror.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"

namespace {
   sge_evc_class_t *test_evc = nullptr;   ///< the unregistered event client of the test

   constexpr const char *CAL_A = "always_suspend";   ///< the calendar of the events
   constexpr const char *WEEK_OLD = "mon-sun=0-24=suspended";   ///< its week calendar in the total update
   constexpr const char *WEEK_NEW = "mon-fri=0-24=suspended";   ///< its week calendar in a modify event

   /** @brief A mirror that applies event lists given by the test; it never connects nor registers */
   class TestMirror : public ocs::MirrorDataStore {
   public:
      int registration_requests = 0;   ///< how often the mirror asked for a new registration

      /** @brief Construct the mirror for the global data store, with the event client of the test */
      TestMirror() : MirrorDataStore(ocs::DataStore::GLOBAL, LOCK_GLOBAL) {
         evc = test_evc;
      }

      /** @brief The test client belongs to main(), the mirror does not own it */
      ~TestMirror() override {
         evc = nullptr;
      }

      /** @brief Not used: the test does not connect */
      void init_connection() override {}
      /** @brief Not used: the test does not register */
      void init_event_mirror() override {}
      /**
       * @brief Not used: the test does not subscribe
       * @return true
       */
      bool subscribe_events() override { return true; }
      /**
       * @brief Not used: there are no sessions in the test
       * @param unique_id unused
       */
      void update_sessions_and_move_requests([[maybe_unused]] uint64_t unique_id) override {}

   protected:
      /** @brief Count the request instead of marking the client, whose registration state the test cannot see */
      void request_new_registration() override {
         registration_requests++;
      }
   };

   /**
    * @brief A calendar with a week calendar
    * @param week the week calendar
    * @return the calendar
    */
   ocs::tom::ElementPtr<ocs::tom::CAL>
   ocs_test_calendar(const char *week) {
      auto cal = ocs::tom::ElementPtr<ocs::tom::CAL>::create();
      cal->set<CAL_name>(CAL_A);
      cal->set<CAL_week_calendar>(week);
      return cal;
   }

   /**
    * @brief Append an event about the calendar to an event list, as the event master builds it
    * @param events the event list
    * @param type sgeE_CALENDAR_LIST, sgeE_CALENDAR_ADD or sgeE_CALENDAR_MOD
    * @param number the event number of the client
    * @param week the week calendar of the calendar the event carries
    */
   void
   ocs_test_add_event(const ocs::tom::List<ocs::tom::ET> events, const ev_event type, const uint32_t number,
                      const char *week) {
      auto event = ocs::tom::ElementPtr<ocs::tom::ET>::create();
      event->set<ET_unique_id>(number);
      event->set<ET_number>(number);
      event->set<ET_type>(type);
      if (type != sgeE_CALENDAR_LIST) {
         event->set<ET_strkey>(CAL_A);
      }
      auto objects = ocs::tom::ListPtr<ocs::tom::CAL>::create("Events", ocs::tom::Hashing::Off);
      objects->push_back(ocs_test_calendar(week));
      event->set<ET_new_version>(std::move(objects));
      events.push_back(std::move(event));
   }

   /**
    * @brief An event list: the total update of the calendars, holding the calendar, and an event after it
    * @param first_number the number of the list event, 1 for the first events of a registration
    * @param second the event after the list event, sgeE_CALENDAR_ADD or sgeE_CALENDAR_MOD
    * @return the event list
    */
   ocs::tom::ListPtr<ocs::tom::ET>
   ocs_test_events(const uint32_t first_number, const ev_event second) {
      auto events = ocs::tom::ListPtr<ocs::tom::ET>::create("Events", ocs::tom::Hashing::Off);
      ocs_test_add_event(*events, sgeE_CALENDAR_LIST, first_number, WEEK_OLD);
      ocs_test_add_event(*events, second, first_number + 1, WEEK_NEW);
      return events;
   }

   /**
    * @brief An event list with a modify event of the calendar only, as one of an older registration
    * @param number the number of the event, not 1
    * @return the event list
    */
   ocs::tom::ListPtr<ocs::tom::ET>
   ocs_test_mod_only(const uint32_t number) {
      auto events = ocs::tom::ListPtr<ocs::tom::ET>::create("Events", ocs::tom::Hashing::Off);
      ocs_test_add_event(*events, sgeE_CALENDAR_MOD, number, WEEK_NEW);
      return events;
   }

   /**
    * @brief How many calendars named CAL_A the master list of the global data store holds
    * @return the number
    */
   int
   ocs_test_count_cal() {
      int count = 0;
      for (const auto cal : ocs::DataStore::master_list<SGE_TYPE_CALENDAR>()) {
         if (std::string(cal.get<CAL_name>()) == CAL_A) {
            count++;
         }
      }
      return count;
   }

   /**
    * @brief The week calendar of the calendar CAL_A in the master list
    * @return the week calendar, empty if the list does not hold the calendar
    */
   std::string
   ocs_test_week() {
      const auto cal = ocs::DataStore::master_list<SGE_TYPE_CALENDAR>().find_first<CAL_name>(CAL_A);
      if (!cal || cal.get<CAL_week_calendar>() == nullptr) {
         return {};
      }
      return cal.get<CAL_week_calendar>();
   }

   std::atomic<int> wait_result{-1};   ///< result of block_till_initial_events_handled(), -1 while it blocks

   /**
    * @brief Wait for the initial events of a mirror, as the qmaster main thread does
    * @param arg the TestMirror
    * @return nullptr
    */
   void *
   ocs_test_wait_thread(void *arg) {
      auto *mirror = static_cast<TestMirror *>(arg);
      wait_result = mirror->block_till_initial_events_handled() ? 1 : 0;
      return nullptr;
   }

   /**
    * @brief Run block_till_initial_events_handled() in a thread and give it some seconds
    *
    * A waiter that does not return in time is cancelled, the old behaviour would let it wait forever.
    *
    * @param mirror the mirror
    * @param max_s how many seconds the waiter gets
    * @return 1 if the waiter returned true, 0 if it returned false, -1 if it still waited and was cancelled
    */
   int
   ocs_test_wait(TestMirror &mirror, const int max_s) {
      wait_result = -1;
      pthread_t waiter;
      if (pthread_create(&waiter, nullptr, ocs_test_wait_thread, &mirror) != 0) {
         return -1;
      }
      for (int i = 0; i < max_s * 100 && wait_result == -1; i++) {
         usleep(10000);
      }
      const int result = wait_result;
      if (result == -1) {
         pthread_cancel(waiter);
      }
      pthread_join(waiter, nullptr);
      return result;
   }

   /**
    * @brief An ADD event for a calendar the list event already brought fails, a MOD event is applied [T01-T04]
    * @return nothing; CHECK records the results
    */
   void
   test_duplicate_add_and_mod() {
      ocs::DataStore::free_master_list(SGE_TYPE_CALENDAR);
      auto events = ocs_test_events(1, sgeE_CALENDAR_ADD);
      CHECK(1, "a LIST event followed by an ADD of a calendar it holds is an error",
            sge_mirror_process_event_list(test_evc, *events) == SGE_EM_PROCESS_ERRORS);
      CHECK(2, "the calendar is held once, as the LIST event brought it",
            ocs_test_count_cal() == 1 && ocs_test_week() == WEEK_OLD);

      ocs::DataStore::free_master_list(SGE_TYPE_CALENDAR);
      events = ocs_test_events(1, sgeE_CALENDAR_MOD);
      CHECK(3, "a LIST event followed by a MOD of a calendar it holds is applied",
            sge_mirror_process_event_list(test_evc, *events) == SGE_EM_OK);
      CHECK(4, "the calendar is held once, as the MOD event changed it",
            ocs_test_count_cal() == 1 && ocs_test_week() == WEEK_NEW);
      ocs::DataStore::free_master_list(SGE_TYPE_CALENDAR);
   }

   /**
    * @brief The initial events make the data store ready [T05-T06]
    * @return nothing; CHECK records the results
    */
   void
   test_initial_events_ok() {
      ocs::DataStore::free_master_list(SGE_TYPE_CALENDAR);
      TestMirror mirror;
      mirror.set_initial_events_timeout(2);
      const auto events = ocs_test_events(1, sgeE_CALENDAR_MOD);
      CHECK(5, "the initial events are applied", mirror.apply_events(events) && mirror.registration_requests == 0);
      CHECK(6, "the waiter is released with true", ocs_test_wait(mirror, 5) == 1);
      ocs::DataStore::free_master_list(SGE_TYPE_CALENDAR);
   }

   /**
    * @brief A failed initial batch leads to a new registration, only its total update makes the store ready
    *        [T07-T11]
    * @return nothing; CHECK records the results
    */
   void
   test_initial_events_failed() {
      ocs::DataStore::free_master_list(SGE_TYPE_CALENDAR);
      TestMirror mirror;
      mirror.set_initial_events_timeout(1);

      const auto failing = ocs_test_events(1, sgeE_CALENDAR_ADD);
      const bool applied = mirror.apply_events(failing);
      CHECK(7, "the initial events with a duplicate ADD fail", !applied);
      CHECK(8, "the mirror asks for a new registration", mirror.registration_requests == 1);

      // an event still queued from the old registration is applied, but brings no total update
      const auto old_events = ocs_test_mod_only(3);
      const bool old_applied = mirror.apply_events(old_events);
      CHECK(9, "an event of the old registration does not make the data store ready",
            old_applied && ocs_test_wait(mirror, 3) == 0);

      // the total update of the new registration, numbered from 1 again
      const auto total_update = ocs_test_events(1, sgeE_CALENDAR_MOD);
      CHECK(10, "the total update of the new registration is applied", mirror.apply_events(total_update));
      CHECK(11, "it makes the data store ready, the waiter is released with true",
            ocs_test_wait(mirror, 5) == 1 && mirror.registration_requests == 1);
      ocs::DataStore::free_master_list(SGE_TYPE_CALENDAR);
   }

   /**
    * @brief A mirror whose initial lists fail with every registration gives up [T14-T15]
    *
    * MirrorDataStore::INITIAL_RESYNC_MAX is 3: three failures ask for a registration each, the fourth ends the
    * start.
    *
    * @return nothing; CHECK records the results
    */
   void
   test_initial_resync_limit() {
      ocs::DataStore::free_master_list(SGE_TYPE_CALENDAR);
      TestMirror mirror;
      mirror.set_initial_events_timeout(30);
      for (int i = 0; i < 4; i++) {
         ocs::DataStore::free_master_list(SGE_TYPE_CALENDAR);
         const auto failing = ocs_test_events(1, sgeE_CALENDAR_ADD);
         mirror.apply_events(failing);
      }
      CHECK(14, "three failed initial batches ask for a registration each, the fourth for none",
            mirror.registration_requests == 3);
      const uint64_t start = sge_get_gmt64();
      const int result = ocs_test_wait(mirror, 10);
      const uint64_t waited_s = sge_gmt64_to_gmt32(sge_get_gmt64() - start);
      CHECK(15, "the waiter returns false at once, without waiting for the bound", result == 0 && waited_s <= 2);
      ocs::DataStore::free_master_list(SGE_TYPE_CALENDAR);
   }

   /**
    * @brief A mirror that never gets its initial lists does not keep its waiter forever [T12-T13]
    * @return nothing; CHECK records the results
    */
   void
   test_initial_events_timeout() {
      TestMirror mirror;
      mirror.set_initial_events_timeout(1);
      const uint64_t start = sge_get_gmt64();
      const int result = ocs_test_wait(mirror, 10);
      const uint64_t waited_s = sge_gmt64_to_gmt32(sge_get_gmt64() - start);
      CHECK(12, "the waiter returns false after the bound", result == 0);
      CHECK(13, "it waited about as long as the bound", waited_s >= 1 && waited_s <= 5);
   }
}

/**
 * @brief Run the scenarios
 * @param argc argument count
 * @param argv argument vector
 * @return EXIT_SUCCESS if every check passed
 */
int
main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_mir_initial_events");
   ocs::module_test::install_gcs_model();
   ocs::DataStore::select_active_ds(ocs::DataStore::GLOBAL);

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   if (!sge_gdi2_evc_setup(&test_evc, EV_ID_ANY, &alp, "test_mir_initial_events")) {
      answer_list_output(&alp);
      DRETURN(EXIT_FAILURE);
   }
   sge_mirror_initialize(test_evc, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);

   const int ret = ocs::module_test::run(argc, argv, {
      {"MIRINIT-01", "an ADD of a held calendar fails, a MOD of it is applied (CS-3550)",
       "the mirror refuses an ADD event for an object its list holds; qmaster has to send a MOD for a calendar "
       "the event clients hold already",
       {"apply a LIST event with a calendar and an ADD of the same calendar",
        "apply a LIST event with a calendar and a MOD of the same calendar"},
       "the ADD is an error and leaves the calendar as listed, the MOD is applied",
       {}, {1, 2, 3, 4}, test_duplicate_add_and_mod},
      {"MIRINIT-02", "the initial events make the data store ready (CS-3550)",
       "the first event list a mirror applies without error makes its data store ready",
       {"apply the total update", "wait for the initial events"},
       "the events are applied without a new registration, the waiter gets true",
       {}, {5, 6}, test_initial_events_ok},
      {"MIRINIT-03", "a failed initial batch leads to a new registration (CS-3550)",
       "an error in the initial events leaves the data store not ready and makes the mirror register again; "
       "only the total update of the new registration makes the data store ready, an event of the old one not",
       {"apply a total update with a duplicate ADD", "apply a MOD event numbered 3",
        "apply a total update numbered from 1"},
       "the first list fails and asks for a registration once, the MOD does not make the store ready, the total "
       "update does",
       {}, {7, 8, 9, 10, 11}, test_initial_events_failed},
      {"MIRINIT-04", "the wait for the initial events is bounded (CS-3550)",
       "a mirror that never gets its initial lists keeps qmaster from starting; the waiter gives up after the "
       "bound and qmaster exits instead of waiting forever",
       {"set the bound to 1 second", "wait for the initial events of a mirror that gets none"},
       "the waiter returns false after about 1 second",
       {}, {12, 13}, test_initial_events_timeout},
      {"MIRINIT-05", "a mirror whose initial lists keep failing gives up (CS-3550)",
       "every registration costs a copy of all master lists; a failure that repeats with every total update ends "
       "the start after three registrations instead of asking again until the bound",
       {"apply four failing initial batches", "wait for the initial events"},
       "three registrations are asked for, the waiter returns false at once",
       {}, {14, 15}, test_initial_resync_limit},
   });

   // the client never registered: destroy it locally, a deregistration would try to reach a qmaster
   sge_evc_class_destroy(&test_evc);
   DRETURN(ret);
}
