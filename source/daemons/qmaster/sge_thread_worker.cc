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
 *  Copyright: 2003 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The threads that answer requests which change something
 */

#include <pthread.h>
#include <cstring>

#include "ocs_Bootstrap.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_os.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_thread_ctrl.h"
#include "uti/sge_time.h"

#include "gdi/ocs_gdi_ClientServerBase.h"

#include "sgeobj/ocs_Session.h"

#include "sge_event_master.h"

#include "sgeobj/sge_jsv.h"
#include "sgeobj/sge_conf.h"

#include "gdi/ocs_gdi_Packet.h"

#include "comm/cl_commlib.h"

#include <cinttypes>
#include "ocs_SharetreeUsage.h"
#include "setup_qmaster.h"
#include "sge_persistence_qmaster.h"
#include "sge_reporting_qmaster.h"
#include "sge_job_qmaster.h"
#include "ocs_JobAddTiming.h"
#include "ocs_JobScriptPrewrite.h"
#include "sge_advance_reservation_qmaster.h"
#include "sge_c_report.h"
#include "sge_thread_main.h"
#include "sge_thread_worker.h"
#include "sge_qmaster_process_message.h"
#include "msg_qmaster.h"
#include "sgeobj/sge_answer.h"
#include "tom/ocs_PackCore.h"

/** @brief Release the monitoring state when the worker thread ends
 *
 * @param arg the thread argument
 */
static void
sge_worker_cleanup_monitor(void *arg) {
   DENTER(TOP_LAYER);
   auto *monitor = static_cast<monitoring_t *>(arg);
   sge_monitor_free(monitor);
   DRETURN_VOID;
}

/** @brief Start the worker thread pool
 * @return nothing
 */
void
sge_worker_initialize() {
   DENTER(TOP_LAYER);

   const int max_initial_worker_threads = ocs::Bootstrap::get_worker_thread_count();
   ocs::comm::Thread *dummy_thread_p = nullptr;

   sge_init_job_number();
   sge_init_ar_id();
   DPRINTF("job/ar counter have been initialized\n");

   // CS-3388: scripts left behind by a qmaster that ended between writing a script and spooling its job
   ocs::JobScriptPrewrite::remove_orphans();

   reporting_initialize();
   DPRINTF("accounting and reporting module has been initialized\n");

   INFO(MSG_QMASTER_THREADCOUNT_IS, max_initial_worker_threads, to_cstr(WORKER_THREAD));
   Main_Control.worker_thread_pool = new ocs::comm::ThreadList();
   for (int i = 0; i < max_initial_worker_threads; i++) {
      Main_Control.worker_thread_pool->create_thread(&dummy_thread_p, to_cstr(WORKER_THREAD),
                                                     i, sge_worker_main, nullptr, nullptr,
                                                     ocs::comm::ThreadType::WORKER);
   }
   DRETURN_VOID;
}

/** @brief Stop the worker threads and wait for them, then do the final spooling
 *
 * After the worker threads have terminated, the JSV instances and the reporting module
 * are shut down. Unless another qmaster instance has already taken over, the job and
 * AR id counters are stored, and the users and projects with booked but not yet spooled
 * usage are spooled (ocs::SharetreeUsage::spool_all()). Users and projects without such
 * usage are not spooled again (CS-3521).
 *
 * @return nothing
 */
