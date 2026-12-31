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
 * @brief sge_qmaster - the cluster's master daemon
 */

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <iostream>

#include "ocs_Bootstrap.h"

#ifdef WITH_PYTHON_IN_QMASTER
#  include "pybind11/embed.h"
#endif

#include "uti/ocs_TerminationManager.h"
#include "uti/ocs_startup_progress.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_arch.h"
#include "uti/sge_log.h"
#include "uti/sge_monitor.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_thread_ctrl.h"
#include "uti/sge_time.h"
#include "uti/sge_unistd.h"
#include "uti/sge.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/msg_tom.h"
#include "tom/ocs_Model.h"

#include "comm/cl_commlib.h"

#include "gdi/ocs_gdi_ClientBase.h"

#include "evm/sge_event_master.h"

#include <cinttypes>
#include "ocs_MirrorDataStore.h"
#include "ocs_ReportingFileWriter.h"
#include "sge_thread_main.h"
#include "sge_give_jobs.h"
#include "sge_qmaster_heartbeat.h"
#include "sge_thread_listener.h"
#include "sge_thread_signaler.h"
#include "sge_thread_scheduler.h"
#include "sge_thread_timer.h"
#include "sge_thread_worker.h"
#include "sge_persistence_qmaster.h"
#include "sge_thread_reader.h"
#include "sge_thread_event_master.h"
#include "sge_c_gdi_procedure.h"
#include "ocs_JobAddTiming.h"
#include "procedure/qconf/ocs_QConfModelServer.h"
#include "ocs_QConfMemberQmaster.h"
#include "ocs_QConfPurgeQmaster.h"
#include "ocs_QConfShareTreeQmaster.h"
#include "ocs_QConfUsageQmaster.h"
#include "ocs_QConfDeleteQmaster.h"
#include "ocs_QConfWriteQmaster.h"
#include "sge_calendar_qmaster.h"

#include "sge_thread_utility.h"
#include "setup_qmaster.h"
#include "qmaster_heartbeat.h"
#include "shutdown.h"
#include "sge_qmaster_threads.h"
#include "msg_qmaster.h"

#if defined(SOLARIS)
#   include "sge_smf.h"
#endif

static void init_sig_action_and_mask();

/// Set once the spooled data is read and the threads answering requests run; until then clients are refused and
/// qping reports #OCS_QMASTER_STATUS_STARTING_UP (CS-3522)
static std::atomic<bool> qmaster_startup_done{false};

static bool
ocs_qmaster_admit_endpoint(const char *comp_host, const char *comp_name, unsigned long comp_id,
                           std::string *refusal_text);

/**
 * @brief Commlib status callback function
 *
 *  This is the implementation of the commlib application status callback
 *  function. This function is called from the commlib when a connected
 *  client wants to get a SIRM (Status Information Response Message).
 *  The standard client for this action is the qping command.
 *  The callback function is set with cl_com_set_status_func() before the
 *  commlib handle of qmaster is created.
 *  The function is called by a commlib thread which is not in the
 *  context of the qmaster application. This means no qmaster specific
 *  functions should be called (locking of global variables).
 *  status 0:  no errors
 *  status 1:  one or more threads has reached warning timeout
 *  status 2:  one or more threads has reached error timeout
 *  status 3:  thread alive timeout struct not initalized
 *  status 4:  qmaster is still starting up, it reads its spooled data and
 *             refuses clients (CS-3522); the endpoint answers nevertheless, so
 *             sge_shadowd and a second sge_qmaster see it as running; the info
 *             reports the startup progress, e.g.
 *             "STARTING: phase 8/17 (jobs: debit ...) takeable 123456" (CS-3623), whose
 *             last word, a counter that grows while qmaster loads, sge_shadowd
 *             evaluates
 *  With monitoring on, the phase timing of the stored procedures (CS-3331) and
 *  of the job submissions (CS-3368) is appended to the info message; it only
 *  reads atomic counters.
 *
 * @param info_message receives the status text for commlib
 *
 * @return status of application
 *
 * @note This function is MT save
 */
