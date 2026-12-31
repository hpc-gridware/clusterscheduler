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
 *  Portions of this software are Copyright (c) 2011 Univa Corporation
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Bringing qmaster up: spool, master lists, built-in complexes and threads
 */

#include <cstring>
#include <new>
#include <csignal>
#include <ctime>

#include <sys/resource.h>

#include <optional>
#include <memory>
#include <string>
#include <utility>

#include "uti/ocs_Bootstrap.h"
#include "uti/ocs_OpenSSL.h"
#include "uti/ocs_TerminationManager.h"
#include "uti/config_file.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_startup_progress.h"
#include "uti/ocs_string_format.h"
#include "uti/ocs_Bits.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/sge_bootstrap_files.h"
#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge.h"
#include "uti/sge_spool.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"

#include "evm/sge_event_master.h"

#include "spool/ocs_spool_duplicates.h"
#include "spool/ocs_spool_startup.h"
#include "spool/sge_spooling.h"

#include "sgeobj/parse.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_Role.h"
#include "sgeobj/ocs_Session.h"
#include "sgeobj/ocs_Usage.h"
#include "sgeobj/sge_hgroup.h"
#include "sgeobj/ocs_Matcher.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_resource_quota.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_qinstance_state.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_userprj.h"
#include "sgeobj/sge_manop.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_suser.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/ocs_object_type.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_ASOLIST.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/tom/ocs_tom_HR.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_RL.h"
#include "sgeobj/tom/ocs_tom_RQS.h"
#include "sgeobj/tom/ocs_tom_SPA.h"
#include "sgeobj/tom/ocs_tom_SPC.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "sgeobj/tom/ocs_tom_SU.h"
#include "sgeobj/tom/ocs_tom_UE.h"
#include "sgeobj/tom/ocs_tom_UPU.h"
#include "sgeobj/tom/ocs_tom_UU.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_SO.h"
#include "sgeobj/tom/ocs_tom_UA.h"
#include "sgeobj/tom/ocs_tom_UPP.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_US.h"

#include "comm/ocs_CommLimits.h"
#include "comm/cl_commlib.h"
#include "gdi/ocs_gdi_ClientBase.h"

#include "sched/debit.h"

#include "ocs_CategoryQmaster.h"
#include "sge_advance_reservation_qmaster.h"
#include "sge_qinstance_qmaster.h"
#include "sge_qmod_qmaster.h"
#include "sge_persistence_qmaster.h"
#include "sge_sharetree_qmaster.h"
#include "sge_host_qmaster.h"
#include "sge_pe_qmaster.h"
#include "sge_cqueue_qmaster.h"
#include "sge_job_qmaster.h"
#include "sge_task_depend.h"
#include "sched_conf_qmaster.h"
#include "configuration_qmaster.h"
#include "lock.h"
#include "qmaster_heartbeat.h"
#include "sge_qmaster_heartbeat.h"
#include "usage.h"
#include "shutdown.h"
#include "sge_give_jobs.h"
#include "setup_qmaster.h"

#include "msg_daemons_common.h"
#include "msg_qmaster.h"
#include "msg_common.h"

/** @brief One built-in complex entry, as it is created on a fresh cluster
 *
 * The complex entries a cluster starts with - `slots`, `h_vmem`, `arch` and
 * the rest - are defined by this table rather than spooled, so that a new
 * installation has them before anyone configures anything.
 */
struct cmplx_tmp {
   const char *name;              ///< The resource's name
   const char *shortcut;          ///< Its abbreviation, as accepted on a command line
   ocs::CEntry::Type valtype;     ///< Its value type
   uint32_t relop;                ///< How a request is compared against it
   uint32_t consumable;           ///< Whether it is consumed by a job, and per slot or per job
   const char *valdefault;        ///< What a job requests when it does not say
   uint32_t requestable;          ///< Whether a job may request it at all
   const char *urgency_weight;    ///< How much requesting it adds to a job's urgency
};

static void
process_cmdline(char **);

static ocs::tom::ListPtr<ocs::tom::AN> parse_cmdline_qmaster(char **, ocs::tom::ListPtr<ocs::tom::SPA> &);

static ocs::tom::ListPtr<ocs::tom::AN> parse_qmaster(ocs::tom::List<ocs::tom::SPA>, uint32_t *);

static void
qmaster_init();

static void
communication_setup();

static bool
is_qmaster_already_running(const char *qmaster_spool_dir);

static void
qmaster_lock_and_shutdown(int anExitValue);

static int
setup_qmaster();

template <sge_object_type V, auto NameF, auto DebitedF>
static void
remove_invalid_job_references(const char *object_name);

static void
remove_irrelevant_userprj_usage(bool user, ocs::tom::ConstList<ocs::tom::UA> usage_weight_list);

static void
debit_all_jobs_from_qs();

static void
clear_deferred_starts(ocs::tom::Element<ocs::tom::JB> jep);

static bool
ocs_qmaster_check_unique_keys(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);

static void
ocs_qmaster_add_pseudo_host(const char *name);


/**
 * @brief After the takeover from a stalled qmaster: make sure that it has not decided to start meanwhile (CS-3623)
 *
 * sge_shadowd takes over from a qmaster that still answers only if its startup stood still, and this qmaster
 * checked in prepare_enroll() that the counter still stands where the shadowd found it. The stalled qmaster may
 * go on any time after that check. It reads act_qmaster in its phase VERIFY and exits if another host is named
 * there; that is safe only if it reads after this qmaster has written its name. So it is asked once more, after the
 * write:
 *
 * - still in a takeable phase, i.e. before VERIFY: it reads act_qmaster only later and finds this host there, the
 *   takeover goes on;
 * - any other answer (VERIFY or later, running) and no answer at all: it may have read act_qmaster before the
 *   write and decided to start. When in doubt, no takeover: its name is written back into act_qmaster and this
 *   qmaster exits before it has read the spool. If the stalled qmaster had read this host's name instead, it exits
 *   as well, and sge_shadowd takes over again later, as from any qmaster that does not answer.
 *
 * The request goes through the handle of this qmaster; with TLS its client side verifies the qmaster on
 * @p old_master with the certificate prepare_enroll() configured for the act_qmaster host, which is that host.
 *
 * The write back is a compare and write: it is done only if act_qmaster still names this host. The lock file that
 * sge_shadowd created before it started this qmaster is still held, see sge_setup_qmaster(), so no other
 * sge_shadowd can start a qmaster meanwhile; a qmaster that another shadowd started earlier has written its host
 * into act_qmaster before that qmaster released the lock, and its name is not overwritten. The lock is released
 * before the exit, so that a sge_shadowd can try again later.
 *
 * For the testsuite, `SGE_TEST_TAKEOVER_VERIFY_DELAY` waits that many seconds between the write and the request,
 * so that the stalled qmaster can go on into VERIFY meanwhile.
 *
 * @param old_master the host act_qmaster named before this qmaster wrote its own name
 * @param act_qmaster_file the act_qmaster file
 */
static void
ocs_qmaster_verify_takeover(const std::string &old_master, const char *act_qmaster_file) {
   DENTER(TOP_LAYER);

   if (const char *delay_text = getenv("SGE_TEST_TAKEOVER_VERIFY_DELAY"); delay_text != nullptr) {
      if (unsigned int delay = 0; ocs::uti::parse_number(delay_text, delay)) {
         sleep(delay);
      }
   }

   cl_com_handle_t *handle = cl_com_get_handle(to_cstr(QMASTER), 1);
   if (handle != nullptr) {
      cl_com_append_known_endpoint_from_name(const_cast<char *>(old_master.c_str()), to_cstr(QMASTER), 1,
                                             static_cast<int>(bootstrap_get_sge_qmaster_port()), CL_CM_AC_DISABLED,
                                             true);
      std::unique_ptr<ocs::comm::StatusInfo> status;
      const int ret = cl_commlib_get_endpoint_status(handle, const_cast<char *>(old_master.c_str()), to_cstr(QMASTER),
                                                     1, status);
      if (ret == CL_RETVAL_OK && status != nullptr && status->info &&
          ocs_startup_progress_may_take_over(status->application_status, status->info->c_str(), nullptr)) {
         DPRINTF("the qmaster taken over on " SFQ " has not reached its phase VERIFY\n", old_master.c_str());
         DRETURN_VOID;
      }
   }
   // compare and write: only a host this qmaster wrote itself is replaced
   const char *qualified_hostname = component_get_qualified_hostname();
   // a short file server error must not leave act_qmaster naming this host, which exits: a few tries
   for (int attempt = 0; attempt < 3; attempt++) {
      char act_master[CL_MAXHOSTNAMELEN + 1];
      if (std::string err_str; ocs::gdi::ClientBase::get_qm_name(act_master, act_qmaster_file, err_str) != 0) {
         ERROR("%s\n", err_str.c_str());
      } else if (sge_hostcmp(act_master, qualified_hostname) != 0) {
         break;
      } else if (std::string write_err; ocs::gdi::ClientBase::write_qm_name(old_master.c_str(), act_qmaster_file,
                                                                            write_err) == 0) {
         break;
      } else {
         ERROR("%s\n", write_err.c_str());
      }
      sleep(1);
   }
   CRITICAL(MSG_QMASTER_TAKEOVER_LOST_S, old_master.c_str());
   qmaster_unlock(QMASTER_LOCK_FILE);
   sge_exit(1);
}

/**
 * @brief Setup qmaster
 *
 * Process commandline arguments. Write the qmaster host to the 'act_qmaster'
 * file, verify a takeover from a stalled qmaster (CS-3623), then remove the
 * qmaster lock file. Initialize qmaster and reporting. The PID file is written
 * by ocs_qmaster_commit_startup().
 * NOTE: Before this function is invoked, qmaster must become admin user.
 *
 * @param anArgv the qmaster command line arguments, as passed to `main()`
 *
 * @return success
 *
 * @note MT-NOTE: sge_setup_qmaster() is NOT MT safe!
 *       MT-NOTE:
 *       MT-NOTE: This function must be called exclusively, with the qmaster main
 *       MT-NOTE: thread being the *only* active thread. In other words, do not
 *       MT-NOTE: invoke this function after any additional thread (directly or
 *       MT-NOTE: indirectly) has been created.
 *
 *       Do *not* write the qmaster pid file, before 'qmaster_init()' did return
 *       successfully. Otherwise, if we do have a running qmaster and a second
 *       qmaster is started (illegally) on the same host, the second qmaster will
 *       overwrite the pid of the qmaster started first. The second qmaster will
 *       detect it's insubordinate doing and terminate itself, thus leaving behind
 *       a useless pid.
 */
int
sge_setup_qmaster(char *anArgv[]) {
   DENTER(TOP_LAYER);

   const char *qualified_hostname = component_get_qualified_hostname();
   const char *act_qmaster_file = bootstrap_get_act_qmaster_file();

   umask(022); /* this needs a better solution */

   process_cmdline(anArgv);

   INFO(SFNMAX, MSG_STARTUP_BEGINWITHSTARTUP);

   // Started by sge_shadowd to take over from a qmaster whose startup stood still (CS-3623): act_qmaster must still
   // name the host that prepare_enroll() checked. When in doubt - unreadable, this host, another host - no takeover.
   std::string stalled_master;
   if (uint64_t stalled_counter = 0; ocs_startup_progress_takeover_counter(&stalled_counter)) {
      const char *checked_master = ocs::gdi::ClientBase::gdi_get_act_master_host(false);
      char old_master[CL_MAXHOSTNAMELEN + 1];
      if (ocs::gdi::ClientBase::get_qm_name(old_master, act_qmaster_file) != 0 || checked_master == nullptr ||
          sge_hostcmp(old_master, qualified_hostname) == 0 || sge_hostcmp(old_master, checked_master) != 0) {
         CRITICAL(MSG_QMASTER_TAKEOVER_NOACTQMASTER_S, checked_master != nullptr ? checked_master : "");
         qmaster_unlock(QMASTER_LOCK_FILE);
         sge_exit(1);
      }
      stalled_master = old_master;
   }

   // The lock file is released only after act_qmaster names this host, and after the takeover was verified: while
   // it exists, no sge_shadowd starts a qmaster, so the write and a retreat cannot cross another takeover (CS-3623).
   if (std::string err_str; ocs::gdi::ClientBase::write_qm_name(qualified_hostname, act_qmaster_file, err_str)) {
      ERROR("%s\n", err_str.c_str());
      qmaster_unlock(QMASTER_LOCK_FILE);
      sge_exit(1);
   }
   if (!stalled_master.empty()) {
      ocs_qmaster_verify_takeover(stalled_master, act_qmaster_file);
      // the startup heartbeat, which main() leaves out for a takeover until it is verified
      inc_qmaster_heartbeat(QMASTER_HEARTBEAT_FILE, HEARTBEAT_INTERVAL, nullptr);
   }
   qmaster_unlock(QMASTER_LOCK_FILE);

   qmaster_init();

   // the pid file is written by ocs_qmaster_commit_startup(), once this qmaster has verified that it may start:
   // a qmaster taken over while it loaded must not overwrite the pid file of the new master (CS-3623)
   DRETURN(0);
}

