/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2024-2026 HPC-Gridware GmbH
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
 * @brief Mirroring one mirroring thread per snapshot data store
 *
 * qmaster keeps several snapshots so readers do not block writers; each is fed
 * by its own thread, registered as its own event client.
 *
 * @see ocs_MirrorDataStore.h
 * @see sge_mirror.h
 */

#include <chrono>
#include <functional>
#include <iostream>

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_cond.h"
#include "uti/sge_component.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/sge_profiling.h"
#include "uti/sge_log.h"

#include "sgeobj/sge_conf.h"
#include "sgeobj/tom/ocs_tom_ET.h"
#include "sgeobj/tom/ocs_tom_REP.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "mir/sge_mirror.h"
#include "mir/msg_mirlib.h"

#include "ocs_ReportingFileWriter.h"
#include "ocs_MirrorDataStore.h"
#include "sgeobj/sge_answer.h"

/**
 * Constructor.
 *
 * @param data_store_id Data store that will be filled with data.
 * @param lock_type Lock that should be used to secure the data store
 */
ocs::MirrorDataStore::MirrorDataStore(const DataStore::Id data_store_id, const sge_locktype_t lock_type) :
        cond_var(PTHREAD_COND_INITIALIZER),
        triggered(false),
        lock_type(lock_type),
        did_handle_initial_events(false),
        do_try_lock(false),
        mutex(PTHREAD_MUTEX_INITIALIZER),
        mutex_name("event_mirror_control_mutex"),
        data_store_id(data_store_id),
        mirror_name(std::string(to_cstr(EVENT_MIRROR_THREAD)) + '-' + std::to_string(data_store_id)) {
   ocs::uti::condition_initialize(&cond_var);
}

ocs::MirrorDataStore::~MirrorDataStore() {
   pthread_mutex_destroy(&mutex);
   pthread_cond_destroy(&cond_var);
}

/**
 * pthread cleanup handler to release the monitor
 * @param arg Monitor pointer
 */
void
ocs::MirrorDataStore::thread_cleanup_monitor(void *arg) {
   DENTER(TOP_LAYER);
   auto *monitor = static_cast<monitoring_t *>(arg);
   sge_monitor_free(monitor);
   DRETURN_VOID;
}

/**
 * @brief Take the data store's lock for a cleanup handler, waiting as long as it takes
 *
 * The cleanup handlers free what the readers of the data store use, so they must hold the lock those readers
 * take. That is the lock of the concrete store: lock() is virtual, a store with its own lock (e.g. the client
 * side store, which has a mutex) overrides it, and the qmaster mirrors keep the write lock of #lock_type. A try
 * lock would let a handler free the lists without holding the lock, so it is switched off first.
 */
void
ocs::MirrorDataStore::lock_for_cleanup() {
   do_try_lock = false;
   while (!lock()) {
      // not reached: without do_try_lock the lock waits; kept so that a failing lock() never lets the free run
      sge_usleep(1000);
   }
}

/**
 * @brief pthread cleanup handler to shut down the event client
 *
 * Unsubscribing frees the master lists of the mirrored data store, so it runs under the lock of that data store
 * (lock_for_cleanup(), the virtual lock() of the concrete store): reader or listener threads may still use it
 * while the mirror ends. The thread is cancelled only at its cancellation point, where it does not hold the lock.
 *
 * @param arg the mirror (MirrorDataStore)
 */
void
ocs::MirrorDataStore::thread_cleanup_event_client(void *arg) {
   DENTER(TOP_LAYER);
   auto *mirror = static_cast<MirrorDataStore *>(arg);
   Lock ds_lock(*mirror, Lock::ForCleanup{});
   sge_mirror_shutdown(&mirror->evc);
   ds_lock.unlock();
   DRETURN_VOID;
}

/**
 * @brief pthread cleanup handler to free all master lists of the mirrored data store
 *
 * Runs under the lock of the data store for the same reason as thread_cleanup_event_client().
 *
 * @param arg the mirror (MirrorDataStore)
 */
void
ocs::MirrorDataStore::thread_cleanup_data_store(void *arg) {
   DENTER(TOP_LAYER);
   auto *mirror = static_cast<MirrorDataStore *>(arg);
   Lock ds_lock(*mirror, Lock::ForCleanup{});
   DataStore::free_all_master_lists();
   ds_lock.unlock();
   DRETURN_VOID;
}