unsigned long
sge_qmaster_application_status(std::string *info_message) {
   if (!qmaster_startup_done.load(std::memory_order_acquire)) {
      if (info_message != nullptr) {
         // the startup progress: sge_shadowd reads the counter, the last word, to tell loading from hanging
         info_message->clear();
         ocs::uti::sprintf_append(*info_message, MSG_QMASTER_STARTING_UP_STATUS_S,
                                  ocs_startup_progress_text().c_str());
         info_message->append("\n");
      }
      return OCS_QMASTER_STATUS_STARTING_UP;
   }
   const uint32_t monitor_time = mconf_get_monitor_time();
   // CS-3331: with monitoring on, the phase timing of the stored procedures follows the thread lines
   // CS-3368: and the phase timing of the job submissions
   const std::string report = monitor_time != 0 ? ocs_procedure_timing_report() + ocs::JobAddTiming::report()
                                                : std::string{};
   return sge_monitor_status(info_message, monitor_time, report);
}

/**
 * @brief Commlib admission callback: refuse clients while qmaster is starting up
 *
 *  qmaster listens on its port before it reads the spooled data: the endpoint has to answer a status request
 *  (SIM) during the whole startup, because sge_shadowd and a second sge_qmaster take the master over only from
 *  a qmaster that does not answer. A request of a client, however, is not processed before the listener
 *  threads run, and the client ran into its synchronous receive timeout (CS-3522). So until the startup is done
 *  only the endpoints are admitted that ask for the status: qping, sge_shadowd and sge_qmaster. All others get
 *  a connect response "service not ready" with a text that says why, at once; a GDI client takes it as
 *  transient and sends its request again until its synchronous receive timeout is used up.
 *
 *  The function is called by a commlib thread with the connection list locked; it only reads an atomic flag.
 *
 * @param comp_host host of the connecting endpoint, not used
 * @param comp_name component name of the connecting endpoint
 * @param comp_id component id of the connecting endpoint, not used
 * @param refusal_text receives the reason when the endpoint is refused
 * @return true to admit the endpoint, false to refuse it
 *
 * @note MT-NOTE: ocs_qmaster_admit_endpoint() is MT safe
 */
static bool
ocs_qmaster_admit_endpoint([[maybe_unused]] const char *comp_host, const char *comp_name,
                           [[maybe_unused]] unsigned long comp_id, std::string *refusal_text) {
   if (qmaster_startup_done.load(std::memory_order_acquire)) {
      return true;
   }
   if (comp_name != nullptr &&
       (strcmp(comp_name, "qping") == 0 || strcmp(comp_name, CL_COM_DEBUG_CLIENT_NAME) == 0 ||
        strcmp(comp_name, to_cstr(SHADOWD)) == 0 || strcmp(comp_name, to_cstr(QMASTER)) == 0)) {
      return true;
   }
   if (refusal_text != nullptr) {
      *refusal_text = MSG_QMASTER_STARTING_UP_REFUSED;
   }
   return false;
}