/**
 * @brief Initialize a qmaster thread
 *
 * Subsume functions which need to be called immediately after thread
 * startup. This function does make sure that the thread local data
 * structures do contain reasonable values. Exits qmaster with 1 if the
 * object model is rejected (main() has installed it before daemonizing, so
 * that happens only if a thread is started without it) or the thread cannot
 * be set up.
 *
 * @param prog_id the program, QMASTER
 * @param thread_id the thread to initialize
 * @param switch_to_admin_user become admin user if set to true
 *
 * @return 0
 *
 * @note MT-NOTE: sge_qmaster_thread_init() is MT safe
 *       MT-NOTE:
 *       MT-NOTE: sge_qmaster_thread_init() should be invoked at the beginning
 *       MT-NOTE: of a thread function.
 */
int
sge_qmaster_thread_init(ProgName prog_id, ThreadName thread_id, bool switch_to_admin_user) {
   DENTER(TOP_LAYER);

   const char *admin_user;
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   // install signal handler for synchronous signals that will only be delivered to the thread that caused it.
   ocs::TerminationManager::install_signal_handler();

   // install terminate handler once, that shows us uncaught exceptions
   if (thread_id == SIGNAL_THREAD) {
      ocs::TerminationManager::install_terminate_handler();
   }

   // install the object model the list library takes field names and static descriptors from; qmaster cannot run
   // without it, install_model() has logged why it was rejected
   if (!ocs::tom::install_model(ocs::tom::gcs_model())) {
      sge_exit(1);
   }

   if (ocs::gdi::ClientBase::setup(prog_id, thread_id, &alp, true) != ocs::gdi::ErrorValue::AE_OK) {
      answer_list_output(&alp);
      sge_exit(1);
   }
   reresolve_qualified_hostname();
   DEBUG("%s: qualified hostname \"%s\"\n", __func__, component_get_qualified_hostname());
   admin_user = ocs::Bootstrap::get_admin_user();

   if (std::string str; sge_set_admin_username(admin_user, str) == -1) {
      CRITICAL(SFNMAX, str.c_str());
      sge_exit(1);
   }

   if (switch_to_admin_user) {
      if (sge_switch2admin_user()) {
         CRITICAL(SFNMAX, MSG_ERROR_CANTSWITCHTOADMINUSER);
         sge_exit(1);
      }
   }

   DRETURN(0);
} /* sge_qmaster_thread_init() */

/**
 * @brief Setup job resend events
 *
 * Register a job resend event for each job or array task which does have a
 * 'JTRANSFERING' status.
 *
 * @note MT-NOTE: sge_setup_job_resend() is not MT safe
 */
void
sge_setup_job_resend() {
   DENTER(TOP_LAYER);

   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();
   const auto master_cqueue_list = ocs::DataStore::master_list<SGE_TYPE_CQUEUE>();
   for (const auto job : master_job_list) {
      const uint32_t job_num = job.get<JB_job_number>();
      for (const auto task : job.get<JB_ja_tasks>()) {
         if (task.get<JAT_status>() == JTRANSFERING) {
            const uint32_t task_num = task.get<JAT_task_number>();
            const auto granted_queue = task.get<JAT_granted_destin_identifier_list>().front();
            const char *qname = granted_queue.get<JG_qname>();
            const auto qinstance = cqueue_list_locate_qinstance(master_cqueue_list, qname);
            // host_list_locate() searches the EH master list
            const auto host = ocs::tom::Element<ocs::tom::EH>::from_typed(
                    host_list_locate(ocs::DataStore::master_list<SGE_TYPE_EXECHOST>(),
                                     qinstance.get<QU_qhostname>()));
            uint64_t when = task.get<JAT_start_time>();
            when += sge_gmt32_to_gmt64(std::max(load_report_interval(host), MAX_JOB_DELIVER_TIME));
            te_event_t ev = te_new_event(when, TYPE_JOB_RESEND_EVENT, ONE_TIME_EVENT, job_num, task_num,
                                         "job-resend_event");
            te_add_event(ev);
            te_free_event(&ev);

            DPRINTF("Did add job resend for " sge_u32 "/" sge_u32 " at " sge_u64 "\n", job_num, task_num, when);
         }
      }
   }

   DRETURN_VOID;
} /* sge_setup_job_resend() */

/**
 * @brief Global available function for qmaster
 *
 * This function simply calls the static function process_cmdline()
 *
 * @param anArgv command line arguments from main()
 *
 * @note MT-NOTE: sge_process_qmaster_cmdline() is NOT MT safe
 *
 * @see `process_cmdline()`
 */
void
sge_process_qmaster_cmdline(char **anArgv) {
   process_cmdline(anArgv);
}

/**
 * @brief Handle command line arguments
 *
 * Handle command line arguments. Parse argument vector and handle options.
 *
 * @param anArgv pointer to agrument vector
 *
 * @note MT-NOTE: process_cmdline() is NOT MT safe.
 */
static void
process_cmdline(char **anArgv) {
   DENTER(TOP_LAYER);
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   ocs::tom::ListPtr<ocs::tom::SPA> pcmdline;
   uint32_t help = 0;

   alp = parse_cmdline_qmaster(&anArgv[1], pcmdline);
   if (alp) {
      /*
      ** high level parsing error! show answer list
      */
      for (const auto aep : *alp) {
         fprintf(stderr, "%s", aep.get<AN_text>());
      }
      alp.reset();
      pcmdline.reset();
      sge_exit(1);
   }

   alp = parse_qmaster(pcmdline.get(), &help);
   if (alp) {
      /*
      ** low level parsing error! show answer list
      */
      for (const auto aep : *alp) {
         fprintf(stderr, "%s", aep.get<AN_text>());
      }
      alp.reset();
      pcmdline.reset();
      sge_exit(1);
   }

   if (help) {
      /* user wanted to see help. we can exit */
      pcmdline.reset();
      sge_exit(0);
   }

   DRETURN_VOID;
} /* process_cmdline */

/**
 * @brief Parse command line arguments
 *
 * Decompose argument vector. Handle options and option arguments.
 *
 * @param argv pointer to argument vector
 * @param ppcmdline the parsed command line arguments (SPA) upon return
 *
 * @return pointer to answer list
 *
 * @note MT-NOTE: parse_cmdline_qmaster() is MT safe.
 */
static ocs::tom::ListPtr<ocs::tom::AN> parse_cmdline_qmaster(char **argv, ocs::tom::ListPtr<ocs::tom::SPA> &ppcmdline) {
   DENTER(TOP_LAYER);

   char **sp;
   char **rp;
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   rp = argv;
   while (*(sp = rp)) {
      /* -help */
      if ((rp = parse_noopt(sp, "-help", nullptr, ppcmdline, &alp)) != sp)
         continue;

      /* oops */
      printf("%s\n", *sp);
      sge_usage(QMASTER, stderr);
      answer_list_add_sprintf(&alp, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR, MSG_PARSE_INVALIDOPTIONARGUMENTX_S, *sp);
      DRETURN(alp);
   }

   DRETURN(alp);
} /* parse_cmdline_qmaster() */

/**
 * @brief Process options
 *
 * @param ppcmdline list of options (SPA), may be an empty handle
 * @param help flag is set upon return if help has been requested
 *
 * @return answer list
 *
 * @note MT-NOTE: parse_qmaster() is not MT safe.
 */