/**
 * @brief Hand a list of events from the event master to a mirror thread
 *
 * Will be called by event master to pass a list of events to a mirror thread (main method of this class).
 * Triggers also the wakeup of the mirror thread so that it can process the received events.
 *
 * @param ec_id Event client ID
 * @param answer_list AN list that might be used to report errors to the event mirror.
 * @param event_list List of new events
 * @param arg Passthrough argument - here it is the instance of a MirrorDataStore subclass
 */
void
ocs::MirrorDataStore::event_mirror_update_func([[maybe_unused]] uint32_t ec_id,
                                               [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                               ocs::tom::ListData *event_list, void *arg) {
   DENTER(TOP_LAYER);
   auto *mirror_thread = static_cast<MirrorDataStore *>(arg);

   ocs::uti::ScopedMutex mirror_lock(mirror_thread->mutex_name.c_str(), &mirror_thread->mutex);

   // move the events from control of event master to the event mirror thread
   // the event master hands over one report (REP) whose event list holds events (ET); the report list is
   // taken unchecked, the event list is adopted checked
   const auto new_event_obj = ocs::tom::List<ocs::tom::REP>::from_typed(event_list).front();
   auto events =
      ocs::tom::adopt<ocs::tom::ET>(new_event_obj.exchange<REP_list>(ocs::tom::ListPtr<ocs::tom::ET>{}));
   if (mirror_thread->new_events) {
      // lAddList() refused a list of another layout softly, splice() throws - not reachable, the event master
      // always builds full ET lists
      mirror_thread->new_events->splice(std::move(events));
   } else {
      mirror_thread->new_events = std::move(events);
   }

   // wakeup the mirror
   mirror_thread->triggered = true;
   pthread_cond_signal(&mirror_thread->cond_var);

   mirror_lock.unlock();

   DRETURN_VOID;
}

/**
 * @brief Subscribe the events of the data store, and mark the start as failed if that is not possible
 *
 * Called by main() before the first commit. On failure the thread that waits in
 * block_till_initial_events_handled() is released and told that the data store never gets ready (CS-3380).
 *
 * @param name the name of the mirror thread, for the log
 * @return true if subscribe_events() succeeded, false otherwise; the error is logged as CRITICAL
 */
bool
ocs::MirrorDataStore::start_subscriptions(const char *name) {
   DENTER(TOP_LAYER);

   const bool ret = subscribe_events();
   if (!ret) {
      CRITICAL(MSG_MIRROR_SUBSCRIBEFAILED_SS, name, "subscribe_events() failed");
      ocs::uti::ScopedMutex mirror_lock(mutex_name.c_str(), &mutex);
      start_failed = true;
   }

   DRETURN(ret);
}

/**
 * @brief Ask the event master for a new registration of the mirror's event client
 *
 * The registration is made by main() at the end of the pass, the event master answers it with a total update of
 * every subscribed list. A virtual function so that a test can observe the request without an event master.
 */
void
ocs::MirrorDataStore::request_new_registration() {
   evc->ec_mark4registration(evc);
}

/**
 * @brief Block the executing thread till the initial events are handled
 *
 * Returns early if the mirror thread could not subscribe its events: the data store never gets ready then
 * (CS-3380), or after it gave up applying its initial lists (#INITIAL_RESYNC_MAX). Waits at most
 * #initial_events_timeout_s seconds (CS-3550): a mirror that never gets its initial lists would keep qmaster from
 * starting forever, and nothing else ends that wait. A slow start is told every #INITIAL_EVENTS_NOTE_S seconds. The
 * time is measured on the steady clock, so that a step of the system clock during the start does not end it.
 *
 * @return true when the initial events are handled, false if the mirror thread failed to start or did not get
 *         its initial lists in time; the latter is logged as CRITICAL
 */
bool
ocs::MirrorDataStore::block_till_initial_events_handled() {
   DENTER(TOP_LAYER);
   using clock = std::chrono::steady_clock;
   const auto start = clock::now();
   auto next_note = start + std::chrono::seconds(INITIAL_EVENTS_NOTE_S);
   bool failed = false;

   while (true) {
      ocs::uti::ScopedMutex mirror_lock(mutex_name.c_str(), &mutex);
      failed = start_failed;
      const bool ready = did_handle_initial_events;
      const uint32_t timeout_s = initial_events_timeout_s;
      mirror_lock.unlock();

      if (ready || failed) {
         break;
      }

      const auto now = clock::now();
      if (now - start >= std::chrono::seconds(timeout_s)) {
         CRITICAL(MSG_MIRROR_INITIALEVENTSTIMEOUT_SU, mirror_name.c_str(), timeout_s);
         failed = true;
         break;
      }
      if (now >= next_note) {
         WARNING(MSG_MIRROR_INITIALEVENTSWAITING_SU, mirror_name.c_str(),
                 static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::seconds>(now - start).count()));
         next_note += std::chrono::seconds(INITIAL_EVENTS_NOTE_S);
      }

      DPRINTF("still waiting for initial events to be handled\n");
      sge_usleep(25000);
   }
   DRETURN(!failed);
}