/**
 * @brief Qmaster entry point
 *
 * Qmaster entry point.
 * NOTE: The main thread must block all signals before any additional thread
 * is created. Failure to do so will ruin signal handling!
 *
 * @param argc number of commandline arguments
 * @param argv commandline arguments
 *
 * @return success; exits with 1 if the object model is rejected, after printing the reason to stderr
 *
 * @note We check whether 'SGE_ROOT' is set before we daemonize. Once qmaster is
 *       a daemon, we are no longer connected to a terminal and hence can not
 *       output an error message to stdout or stderr.
 *
 *       We need to inovke 'prepare_enroll()' *before* the user id is switched via
 *       'become_admin_user()'. This is because qmaster must be able to bind a so
 *       called reserved port (requires root privileges) if configured to do so.
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "qmaster");

   int max_enroll_tries;
   int ret_val;
   uint64_t start_time = sge_get_gmt64();
   monitoring_t monitor;
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   // installed before daemonizing: afterwards stderr is /dev/null, and the message file is not set up yet, so a
   // rejected model would end qmaster without a trace; the threads install the same model again, which is cheap
   if (std::string reason; !ocs::tom::install_model(ocs::tom::gcs_model(), &reason)) {
      fprintf(stderr, MSG_TOM_MODELREJECTED_S, reason.c_str());
      fprintf(stderr, "\n");
      sge_exit(1);
   }

#ifdef WITH_PYTHON_IN_QMASTER
   // @todo: initialize_interpreter() is called within scoped_interpreter(). This function allows to disable signal handling. We need to find out what this means for the qmaster.

   // This is necessary to initialize the Python interpreter in the main thread. It will be automatically
   // finalized when the main thread exits.
   pybind11::scoped_interpreter python;


   // Import the Python module that contains the Python code we want to execute within embedded Python.
   // This will show already here if the module can be found. (Early exit in case of error)
   pybind11::module_ gcs_bridge_module;
   try {
      gcs_bridge_module = pybind11::module::import("gcs_bridge");
   } catch (const pybind11::error_already_set &e) {
      // If the Python module could not be imported, we print the error message and exit.
      std::cerr << e.what() << std::endl;
      std::cerr << "To solve this you can add the correct path to your PYTHONPATH (export PYTHONPATH=$SGE_ROOT/lib/$SGE_ARCH)" << std::endl;
      sge_exit(1);
   }

   // The GIL must be released here. The main thread is not interested in doing any Python work.
   // After this call all other threads can acquire the GIL with py::gil_scoped_acquire acquire; before
   // they do any Python work.
   pybind11::gil_scoped_release release;
#endif

   sge_monitor_init(&monitor, "MAIN", NONE_EXT, MT_WARNING, MT_ERROR,
                    ocs::ReportingFileWriter::create_monitoring_records);

   sge_get_root_dir(true, nullptr, 0, true);

#ifdef __SGE_COMPILE_WITH_GETTEXT__
   sge_init_language_func((gettext_func_type)gettext, (setlocale_func_type)setlocale, (bindtextdomain_func_type)bindtextdomain, (textdomain_func_type)textdomain);
   sge_init_language(nullptr,nullptr);
#endif

   // If possible we want to generate a core dump. Try to set OS specific core dump settings
   if (!ocs::TerminationManager::allow_core_dumps()) {
      sge_exit(1);
   }

   /*
    * qmaster doesn't support any commandline anymore,
    * but we should show version string and -help option
    */
   if (argc != 1) {
      sigset_t sig_set;
      sigfillset(&sig_set);
      pthread_sigmask(SIG_SETMASK, &sig_set, nullptr);
      sge_qmaster_thread_init(QMASTER, MAIN_THREAD, true);
      sge_process_qmaster_cmdline(argv);
      sge_exit(1);
   }

   /*
    * daemonize qmaster
    * set filedescriptor limits
    * and initialize libraries to be used in multithreaded environment
    * also take care that finished child processed of this process become
    * zombie jobs
    */
   bool has_daemonized = sge_daemonize_qmaster();
   init_sig_action_and_mask();

   /* init qmaster threads without becoming admin user */
   sge_qmaster_thread_init(QMASTER, MAIN_THREAD, false);

   component_set_daemonized(has_daemonized);

   /*
    * The port is listened on as soon as the commlib handle exists, long before the spooled data is read, so that
    * sge_shadowd and a second qmaster see this one as running. The hooks refusing clients and reporting the
    * startup to qping are set before, so no client gets through before qmaster can answer it (CS-3522).
    */
   // the status reports the startup progress from now on, phase 0 until the spool is opened (CS-3623)
   ocs_startup_progress_begin(static_cast<uint32_t>(OcsQmasterStartupPhase::COUNT));
   cl_com_set_admission_func(ocs_qmaster_admit_endpoint);
   ret_val = cl_com_set_status_func(sge_qmaster_application_status);
   if (ret_val != CL_RETVAL_OK) {
      ERROR(SFNMAX, ocs::comm::error_text(ret_val));
   }

   /* this must be done as root user to be able to bind ports < 1024 */
   max_enroll_tries = 30;
   while (cl_com_get_handle(to_cstr(QMASTER), 1) == nullptr) {
      if (ocs::gdi::ClientBase::prepare_enroll(&alp) != CL_RETVAL_OK) {
         answer_list_output(&alp);
      }
      max_enroll_tries--;
      if (max_enroll_tries <= 0) {
         /* exit after 30 seconds */
         CRITICAL(SFNMAX, MSG_QMASTER_COMMUNICATION_ERRORS);
         sge_exit(1);
      }
      cl_com_handle_t *handle = cl_com_get_handle(to_cstr(QMASTER), 1);
      if (handle != nullptr) {
         // this is the smallest possible synchron receive timeout
         // it is used by listener threads waiting for messages
         // the default (5s) seems pretty high, if listener threads pass their main loop once a second in an idle
         // system, this shouldn't cause any noticeable load
         cl_com_set_synchron_receive_timeout(handle, 1);
      } else {
         /* sleep when prepare_enroll() failed */
         sleep(1);
      }
   }

   /*
    * now we become admin user change into the correct root directory set the
    * the target for logging messages
    */
   sge_become_admin_user(ocs::Bootstrap::get_admin_user());
   sge_chdir_exit(ocs::Bootstrap::get_qmaster_spool_dir(), 1);
   log_state_set_log_file(ERR_FILE);
   component_set_exit_func(sge_exit_func);