void
sge_worker_terminate() {
   DENTER(TOP_LAYER);

   bool do_final_spooling;

   /*
    * trigger pthread_cancel for each thread so that further 
    * shutdown process will be faster
    */
   for (ocs::comm::Thread *pool_thread : Main_Control.worker_thread_pool->threads()) {
      cl_thread_shutdown(pool_thread);
   }

   GlobalRequestQueue.wakeup_waiting();

   /*
    * Shutdown/delete the threads and wait for termination
    */
   ocs::comm::Thread *thread = Main_Control.worker_thread_pool->first();
   while (thread != nullptr) {
      DPRINTF("gets canceled\n");
      Main_Control.worker_thread_pool->delete_thread(thread);

      thread = Main_Control.worker_thread_pool->first();
   }
   DPRINTF("all " SFN " threads terminated\n", to_cstr(WORKER_THREAD));

   do_final_spooling = sge_qmaster_do_final_spooling();

   /* shutdown and remove JSV instances */
   jsv_list_remove_all();

   reporting_shutdown(nullptr, do_final_spooling);
   DPRINTF("accounting and reporting module has been shutdown\n");

   /*
    * final spooling is only done if the shutdown of the current instance
    * of this master process is not triggered due to the fact that
    * shadowd started another instance which is currently running ...
    *
    * ... in that case we would overwrite data which might have already
    * changed in the second instance of the master
    */
   if (do_final_spooling) {
      sge_store_job_number(nullptr, nullptr);
      sge_store_ar_id(nullptr, nullptr);
      DPRINTF("job/ar counter were made persistent\n");
      /* CS-1239, CS-3521: spool the users and projects marked spool-dirty since the last
       * periodic share tree spool; spool_all() writes each of them completely. All users
       * and projects are no longer re-spooled here: every change of a spooled field reaches
       * the spool by one of these paths (audit CS-3521):
       *
       *   GDI add/mod/del, startup cleanups                 spooled right away
       *   booked usage of a finished job                    marked spool-dirty
       *   usage clear (qconf -clearusage, CS-3502)          marked spool-dirty
       *   moved delete_time of an auto user (submit)        marked spool-dirty
       *   moved delete_time of an auto user (jobs)          marked spool-dirty per bucket, at most 6 h
       *   delete_time 0 after a failed auto user delete     marked spool-dirty
       *   decay of usage, usage_seqno                       not spooled, the next qmaster decays
       *                                                     from the spooled usage_time_stamp
       *   version, job counters, consider_with_categories   not spooled fields, rebuilt at start
       */
      {
         // the timer thread still runs: its spool handler pops the same FIFOs under the read lock
         // and its tick handler changes the users and projects, so only the write lock excludes both
         ocs::uti::ScopedLock global_lock(LOCK_GLOBAL, LOCK_WRITE);
         ocs::SharetreeUsage::spool_all(ocs::SessionManager::GDI_SESSION_NONE);
      }
      DPRINTF("final job and user/project spooling has been triggered\n");
   }

   // the persistence module is shut down in main() after the timer thread has terminated,
   // the timer's event handlers still spool

   INFO(MSG_THREADPOOL_XTERMINATED_S, to_cstr(WORKER_THREAD));

   DRETURN_VOID;
}

/** @brief One worker thread: take a request, answer it, repeat
 *
 * @param arg see the brief above
 * @return never returns; the thread is cancelled at shutdown
 */
