#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024,2026 HPC-Gridware GmbH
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
 * @brief Declarations for mirroring one mirroring thread per snapshot data store
 *
 * @see ocs_MirrorDataStore.cc
 */

#include <string>
#include "pthread.h"

#include "uti/sge_lock.h"

#include "sgeobj/ocs_DataStore.h"

#include <cinttypes>
#include "evc/sge_event_client.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_ET.h"

#include "ocs_thread_mirror.h"
#include "sgeobj/sge_answer.h"

namespace ocs {
   /**
    * @brief One thread mirroring the master lists into one data store
    *
    * qmaster keeps several snapshots of the object model so readers do not
    * block writers. Each snapshot is fed by its own instance of this: the
    * thread registers as an event client, applies what arrives, and takes the
    * data store's lock only while it does so.
    *
    * The four pure virtual methods are what a concrete store has to supply -
    * how it connects, which events it wants, and what it does with sessions.
    */
   class MirrorDataStore {
   private:
      /// wait time before a failed registration is retried
      static constexpr long REGISTRATION_RETRY_S = 1;
      /**
       * @brief How long qmaster waits for the initial lists of a mirror before it gives up its start (CS-3550)
       *
       * The initial lists are the copy of every master list the event master makes for the mirror, and the mirror
       * applies them by exchanging lists. Unspooling is done before the mirrors start and is not part of the wait.
       * On a large cluster the copy takes seconds up to a minute or two; 10 minutes leave room for that and for one
       * resync after a failed initial batch, and still end a start that can never complete instead of waiting
       * forever.
       */
      static constexpr uint32_t INITIAL_EVENTS_TIMEOUT_S = 600;
      /// interval of the messages that tell a slow start of a mirror (CS-3550)
      static constexpr uint32_t INITIAL_EVENTS_NOTE_S = 60;
      /**
       * @brief How often a mirror registers again because its initial lists failed, before qmaster gives up
       *
       * Each registration costs a copy of every master list; a failure that repeats with every total update is
       * not cured by more of them (CS-3550).
       */
      static constexpr uint32_t INITIAL_RESYNC_MAX = 3;
      pthread_cond_t cond_var;                     ///< used to wait for new events and to wake up this thread
      volatile bool triggered;                     ///< true if new events are pending that need to get processed
      ocs::tom::ListPtr<ocs::tom::ET> new_events;  ///< new events that need to get processed
      sge_locktype_t lock_type;                    ///< lock type used to secure the DS
      volatile bool did_handle_initial_events;     ///< true if the initial events have been handled and other threads can access the DS
      bool start_failed = false;                   ///< true if the mirror failed to start, it never gets ready
      /// true after the initial lists could not be applied: only the total update of a new registration makes
      /// the data store ready then (CS-3550)
      bool initial_resync_pending = false;
      uint32_t initial_resyncs = 0;                ///< new registrations asked for because of a failed initial batch
      /// how long block_till_initial_events_handled() waits for the initial lists (CS-3550)
      uint32_t initial_events_timeout_s = INITIAL_EVENTS_TIMEOUT_S;
      bool do_try_lock;                            ///< true if we should try to get the lock without waiting

      void lock_for_cleanup();

   protected:
      pthread_mutex_t mutex;                       ///< used to secure other attributes within this object
      const std::string mutex_name;                ///< unique mutex name
      DataStore::Id data_store_id;                 ///< data store that is managed by this thread
      pthread_t thread{};                          ///< pthread that handles the mirroring
      sge_evc_class_t *evc = nullptr;              ///< event client that is used to subscribe to events

      std::string mirror_name;                     ///< name of the mirror thread and of its event client, for the log

      bool start_subscriptions(const char *name);
      virtual void request_new_registration();

   public:
      explicit MirrorDataStore(ocs::DataStore::Id data_store_id, sge_locktype_t lock_type);
      virtual ~MirrorDataStore();

      virtual ocs::tom::ListPtr<ocs::tom::ET> wait_for_event();
      virtual void wakeup();
      virtual bool block_till_initial_events_handled();
      void set_initial_events_timeout(uint32_t timeout_s);
      bool apply_events(const ocs::tom::ListPtr<ocs::tom::ET> &event_list);

      [[noreturn]] virtual void *main([[maybe_unused]] void *arg);
      /// Establish this thread's connection to qmaster
      virtual void init_connection() = 0;
      /// Set up the event mirror for this data store
      virtual void init_event_mirror() = 0;
      /**
       * @brief Subscribe the object types this data store needs
       * @return true on success, false if a subscription failed; the mirror thread is not started then (CS-3380)
       */
      virtual bool subscribe_events() = 0;
      /**
       * @brief Release the requests that were waiting for this snapshot to catch up
       *
       * A client that just wrote may not be answered from a snapshot older than
       * its write; those requests wait until the snapshot reaches the id they
       * need.
       *
       * @param unique_id the write id this snapshot has now reached
       */
      virtual void update_sessions_and_move_requests(uint64_t unique_id) = 0;
      /**
       * @brief Lock the data store
       *
       * Every access to the data store's lists goes through this lock, also the frees of the cleanup handlers. A
       * store that secures its lists with a lock of its own overrides lock() and unlock() together.
       *
       * @return true if the lock is held, false if a try lock did not get it
       */
      virtual bool lock();
      /// Unlock the data store, see lock()
      virtual void unlock();

      /**
       * @brief Scoped lock of a mirrored data store
       *
       * Calls the virtual lock() of the store on construction and unlock() on destruction, also when the code in
       * between throws. With a try lock (see #do_try_lock) the lock may not be taken: owns_lock() tells.
       */
      class Lock {
         MirrorDataStore &store_; ///< the locked data store
         bool owns_;              ///< whether this guard holds the lock of the store

      public:
         /// Tag for the constructor of the cleanup handlers
         struct ForCleanup {};

         /**
          * @brief Takes the lock of the store, a try lock if the store is set up for it
          *
          * @param store the data store
          */
         explicit Lock(MirrorDataStore &store) : store_(store), owns_(store.lock()) {
         }

         /**
          * @brief Takes the lock of the store for a cleanup handler, waiting as long as it takes
          *
          * @param store the data store
          */
         Lock(MirrorDataStore &store, ForCleanup) : store_(store), owns_(true) {
            store.lock_for_cleanup();
         }

         Lock(const Lock &) = delete;
         Lock &operator=(const Lock &) = delete;

         /**
          * @brief Releases the lock if this guard still holds it
          */
         ~Lock() {
            unlock();
         }

         /**
          * @brief Whether this guard holds the lock of the store
          *
          * @return true if the lock is held
          */
         [[nodiscard]] bool owns_lock() const noexcept {
            return owns_;
         }

         /**
          * @brief Releases the lock if this guard holds it
          */
         void unlock() {
            if (owns_) {
               owns_ = false;
               store_.unlock();
            }
         }
      };

      static void event_mirror_update_func([[maybe_unused]] uint32_t ec_id,
                                           [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                           ocs::tom::ListData *event_list, void *arg);

      static void thread_cleanup_monitor(void *arg);
      static void thread_cleanup_event_client(void *arg);
      static void thread_cleanup_data_store(void *arg);

      /// Creates the mirror threads; needs access to the private members
      friend void event_mirror_initialize();
      /// Stops the mirror threads; needs access to the private members
      friend void event_mirror_terminate();
   };
}