static ocs::tom::ListPtr<ocs::tom::AN> parse_qmaster(const ocs::tom::List<ocs::tom::SPA> ppcmdline, uint32_t *help) {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   int usageshowed = 0;

   /* Loop over all options. Only valid options can be in the
      ppcmdline list.
   */
   while (!ppcmdline.empty()) {
      /* -help */
      if (parse_flag(ppcmdline, "-help", &alp, help)) {
         usageshowed = 1;
         sge_usage(QMASTER, stdout);
         break;
      }
   }

   if (!ppcmdline.empty()) {
      if (!usageshowed) {
         sge_usage(QMASTER, stderr);
      }
      answer_list_add(&alp, MSG_PARSE_TOOMANYOPTIONS, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
      DRETURN(alp);
   }
   DRETURN(alp);
} /* parse_qmaster() */

/**
 * @brief Initialize qmaster
 *
 * Initialize qmaster. Do general setup and communication setup.
 *
 * @param anArgv process argument vector
 *
 * @note MT-NOTE: qmaster_init() is NOT MT safe.
 */
static void
qmaster_init() {
   DENTER(TOP_LAYER);

   starting_up(); /* write startup info message to message file */

   if (setup_qmaster()) {
      CRITICAL(SFNMAX, MSG_STARTUP_SETUPFAILED);
      sge_exit(1);
   }

   component_set_exit_func(qmaster_lock_and_shutdown);
   communication_setup();

   DRETURN_VOID;
}

/**
 * @brief Set up communication
 *
 * Initialize qmaster communication.
 * This function will fail, if the configured qmaster port is already in
 * use.
 * This could happen if either qmaster has been terminated shortly before
 * and the operating system did not get around to free the port or there
 * is a qmaster already running.
 *
 * It does not open the port for clients: qmaster listens since prepare_enroll() and refuses clients until
 * its startup is done (CS-3522).
 *
 * @note MT-NOTE: communication_setup() is NOT MT safe
 */
static void
communication_setup() {
   DENTER(TOP_LAYER);

   struct rlimit qmaster_rlimits{};

   const char *qualified_hostname = component_get_qualified_hostname();
   uint32_t qmaster_port = bootstrap_get_sge_qmaster_port();
   const char *qmaster_spool_dir = ocs::Bootstrap::get_qmaster_spool_dir();

   DEBUG("my resolved hostname name is: \"%s\"\n", qualified_hostname);

   cl_com_handle_t *com_handle = cl_com_get_handle(to_cstr(QMASTER), 1);

   if (com_handle == nullptr) {
      ERROR("port " sge_u32 " already bound\n", qmaster_port);

      if (is_qmaster_already_running(qmaster_spool_dir)) {
         std::string host;
         const int res = ocs::comm::HostResolve::gethostname(&host, nullptr, nullptr, nullptr);

         CRITICAL(MSG_QMASTER_FOUNDRUNNINGQMASTERONHOSTXNOTSTARTING_S,
                  ((CL_RETVAL_OK == res) ? host.c_str() : "unknown"));
      }

      sge_exit(1);
   }

   if (com_handle) {
      unsigned long max_connections = 0;

      /*
       * re-check file descriptor limits for qmaster
       */
      getrlimit(RLIMIT_NOFILE, &qmaster_rlimits);

      /* save old debug log level and set log level to INFO */
      uint32_t old_ll = log_state_get_log_level();

      /* enable max connection close mode */
      cl_com_set_max_connection_close_mode(com_handle, CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_CLIENTS);

      cl_com_get_max_connections(com_handle, &max_connections);

      /* check dynamic event client count */
      mconf_set_max_dynamic_event_clients(sge_set_max_dynamic_event_clients(mconf_get_max_dynamic_event_clients()));

      /* log startup info into qmaster messages file */
      log_state_set_log_level(LOG_INFO);
      INFO(MSG_QMASTER_FD_HARD_LIMIT_SETTINGS_U, static_cast<uint32_t>(qmaster_rlimits.rlim_max));
      INFO(MSG_QMASTER_FD_SOFT_LIMIT_SETTINGS_U, static_cast<uint32_t>(qmaster_rlimits.rlim_cur));
      INFO(MSG_QMASTER_MAX_FILE_DESCRIPTORS_LIMIT_L, max_connections);
      INFO(MSG_QMASTER_MAX_EVC_LIMIT_I, mconf_get_max_dynamic_event_clients());
#if defined(OCS_WITH_OPENSSL)
      ocs::uti::OpenSSL::log_library_info();
#endif
      log_state_set_log_level(old_ll);
   }

   sge_update_heard_from_timeout();

   /* fetching qmaster_params and begin to parse */
   std::optional<std::string> qmaster_params = mconf_get_qmaster_params();

   /* updating the commlib parameterlist with new or changed parameters */
   cl_com_update_parameter_list(qmaster_params ? qmaster_params->c_str() : nullptr);
   DPRINTF("received qmaster_params are: %s\n", ocs_conf_c_str(qmaster_params));

   // qmaster listens since its commlib handle exists; clients are admitted once the startup is done (CS-3522)

   DRETURN_VOID;
} /* communication_setup() */

/**
 * @brief Is qmaster already running
 *
 * Check, whether there is running qmaster already.
 *
 * @param qmaster_spool_dir the spool directory of qmaster that holds the PID file
 *
 * @return true if a running qmaster was detected, false otherwise
 *
 * @note MT-NOTE: is_qmaster_already_running() is not MT safe
 *
 * @bug This function will only work, if the PID found in the qmaster PID file
 *      either does belong to a running qmaster or no process at all.
 *
 *      Of course PID's will be reused. This is, however, not a problem because
 *      of the very specifc situation in which this function is called.
 */
static bool
is_qmaster_already_running(const char *qmaster_spool_dir) {
   DENTER(TOP_LAYER);
   enum {
      NULL_SIGNAL = 0
   };
   std::string pidfile;
   ocs::uti::sprintf_assign(pidfile, "%s/%s", qmaster_spool_dir, QMASTER_PID_FILE);

   const pid_t pid = sge_readpid(pidfile.c_str());
   if (pid == 0) {
      DRETURN(false);
   }

   bool res = (kill(pid, NULL_SIGNAL) == 0) ? true : false;
   DRETURN(res);
} /* is_qmaster_already_running() */


/**
 * @brief Set or clear JSUSPENDED_ON_SUBORDINATE of the tasks of a job from the state of their queue instances
 *
 * A task is suspended on subordinate if one of its granted queue instances is suspended manually, on
 * subordinate or by a calendar.
 *
 * @param jep the job (JB)
 * @param cqueue_name buffer for the cluster queue name, reused by the caller
 * @param host_domain buffer for the host or host group name, reused by the caller
 */
static void
sge_propagate_queue_suspension(const ocs::tom::Element<ocs::tom::JB> jep, std::string &cqueue_name,
                               std::string &host_domain) {
   DENTER(TOP_LAYER);

   const auto master_cqueue_list = ocs::DataStore::master_list<SGE_TYPE_CQUEUE>();
   for (const auto jatep : jep.get<JB_ja_tasks>()) {
      uint32_t jstate = jatep.get<JAT_state>();
      bool is_suspended = false;

      for (const auto gdil_ep : jatep.get<JAT_granted_destin_identifier_list>()) {

         if (!ocs_cqueue_name_split(gdil_ep.get<JG_qname>(), cqueue_name, host_domain, nullptr, nullptr)) {
            continue;
         }

         // a missing part is looked up as nullptr, as for the first entry; the reused dstrings gave "" for later
         // ones (CS-3463)
         const auto cq = master_cqueue_list.find_first<CQ_name>(cqueue_name.empty() ? nullptr : cqueue_name.c_str());
         if (!cq) {
            continue;
         }
         const auto qi = cq.get<CQ_qinstances>().find_first<QU_qhostname>(
                 ocs::tom::Host(host_domain.empty() ? nullptr : host_domain.c_str()));
         if (!qi) {
            continue;
         }

         if (qinstance_state_is_manual_suspended(qi) ||
             qinstance_state_is_susp_on_sub(qi) ||
             qinstance_state_is_cal_suspended(qi)) {
            is_suspended = true;
            break;
         }
      }

      if (is_suspended)
         jstate = ocs::uti::set_bits(jstate, JSUSPENDED_ON_SUBORDINATE);
      else
         jstate = ocs::uti::clear_bits(jstate, JSUSPENDED_ON_SUBORDINATE);
      jatep.set<JAT_state>(jstate);
   }

   DRETURN_VOID;
}

/** @brief Allow the new runs of the tasks of a job rescheduled with qmod -r to start
 *
 * Called when sge_qmaster starts. JDEFERRED_REQ in JAT_state is spooled with the job, but with
 * berkeleydb or postgres spooling the reschedule unknown lists of the hosts are not restored.
 * Nothing would clear the flag any more.
 *
 * @param jep the job (JB)
 */
static void
clear_deferred_starts(const ocs::tom::Element<ocs::tom::JB> jep) {
   DENTER(TOP_LAYER);

   for (const auto jatep : jep.get<JB_ja_tasks>()) {
      uint32_t state = jatep.get<JAT_state>();
      if (ocs::uti::has_all(state, JDEFERRED_REQ)) {
         state = ocs::uti::clear_bits(state, JDEFERRED_REQ);
         jatep.set<JAT_state>(state);
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Acquire qmaster lock file and shutdown
 *
 * qmaster exit function. This version MUST NOT be used, if the current
 * working   directory is NOT the spool directory. Other components do rely
 * on finding the lock file in the spool directory.
 *
 * @param anExitValue exit value
 *
 * @note MT-NOTE: qmaster_lock_and_shutdown() is MT safe
 */
static void
qmaster_lock_and_shutdown(int anExitValue) {
   DENTER(TOP_LAYER);

   if (anExitValue == 0) {
      if (qmaster_lock(QMASTER_LOCK_FILE) == -1) {
         CRITICAL(SFNMAX, MSG_QMASTER_LOCKFILE_ALREADY_EXISTS);
      }
   }
   ocs::gdi::ClientBase::shutdown();
   component_ts0_destroy();

   DRETURN_VOID;
} /* qmaster_lock_and_shutdown() */

/**
 * @brief Log how many objects of each type the qmaster read from the spool at startup (CS-999)
 *
 * Writes one line in the style of the scheduler profiling, e.g.
 * `unspooled objects in 0.012 s: 6 H, 5 Q, 5 QI, 0 J, 52 C, ...`. It is logged with level INFO even if the
 * configured log level is lower, as the former line about the job database was.
 *
 * @param duration time in microseconds the qmaster needed to read the objects
 */
static void
ocs_qmaster_log_unspooled_objects(const uint64_t duration) {
   DENTER(TOP_LAYER);

   using ocs::DataStore;
   std::size_t qinstances = 0;
   for (const auto cqueue : DataStore::master_list<SGE_TYPE_CQUEUE>()) {
      qinstances += cqueue.get<CQ_qinstances>().size();
   }

   const std::pair<std::size_t, const char *> counts[] = {
      {DataStore::master_list<SGE_TYPE_EXECHOST>().size(), "H"},
      {DataStore::master_list<SGE_TYPE_HGROUP>().size(), "HGRP"},
      {DataStore::master_list<SGE_TYPE_CQUEUE>().size(), "Q"},
      {qinstances, "QI"},
      {DataStore::master_list<SGE_TYPE_JOB>().size(), "J"},
      {DataStore::master_list<SGE_TYPE_AR>().size(), "AR"},
      {DataStore::master_list<SGE_TYPE_CENTRY>().size(), "C"},
      {DataStore::master_list<SGE_TYPE_USERSET>().size(), "ACL"},
      {DataStore::master_list<SGE_TYPE_PE>().size(), "PE"},
      {DataStore::master_list<SGE_TYPE_CKPT>().size(), "CKPT"},
      {DataStore::master_list<SGE_TYPE_CALENDAR>().size(), "CAL"},
      {DataStore::master_list<SGE_TYPE_RQS>().size(), "RQS"},
      {DataStore::master_list<SGE_TYPE_USER>().size(), "U"},
      {DataStore::master_list<SGE_TYPE_PROJECT>().size(), "PRJ"},
      {DataStore::master_list<SGE_TYPE_SHARETREE>().size(), "ST"},
      {DataStore::master_list<SGE_TYPE_RL>().size(), "RL"},
      {DataStore::master_list<SGE_TYPE_CONFIG>().size(), "CONF"},
   };
   std::string text;
   for (const auto &[count, abbreviation] : counts) {
      if (!text.empty()) {
         text += ", ";
      }
      text += std::to_string(count) + " " + abbreviation;
   }

   const uint32_t saved_logginglevel = log_state_get_log_level();
   log_state_set_log_level(LOG_INFO);
   INFO(MSG_QMASTER_UNSPOOLED_OBJECTS_FS, sge_gmt64_to_gmt32_double(duration), text.c_str());
   log_state_set_log_level(saved_logginglevel);

   DRETURN_VOID;
}

namespace {
   /// the names of the startup phases, in the order of OcsQmasterStartupPhase
   constexpr const char *startup_phase_names[] = {
      "spool: open",
      "read configuration, complexes, hosts",
      "exec hosts: ensure slots",
      "read host groups, user sets, calendars, quotas, queues",
      "queues: subordinates, queue instance state and values",
      "read parallel environments, roles, checkpoints, reservations, jobs",
      "jobs: priority, dependencies, requests, suspension",
      "jobs: debit in queues and parallel environments",
      "queue instances: calendar and subordinate actions",
      "read users, projects, scheduler configuration",
      "strip irrelevant usage",
      "share tree: read and check",
      "create categories",
      "check unique keys",
      "verify that qmaster may start",
      "commit startup repairs",
      "start threads",
   };
   static_assert(std::size(startup_phase_names) == static_cast<std::size_t>(OcsQmasterStartupPhase::COUNT),
                 "one name per startup phase");

   /**
    * Whether a qmaster that hangs in a phase may be taken over by sge_shadowd for a standing counter (CS-3623).
    *
    * The rule: a phase is takeable only if neither it nor any later phase before VERIFY writes to the spool or to
    * other state shared with a second qmaster. Not the phase alone counts: a qmaster taken over in a phase goes on
    * later through all the following phases until VERIFY, where it finds the new master in act_qmaster and exits.
    * So the takeable phases are one run that ends right before VERIFY; ocs_startup_takeable_table_is_valid()
    * enforces that at compile time. When in doubt a phase is not takeable: sge_shadowd asks again later, while two
    * masters would write the spool concurrently.
    *
    * What keeps the phases from READ_HOSTS to UNIQUE_KEYS free of writes: spool_write_object() and
    * spool_delete_object() are refused while the writes are blocked, repairs go to the startup write list, the
    * classic job reader defers its removals with ocs::spool::startup_defer(), and spool_transaction() calls no
    * backend (see ocs_spool_startup.h); the startup heartbeat and act_qmaster are written and the lock file is
    * removed before OPEN_SPOOL, the pid file after VERIFY.
    *
    * - spool: open - not takeable, it may write: berkeleydb recovers its environment; it is not taken as read only
    *   for any spooling method
    * - read configuration ... check unique keys - takeable
    * - verify that qmaster may start - not takeable: it reads act_qmaster and decides to write
    * - commit startup repairs, start threads - not takeable, they write the spool
    *
    * Phase 0, before the spool is opened and before act_qmaster names this host, is never takeable, and with
    * berkeleydb spooling no phase is, see ocs_qmaster_startup_phase().
    */
   constexpr bool startup_phase_takeable[] = {
      false, // OPEN_SPOOL
      true,  // READ_HOSTS
      true,  // ENSURE_SLOTS
      true,  // READ_QUEUES
      true,  // QUEUES
      true,  // READ_JOBS
      true,  // JOBS
      true,  // DEBIT
      true,  // QINSTANCE_ACTIONS
      true,  // READ_USERS
      true,  // STRIP_USAGE
      true,  // SHARETREE
      true,  // CATEGORIES
      true,  // UNIQUE_KEYS
      false, // VERIFY
      false, // COMMIT
      false, // START_THREADS
   };
   static_assert(std::size(startup_phase_takeable) == static_cast<std::size_t>(OcsQmasterStartupPhase::COUNT),
                 "one takeable flag per startup phase");

   /**
    * @brief Do the takeable phases follow the rule of startup_phase_takeable?
    *
    * Before VERIFY, a takeable phase must be followed only by takeable phases: a phase that is not takeable, i.e.
    * that may write, makes every earlier phase not takeable as well. From VERIFY on no phase is takeable.
    *
    * @return true if the table follows the rule
    */
   constexpr bool
   ocs_startup_takeable_table_is_valid() {
      constexpr auto verify = static_cast<std::size_t>(OcsQmasterStartupPhase::VERIFY);
      bool takeable_seen = false;
      for (std::size_t i = 0; i < std::size(startup_phase_takeable); i++) {
         if (i >= verify) {
            if (startup_phase_takeable[i]) {
               return false;
            }
         } else if (startup_phase_takeable[i]) {
            takeable_seen = true;
         } else if (takeable_seen) {
            return false;
         }
      }
      return true;
   }
   static_assert(ocs_startup_takeable_table_is_valid(),
                 "a takeable phase may only be followed by takeable phases until VERIFY, see startup_phase_takeable");


   /// when each startup phase began, in microseconds; 0 for a phase not entered; main thread only
   uint64_t startup_phase_begin[static_cast<std::size_t>(OcsQmasterStartupPhase::COUNT)] = {};
} // namespace

/**
 * @brief The test hook `SGE_TEST_STARTUP_STALL`: how long, and in which phase, the startup is held (CS-3623)
 *
 * The value is `<seconds>` to hold the qmaster at the end of its last load phase, right before VERIFY, or
 * `<seconds>:<phase>` to hold it right after it entered the phase with that number (1 based, as the status shows
 * it). A value that does not parse is ignored with a warning. Read once, by the main thread.
 *
 * @return the seconds, 0 for no hold, and the phase, 0 for the end of the last load phase
 */
static std::pair<unsigned int, uint32_t>
ocs_qmaster_test_stall() {
   static const std::pair<unsigned int, uint32_t> hook = []() -> std::pair<unsigned int, uint32_t> {
      const char *text = getenv("SGE_TEST_STARTUP_STALL");
      if (text == nullptr) {
         return {0, 0};
      }
      const std::string_view value{text};
      const std::size_t colon = value.find(':');
      unsigned int seconds = 0;
      uint32_t phase = 0;
      if (!ocs::uti::parse_number(value.substr(0, colon), seconds) ||
          (colon != std::string_view::npos && !ocs::uti::parse_number(value.substr(colon + 1), phase))) {
         WARNING("SGE_TEST_STARTUP_STALL \"%s\" is no number or <number>:<phase>, it is ignored", text);
         return {0, 0};
      }
      return {seconds, phase};
   }();
   return hook;
}

/**
 * @brief Enter a phase of the qmaster startup (CS-3623)
 *
 * Reports the phase to the startup progress, which the status of the starting qmaster shows, together with whether
 * the phase may be taken over (startup_phase_takeable), and records when it began for
 * ocs_qmaster_log_startup_phases(). Called by the main thread only.
 *
 * With berkeleydb spooling no phase is takeable: the qmaster that takes over recovers the environment, which
 * berkeleydb allows only while no other process uses it, and the qmaster taken over still has it open - its lock
 * and buffer regions are shared files in the spool directory, and it goes on using them until it exits at VERIFY.
 *
 * For the testsuite, `SGE_TEST_STARTUP_STALL` with a phase holds the qmaster right after it entered that phase,
 * see ocs_qmaster_test_stall().
 *
 * @param phase the phase
 */
void
ocs_qmaster_startup_phase(const OcsQmasterStartupPhase phase) {
   const auto index = static_cast<std::size_t>(phase);
   if (index >= std::size(startup_phase_names)) {
      return;
   }
   if (index == 0) {
      ocs_startup_progress_begin(static_cast<uint32_t>(OcsQmasterStartupPhase::COUNT));
   }
   startup_phase_begin[index] = sge_get_gmt64();
   // the spooling method is known from the bootstrap file before the first phase
   static const bool berkeleydb = sge_strnullcmp(ocs::Bootstrap::get_spooling_method(), "berkeleydb") == 0;
   ocs_startup_progress_phase(static_cast<uint32_t>(index + 1), startup_phase_names[index],
                              startup_phase_takeable[index] && !berkeleydb);

   // test hook: hold the qmaster right after it entered a phase, with a standing counter
   if (const auto [stall, stall_phase] = ocs_qmaster_test_stall(); stall > 0 && stall_phase == index + 1) {
      sleep(stall);
   }
}

/**
 * @brief Log how long each phase of the qmaster startup took, and the units the startup progress counted
 *
 * One line in the style of the line about the unspooled objects, logged with level INFO even if the configured
 * log level is lower. A phase lasts until the next phase that was entered; the last one until now. Called by
 * the main thread after the startup commit, before any other thread that logs runs, as it changes the log level
 * for the line.
 */
void
ocs_qmaster_log_startup_phases() {
   DENTER(TOP_LAYER);

   const uint64_t now = sge_get_gmt64();
   std::string text;
   constexpr std::size_t count = std::size(startup_phase_names);
   for (std::size_t i = 0; i < count; i++) {
      if (startup_phase_begin[i] == 0) {
         continue;
      }
      uint64_t end = now;
      for (std::size_t j = i + 1; j < count; j++) {
         if (startup_phase_begin[j] != 0) {
            end = startup_phase_begin[j];
            break;
         }
      }
      if (!text.empty()) {
         text += ", ";
      }
      ocs::uti::sprintf_append(text, "%s %.3f", startup_phase_names[i],
                               sge_gmt64_to_gmt32_double(end - startup_phase_begin[i]));
   }

   const uint32_t saved_logginglevel = log_state_get_log_level();
   log_state_set_log_level(LOG_INFO);
   INFO(MSG_QMASTER_STARTUP_PHASES_LS, ocs_startup_progress_get().counter, text.c_str());
   log_state_set_log_level(saved_logginglevel);

   DRETURN_VOID;
}

/**
 * @brief Create one of the pseudo hosts "template" and "global" in the exec host list, in memory only
 *
 * Does at startup what the GDI add of a host does for a host request that holds nothing but the name: the host
 * gets the name and nothing else, and it is merged with the global host, as host_success() does. Neither the
 * spool nor the event clients are told: the host is recorded in the startup write list instead (CS-3623), and no
 * event client exists yet. The categories are created after the load anyway.
 *
 * @param name SGE_TEMPLATE_NAME or SGE_GLOBAL_NAME; the caller checked that the host does not exist yet
 */
static void
ocs_qmaster_add_pseudo_host(const char *name) {
   DENTER(TOP_LAYER);

   auto ep = ocs::tom::ElementPtr<ocs::tom::EH>::create();
   ep->set<EH_name>(ocs::tom::Host(name));

   // an empty spool leaves no list
   const auto master_ehost_list = ocs::DataStore::master_list_create<SGE_TYPE_EXECHOST>("");
   const auto stored = master_ehost_list.push_back(std::move(ep));
   if (strcmp(name, SGE_GLOBAL_NAME) == 0) {
      host_list_merge(master_ehost_list);
   } else {
      host_merge(stored, master_ehost_list.find_first<EH_name>(ocs::tom::Host(SGE_GLOBAL_NAME)));
   }
   ocs::spool::startup_record(stored, SGE_TYPE_EXECHOST, name);

   DRETURN_VOID;
}

/**
 * @brief Startup stage 3: verify that this qmaster may start, then write what the load repaired (CS-3623)
 *
 * Called by main() right after sge_setup_qmaster(), before any other thread that works on the objects is started:
 * the timer, the worker and the event master threads write to the spool and send events as soon as they run.
 *
 * 1. `act_qmaster` is read again. If it names another host, a sge_shadowd or a second qmaster took over while this
 *    one was loading. The qmaster then exits without writing to the spool and without ever having served a
 *    request.
 * 2. The queue instances whose internal state the load changed (tag SGE_QI_TAG_MOD) are added to the startup
 *    write list. Then the list is written, every object once. A failure is critical and the qmaster exits, as the
 *    seeding of the reserved objects did when it still wrote directly.
 * 3. The tag of every queue instance is reset to SGE_QI_TAG_DEFAULT, without events: no event client exists yet,
 *    and the mirrors get the full state when they subscribe. A tag left over from the load would make the next
 *    modification of the queue or of an affected host group send a superfluous event for every such instance.
 *
 * 4. The pid file is written.
 *
 * Until this function the qmaster writes only its runtime files: the startup heartbeat and `act_qmaster` before the
 * load, and its messages file; it removes the lock file before the load. Writes that bypass spool_write_object() wait as well: the removals of the classic
 * job reader are deferred and run with the commit in step 2, and spool_transaction() calls no backend while the
 * writes are blocked. Not covered, and therefore not takeable: opening the spooling method (the environment
 * recovery of berkeleydb), see startup_phase_takeable.
 *
 * For the testsuite, `SGE_TEST_STARTUP_COMMIT_DELAY` holds the qmaster that many seconds before step 1, as a
 * qmaster that hangs after its load; it reports the phase VERIFY meanwhile. `SGE_TEST_STARTUP_STALL` holds it that
 * many seconds before the phase VERIFY begins, as a qmaster that hangs in its last load phase, which sge_shadowd
 * may take over; with a phase it holds it in that phase instead, see ocs_qmaster_test_stall().
 * `SGE_TEST_STARTUP_GROW` makes it work that many seconds before VERIFY, one unit per second, as a qmaster whose
 * long load makes progress.
 *
 * Exits the process on a failure.
 */
void
ocs_qmaster_commit_startup() {
   DENTER(TOP_LAYER);

   // test hook: keep the qmaster in its last load phase with a growing counter, as a qmaster with a long load
   if (const char *grow_text = getenv("SGE_TEST_STARTUP_GROW"); grow_text != nullptr) {
      if (unsigned int grow = 0; ocs::uti::parse_number(grow_text, grow)) {
         for (unsigned int i = 0; i < grow; i++) {
            sleep(1);
            ocs_startup_progress_tick();
         }
      } else {
         WARNING("SGE_TEST_STARTUP_GROW \"%s\" is no number, it is ignored", grow_text);
      }
   }
   // test hook: hold the qmaster in its last load phase, with a standing counter, as a qmaster that hangs there
   if (const auto [stall, stall_phase] = ocs_qmaster_test_stall(); stall > 0 && stall_phase == 0) {
      sleep(stall);
   }

   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::VERIFY);

   // test hook: hold the qmaster between the load and the check, as a qmaster that hangs there; strict, a value
   // that is no number is ignored with a warning
   if (const char *delay_text = getenv("SGE_TEST_STARTUP_COMMIT_DELAY"); delay_text != nullptr) {
      if (unsigned int delay = 0; ocs::uti::parse_number(delay_text, delay)) {
         sleep(delay);
      } else {
         WARNING("SGE_TEST_STARTUP_COMMIT_DELAY \"%s\" is no number, it is ignored", delay_text);
      }
   }

   const char *qualified_hostname = component_get_qualified_hostname();
   const char *act_qmaster_file = bootstrap_get_act_qmaster_file();
   char act_qmaster[CL_MAXHOSTNAMELEN + 1];
   if (std::string err_str; ocs::gdi::ClientBase::get_qm_name(act_qmaster, act_qmaster_file, err_str) != 0) {
      ocs::spool::startup_discard();
      CRITICAL(MSG_QMASTER_STARTUP_NOACTQMASTER_S, err_str.c_str());
      sge_exit(1);
   }
   if (sge_hostcmp(act_qmaster, qualified_hostname) != 0) {
      ocs::spool::startup_discard();
      CRITICAL(MSG_QMASTER_STARTUP_TAKENOVER_SS, act_qmaster, qualified_hostname);
      sge_exit(1);
   }

   // from here on this qmaster writes to its spool, sge_shadowd does not take it over for a standing counter
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::COMMIT);
   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
   std::string key;
   for (const auto cqueue : master_cqueue_list) {
      for (const auto qinstance : cqueue.get<CQ_qinstances>()) {
         if (qinstance.get<QU_tag>() == SGE_QI_TAG_MOD) {
            key.clear();
            ocs::uti::sprintf_append(key, "%s/%s", cqueue.get<CQ_name>(), qinstance.get<QU_qhostname>().c_str());
            ocs::spool::startup_record(qinstance, SGE_TYPE_QINSTANCE, key);
         }
      }
   }

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   std::size_t written = 0;
   const bool committed = ocs::spool::startup_commit(&answer_list, spool_get_default_context(), &written);
   answer_list_output(&answer_list);
   if (!committed) {
      CRITICAL(SFNMAX, MSG_QMASTER_STARTUP_COMMITFAILED);
      sge_exit(1);
   }

   // logged like the line about the unspooled objects, also with a lower log level
   const uint32_t saved_logginglevel = log_state_get_log_level();
   log_state_set_log_level(LOG_INFO);
   INFO(MSG_QMASTER_STARTUP_COMMITTED_U, static_cast<uint32_t>(written));
   log_state_set_log_level(saved_logginglevel);

   for (const auto cqueue : master_cqueue_list) {
      for (const auto qinstance : cqueue.get<CQ_qinstances>()) {
         qinstance.set<QU_tag>(SGE_QI_TAG_DEFAULT);
      }
   }

   sge_write_pid(QMASTER_PID_FILE);

   DRETURN_VOID;
}

/**
 * @brief Read the spool into the master lists and bring them into a consistent state
 *
 * Reads every spooled object type, checks the lists for duplicate keys in unique attributes (N-H-18) and the
 * role references, and builds the derived data such as the categories and the per-user job counters for
 * max_u_jobs.
 *
 * @return 0 on success, -1 if the qmaster cannot start with the spool as it is
 */
static int
setup_qmaster() {
   DENTER(TOP_LAYER);
   static bool first = true;
   ocs::tom::ConstElement<ocs::tom::SPC> spooling_context;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   monitoring_t monitor;

   if (first) {
      first = false;
   } else {
      CRITICAL(SFNMAX, MSG_SETUP_SETUPMAYBECALLEDONLYATSTARTUP);
      DRETURN(-1);
   }

   /* register our error function for use in replace_params() */
   config_errfunc = set_error;

   /*
    * Initialize Master lists and hash tables, if necessary
    */
   // a master list: the data store owns it
   ocs::DataStore::master_list_create<SGE_TYPE_SUSER>("master submit user list");

   // a single step without units: the environment recovery of berkeleydb can take long, it is a possible stall
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::OPEN_SPOOL);
   if (!sge_initialize_persistence(&answer_list)) {
      answer_list_output(&answer_list);
      DRETURN(-1);
   } else {
      answer_list_output(&answer_list);
      // the SPC context sge_initialize_persistence() has set as default
      spooling_context = ocs::tom::ConstElement<ocs::tom::SPC>::from_typed(spool_get_default_context());
   }

   /*
    * CS-3623, startup stage 1: from here on until ocs_qmaster_commit_startup() nothing is written to the spool.
    * This qmaster has not yet verified that it may start: a sge_shadowd may take over while it loads, and a
    * qmaster that hung and continues later must not overwrite what the new master wrote meanwhile. Repairs and
    * additions change only memory and are recorded in the startup write list; a write path that is not converted
    * fails, as spool_write_object() refuses every call on the blocked context. Opening the spooling method above
    * (spool directories, berkeleydb environment recovery) is not covered: the load needs it.
    */
   ocs::spool::startup_block_writes(spool_get_default_context());

   // measure the time needed to read all spooled objects, see ocs_qmaster_log_unspooled_objects()
   const uint64_t unspool_start = sge_get_gmt64();
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::READ_HOSTS);
   if (sge_read_configuration(spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_CONFIG),
                              &answer_list) != 0) {
      DRETURN(-1);
   }

   mconf_set_new_config(true);

   /* get aliased hostname from commd */
   reresolve_qualified_hostname();
   const char *qualified_hostname = component_get_qualified_hostname();
   DEBUG("component_get_qualified_hostname() returned \"%s\"\n", qualified_hostname);

   /*
   ** read in all objects and check for correctness
   */
   DPRINTF("Complex Attributes----------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_CENTRY), SGE_TYPE_CENTRY);
   answer_list_output(&answer_list);

   /*
    * for release 6.2u5 the "job to core"- binding feature has been added
    * that needs some additional complex entries. We check here if those
    * entries exist and create them silently if they are not there. Only
    * this prevents from creating a update procedure.
    *
    * TODO: As soon as there is a release where an update procedure is
    *       available we should put that code there and remove it here.
    */
   {
      struct cmplx_tmp new_complexes[] = {
              {LOAD_ATTR_THREADS,  "thread", ocs::CEntry::Type::INT, CMPLXLE_OP, CONSUMABLE_NO, "0",     REQU_YES, "0"},
              {LOAD_ATTR_CORES,    "core",   ocs::CEntry::Type::INT, CMPLXLE_OP, CONSUMABLE_NO, "0",     REQU_YES, "0"},
              {LOAD_ATTR_SOCKETS,  "socket", ocs::CEntry::Type::INT, CMPLXLE_OP, CONSUMABLE_NO, "0",     REQU_YES, "0"},
              {LOAD_ATTR_TOPOLOGY, "topo",   ocs::CEntry::Type::RESTR, CMPLXEQ_OP, CONSUMABLE_NO, nullptr, REQU_YES, "0"},
#if defined(WITH_EXTENSIONS)
              /* CS-2462: RSMAP characteristic name for systemd device isolation
               * (see sge_shepherd/ocs_shepherd_systemd.cc devices_allow handling).
               * RSMAP per-instance characteristics are GCS-only, so an OCS build
               * must not create the complex - it could never be used there. */
              {LOAD_ATTR_DEVICES,  "devs",   ocs::CEntry::Type::RESTR, CMPLXEQ_OP, CONSUMABLE_NO, nullptr, REQU_YES, "0"},
#endif
              {nullptr,            nullptr,  ocs::CEntry::Type::NONE, 0,          0,  nullptr, 0,        nullptr}
      };
      int i;

      // an empty spool leaves no list; it is created, so that the added entries are kept in memory, too
      const auto centry_list = ocs::DataStore::master_list_create<SGE_TYPE_CENTRY>("");
      for (i = 0; new_complexes[i].name != nullptr; i++) {
         const auto entry_long = centry_list.find_first<CE_name>(new_complexes[i].name);
         const auto entry_short = centry_list.find_first<CE_shortcut>(new_complexes[i].shortcut);

         if (entry_long == nullptr && entry_short == nullptr) {
            auto new_centry_ptr = ocs::tom::ElementPtr<ocs::tom::CE>::create();
            const auto new_centry = new_centry_ptr.get();

            new_centry.set<CE_name>(new_complexes[i].name);
            new_centry.set<CE_shortcut>(new_complexes[i].shortcut);
            new_centry.set<CE_defaultval>(new_complexes[i].valdefault);
            new_centry.set<CE_urgency_weight>(new_complexes[i].urgency_weight);
            new_centry.set<CE_valtype>(static_cast<uint32_t>(new_complexes[i].valtype));
            new_centry.set<CE_relop>(new_complexes[i].relop);
            new_centry.set<CE_consumable>(new_complexes[i].consumable);
            new_centry.set<CE_requestable>(new_complexes[i].requestable);
            ocs_centry_fill_default(new_centry);

            // append the object; it is written by the startup commit (CS-3623)
            const auto stored = centry_list.push_back(std::move(new_centry_ptr));
            ocs::spool::startup_record(stored, SGE_TYPE_CENTRY, stored.get<CE_name>());
         }
      }
   }

   DPRINTF("host_list----------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_EXECHOST),
                   SGE_TYPE_EXECHOST);
   answer_list_output(&answer_list);

   // the exec hosts "template" and "global" are created in memory and written by the startup commit (CS-3623)
   if (!host_list_locate(ocs::DataStore::master_list<SGE_TYPE_EXECHOST>(), SGE_TEMPLATE_NAME)) {
      ocs_qmaster_add_pseudo_host(SGE_TEMPLATE_NAME);
   }
   if (!host_list_locate(ocs::DataStore::master_list<SGE_TYPE_EXECHOST>(), SGE_GLOBAL_NAME)) {
      ocs_qmaster_add_pseudo_host(SGE_GLOBAL_NAME);
   }

   /*
    * CS-2438: the qmaster host is seeded into the reserved "@admin_hosts" group
    * a few lines below; the old AH_LIST seeding this replaced is gone with the
    * list itself.
    */

   // ensure that all exec hosts have defined slots
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::ENSURE_SLOTS);
   for (const auto ehost : ocs::DataStore::master_list_rw<SGE_TYPE_EXECHOST>()) {
      uint32_t processors = ehost.get<EH_processors>();

      host_ensure_slots_are_defined(ehost, processors);
      ocs_startup_progress_tick();
   }

   // the host group caches are built in single calls without units below, they are possible stalls
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::READ_QUEUES);
   DPRINTF("host group definitions-----------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_HGROUP), SGE_TYPE_HGROUP);
   answer_list_output(&answer_list);

   /*
    * CS-2438: admin and submit hosts are stored in the reserved "@admin_hosts"
    * and "@submit_hosts" host groups; "@exec_hosts" mirrors the execution host
    * list. Ensure all three exist, the same way CS-2394 seeds the reserved
    * manager/operator usersets a few lines below.
    *
    * No migration is attempted here. A minor-release upgrade (9.0.x/9.1.x ->
    * 9.2.0) is the only supported path, and the upgrade procedure reads the old
    * admin_hosts/submit_hosts spool entries and writes them into these groups.
    *
    * Idempotent: an existing group is left untouched, except that the qmaster
    * host is (re-)added to @admin_hosts -- the guarantee the "add qmaster host
    * to master admin host list" step further below gave while admin hosts were
    * their own list.
    */
   try {
      // an empty spool leaves no list; it is created as ocs::tom::emplace_back() created it, as one group is missing
      const auto master_hgroup_list = ocs::DataStore::master_list_create<SGE_TYPE_HGROUP>("");

      for (const char *hgrp_name : {ADMIN_HOSTGROUP, SUBMIT_HOSTGROUP, EXEC_HOSTGROUP}) {
         auto hgrp = master_hgroup_list.find_first<HGRP_name>(ocs::tom::Host(hgrp_name));
         bool changed = false;

         if (!hgrp) {
            // throws on no memory, caught at the end of the block
            hgrp = master_hgroup_list.emplace_back<HGRP_name>(ocs::tom::Host(hgrp_name));
            changed = true;
         }

         /* the qmaster is an admin host by definition -- see the block below */
         if (strcmp(hgrp_name, ADMIN_HOSTGROUP) == 0 &&
             !hgrp.find_first_in<HGRP_host_list, HR_name>(qualified_hostname)) {
            hgrp.emplace_back_in<HGRP_host_list, HR_name>(qualified_hostname);
            changed = true;
         }

         // written by the startup commit (CS-3623)
         if (changed) {
            ocs::spool::startup_record(hgrp, SGE_TYPE_HGROUP, hgrp_name);
         }
      }
   } catch (const std::bad_alloc &) {
      // the seeding creates objects; the startup stops with the message it gave before the typed forms threw
      CRITICAL(SFNMAX, MSG_SGETEXT_NOMEM);
      DRETURN(-1);
   }

   /*
    * CS-2438 chunk 7: @exec_hosts is derived from the execution host list, so it
    * is rebuilt from scratch here rather than trusted from the spool -- the spool
    * copy can be stale (nothing writes it at runtime, by design) and an upgrade
    * or downgrade can bypass the runtime path entirely.
    *
    * Placed after the seeding block, which creates the group, and before the
    * cache rebuild below, which then resolves it with its members already in.
    * No events: the event system is not serving yet at this point.
    */
   {
      ocs::gdi::Packet packet;
      ocs::gdi::Task task;
      packet.gdi_session = ocs::SessionManager::GDI_SESSION_NONE;

      /* no cluster queue exists yet -- they are read from the spool further
       * below, with their queue instances -- so the cqueue reconciliation inside
       * is a no-op here and only the membership is established */
      host_sync_exec_hostgroup(&packet, &task, &monitor, false);
   }

   /*
    * CS-2451: with the final host group list in place -- spooled groups plus the
    * reserved ones seeded above -- resolve every group once and store the flat
    * result in HGRP_cached_hosts. From here on the caches are maintained
    * incrementally in hgroup_success(); this is the only full rebuild.
    */
   if (!hgroup_list_update_caches(ocs::DataStore::master_list_rw<SGE_TYPE_HGROUP>(),
                                  &answer_list)) {
      answer_list_output(&answer_list);
   }

   /*
    * CS-2680, N-M-5. A matcher is normalised once, when it is written. If the
    * domain handling changed afterwards -- which takes a bootstrap file edit and
    * therefore a restart -- its stored form no longer fits the rules in force
    * and it matches no host. That is the safe direction, but a silent one: what
    * remains is a group whose definition promises a grant it no longer confers.
    * Reported at every start, because the state persists and a one-off message
    * would be lost in exactly the restart that caused it.
    */
   const auto hgroups = ocs::DataStore::master_list<SGE_TYPE_HGROUP>();
   ocs::Matcher::report_ineffective(hgroups, &answer_list);
   answer_list_output(&answer_list);

   DPRINTF("userset_list------------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_USERSET),
                   SGE_TYPE_USERSET);
   answer_list_output(&answer_list);

   /*
    * CS-2394: managers/operators are stored in the reserved "manager"/"operator"
    * usersets. Ensure they exist and contain root plus the admin user. Existing
    * clusters carry their members across an upgrade via the qconf -am/-ao replay
    * in load_config.sh. Idempotent: an existing reserved userset is left as-is.
    */
   try {
      // an empty spool leaves no list; it is created as ocs::tom::emplace_back() created it, as both usersets
      // are missing then
      const auto master_userset_list = ocs::DataStore::master_list_create<SGE_TYPE_USERSET>("");
      const char *admin_user_name = ocs::Bootstrap::get_admin_user();

      for (const char *us_name : {MANAGER_USERSET, OPERATOR_USERSET}) {
         if (master_userset_list.find_first<US_name>(us_name)) {
            continue;
         }

         const auto us = master_userset_list.emplace_back<US_name>(us_name);
         us.set<US_type>(US_ACL);
         us.emplace_back_in<US_entries, UE_name>("root");
         if (admin_user_name != nullptr && sge_strnullcasecmp(admin_user_name, NONE_STR) != 0 &&
             !us.find_first_in<US_entries, UE_name>(admin_user_name)) {
            us.emplace_back_in<US_entries, UE_name>(admin_user_name);
         }

         // written by the startup commit (CS-3623)
         ocs::spool::startup_record(us, SGE_TYPE_USERSET, us_name);
      }
   } catch (const std::bad_alloc &) {
      // the seeding creates objects; the startup stops with the message it gave before the typed forms threw
      CRITICAL(SFNMAX, MSG_SGETEXT_NOMEM);
      DRETURN(-1);
   }

   DPRINTF("calendar list ------------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_CALENDAR),
                   SGE_TYPE_CALENDAR);
   answer_list_output(&answer_list);

   DPRINTF("resource quota list -----------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_RQS), SGE_TYPE_RQS);
   answer_list_output(&answer_list);

   DPRINTF("cluster_queue_list---------------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_CQUEUE), SGE_TYPE_CQUEUE);
   answer_list_output(&answer_list);
   cqueue_list_set_unknown_state(ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>(),
                                 nullptr, false, true, ocs::SessionManager::GDI_SESSION_NONE);

   /*
    * CS-2677: every cluster queue owns the host group carrying its host list.
    * The groups were read above, before the queues, so the ones that exist are
    * already in place; this seeds the ones that are not.
    *
    * A queue without its group is not an error to report but a state to repair:
    * it is what a spool written before this change leaves behind, and what a
    * queue add interrupted between the two writes would leave. An empty group
    * means a queue with no instances, which is the same thing the missing host
    * list said. The full migration belongs to the upgrade.
    */
   {
      const auto master_hgroup_list = ocs::DataStore::master_list_rw<SGE_TYPE_HGROUP>();
      // one buffer for all queues, it keeps its capacity
      std::string name_buffer;

      for (const auto cqueue : ocs::DataStore::master_list<SGE_TYPE_CQUEUE>()) {
         name_buffer.clear();
         const char *group_name = ocs_hgroup_queue_group_name_append(name_buffer, cqueue.get<CQ_name>()).c_str();

         if (master_hgroup_list.find_first<HGRP_name>(ocs::tom::Host(group_name))) {
            continue;
         }

         auto hgrp = hgroup_create(&answer_list, group_name, ocs::tom::ListPtr<ocs::tom::HR>(), false);
         if (!hgrp) {
            answer_list_output(&answer_list);
            CRITICAL(MSG_HGRP_RESERVED_NOSEED_S, group_name);
            DRETURN(-1);
         }
         // written by the startup commit (CS-3623)
         const auto stored = master_hgroup_list.push_back(std::move(hgrp));
         ocs::spool::startup_record(stored, SGE_TYPE_HGROUP, group_name);
         INFO(MSG_SGETEXT_ADDEDTOLIST_SSSS, "qmaster", "local", group_name, "host group entry");
      }

      /* the seeded groups are empty, so no resolution changed -- but they must
       * carry a cache like every other group (CS-2451) */
      if (!hgroup_list_update_caches(master_hgroup_list, &answer_list)) {
         answer_list_output(&answer_list);
      }
   }

   /*
    * Initialize cached values for each qinstance:
    *    - fullname
    *    - suspend_on_subordinate
    */
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::QUEUES);
   for (const auto tmpqep : ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>()) {
      /*
       * Update cluster queue configuration from pre-6.2u5 to 6.2u5, i.e. from
       * cluster queues without slotwise suspend on subordinate to such with
       * slotwise ssos.
       */
      const auto aso_list = tmpqep.get<CQ_subordinate_list>();
      if (aso_list != nullptr) {

         /* This cluster queue has a list of subordinate lists (possibly one
          * for each host).*/
         for (const auto aso : aso_list) {
            const auto so_list = aso.get<ASOLIST_value>();

            /* Every element of the ASOLIST should have a SOLIST, but we
             * check it to be sure.
             */
            if (so_list != nullptr) {
               /* In each subordinate list, all elements must have the same
                * SO_slots_sum value, so it's enough to look in the first
                * element. A spool written before 6.2u5 has SO elements without the field.
                */
               // an empty subordinate list has nothing to convert
               const auto first_so = so_list.front();
               if (first_so && !first_so.has<SO_slots_sum>()) {
                  /* In the subordinate list of the cluster queue there is no
                   * SO_slots_sum field yet, so we have to create a new
                   * subordinate list, copy the values from the old one and
                   * initialize the new fields, remove the old subordinate list
                   * from the cluster queue and add the new one instead.
                   */
                  const char *so_list_name = so_list.name();
                  auto new_so_list = ocs::tom::ListPtr<ocs::tom::SO>::create(so_list_name);

                  for (const auto so : so_list) {
                     auto new_so = ocs::tom::ElementPtr<ocs::tom::SO>::create();
                     new_so->set<SO_name>(so.get<SO_name>());
                     new_so->set<SO_threshold>(so.get<SO_threshold>());
                     new_so->set<SO_slots_sum>(0);
                     new_so->set<SO_seq_no>(0);
                     new_so->set<SO_action>(0);
                     new_so_list->push_back(std::move(new_so));
                  }
                  aso.set<ASOLIST_value>(std::move(new_so_list));
               }
            }
         }
      }
      for (const auto qinstance : tmpqep.get<CQ_qinstances>()) {
         qinstance_set_full_name(qinstance);
         sge_qmaster_qinstance_state_set_susp_on_sub(qinstance, false, ocs::SessionManager::GDI_SESSION_NONE);
         ocs_startup_progress_tick();
      }
   }

   /*
    * Resolve all configuration values of the queue instances, they are not spooled. The reservations and the jobs
    * read below are booked against them. What the calendars and the subordinate lists demand of running jobs is
    * done when the jobs are booked (CS-3765).
    */
   {
      const auto master_hgroup_list = ocs::DataStore::master_list<SGE_TYPE_HGROUP>();
      const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
      for (const auto cqueue : master_cqueue_list) {
         ocs::gdi::Packet packet;
         ocs::gdi::Task task;
         packet.gdi_session = ocs::SessionManager::GDI_SESSION_NONE;
         cqueue_mod_qinstances(&packet, &task, cqueue, nullptr, cqueue, true, true, &monitor, master_hgroup_list,
                               master_cqueue_list);
         ocs_startup_progress_tick(cqueue.get<CQ_qinstances>().size());
      }
   }

   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::READ_JOBS);
   DPRINTF("pe_list---------------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_PE), SGE_TYPE_PE);
   answer_list_output(&answer_list);

   DPRINTF("role_list---------------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_RL), SGE_TYPE_RL);
   answer_list_output(&answer_list);

   DPRINTF("ckpt_list---------------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_CKPT), SGE_TYPE_CKPT);
   answer_list_output(&answer_list);

   DPRINTF("advance reservation list -----------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_AR), SGE_TYPE_AR);
   answer_list_output(&answer_list);

   /* initialize cached advance reservations structures */
   {
      for (const auto ar : ocs::DataStore::master_list_rw<SGE_TYPE_AR>()) {
         ar_initialize_resource_booking(ar);
      }
   }

   DPRINTF("job_list-----------------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_JOB), SGE_TYPE_JOB);
   answer_list_output(&answer_list);

   {
      // reused for every job
      std::string cqueue_name;
      std::string host_domain;

      const auto master_centry_list = ocs::DataStore::master_list<SGE_TYPE_CENTRY>();
      const auto master_suser_list = ocs::DataStore::master_list_rw<SGE_TYPE_SUSER>();
      ocs_qmaster_startup_phase(OcsQmasterStartupPhase::JOBS);
      for (const auto jep : ocs::DataStore::master_list_rw<SGE_TYPE_JOB>()) {
         ocs_startup_progress_tick();

         DPRINTF("JOB " sge_u32 " PRIORITY" sge_u32 "\n", jep.get<JB_job_number>(),
                 jep.get<JB_priority>() - BASE_PRIORITY);

         // normalize the priority and store the normalized value
         job_normalize_priority(jep, jep.get<JB_priority>());

         // count the job for its owner's max_u_jobs; the spooling backends only read the jobs, every
         // backend relies on this registration (CS-3174)
         suser_register_new_job(jep, mconf_get_max_u_jobs(), 1, master_suser_list);

         /* doing this operation we need the complete job list read in */
         job_suc_pre(jep, false, ocs::SessionManager::GDI_SESSION_NONE);

         /* also do this for array dependency predecessors */
         job_suc_pre_ad(jep, false, ocs::SessionManager::GDI_SESSION_NONE);

         /* array successor jobs need to have their cache rebuilt. this will
            do nothing spectacular if the AD reqest list for this job is empty. */
         sge_task_depend_init(jep, &answer_list, ocs::SessionManager::GDI_SESSION_NONE);

         centry_list_fill_request(job_get_hard_resource_listRW(jep), nullptr, master_centry_list, false, true, false);

         /* need to update JSUSPENDED_ON_SUBORDINATE since task spooling is not
            triggered upon queue un/-suspension */
         sge_propagate_queue_suspension(jep, cqueue_name, host_domain);

         clear_deferred_starts(jep);
      }
   }

   /*
      if the job is in state running
      we have to register each slot
      in a queue, in the resource quota sets
      and in the parallel
      environment if the job is a
      parallel one
   */
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::DEBIT);
   debit_all_jobs_from_qs();
   debit_all_jobs_from_pes(ocs::DataStore::master_list_rw<SGE_TYPE_PE>());

   /*
    * The queue instances have their values and the jobs are booked: set the calendar states of all queue instances
    * first, then suspend the subordinates according to the used slots.
    */
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::QINSTANCE_ACTIONS);
   {
      const auto master_calendar_list = ocs::DataStore::master_list<SGE_TYPE_CALENDAR>();
      const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
      for (const auto cqueue : master_cqueue_list) {
         for (const auto qinstance : cqueue.get<CQ_qinstances>()) {
            // book the reservations in the queue instances
            qinstance_reinit_consumable_actual_list(qinstance, nullptr);
            ocs_qinstance_startup_calendar_action(qinstance, master_calendar_list, &monitor);
         }
         ocs_startup_progress_tick(cqueue.get<CQ_qinstances>().size());
      }
      for (const auto cqueue : master_cqueue_list) {
         for (const auto qinstance : cqueue.get<CQ_qinstances>()) {
            ocs_qinstance_startup_subordinate_action(qinstance, master_cqueue_list, &monitor);
         }
         ocs_startup_progress_tick(cqueue.get<CQ_qinstances>().size());
      }
   }

   /* rebuild signal resend events */
   rebuild_signal_events();


   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::READ_USERS);
   DPRINTF("user list-----------------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_USER), SGE_TYPE_USER);
   answer_list_output(&answer_list);

   remove_invalid_job_references<SGE_TYPE_USER, UU_name, UU_debited_job_usage>(MSG_OBJ_USER);

   DPRINTF("project list-----------------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_PROJECT),
                   SGE_TYPE_PROJECT);
   answer_list_output(&answer_list);

   remove_invalid_job_references<SGE_TYPE_PROJECT, PR_name, PR_debited_job_usage>(MSG_OBJ_PRJ);

   DPRINTF("scheduler config -----------------------------------\n");

   sge_read_sched_configuration(spooling_context, &answer_list, ocs::SessionManager::GDI_SESSION_NONE);
   answer_list_output(&answer_list);

   /*
    * CS-1385: older versions booked all online usage attributes into the
    * user/project usage lists. Now that the scheduler configuration (and
    * with it the usage weights) is available, strip the irrelevant ones
    * from objects that were spooled by such older versions.
    */
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::STRIP_USAGE);
   {
      const auto usage_weight_list = sconf_get_usage_weight_list();
      remove_irrelevant_userprj_usage(true, usage_weight_list.get());
      remove_irrelevant_userprj_usage(false, usage_weight_list.get());
   }

   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::SHARETREE);
   DPRINTF("share tree list-----------------------------------\n");
   spool_read_list(&answer_list, spooling_context, ocs::DataStore::master_list_slot(SGE_TYPE_SHARETREE),
                   SGE_TYPE_SHARETREE);
   answer_list_output(&answer_list);
   const auto ep = ocs::DataStore::master_list_rw<SGE_TYPE_SHARETREE>().front();
   if (ep) {
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      ocs::tom::ListPtr<ocs::tom::STN> found;
      check_sharetree(&alp, ep, ocs::DataStore::master_list<SGE_TYPE_USER>(),
                      ocs::DataStore::master_list<SGE_TYPE_PROJECT>(),
                      nullptr, found);
      alp.reset();
   }

   // the share tree is the last object type read from the spool
   ocs_qmaster_log_unspooled_objects(sge_get_gmt64() - unspool_start);

   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::CATEGORIES);
   DPRINTF("post init of prj/uset and create of categories--------------------\n");
   const auto master_job_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();
   const auto master_userset_list = ocs::DataStore::master_list_rw<SGE_TYPE_USERSET>();
   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
   const auto master_project_list = ocs::DataStore::master_list_rw<SGE_TYPE_PROJECT>();
   const auto master_rqs_list = ocs::DataStore::master_list_rw<SGE_TYPE_RQS>();
   const auto master_pe_list = ocs::DataStore::master_list<SGE_TYPE_PE>();
   const auto master_host_list = ocs::DataStore::master_list<SGE_TYPE_EXECHOST>();

   ocs::CategoryQmaster::initialize_prj_uset_and_create_categories(master_job_list, master_project_list,
                                                                   master_userset_list, master_rqs_list,
                                                                   master_cqueue_list, master_pe_list,
                                                                   master_host_list);

   // duplicate keys in unique attributes, written by earlier versions: repair what the input paths repair, stop on
   // the rest (N-H-18)
   ocs_qmaster_startup_phase(OcsQmasterStartupPhase::UNIQUE_KEYS);
   {
      ocs::tom::ListPtr<ocs::tom::AN> unique_answers;
      const bool unique = ocs_qmaster_check_unique_keys(&unique_answers);
      answer_list_output(&unique_answers);
      if (!unique) {
         DRETURN(-1);
      }
   }

   // post-load integrity scan: warn about dangling role references (does not abort startup)
   {
      ocs::tom::ListPtr<ocs::tom::AN> integrity_answers;
      ocs::Role::check_integrity(ocs::DataStore::master_list<SGE_TYPE_RL>(),
                                 ocs::DataStore::master_list<SGE_TYPE_USERSET>(),
                                 &integrity_answers);
      answer_list_output(&integrity_answers);
      integrity_answers.reset();
   }

   DRETURN(0);
}