/**
 * @brief Set how long block_till_initial_events_handled() waits for the initial lists
 *
 * @param timeout_s the bound in seconds, see #INITIAL_EVENTS_TIMEOUT_S for the default
 */
void
ocs::MirrorDataStore::set_initial_events_timeout(const uint32_t timeout_s) {
   ocs::uti::ScopedMutex mirror_lock(mutex_name.c_str(), &mutex);
   initial_events_timeout_s = timeout_s;
}

/**
 * @brief Apply a list of events to the data store and track whether the data store is ready
 *
 * The caller holds the lock of the data store. The first list that is applied without an error makes the data
 * store ready for the other threads (listener, reader, scheduler, ...).
 *
 * A list that fails before the data store is ready leaves it not ready, and the mirror registers again
 * (CS-3550): an error in the initial lists, e.g. an ADD event for an object the total update already held, would
 * otherwise keep qmaster waiting for good, because no further events arrive before qmaster starts its other
 * threads. Only the total update of the new registration - its first event carries the number 1 - makes the data
 * store ready then; events still queued from the old registration do not. After #INITIAL_RESYNC_MAX registrations
 * that did not help the mirror gives up, the data store never gets ready and qmaster does not start.
 *
 * @param event_list the events (ET), may be an empty handle
 * @return true if every event was applied, false otherwise
 */
bool
ocs::MirrorDataStore::apply_events(const ocs::tom::ListPtr<ocs::tom::ET> &event_list) {
   DENTER(TOP_LAYER);

   if (!event_list) {
      DRETURN(true);
   }

   // find the biggest unique ID of the events that we have to process
   const auto last_event = event_list->back();
   const bool found_last_event = static_cast<bool>(last_event);
   const uint64_t last_unique_id = found_last_event ? last_event.get<ET_unique_id>() : 0;

   // only this thread changes the flag, it is read under the mutex for the waiting thread
   ocs::uti::ScopedMutex mirror_lock(mutex_name.c_str(), &mutex);
   const bool ready = did_handle_initial_events;
   mirror_lock.unlock();

   // a total update of a (new) registration starts the event numbering at 1
   const bool has_total_update = !ready && static_cast<bool>(event_list->find_first<ET_number>(1));

   const sge_mirror_error mirror_ret = sge_mirror_process_event_list(evc, *event_list);

   bool do_resync = false;
   bool give_up = false;
   mirror_lock.lock();
   if (mirror_ret == SGE_EM_OK) {
      if (!ready && (!initial_resync_pending || has_total_update)) {
         did_handle_initial_events = true;
         initial_resync_pending = false;
      }
   } else if (!ready && !start_failed) {
      initial_resync_pending = true;
      if (initial_resyncs < INITIAL_RESYNC_MAX) {
         initial_resyncs++;
         do_resync = true;
      } else {
         start_failed = true;
         give_up = true;
      }
   }
   mirror_lock.unlock();

   if (mirror_ret == SGE_EM_OK) {
      // update the sessions about the last event that we processed so that waiting requests can continue
      if (found_last_event) {
         update_sessions_and_move_requests(last_unique_id);
      }
   } else {
      DPRINTF("error during event processing\n");
      if (do_resync) {
         ERROR(MSG_MIRROR_INITIALEVENTSFAILED_S, mirror_name.c_str());
         request_new_registration();
      } else if (give_up) {
         CRITICAL(MSG_MIRROR_INITIALEVENTSUNAPPLIED_SU, mirror_name.c_str(), INITIAL_RESYNC_MAX);
      }
   }

   DRETURN(mirror_ret == SGE_EM_OK);
}

