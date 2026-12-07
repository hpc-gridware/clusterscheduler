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
 * @brief The cleanup handlers of a cancelled mirror thread free the data store under the store's own lock
 *
 * A mirror thread that is cancelled frees its master lists in the pthread cleanup handlers of
 * ocs::MirrorDataStore. Readers of the data store hold the lock of the concrete store, which for a subclass with
 * a lock of its own is not the global SGE lock. The test cancels a mirror thread while a reader holds such a
 * lock and checks that the lists are not freed before the reader lets go (CS-3246).
 */

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>

#include <pthread.h>
#include <unistd.h>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"

#include "mir/ocs_MirrorDataStore.h"

#include "ocs_test_model.h"

namespace {
   /** @brief A mirror whose data store is secured by a mutex of its own, like the client side store */
   class TestMirror : public ocs::MirrorDataStore {
   public:
      std::mutex store_mutex;              ///< the lock the readers of this store take
      std::atomic<int> cleanup_locks{0};   ///< how often lock() was called (by the cleanup handlers)

      /** @brief Construct the mirror for the global data store */
      TestMirror() : MirrorDataStore(ocs::DataStore::GLOBAL, LOCK_GLOBAL) {}

      /** @brief Not used: the test thread does not connect */
      void init_connection() override {}
      /** @brief Not used: the test thread does not register */
      void init_event_mirror() override {}
      /**
       * @brief Not used: the test thread does not subscribe
       * @return always true
       */
      bool subscribe_events() override { return true; }
      /**
       * @brief Not used: there are no sessions in the test
       * @param unique_id unused
       */
      void update_sessions_and_move_requests([[maybe_unused]] uint64_t unique_id) override {}

      /**
       * @brief Lock the store's own mutex
       * @return always true
       */
      bool lock() override {
         store_mutex.lock();
         ++cleanup_locks;
         return true;
      }

      /** @brief Unlock the store's own mutex */
      void unlock() override {
         store_mutex.unlock();
      }
   };

   std::atomic<bool> mirror_running{false};   ///< set once the mirror thread has pushed its cleanup handlers

   /**
    * @brief A mirror thread reduced to its cancellation point, with the cleanup handlers of MirrorDataStore::main()
    * @param arg the TestMirror
    * @return never returns normally, the thread ends by cancellation
    */
   void *ocs_test_mirror_thread(void *arg) {
      auto *mirror = static_cast<TestMirror *>(arg);
      ocs::DataStore::select_active_ds(ocs::DataStore::GLOBAL);
      pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);
      pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, nullptr);
      bool cancelled = false;
      pthread_cleanup_push(ocs::MirrorDataStore::thread_cleanup_data_store, static_cast<void *>(mirror));
      pthread_cleanup_push(ocs::MirrorDataStore::thread_cleanup_event_client, static_cast<void *>(mirror));
      mirror_running = true;
      while (!cancelled) {
         pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
         pthread_testcancel();
         pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);
         usleep(1000);
      }
      pthread_cleanup_pop(0);
      pthread_cleanup_pop(0);
      return nullptr;
   }

   /**
    * @brief Does the global data store hold a calendar master list?
    * @return true if the slot holds a list
    */
   bool ocs_test_has_list() {
      return *ocs::DataStore::master_list_slot(SGE_TYPE_CALENDAR) != nullptr;
   }
}

/**
 * @brief Cancel a mirror thread while a reader holds the store's lock
 * @return EXIT_SUCCESS if the lists were freed only after the reader let go
 */
int main() {
   DENTER_MAIN(TOP_LAYER, "test_mir_cleanup_lock");
   ocs::module_test::install_gcs_model();
   ocs::DataStore::select_active_ds(ocs::DataStore::GLOBAL);

   int ret = EXIT_SUCCESS;
   TestMirror mirror;
   mirror.store_mutex.lock();
   ocs::DataStore::master_list_create<SGE_TYPE_CALENDAR>("test calendars");
   mirror.store_mutex.unlock();

   pthread_t thread;
   if (pthread_create(&thread, nullptr, ocs_test_mirror_thread, &mirror) != 0) {
      printf("FAILED: cannot create the mirror thread\n");
      DRETURN(EXIT_FAILURE);
   }
   while (!mirror_running) {
      usleep(1000);
   }

   // the reader holds the store's lock while the mirror is cancelled
   mirror.store_mutex.lock();
   pthread_cancel(thread);
   usleep(300000);
   if (!ocs_test_has_list()) {
      printf("FAILED: the cleanup handlers freed the master lists while a reader held the store's lock\n");
      ret = EXIT_FAILURE;
   }
   mirror.store_mutex.unlock();

   pthread_join(thread, nullptr);
   if (ocs_test_has_list()) {
      printf("FAILED: the cleanup handlers did not free the master lists\n");
      ret = EXIT_FAILURE;
   }
   if (mirror.cleanup_locks != 2) {
      printf("FAILED: the cleanup handlers took the store's lock %d times instead of 2\n", mirror.cleanup_locks.load());
      ret = EXIT_FAILURE;
   }

   if (ret == EXIT_SUCCESS) {
      printf("test_mir_cleanup_lock: OK\n");
   }
   DRETURN(ret);
}