/**
 * @brief The key of a spooled object as text
 *
 * Compiled per object type, so the key field and its type are known at compile time.
 *
 * @tparam E the entry of the object type in #ocs_object_types
 * @param object the object, from the master list of the entry's type
 * @return the value of the type's key attribute; empty if the type has none, the object does not hold it or the
 *         key is neither a string, a host nor a 32 bit number
 */
template <typename E>
static std::string
ocs_qmaster_object_key([[maybe_unused]] const ocs::tom::ConstElement<typename E::type> object) {
   DENTER(TOP_LAYER);
   std::string ret;
   if constexpr (E::has_key) {
      constexpr auto key = E::key;
      constexpr ocs::tom::FieldType key_type = ocs::tom::FieldTraits<key>::type;
      if (object.template has<key>()) {
         if constexpr (key_type == ocs::tom::FieldType::String) {
            const char *value = object.template get<key>();
            ret = value != nullptr ? value : "";
         } else if constexpr (key_type == ocs::tom::FieldType::Host) {
            const char *value = object.template get<key>().c_str();
            ret = value != nullptr ? value : "";
         } else if constexpr (key_type == ocs::tom::FieldType::Uint32) {
            ret = std::to_string(object.template get<key>());
         }
      }
   }
   DRETURN(ret);
}