/**
 * @brief Block till event master has new events to get processed.
 *
 * MirrorDataStore::wakeup() can be used to wakeup a thread that is blocking in this call.
 *
 * @return the new events (ET); an empty handle if no events arrived
 */
ocs::tom::ListPtr<ocs::tom::ET>
ocs::MirrorDataStore::wait_for_event() {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<ocs::tom::ET> event_list;

   bool do_ack = false;

   // fetch events
   {
      ocs::uti::ScopedMutex mirror_lock(mutex_name.c_str(), &mutex);

      // if we did not receive a signal about new events then we will wait for one
      if (!triggered) {
         if (evc->ec_need_new_registration(evc)) {
            // a client which still has to register again gets no events (CS-3032),
            // return after a while so that the main loop retries the registration
            ocs::uti::cond_timedwait(&cond_var, mirror_lock, REGISTRATION_RETRY_S);
         } else {
            ocs::uti::cond_wait(&cond_var, mirror_lock);
         }
      }

      // fetch the new events
      if (triggered) {
         event_list = std::move(new_events);
         triggered = false;
         do_ack = true;
      }

      mirror_lock.unlock();
   }

   // acknowledge events
   if (do_ack) {
      if (event_list && event_list->find_first<ET_type>(sgeE_ACK_TIMEOUT)) {
         evc->ec_mark4registration(evc);
      }
      evc->ec_ack(evc);
   }

   DRETURN(event_list);
}

/** @brief Lock the data store.
 *
 * Depending on the `do_try_lock` flag the lock will be tried to get without waiting or a regular lock will be requested.
 *
 * @return true if lock was successful, false if not
 */
bool
ocs::MirrorDataStore::lock() {
   // acquire lock. first try to get the lock. Only if we have to wait to long we will enforce to get the lock
   if (do_try_lock) {
      return SGE_TRY_LOCK(lock_type, LOCK_WRITE); // OCS_RAW_LOCK: the primitive under MirrorDataStore::Lock
   } else {
      SGE_LOCK(lock_type, LOCK_WRITE); // OCS_RAW_LOCK: the primitive under MirrorDataStore::Lock
      return true;
   }
}

/** @brief Unlock the data store. */
void
ocs::MirrorDataStore::unlock() {
   SGE_UNLOCK(lock_type, LOCK_WRITE);
}

/**
 * @brief Mirror threads main routine.
 *
 * Does the setup of a qmaster thread (with monitor, profiling, ...) but without commlib. Can therefor not
 * communicate with other daemons or clients.
 *
 * This thread subscribes as event client at the event master thread and replicates those data subscribed in
 * subscribe_events() to that data store that has been passed to the constructor of this class. Access to the data
 * store is synchronized using the lock object that was also specified during construction of this object.
 *
 * In the main loop of the thread the thread waits for new events. Within the first second after new events have
 * been received the thread tries to get a write lock to the data store. If this is not possible then a regular
 * write lock is requested.
 *
 * The wait time can therefore be much more that one second if:
 *    - there are either threads already accessing the data store
 *    - there are threads waiting in the FIFO lock list because they tried to acquire the lock before this thread.
 *
 * As soon as the thread gets the lock it will process the events to update the data store and notify the event
 * master about the processed events.
 *
 * After that it will pass the cancellation point and restart in the main loop.
 *
 * @param arg The usual void* argument of pthreads.
 * @return Will never return.
 */
