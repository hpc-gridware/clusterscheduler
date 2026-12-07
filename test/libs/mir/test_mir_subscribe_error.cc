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
 * @brief A subscription that cannot be made is reported, and a mirror data store does not get ready (CS-3380)
 *
 * sge_mirror_subscribe() reports an object type that is no type and a filter that cannot be packed. A mirror data
 * store whose subscribe_events() fails marks its start as failed: the thread that waits for the initial events is
 * released and told so, instead of waiting forever. The test needs no cluster: the event client is set up but never
 * registered.
 */

#include <atomic>
#include <cstdlib>

#include <pthread.h>
#include <unistd.h>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/detail/ocs_WhereP.h"

#include "evc/sge_event_client.h"
#include "mir/ocs_MirrorDataStore.h"
#include "mir/sge_mirror.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"

namespace {
   sge_evc_class_t *test_evc = nullptr;   ///< the unregistered event client of the test

   /** @brief A mirror whose subscription result is chosen by the test; it never connects nor registers */
   class TestMirror : public ocs::MirrorDataStore {
   public:
      bool subscribe_result = true;   ///< what subscribe_events() returns

      /** @brief Construct the mirror for the global data store */
      TestMirror() : MirrorDataStore(ocs::DataStore::GLOBAL, LOCK_GLOBAL) {}

      /** @brief Not used: the test does not connect */
      void init_connection() override {}
      /** @brief Not used: the test does not register */
      void init_event_mirror() override {}
      /**
       * @brief Pretend to subscribe
       * @return the result chosen by the test
       */
      bool subscribe_events() override { return subscribe_result; }
      /**
       * @brief Not used: there are no sessions in the test
       * @param unique_id unused
       */
      void update_sessions_and_move_requests([[maybe_unused]] uint64_t unique_id) override {}

      /**
       * @brief Run the subscription step of the mirror thread, as main() does before its first commit
       * @return the result of start_subscriptions()
       */
      bool start() { return start_subscriptions("test mirror"); }
   };

   std::atomic<int> wait_result{-1};   ///< result of block_till_initial_events_handled(), -1 while it blocks

   /**
    * @brief Wait for the initial events of a mirror, as the qmaster main thread does
    * @param arg the TestMirror
    * @return nullptr
    */
   void *ocs_test_wait_thread(void *arg) {
      auto *mirror = static_cast<TestMirror *>(arg);
      wait_result = mirror->block_till_initial_events_handled() ? 1 : 0;
      return nullptr;
   }

   /**
    * @brief Valid subscriptions succeed [T01-T02]
    * @return nothing; CHECK records the results
    */
   void test_valid_subscriptions() {
      CHECK(1, "a single object type without filter is subscribed",
            sge_mirror_subscribe(test_evc, SGE_TYPE_JOB, nullptr, nullptr, nullptr, nullptr, nullptr) == SGE_EM_OK);
      CHECK(2, "all object types are subscribed",
            sge_mirror_subscribe(test_evc, SGE_TYPE_ALL, nullptr, nullptr, nullptr, nullptr, nullptr) == SGE_EM_OK);
   }

   /**
    * @brief An object type that is no type and a filter that cannot be packed are reported [T03-T04]
    * @return nothing; CHECK records the results
    */
   void test_invalid_subscriptions() {
      CHECK(3, "SGE_TYPE_NONE is refused with SGE_EM_BAD_ARG",
            sge_mirror_subscribe(test_evc, SGE_TYPE_NONE, nullptr, nullptr, nullptr, nullptr, nullptr) ==
               SGE_EM_BAD_ARG);

      // a condition with an operator that does not exist cannot be packed into the subscription
      ocs::tom::WhereData broken{};
      broken.op = 9999;
      CHECK(4, "a filter that cannot be packed is refused with SGE_EM_BAD_ARG",
            sge_mirror_subscribe(test_evc, SGE_TYPE_JOB, nullptr, nullptr, nullptr, &broken, nullptr) ==
               SGE_EM_BAD_ARG);
   }

   /**
    * @brief A failed subscription releases the thread that waits for the data store [T05-T07]
    * @return nothing; CHECK records the results
    */
   void test_mirror_start_failed() {
      TestMirror mirror;
      mirror.subscribe_result = false;

      wait_result = -1;
      pthread_t waiter;
      const bool created = pthread_create(&waiter, nullptr, ocs_test_wait_thread, &mirror) == 0;
      CHECK(5, "the waiting thread is created", created);
      if (!created) {
         return;
      }
      usleep(100000);
      const bool blocked_before = wait_result == -1;

      const bool started = mirror.start();
      // block_till_initial_events_handled() polls every 25 ms
      for (int i = 0; i < 200 && wait_result == -1; i++) {
         usleep(10000);
      }
      const int result = wait_result;
      if (result == -1) {
         // the old behaviour: the waiter would block forever, end it to finish the test
         pthread_cancel(waiter);
      }
      pthread_join(waiter, nullptr);

      CHECK(6, "start_subscriptions() reports the failed subscription", !started);
      CHECK(7, "the waiter blocked until then, and is released with false",
            blocked_before && result == 0);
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
   DENTER_MAIN(TOP_LAYER, "test_mir_subscribe_error");
   ocs::module_test::install_gcs_model();
   ocs::DataStore::select_active_ds(ocs::DataStore::GLOBAL);

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   if (!sge_gdi2_evc_setup(&test_evc, EV_ID_ANY, &alp, "test_mir_subscribe_error")) {
      answer_list_output(&alp);
      DRETURN(EXIT_FAILURE);
   }
   sge_mirror_initialize(test_evc, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);

   const int ret = ocs::module_test::run(argc, argv, {
      {"MIRSUB-01", "valid subscriptions succeed",
       "sge_mirror_subscribe() returns SGE_EM_OK for a single type and for all types; types without events are "
       "skipped (CS-3380)",
       {"subscribe SGE_TYPE_JOB", "subscribe SGE_TYPE_ALL"},
       "both return SGE_EM_OK",
       {}, {1, 2}, test_valid_subscriptions},
      {"MIRSUB-02", "an invalid type and a broken filter are refused (CS-3373)",
       "sge_mirror_subscribe() reports what cannot be subscribed, the callers stop their start on it",
       {"subscribe SGE_TYPE_NONE", "subscribe SGE_TYPE_JOB with a condition of an unknown operator"},
       "both return SGE_EM_BAD_ARG",
       {}, {3, 4}, test_invalid_subscriptions},
      {"MIRSUB-03", "a mirror data store whose subscription fails does not get ready (CS-3380)",
       "the qmaster main thread waits for the initial events of every mirror; a failed subscription releases it "
       "with false, so qmaster does not start, instead of waiting forever",
       {"start a thread waiting for the initial events", "run the subscription step with a failing "
        "subscribe_events()"},
       "the step reports false, the waiter blocked before and returns false",
       {}, {5, 6, 7}, test_mirror_start_failed},
   });

   // the client never registered: destroy it locally, a deregistration would try to reach a qmaster
   sge_evc_class_destroy(&test_evc);
   DRETURN(ret);
}