/**
 * @brief Append an entry to a list of entries separated by "; "
 * @param[in,out] text the list
 * @param entry the entry; nullptr appends an empty entry (CS-3543), appending it was undefined behaviour
 */
static void
ocs_qmaster_append_entry(std::string &text, const char *entry) {
   if (!text.empty()) {
      text += "; ";
   }
   if (entry != nullptr) {
      text += entry;
   }
}

/**
 * @brief Repair the repeated keys inside one spooled object, and collect those that are not repaired
 *
 * A repaired object is logged with one warning and recorded in the startup write list, which writes it once
 * sge_qmaster has verified that it may start (CS-3623).
 *
 * @param ep the object, not empty; a raw handle, the repair and the spooling are descriptor-generic
 * @param type its object type
 * @param spool_key the key it is spooled with
 * @param[in,out] unrepaired receives one entry per repeated key that is not repaired
 * @param skip_nm a list attribute left out of the check, because its elements are spooled and checked on their
 *        own; NoName for none
 * @return true if no repeated key is left in the object
 */
static bool
ocs_qmaster_repair_spooled_object(const ocs::tom::RawElement ep, const sge_object_type type,
                                  const std::string &spool_key, std::string &unrepaired, const int skip_nm = NoName) {
   DENTER(TOP_LAYER);

   const std::string name = std::string(object_type_get_name(type)) + " " + spool_key;
   std::string repairs;
   ocs::tom::ListPtr<ocs::tom::AN> errors;
   // the left out list is parked in an owner while the object is checked and put back afterwards
   ocs::tom::RawListPtr skipped;
   if (skip_nm != NoName) {
      skipped = ep.exchange(skip_nm, std::move(skipped));
   }
   const bool repaired = ocs_object_repair_repeated_keys(ep, repairs, &errors, name.c_str());
   if (skip_nm != NoName) {
      skipped = ep.exchange(skip_nm, std::move(skipped));
   }
   if (!repairs.empty()) {
      WARNING(MSG_QMASTER_REPAIREDREPEATEDKEYS_SS, name.c_str(), repairs.c_str());
      // written by the startup commit (CS-3623)
      ocs::spool::startup_record(ep, type, spool_key);
   }
   for (const auto error : *errors) {
      ocs_qmaster_append_entry(unrepaired, error.get<AN_text>());
   }
   errors.reset();

   DRETURN(repaired);
}

