/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2023-2026 HPC-Gridware GmbH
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
 * @brief The threads that answer read-only requests from a mirror store
 */

#include <pthread.h>
#include <cstring>
#include <string>
#include <string_view>

#include "ocs_Bootstrap.h"

#ifdef WITH_PYTHON_IN_QMASTER
#  include <pybind11/embed.h>
#endif

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_nprocs.h"
#include "uti/sge_os.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/ocs_TerminationManager.h"
#include "uti/ocs_FaultPoint.h"

#include "sgeobj/ocs_DataStore.h"

#include "sge_thread_ctrl.h"

#include "sgeobj/sge_jsv.h"
#include "sgeobj/sge_conf.h"

#include "gdi/ocs_gdi_Packet.h"

#include "comm/cl_commlib.h"

#include <cinttypes>
#include "setup_qmaster.h"
#include "sge_persistence_qmaster.h"
#include "sge_reporting_qmaster.h"
#include "sge_advance_reservation_qmaster.h"
#include "sge_c_report.h"
#include "sge_thread_main.h"
#include "sge_thread_reader.h"
#include "sge_qmaster_process_message.h"
#include "msg_qmaster.h"

#include <ocs_gdi_ClientServerBase.h>
#include "sgeobj/sge_answer.h"
#include "tom/ocs_PackCore.h"

namespace {
   /**
    * @brief The LOCK_READER guard of one request, with the early-release protocol of the reader
    *
    * A read-only request with a single task offers its read lock for early release: a stored procedure gives it
    * up through ocs_lock_release_early() once it has its own copy of the data, so the mirror thread can apply
    * events while the procedure renders. A plain ocs::uti::ScopedLock must not hold such a lock, because it would
    * release it a second time. This guard withdraws the offer first and releases the lock only if nobody has
    * released it early - also when the request handling throws, which clears the thread-local offer as well.
    */
   class ReaderRequestLock {
      ocs::uti::ScopedLock lock_; ///< LOCK_READER, read for read-only requests, write otherwise
      bool offered_;              ///< whether the read lock is offered for early release

   public:
      /**
       * @brief Takes LOCK_READER and offers it for early release if asked to
       *
       * @param read_only take the lock for reading instead of writing
       * @param offer offer the read lock for early release; ignored for a write lock
       * @param monitor monitoring handle the waiting time is booked to
       */
      ReaderRequestLock(const bool read_only, const bool offer, monitoring_t *monitor)
         : lock_(LOCK_READER, read_only ? LOCK_READ : LOCK_WRITE, monitor), offered_(read_only && offer) {
         if (offered_) {
            ocs_lock_offer_early_release(LOCK_READER);
         }
      }

      ReaderRequestLock(const ReaderRequestLock &) = delete;
      ReaderRequestLock &operator=(const ReaderRequestLock &) = delete;

      /**
       * @brief Releases the lock unless it was released early or unlock() was called before
       */
      ~ReaderRequestLock() {
         unlock();
      }

      /**
       * @brief Withdraws an open early-release offer and releases the lock if this thread still holds it
       */
      void unlock() {
         if (offered_) {
            offered_ = false;
            if (!ocs_lock_withdraw_early_release()) {
               // a stored procedure has released it already
               static_cast<void>(lock_.release());
               return;
            }
         }
         if (lock_.owns_lock()) {
            lock_.unlock();
         }
      }
   };

#if defined(ENABLE_DEBUG_CHECKS)
   /// prefix of the fault point that makes the reader thread read a master list without its lock
   constexpr std::string_view UNLOCKED_LIST_READ_FAULT{"reader_unlocked_list_read:"};