[[noreturn]] void *
sge_worker_main(void *arg) {
   DENTER(TOP_LAYER);

   auto *thread_config = (ocs::comm::Thread *) arg;
   monitoring_t monitor;
   monitoring_t *p_monitor = &monitor;
   uint64_t next_prof_output = 0;

   DPRINTF("started\n");

   // set thread name and id used by logging an others
   const char *thread_name = thread_config->thread_name.c_str();
   int thread_id = thread_config->thread_id;
   component_set_thread_name(thread_name);
   component_set_thread_id(thread_id);
   DPRINTF(SFN "(%d) started\n", thread_name, thread_id);

   // init monitoring
   cl_thread_func_startup(thread_config);
   sge_monitor_init(p_monitor, thread_config->thread_name.c_str(), GDI_EXT, WT_WARNING, WT_ERROR,
                    ocs::ReportingFileWriter::create_monitoring_records);
   sge_qmaster_thread_init(QMASTER, WORKER_THREAD, true);

   /* register at profiling module */
   set_thread_name(pthread_self(), "Worker Thread");
   conf_update_thread_profiling("Worker Thread");

   while (true) {
      ocs::gdi::Packet *packet = nullptr;

      /*
       * Wait for packets. As long as packets are available cancellation
       * of this thread is ignored. The shutdown procedure in the main 
       * thread takes care that packet producers will be terminated 
       * before all worker threads so that this won't be a problem.
       */
      MONITOR_IDLE_TIME(packet = static_cast<ocs::gdi::Packet *>(
                           GlobalRequestQueue.wait_for_task(1, ocs::uti::TaskType::GDI_PACKET)),
                        p_monitor, mconf_get_monitoring_options());

      MONITOR_SET_QLEN(p_monitor, GlobalRequestQueue.get_task_count());

      // during shutdown wait_for_task() returns at once, also without a packet
      const bool got_packet = packet != nullptr;

      // handle the packet if there is one, also during shutdown
      if (got_packet) {
         bool is_only_read_request = true;
         bool adds_jobs = false;  // CS-3368: the packet holds a job submission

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
             *
             * GET_PROCEDURE belongs here next to GET (CS-2815). A procedure that
             * only reads used to reach this thread never - get_datastore_type()
             * answered every GET_PROCEDURE from the reader data store, and the
             * reader thread exempts it in the same way. CS-2799 sends a qconf
             * procedure issued by a manager to the global data store instead, so
             * that a read right after a write cannot see a mirror that has not
             * caught up; that lands it here, and without this exemption such a
             * read would take the global write lock and serialise the daemon.
             *
             * This holds only as long as procedures are read only, which every
             * one of them is: their server side models do nothing but select
             * from a master list. A procedure that may modify state gets its own
             * command value and is deliberately absent from this test.
             *
             * WARNING: the qconf write procedures (MOD_PROCEDURE) parse their
             * text with the flatfile scanner, which is not thread safe. They
             * rely on the global write lock taken below; never let them run
             * under LOCK_READ (see the warning in sge_flatfile.h).
             */
            for (const auto *task : packet->tasks) {
               auto command = task->command;

               if (command != ocs::gdi::Command::GET &&
                   command != ocs::gdi::Command::GET_PROCEDURE) {
                  is_only_read_request = false;
               }
               if (command == ocs::gdi::Command::ADD && task->target == ocs::gdi::Target::JB_LIST) {
                  adds_jobs = true;
               }
            }
         } else {
            // PACKET_REPORT_REQUEST or PACKET_ACK_REQUEST
            is_only_read_request = false;
         }

         // CS-3368: a packet that adds jobs times its script prewrite, its wait for the lock and its job adds;
         // CS-3388: the scripts of submitted jobs are written before the global lock is taken
         if (adds_jobs) {
            ocs::JobAddTiming::packet_begin(p_monitor);
            ocs::JobScriptPrewrite::write(packet);
            ocs::JobAddTiming::packet_prewritten();
         }

         // acquire the correct lock, read for read-only requests, write otherwise
         ocs::uti::ScopedLock global_lock(LOCK_GLOBAL, is_only_read_request ? LOCK_READ : LOCK_WRITE, p_monitor);
         if (adds_jobs) {
            ocs::JobAddTiming::packet_locked();
         }

         // handle the request (GDI/Report/Ack ...
         if (packet->request_type == PACKET_GDI_REQUEST) {
            sge_set_commit_required();

            ocs::tom::ListPtr<ocs::tom::AN> tmp_answer_list;
            if (!packet->is_intern_request) {
               packet->pack_header(&tmp_answer_list, &packet->pb);
            }

            for (size_t i = 0; i < packet->tasks.size(); ++i) {
               bool has_next = (i < packet->tasks.size() - 1);

               ocs::gdi::Task *task = packet->tasks[i];
               sge_c_gdi_process_in_worker(packet, task, &(task->answer_list), p_monitor, has_next);
            }

            sge_commit(packet->gdi_session);
         } else if (packet->request_type == PACKET_REPORT_REQUEST) {
            sge_set_commit_required();

            sge_c_report(packet, packet->tasks[0], packet->host, packet->commproc, packet->commproc_id, packet->tasks[0]->data_list, p_monitor);

            sge_commit(packet->gdi_session);
         } else if (packet->request_type == PACKET_ACK_REQUEST) {
            sge_c_ack(packet, packet->tasks[0], p_monitor);
         } else {
            DPRINTF("unknown request type %d\n", packet->request_type);
         }

         global_lock.unlock();
         if (adds_jobs) {
            ocs::JobAddTiming::packet_end();

            // CS-3388: the scripts written before the lock whose jobs were not added, outside the lock
            ocs::JobScriptPrewrite::remove_unused(packet);
         }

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
                * worker thread if it handled a request. Only this makes sure that
                * other worker threads can handle incoming requests. Otherwise,
                * it might be possible that one worker threads handles all requests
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

         thread_output_profiling("worker thread profiling summary:", &next_prof_output);

         sge_monitor_output(p_monitor);
      }

      // pthread cancellation point
      int execute = 0;
      pthread_cleanup_push(sge_worker_cleanup_monitor, static_cast<void *>(p_monitor));
      cl_thread_func_testcancel(thread_config);
      pthread_cleanup_pop(execute); // cleanup monitor

      // we still process requests also during shutdown until the thread is explicitly cancelled;
      // without a request wait a little like the reader, listener and timer threads do, else the
      // loop spins and can starve the main thread that is to cancel it
      if (!got_packet) {
         sge_thread_usleep_during_shutdown();
      }
   }

   // Don't add cleanup code here. It will never be executed. Instead, register a cleanup function with
   // pthread_cleanup_push()/pthread_cleanup_pop() before and after the call of cl_thread_func_testcancel()
}