[[noreturn]] void *
ocs::MirrorDataStore::main([[maybe_unused]] void *arg) {
   DENTER(TOP_LAYER);
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   auto thread_name = to_cstr(EVENT_MIRROR_THREAD);
   auto thread_id = data_store_id;

   component_set_thread_name(thread_name);
   component_set_thread_id(thread_id);
   DPRINTF(SFN "(%d) started handling data store %d\n", thread_name, thread_id, static_cast<int>(data_store_id));

   // initialize monitoring
   monitoring_t monitor;

   // What has the monitor to do with the reporting file?
   ///json_output_func func_ptr = ReportingFileWriter::create_monitoring_records;
   json_output_func func_ptr = nullptr;
   sge_monitor_init(&monitor, thread_name, NONE_EXT, NO_WARNING, NO_ERROR, func_ptr);

   init_connection();

   DPRINTF("initialized monitoring\n");

   // register at profiling module
   set_thread_name(pthread_self(), "Event Mirror Thread");
   conf_update_thread_profiling("Event Mirror Thread");
   DPRINTF("registered at profiling module\n");

   // set profiling parameters
   uint64_t next_prof_output = 0;
   prof_set_level_name(SGE_PROF_CUSTOM0, "main");
   prof_set_level_name(SGE_PROF_CUSTOM1, "wait");
   prof_set_level_name(SGE_PROF_CUSTOM2, "mirror");
   DPRINTF("set profiling levels\n");

   // this thread will use the READER data store
   DataStore::select_active_ds(data_store_id);

   // prepare as an event client/mirror
   ev_registration_id reg_id = DataStore::get_ev_id_for_data_store(data_store_id);

   bool local_ret = sge_gdi2_evc_setup(&evc, reg_id, &alp, mirror_name.c_str());

   DPRINTF("prepared event client/mirror mechanism\n");

   // register as event mirror and subscribe events
   bool started = false;
   if (local_ret) {
      // initialize the event mirror
      init_event_mirror();

      evc->ec_register(evc, false, nullptr);
      evc->ec_set_busy_handling(evc, EV_BUSY_UNTIL_RELEASED);

      // Subscribe events that are required for the data store. Without them the data store never gets ready:
      // the thread that waits for it is told so and does not start qmaster (CS-3380).
      started = start_subscriptions(mirror_name.c_str());
      if (started) {
         evc->ec_commit(evc, nullptr);
         DPRINTF("registered at event mirror and subscribed events\n");
      }
   } else {
      // without an event client the data store never gets ready either
      answer_list_output(&alp);
      CRITICAL(MSG_MIRROR_SUBSCRIBEFAILED_SS, mirror_name.c_str(), "sge_gdi2_evc_setup() failed");
      ocs::uti::ScopedMutex mirror_lock(mutex_name.c_str(), &mutex);
      start_failed = true;
   }

   // do not exit even if event client shutdown event is received. We want the thread only to terminate in the
   // cancellation point to enforce that: other threads (accessing the data store) terminate before us and we need to
   // do the cleanup (free of data store memory and more) at the cancellation point

   // the thread shall only terminate in pthread_testcancel() to ensure that proper cleanup is done
   pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);
   pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, nullptr);

   // A mirror that did not start neither commits nor registers: it only waits at the cancellation point for the
   // shutdown of qmaster, which runs the same cleanup handlers as the main loop below (CS-3380).
   while (!started) {
      int execute = 0;
      pthread_cleanup_push(thread_cleanup_monitor, static_cast<void *>(&monitor));
      pthread_cleanup_push(thread_cleanup_data_store, static_cast<void *>(this));
      pthread_cleanup_push(thread_cleanup_event_client, static_cast<void *>(this));
      pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
      pthread_testcancel();
      pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);
      pthread_cleanup_pop(execute); // event client registration
      pthread_cleanup_pop(execute); // data store that was filled by this mirror
      pthread_cleanup_pop(execute); // monitor
      sge_usleep(50000);
   }

   volatile bool do_qmaster_shutdown = false;
   while (true) {
      ocs::tom::ListPtr<ocs::tom::ET> event_list;

      // wait for new events
      MONITOR_IDLE_TIME(event_list = wait_for_event(), (&monitor), mconf_get_monitoring_options());

      // if we lost connection we have to register again
      if (evc->ec_need_new_registration(evc)) {
         DPRINTF("event mirror thread lost connection to event master thread\n");
         event_list.reset();
         if (evc->ec_register(evc, false, nullptr)) {
            DPRINTF("re-registered at event master!\n");
         }
      }

      // did we receive a shutdown event?
      bool do_shutdown = false;
      if (event_list) {
         // if we receive a shutdown event for the event client we will re-register with the next iteration of the
         // main loop
         const bool do_event_client_shutdown = static_cast<bool>(event_list->find_first<ET_type>(sgeE_SHUTDOWN));

         // if we receive a qmaster shutdown event we will terminate this qmaster thread
         do_qmaster_shutdown = static_cast<bool>(event_list->find_first<ET_type>(sgeE_QMASTER_GOES_DOWN));
         do_shutdown = do_event_client_shutdown || do_qmaster_shutdown;

         if (do_shutdown) {
            DPRINTF("received event to shutdown\n");

            // no need to handle the events if we shut down afterward
            event_list.reset();
         }
      }

      // handle events (if shutdown is not pending)
      if (!do_shutdown) {
         constexpr long wait_time = 20000;
         const long max_wait_time = mconf_get_max_ds_deviation() * 1000;
         long remaining_wait_time = max_wait_time;
         bool did_handle_events = false;
         bool got_lock = false;

         do_try_lock = (max_wait_time > wait_time);
         while (!got_lock) {
            // acquire lock. first try to get the lock. Only if we have to wait to long we will enforce to get the lock
            Lock ds_lock(*this);
            got_lock = ds_lock.owns_lock();

            // we got the lock and can process the events
            if (got_lock) {
               // process the events; the first list that is applied makes the data store ready
               if (apply_events(event_list)) {
                  did_handle_events = true;
               }
               event_list.reset();

               // Unlock the data store
               ds_lock.unlock();
            } else {
               // we did not get the lock. wait a short time before retry. if the max wait time is consumed
               // then continue with a hard lock instead of a try lock
               INFO("waiting for lock in event mirror thread. remaining_wait_time=%ld", remaining_wait_time);
               sge_usleep(wait_time);
               remaining_wait_time -= wait_time;
               if (remaining_wait_time <= 0) {
                  do_try_lock = false;
               }
            }
         }

         // actions if events where processed
         if (did_handle_events) {
            thread_output_profiling("thread profiling summary:", &next_prof_output);
            sge_monitor_output(&monitor);
         }
      }

      // reset the busy state to get more events
      evc->ec_set_busy(evc, 0);
      if (evc->ec_need_new_registration(evc)) {
         // ec_commit() is refused while a registration is pending, the event master would keep
         // the client busy and never send another event (CS-3032). Register again instead,
         // the new registration is not busy and answers with a total update.
         if (evc->ec_register(evc, false, nullptr)) {
            DPRINTF("re-registered at event master!\n");
         }
      } else {
         evc->ec_commit(evc, nullptr);
      }

      // pthread cancellation point (functions are pushed in reverse order of execution)
      // As soon as we know that qmaster will shut down we will not reiterate the main loop
      // We just wait here for the final termination signal to do the cleanup.
      do {
         int execute = 0;
         pthread_cleanup_push(thread_cleanup_monitor, static_cast<void *>(&monitor));
         pthread_cleanup_push(thread_cleanup_data_store, static_cast<void *>(this));
         pthread_cleanup_push(thread_cleanup_event_client, static_cast<void *>(this));
         pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
         pthread_testcancel();
         pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);
         pthread_cleanup_pop(execute); // event client registration
         pthread_cleanup_pop(execute); // data store that was filled by this mirror
         pthread_cleanup_pop(execute); // monitor

         // we shut down the mirror threads via SHUTDOWN event
         // no need to change to the usual do {} while (sge_thread_has_shutdown_started()) loop
         if (do_qmaster_shutdown) {
            sge_usleep(50000);
         }
      } while (do_qmaster_shutdown);
   }

   // Don't add cleanup code here. It will never be executed. Instead, register a cleanup function with
   // pthread_cleanup_push()/pthread_cleanup_pop() before and after the call of cl_thread_func_testcancel()
}

/**
 * @brief Trigger the event mirror thread to wakeup.
 *
 * Mirror threads wait for new events in MirrorDataStore::wait_for_event(). This method is used by event master
 * to wake up a mirror thread so that it processes the events that event master wants to deliver.
 *
 * Also used during shutdown of qmaster to wake up the thread.
 */
void
ocs::MirrorDataStore::wakeup() {
   DENTER(TOP_LAYER);
   DPRINTF("wakeup call of event mirror to process events\n");
   ocs::uti::ScopedMutex mirror_lock(mutex_name.c_str(), &mutex);
   pthread_cond_signal(&cond_var);
   mirror_lock.unlock();
   DRETURN_VOID;
}