/**
 * @brief Repair the repeated keys in the objects of one spooled master list, and collect those that are not repaired
 *
 * The queue instances of a cluster queue are spooled on their own, so they are repaired on their own, not with
 * the queue.
 *
 * @tparam E the entry of the object type in #ocs_object_types
 * @param[in,out] unrepaired receives one entry per repeated key that is not repaired
 */
template <typename E>
static void
ocs_qmaster_repair_master_list(std::string &unrepaired) {
   DENTER(TOP_LAYER);
   using T = typename E::type;
   for (const auto ep : ocs::DataStore::master_list_rw<E::value>()) {
      ocs_startup_progress_tick();
      int skip_nm = NoName;
      if constexpr (std::is_same_v<T, ocs::tom::CQ>) {
         for (const auto qinstance : ep.template get<CQ_qinstances>()) {
            const std::string key = std::string(qinstance.template get<QU_qname>()) + "/" +
                                    static_cast<const char *>(qinstance.template get<QU_qhostname>());
            ocs_qmaster_repair_spooled_object(qinstance, SGE_TYPE_QINSTANCE, key, unrepaired);
         }
         skip_nm = CQ_qinstances;
      }

      std::string key;
      if constexpr (std::is_same_v<T, ocs::tom::JB>) {
         key = ocs_job_key(ep.template get<JB_job_number>(), 0, nullptr);
      } else if constexpr (E::value == SGE_TYPE_SCHEDD_CONF) {
         key = "schedd_conf";
      } else {
         key = ocs_qmaster_object_key<E>(ep);
      }
      ocs_qmaster_repair_spooled_object(ep, E::value, key, unrepaired, skip_nm);
   }
   DRETURN_VOID;
}