   /**
    * @brief Test hook: read a master list of the reader data store without holding the reader lock
    *
    * Debug builds only (CS-3384). Armed through `qmaster_params __TEST_FAULT=reader_unlocked_list_read:<user>`,
    * the reader thread reads the job list through the normal accessor after it has released LOCK_READER for a
    * request of that user. The lock check of the accessor must then log a critical message and abort qmaster.
    * The user in the name keeps the hook away from the requests of everybody else: the parameter stays spooled,
    * so it is armed again when qmaster is restarted, and the execds' and the restart's own reads must pass until
    * the test has removed it.
    *
    * @param packet the request the reader thread has just handled; its lock is released
    */
   void
   ocs_test_unlocked_list_read(const ocs::gdi::Packet *const packet) {
      if (packet->request_type != PACKET_GDI_REQUEST) {
         return;
      }
      std::string name{UNLOCKED_LIST_READ_FAULT};
      name += packet->user;
      if (ocs::uti::fault_point_is_armed(name)) {
         [[maybe_unused]] const auto jobs = ocs::DataStore::master_list_raw(SGE_TYPE_JOB);
      }
   }
#endif
} // namespace

/** @brief Release the monitoring state when the reader thread ends
 *
 * @param arg the thread argument
 */
static void
sge_reader_cleanup_monitor(void *arg) {
   DENTER(TOP_LAYER);
   auto *monitor = static_cast<monitoring_t *>(arg);
   sge_monitor_free(monitor);
   DRETURN_VOID;
}

/** @brief Start the reader thread pool
 */
void
sge_reader_initialize() {
   DENTER(TOP_LAYER);

   const int max_initial_reader_threads = ocs::Bootstrap::get_reader_thread_count();
   cl_thread_settings_t *dummy_thread_p = nullptr;

   if (ocs::Bootstrap::is_reader_thread_count_auto()) {
      INFO(MSG_QMASTER_READERTHREADS_AUTO_II, ocs_available_cpus(), max_initial_reader_threads);
   }
   INFO(MSG_QMASTER_THREADCOUNT_IS, max_initial_reader_threads, to_cstr(READER_THREAD));
   cl_thread_list_setup(&(Main_Control.reader_thread_pool), "thread pool");
   for (int i = 0; i < max_initial_reader_threads; i++) {
      cl_thread_list_create_thread(Main_Control.reader_thread_pool, &dummy_thread_p, cl_com_get_log_list(),
                                   to_cstr(READER_THREAD), i, sge_reader_main, nullptr, nullptr, CL_TT_READER);
   }
   DRETURN_VOID;
}

/** @brief Stop the reader threads and wait for them
 */
void
sge_reader_terminate() {
   DENTER(TOP_LAYER);

   /*
    * trigger pthread_cancel for each thread so that further
    * shutdown process will be faster
    */
   cl_thread_list_elem_t *thr;

   cl_thread_list_elem_t *thr_nxt = cl_thread_list_get_first_elem(Main_Control.reader_thread_pool);
   while ((thr = thr_nxt) != nullptr) {
      thr_nxt = cl_thread_list_get_next_elem(thr);

      cl_thread_shutdown(thr->thread_config);
   }

   sge_tq_wakeup_waiting(ReaderRequestQueue);
   // no need to handle ReaderWaitingRequestQueue because we have no threads waiting there

   /*
    * Shutdown/delete the threads and wait for termination
    */
   cl_thread_settings_t *thread = cl_thread_list_get_first_thread(Main_Control.reader_thread_pool);
   while (thread != nullptr) {
      DPRINTF("gets canceled\n");
      cl_thread_list_delete_thread(Main_Control.reader_thread_pool, thread);

      thread = cl_thread_list_get_first_thread(Main_Control.reader_thread_pool);
   }
   DPRINTF("all " SFN " threads terminated\n", to_cstr(READER_THREAD));
   INFO(MSG_THREADPOOL_XTERMINATED_S, to_cstr(READER_THREAD));

   DRETURN_VOID;
}

/** @brief Main of the reader thread: it answers read-only requests from a mirror data store
 *
 * @param arg the thread argument
 * @return the thread's exit value
 */