#if defined(SOLARIS)
   /* Init shared SMF libs if necessary */
   if (sge_smf_used() == 1 && sge_smf_init_libs() != 0) {
       sge_exit(1);
   }
#endif

   /*
    * We do increment the heartbeat manually here. This is the 'startup heartbeat'.
    * The first time the hearbeat will be incremented through the heartbeat event
    * handler is after about HEARTBEAT_INTERVAL seconds. The hardbeat event handler
    * is setup during the initialisazion of the timer thread.
    */
   // a qmaster started to take over from a stalled one writes it only once the takeover is verified, see
   // sge_setup_qmaster(): if it retreats, the heartbeat must not have moved (CS-3623)
   if (uint64_t stalled_counter = 0; !ocs_startup_progress_takeover_counter(&stalled_counter)) {
      inc_qmaster_heartbeat(QMASTER_HEARTBEAT_FILE, HEARTBEAT_INTERVAL, nullptr);
   }

   /*
    * Event master module has to be initialized already here because
    * sge_setup_qmaster() might already access it although event delivery
    * thread is not running.
    *
    * Corresponding shutdown is done in sge_event_master_terminate();
    *
    * EB: In my opinion the init function should called in
    * sge_event_master_initialize(). Is it possible to move that call?
    */
   sge_event_master_init();

   // startup stages 1 and 2 (CS-3623): read the spool with writes blocked, repairs change only memory
   sge_setup_qmaster(argv);

   // startup stage 3: verify that this qmaster may start, then write the repairs; before any thread that writes
   ocs_qmaster_commit_startup();
   ocs_qmaster_log_startup_phases();
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::START_THREADS);

   /* CS-2820: "qconf -stl" runs as a stored procedure, and its data is this
    * daemon's own thread state rather than a data store object. A library must
    * not call into a daemon, so the function that builds the list is handed to
    * the procedure model here, before any worker can answer a request. */
   ocs::qconf_set_thread_pool_provider(ocs_get_active_thread_list);
   // CS-2822: the procedure library cannot call into the daemon, so the writing
   // code is handed to it here, once, the same way the thread pool list is.
   ocs::set_qconf_write_provider(qconf_write_from_procedure);
   // CS-2962: and the function of every qconf action, likewise - the purge of
   // host specific queue values (CS-2948) and the access list membership (CS-2959).
   ocs::set_qconf_action_provider(ocs::QConfActionParameter::QUEUE_PURGE, qconf_purge_from_procedure);
   ocs::set_qconf_action_provider(ocs::QConfActionParameter::USERSET_MEMBERS, qconf_member_from_procedure);
   ocs::set_qconf_action_provider(ocs::QConfActionParameter::USAGE_CLEAR, qconf_usage_clear_from_procedure);
   ocs::set_qconf_action_provider(ocs::QConfActionParameter::SHARETREE_NODES, qconf_sharetree_nodes_from_procedure);
   ocs::set_qconf_action_provider(ocs::QConfActionParameter::OBJECT_DELETE, qconf_delete_from_procedure);
   ocs::set_qconf_action_provider(ocs::QConfActionParameter::HGROUP_MEMBERS, qconf_hgroup_member_from_procedure);

   /*
    * Setup all threads and initialize corresponding modules.
    * Order is important!
    */
   sge_signaler_initialize();
   sge_event_master_initialize();

   ocs::event_mirror_initialize();

   sge_timer_initialize(&monitor);
   // In case we are using simulated execds, we need to register timed events to handle them.
   create_timed_events_for_simulated_jobs();

   sge_worker_initialize();

   // before we start reader and listener, we wait for the mirror threads to be ready; a mirror thread that
   // could not subscribe its events logged it, qmaster does not start then and shuts down again (CS-3380)
   if (ocs::event_mirror_block_till_initial_events_handled()) {
      sge_reader_initialize();
      sge_listener_initialize();
      sge_scheduler_initialize(nullptr);

      // the listener threads run, clients are admitted from now on and qping reports the threads (CS-3522)
      qmaster_startup_done.store(true, std::memory_order_release);
      cl_com_set_admission_func(nullptr);
      ocs_startup_progress_end();

      INFO("qmaster startup took %f seconds", sge_gmt64_to_gmt32_double(sge_get_gmt64() - start_time));
   } else {
      sge_qmaster_shutdown_via_signal_thread(1);
   }

   /*
    * Block till signal from signal thread arrives us
    */
   sge_thread_wait_for_signal();

   /*
    * Shutdown all threads and shutdown corresponding modules.
    * Order is important!
    */
   sge_scheduler_terminate(nullptr);

   sge_listener_terminate();
   sge_reader_terminate();
   sge_worker_terminate();
   ocs::gdi::destroy_task_queues();

   sge_timer_terminate();

   // after the last thread that spools (worker, timer) has terminated: a thread exiting later
   // would no longer close its spooling connection (thread specific data of a deleted key)
   sge_shutdown_persistence(nullptr);
   DPRINTF("persistence module has been shutdown\n");

   ocs::event_mirror_terminate();
   sge_event_master_terminate();
   sge_signaler_terminate();

   /*
    * Remaining shutdown operations
    */
   // sge_clean_lists();
   ocs::DataStore::free_all_master_lists();
   sge_monitor_free(&monitor);

   sge_shutdown(sge_qmaster_get_exit_state());

   DRETURN(0);
} /* main() */

/**
 * @brief Initialize signal action and mask
 *
 * Initialize signal action and mask.
 * NOTE: We ignore SIGCHLD. This, together with the 'SA_NOCLDWAIT' flag,
 * does make sure, that an unwaited for child process will not become
 * a zombie process.
 */
static void init_sig_action_and_mask() {
   struct sigaction sa{};
   sigset_t sig_set;

   sa.sa_handler = SIG_IGN;
   sigemptyset(&sa.sa_mask);
   sa.sa_flags = SA_NOCLDWAIT;
   sigaction(SIGCHLD, &sa, nullptr);

   sigfillset(&sig_set);
   pthread_sigmask(SIG_SETMASK, &sig_set, nullptr);
}