/**
 * @brief Check the spooled master lists for duplicate keys in unique attributes (N-H-18)
 *
 * Runs after the spool is read and before a request is served. Objects that the spool holds twice were
 * filtered out while reading and recorded with both spool keys. Inside each object, a repeated key of a kind
 * that the input paths repair is repaired the same way, the object logged and spooled again; such repetitions
 * were written by earlier versions, for example by `qalter -v A=1,A=2`. Every duplicate object and every other
 * repeated key ends up in one message, so that one restart after the repair is enough.
 *
 * The array tasks and parallel tasks of a job are checked with the job; a repair inside them is spooled with
 * the job only.
 *
 * @param answer_list receives the critical message listing what is not repaired
 * @return true if the qmaster may continue, false if it has to stop
 */
static bool
ocs_qmaster_check_unique_keys(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   std::string unrepaired;
   std::string entry;

   for (const auto &duplicate : ocs::spool::duplicate_objects()) {
      entry.clear();
      ocs::uti::sprintf_append(entry, MSG_QMASTER_DUPLICATEOBJECT_SSSSS, duplicate.type.c_str(),
                               duplicate.field.c_str(), duplicate.key.c_str(), duplicate.first_spool_key.c_str(),
                               duplicate.second_spool_key.c_str());
      ocs_qmaster_append_entry(unrepaired, entry.c_str());
   }
   ocs::spool::clear_duplicate_objects();

   static constexpr sge_object_type spooled_types[] = {
      SGE_TYPE_CONFIG, SGE_TYPE_SCHEDD_CONF, SGE_TYPE_CENTRY, SGE_TYPE_EXECHOST, SGE_TYPE_HGROUP,
      SGE_TYPE_USERSET, SGE_TYPE_CALENDAR, SGE_TYPE_RQS, SGE_TYPE_CQUEUE, SGE_TYPE_PE, SGE_TYPE_RL,
      SGE_TYPE_CKPT, SGE_TYPE_AR, SGE_TYPE_JOB, SGE_TYPE_USER, SGE_TYPE_PROJECT, SGE_TYPE_SHARETREE
   };
   for (const sge_object_type type : spooled_types) {
      // dispatched once per type, every spooled type carries objects; the master list is walked typed
      ocs_with_object_type(type, [&unrepaired](const auto &type_entry) {
         ocs_qmaster_repair_master_list<ocs_object_type_entry_t<decltype(type_entry)>>(unrepaired);
      });
   }

   if (!unrepaired.empty()) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_CRITICAL, MSG_QMASTER_UNIQUEKEYSFAILED_S,
                              unrepaired.c_str());
      DRETURN(false);
   }
   DRETURN(true);
}