[[noreturn]] void *
sge_reader_main(void *arg) {
   DENTER(TOP_LAYER);

   auto *thread_config = (cl_thread_settings_t *) arg;
   monitoring_t monitor;
   monitoring_t *p_monitor = &monitor;
   uint64_t next_prof_output = 0;

   DPRINTF("started\n");

   // set thread name and id used by logging an others
   const char *thread_name = thread_config->thread_name;
   int thread_id = thread_config->thread_id;
   component_set_thread_name(thread_name);
   component_set_thread_id(thread_id);
   DPRINTF(SFN "(%d) started\n", thread_name, thread_id);

   // this thread will use the READER data store
   ocs::DataStore::select_active_ds(ocs::DataStore::Id::READER);

   // init monitoring
   cl_thread_func_startup(thread_config);
   sge_monitor_init(p_monitor, thread_config->thread_name, GDI_EXT, RT_WARNING, RT_ERROR,
                    ocs::ReportingFileWriter::create_monitoring_records);
   sge_qmaster_thread_init(QMASTER, READER_THREAD, true);

   /* register at profiling module */
   set_thread_name(pthread_self(), "Reader Thread");
   conf_update_thread_profiling("Reader Thread");

   while (true) {
      ocs::gdi::Packet *packet = nullptr;

      /*
       * Wait for packets. As long as packets are available cancellation
       * of this thread is ignored. The shutdown procedure in the main
       * thread takes care that packet producers will be terminated
       * before all reader threads so that this won't be a problem.
       */
      MONITOR_IDLE_TIME(sge_tq_wait_for_task(ReaderRequestQueue, 1, SGE_TQ_GDI_PACKET, (void **) &packet),
                        p_monitor, mconf_get_monitoring_options());

      MONITOR_SET_QLEN(p_monitor, sge_tq_get_task_count(GlobalRequestQueue));
      MONITOR_SET_RQLEN(p_monitor, sge_tq_get_task_count(ReaderRequestQueue));
      MONITOR_SET_WRQLEN(p_monitor, sge_tq_get_task_count(ReaderWaitingRequestQueue));

      // handle the packet only if it is not nullptr and the shutdown has not started
      if (packet != nullptr && !sge_thread_has_shutdown_started()) {
         bool is_only_read_request = true;

         DPRINTF("Request should be handled by thread type %d\n", packet->ds_type);

         thread_start_stop_profiling();

         /*
          * prepare buffer for sending an answer 
          */
         if (!packet->is_intern_request && packet->request_type == PACKET_GDI_REQUEST) {
            ocs::tom::try_init_buffer(&(packet->pb), 0);
         }

         MONITOR_MESSAGES(p_monitor);

         if (packet->request_type == PACKET_GDI_REQUEST) {
            /*
             * test if a write lock is necessary
             */
            for (auto *task : packet->tasks) {
               auto command = task->command;

               if (command != ocs::gdi::Command::GET && command != ocs::gdi::Command::GET_PROCEDURE) {
                  is_only_read_request = false;
                  break;
               }
            }
         } else {
            // PACKET_REPORT_REQUEST or PACKET_ACK_REQUEST
            is_only_read_request = false;
         }

#if defined (ENABLE_DEBUG_CHECKS)
         if (!is_only_read_request) {
            CRITICAL("reader thread tries to execute write request");
            ocs::TerminationManager::trigger_abort();
         }
#endif

         /*
          * acquire the correct lock
          */
         // A packet with a single task offers its read lock for early release: a stored procedure gives it
         // up once it has its own copy of the data, so the mirror thread can apply events while the
         // procedure renders (CS-3008). With more tasks the next one still needs the lock.
         const bool offer_early_release = is_only_read_request && packet->request_type == PACKET_GDI_REQUEST
                                          && packet->tasks.size() == 1;
         ReaderRequestLock reader_lock(is_only_read_request, offer_early_release, p_monitor);

#ifdef WITH_PYTHON_IN_QMASTER
         // We need to open a new scope here so that at the end the GIL is released
         {
            pybind11::gil_scoped_acquire acquire;
            // Beginning from here it is safe to utilize the python code

#if 0
            pybind11::exec(R"(
                kwargs = dict(name="World", number=42)
                message = "Hello, {name}! The answer is {number}".format(**kwargs)
                print(message)
                version = gcs_bridge.GcsVersion.get_string()
                print("GCS version: " + version)
            )");
#endif

            pybind11::eval_file("/home/ebablick/test.py");

#endif

            // handle the request (GDI/Report/Ack ...
            if (packet->request_type == PACKET_GDI_REQUEST) {
               //sge_usleep(1000000);

               ocs::tom::ListPtr<ocs::tom::AN> tmp_answer_list;
               packet->pack_header(&tmp_answer_list, &packet->pb);

               for (size_t i = 0; i < packet->tasks.size(); ++i) {
                  bool has_next = (i < packet->tasks.size() - 1);
                  ocs::gdi::Task *task = packet->tasks[i];
                  sge_c_gdi_process_in_worker(packet, task, &(task->answer_list), p_monitor, has_next);
               }
            } else if (packet->request_type == PACKET_REPORT_REQUEST) {
               sge_c_report(packet, packet->tasks[0], packet->host, packet->commproc, packet->commproc_id, packet->tasks[0]->data_list, p_monitor);
            } else if (packet->request_type == PACKET_ACK_REQUEST) {
               sge_c_ack(packet, packet->tasks[0], p_monitor);
            } else {
               DPRINTF("unknown request type %d\n", packet->request_type);
            }

#ifdef WITH_PYTHON_IN_QMASTER
            // Here the Python GIL is released
         }
#endif


         // unless a stored procedure has already released it
         reader_lock.unlock();
#if defined(ENABLE_DEBUG_CHECKS)
         ocs_test_unlocked_list_read(packet);
#endif

         if (packet->request_type == PACKET_GDI_REQUEST) {
            /*
             * Send the answer to the client
             */
            if (!packet->is_intern_request) {
               MONITOR_MESSAGES_OUT(p_monitor);
               ocs::gdi::ClientServerBase::sge_gdi_send_any_request(0, nullptr, packet->host, packet->commproc, packet->commproc_id,
                                                                &(packet->pb), ocs::gdi::ClientServerBase::TAG_GDI_REQUEST, packet->response_id, nullptr);
               ocs::tom::clear_buffer(&(packet->pb));
               delete packet;
               /*
                * Code only for TS: 
                *
                * Following if-block will only be executed in testsuite if the qmaster
                * parameter __TEST_SLEEP_AFTER_REQUEST is defined. This will block the
                * reader thread if it handled a request. Only this makes sure that
                * other reader threads can handle incoming requests. Otherwise,
                * it might be possible that one reader threads handles all requests
                * on fast qmaster hosts if testsuite is not fast enough to generate
                * gdi requests.
                */
               if (mconf_get_enable_test_sleep_after_request()) {
                  sleep(5);
               }
            } else {
              packet->broadcast_that_handled();
               /* this is an internal request, packet will get destroyed later,
                * where the caller waits for the answer
                * make sure it is no longer accessed here
                */
               packet = nullptr;
            }
         } else {
            delete packet;
         }

         thread_output_profiling("reader thread profiling summary:", &next_prof_output);

         sge_monitor_output(p_monitor);
      }

      // pass the cancellation point at least once or stay here if shutdown was triggered
      do {
         // pthread cancellation point
         int execute = 0;
         pthread_cleanup_push(sge_reader_cleanup_monitor, static_cast<void *>(p_monitor));
         cl_thread_func_testcancel(thread_config);
         pthread_cleanup_pop(execute); // cleanup monitor

         sge_thread_usleep_during_shutdown();
      } while (sge_thread_has_shutdown_started());
   }

   // Don't add cleanup code here. It will never be executed. Instead, register a cleanup function with
   // pthread_cleanup_push()/pthread_cleanup_pop() before and after the call of cl_thread_func_testcancel()
}