/**
 * @brief Get rid of still debited per job usage contained
 *
 * get rid of still debited per job usage contained
 * in user or project object if the job is no longer existing
 *
 * @tparam V the master list to work on, SGE_TYPE_USER or SGE_TYPE_PROJECT
 * @tparam NameF the name field of its object type
 * @tparam DebitedF the debited job usage field of its object type (UPU list)
 * @param object_name the type's name for the warning
 *
 * @note MT-NOTE: remove_invalid_job_references() is not MT safe
 */
template <sge_object_type V, auto NameF, auto DebitedF>
static void
remove_invalid_job_references(const char *object_name) {
   DENTER(TOP_LAYER);

   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();
   for (const auto up : ocs::DataStore::master_list_rw<V>()) {
      bool spool_me = false;
      const auto debited_job_usage = up.template get<DebitedF>();
      auto next = debited_job_usage.front();
      while (const auto upu = next) {
         next = upu.next();

         const uint32_t jobid = upu.template get<UPU_job_number>();
         if (!master_job_list.find_first<JB_job_number>(jobid)) {
            debited_job_usage.erase(upu);
            WARNING("removing reference to no longer existing job " sge_u32 " of %s " SFQ "\n", jobid, object_name,
                    up.template get<NameF>());
            spool_me = true;
         }
      }

      // written by the startup commit (CS-3623)
      if (spool_me) {
         ocs::spool::startup_record(up, V, up.template get<NameF>());
      }
   }

   DRETURN_VOID;
}

/** @brief Strip irrelevant share tree usage from spooled user/project objects.
 *
 * Older versions accumulated all online usage attributes (vmem, rss, all
 * ru_* and acct_* values, ...) into the user/project usage lists, which made
 * those objects and their spool files grow huge (CS-1385). At startup this
 * cleans up objects that were spooled by such older versions: it strips the
 * UU_usage/UU_long_term_usage (including the per-project UU_project
 * sub-lists) and PR_usage/PR_long_term_usage lists down to the attributes
 * relevant for share tree usage, and records the objects that changed in the startup write list (CS-3623).
 * Once cleaned, later startups find nothing to do. It changes the objects of
 * the master list, so it walks the list for writing.
 *
 * @param user true for the user objects, false for the project objects
 * @param usage_weight_list the usage weights that define the relevant attributes (UA), may be an empty handle
 */
static void
remove_irrelevant_userprj_usage(const bool user, const ocs::tom::ConstList<ocs::tom::UA> usage_weight_list) {
   DENTER(TOP_LAYER);

   if (user) {
      for (const auto up : ocs::DataStore::master_list_rw<SGE_TYPE_USER>()) {
         ocs_startup_progress_tick();
         bool changed = false;

         changed |= ocs::Usage::strip_irrelevant_usage(up.get<UU_usage>(), usage_weight_list);
         changed |= ocs::Usage::strip_irrelevant_usage(up.get<UU_long_term_usage>(), usage_weight_list);

         /* usage of a user within a project is kept in the UU_project sub-list */
         for (const auto upp : up.get<UU_project>()) {
            changed |= ocs::Usage::strip_irrelevant_usage(upp.get<UPP_usage>(), usage_weight_list);
            changed |= ocs::Usage::strip_irrelevant_usage(upp.get<UPP_long_term_usage>(), usage_weight_list);
         }

         // written by the startup commit (CS-3623)
         if (changed) {
            ocs::spool::startup_record(up, SGE_TYPE_USER, up.get<UU_name>());
         }
      }
   } else {
      for (const auto up : ocs::DataStore::master_list_rw<SGE_TYPE_PROJECT>()) {
         ocs_startup_progress_tick();
         bool changed = false;

         changed |= ocs::Usage::strip_irrelevant_usage(up.get<PR_usage>(), usage_weight_list);
         changed |= ocs::Usage::strip_irrelevant_usage(up.get<PR_long_term_usage>(), usage_weight_list);

         // written by the startup commit (CS-3623)
         if (changed) {
            ocs::spool::startup_record(up, SGE_TYPE_PROJECT, up.get<PR_name>());
         }
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Debit the running jobs read from the spool from the hosts, queues, resource quotas and advance reservations
 *
 * Jobs referencing an advance reservation that does not exist any more are removed, as are array tasks
 * granted a queue instance that does not exist any more. Nothing is booked for them.
 */
static void
debit_all_jobs_from_qs() {
   DENTER(TOP_LAYER);
   const auto master_job_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();
   const auto master_centry_list = ocs::DataStore::master_list<SGE_TYPE_CENTRY>();
   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
   const auto master_ar_list = ocs::DataStore::master_list_rw<SGE_TYPE_AR>();
   const auto master_rqs_list = ocs::DataStore::master_list_rw<SGE_TYPE_RQS>();
   const auto master_userset_list = ocs::DataStore::master_list<SGE_TYPE_USERSET>();
   const auto master_hgroup_list = ocs::DataStore::master_list<SGE_TYPE_HGROUP>();
   const auto master_exechost_list = ocs::DataStore::master_list<SGE_TYPE_EXECHOST>();
   const auto master_suser_list = ocs::DataStore::master_list_rw<SGE_TYPE_SUSER>();

   auto next_jep = master_job_list.front();
   while (const auto jep = next_jep) {
      /* maybe we have to delete this job */
      next_jep = jep.next();
      ocs_startup_progress_tick();

      uint32_t ar_id = jep.get<JB_ar>();
      ocs::tom::Element<ocs::tom::AR> ar = nullptr;
      ocs::tom::Element<ocs::tom::EH> ar_global_host = nullptr;
      if (ar_id != 0) {
         ar = master_ar_list.find_first<AR_id>(ar_id);
         if (ar == nullptr) {
            ERROR(MSG_CONFIG_CANTFINDARXREFERENCEDINJOBY_UU, ar_id, jep.get<JB_job_number>());
            // the job was counted for its owner's max_u_jobs in setup_qmaster() (CS-3174)
            suser_unregister_job(jep, master_suser_list);
            job_suc_pre_remove(jep, false, ocs::SessionManager::GDI_SESSION_NONE);
            job_suc_pre_ad_remove(jep, false, ocs::SessionManager::GDI_SESSION_NONE);
            master_job_list.erase(jep);
            continue;
         } else {
            ar_global_host = ar.find_first_in_rw<AR_reserved_hosts, EH_name>(SGE_GLOBAL_NAME);
         }
      }

      const auto ja_tasks = jep.get<JB_ja_tasks>();
      auto next_jatep = ja_tasks.front();
      while (const auto jatep = next_jatep) {
         bool master_task = true;
         next_jatep = jatep.next();

         // looked up before anything is booked: a task that is removed must leave no booking behind
         const char *missing_queue = nullptr;
         for (const auto gdi : jatep.get<JAT_granted_destin_identifier_list>()) {
            if (cqueue_list_locate_qinstance(master_cqueue_list, gdi.get<JG_qname>()) == nullptr) {
               missing_queue = gdi.get<JG_qname>();
               break;
            }
         }
         if (missing_queue != nullptr) {
            ERROR(MSG_CONFIG_CANTFINDQUEUEXREFERENCEDINJOBY_SU, missing_queue, jep.get<JB_job_number>());
            ja_tasks.erase(jatep);
            continue;
         }

         const auto pe = jatep.get<JAT_pe_object>();

         /* don't look at states - we only trust in "granted destin. ident. list" */
         bool do_per_global_host_booking = true;
         const char *last_hostname = nullptr;
         for (const auto gdi : jatep.get<JAT_granted_destin_identifier_list>()) {
            const char *queue_name = gdi.get<JG_qname>();
            int slots = (int)gdi.get<JG_slots>();

            const auto qep = cqueue_list_locate_qinstance(master_cqueue_list, queue_name);
            const char *host_name = gdi.get<JG_qhostname>();
            bool do_per_host_booking = host_do_per_host_booking(&last_hostname, host_name);
            const auto granted_resources_list = jatep.get<JAT_granted_resources_list>();
            // host_list_locate() searches the EH master list
            const auto global_host = ocs::tom::Element<ocs::tom::EH>::from_typed(
                    host_list_locate(master_exechost_list, SGE_GLOBAL_NAME));
            const auto exec_host = ocs::tom::Element<ocs::tom::EH>::from_typed(
                    host_list_locate(master_exechost_list, host_name));

            /* debit in all layers */
            debit_host_consumable(jep, jatep, granted_resources_list, pe, global_host, master_centry_list, slots,
                                  master_task, do_per_global_host_booking, nullptr);
            debit_host_consumable(jep, jatep, granted_resources_list, pe, exec_host, master_centry_list,
                                  slots, master_task, do_per_host_booking, nullptr);
            qinstance_debit_consumable(qep, jep, pe, master_centry_list, slots, master_task,
                                       do_per_host_booking, nullptr);
            if (ar_id == 0) {
               for (const auto rqs : master_rqs_list) {
                  rqs_debit_consumable(rqs, jep, gdi, pe, master_centry_list, master_userset_list,
                                       master_hgroup_list, slots, master_task, do_per_host_booking);
               }
            } else if (ar != nullptr) {
               const auto queue = ar.find_first_in_rw<AR_reserved_queues, QU_full_name>(gdi.get<JG_qname>());
               if (queue != nullptr) {
                  qinstance_debit_consumable(queue, jep, pe, master_centry_list, slots, master_task,
                                             do_per_host_booking, nullptr);
               } else {
                  ERROR("job " sge_u32 " runs in queue " SFQ " not reserved by AR " sge_u32,
                        jep.get<JB_job_number>(), gdi.get<JG_qname>(), ar_id);
               }

               if (ar_global_host != nullptr) {
                  debit_host_consumable(jep, jatep, granted_resources_list, pe, ar_global_host, master_centry_list,
                                        slots, master_task, do_per_global_host_booking, nullptr);
               }
               const auto host = ar.find_first_in_rw<AR_reserved_hosts, EH_name>(host_name);
               if (host != nullptr) {
                  debit_host_consumable(jep, jatep, granted_resources_list, pe, host, master_centry_list, slots,
                                        master_task, do_per_host_booking, nullptr);
               } else {
                  ERROR("job " sge_u32 " runs on host " SFQ " not reserved by AR " sge_u32,
                        jep.get<JB_job_number>(), host_name, ar_id);
               }
            }
            master_task = false;
            do_per_global_host_booking = false;
         }
      }
   }
   DRETURN_VOID;
}


