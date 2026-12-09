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
 * @brief Submitting, modifying and deleting jobs
 */
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <cctype>
#include <optional>
#include <string>

#include "uti/ocs_Pattern.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/sge_bitfield.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_signal.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_stdio.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/ocs_BindingUnit.h"
#include "sgeobj/ocs_BindingStop.h"
#include "sgeobj/ocs_BindingStrategy.h"
#include "sgeobj/ocs_BindingInstance.h"
#include "sgeobj/ocs_Job.h"
#include "sgeobj/ocs_Category.h"
#include "sgeobj/sge_str.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_manop.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_advance_reservation.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/ocs_parse_util.h"
#include "sgeobj/sge_id.h"
#include "sgeobj/sge_ulong.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_suser.h"
#include "sgeobj/sge_var.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_ckpt.h"
#include "sgeobj/sge_userprj.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_qref.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/sge_pe_task.h"
#include "sgeobj/sge_path_alias.h"
#include "sgeobj/sge_report.h"
#include "sgeobj/sge_qinstance_state.h"
#include "sgeobj/sge_jsv.h"
#include "sgeobj/sge_jsv_script.h"
#include "sgeobj/sge_ack.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_resource_quota.h"

#include "sched/debit.h"
#include "sched/sge_job_schedd.h"
#include "sched/schedd_message.h"
#include "sched/sge_schedd_text.h"
#include "sched/sge_complex_schedd.h"

#include "tom/ocs_Types.h"
#include "tom/ocs_PackCore.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_BN.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_CX.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_JRE.h"
#include "sgeobj/tom/ocs_tom_JRS.h"
#include "sgeobj/tom/ocs_tom_MES.h"
#include "sgeobj/tom/ocs_tom_MR.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_PET.h"
#include "sgeobj/tom/ocs_tom_PN.h"
#include "sgeobj/tom/ocs_tom_QR.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_ULNG.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_VA.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_CT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JR.h"
#include "sgeobj/tom/ocs_tom_CK.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_ID.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_RQS.h"
#include "sgeobj/tom/ocs_tom_SME.h"
#include "sgeobj/tom/ocs_tom_STU.h"
#include "tom/ocs_Select.h"

#include "spool/sge_spooling.h"

#include "ocs_CategoryQmaster.h"
#include "ocs_JobAddTiming.h"
#include "ocs_JobScriptPrewrite.h"
#include "ocs_ReportingFileWriter.h"
#include "sge_task_depend.h"
#include "sge_persistence_qmaster.h"
#include "sge_job_qmaster.h"
#include "sge_job_verify.h"
#include "symbols.h"
#include "mail.h"
#include "sge_cqueue_qmaster.h"
#include "sge_give_jobs.h"
#include "sge_qmod_qmaster.h"
#include "evm/sge_event_master.h"
#include "msg_common.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "msg_qmaster.h"
#include "sge_queue_event_master.h"

#include "ocs_gdi_ClientServerBase.h"


/**
 * @brief When are jobs/ja_tasks/pe_tasks spooled?
 *
 * Spooling of jobs is done when
 *    - a new job is added
 *    - a job is modified (qalter)
 *    - a ja_task has been created
 *    - the jobs ja_tasks are partly deleted (not all tasks)
 *    - a job leaves qmaster (all tasks finished)
 * Spooling of ja_tasks is done when
 *    - a ja_task is created (as result of schedd start order)
 *    - a ja_task is sent to execd
 *    - a ja_task has been received (ack) by an execd
 *    - a ja_task is rescheduled
 *    - ja_task delivery to execd failed (reschedule)
 *    - the ja_task is marked as deleted
 *    - jobs are notified about exec host shutdown
 *    - for long running ja_tasks, the reported usage is spooled once a day
 *    - a ja_task is (un)suspended on threshold
 *    - a job is (un)suspended (qmod)
 *    - a job error state is cleared
 * Spooling of pe_tasks is done when
 *    - a new pe_task has been reported from execd
 *    - for long running pe_tasks, the reported usage is spooled once a day
 *    - for finished pe_tasks, usage is summed up in a container pe_task.
 *      This container is spooled whenever usage is summed up.
 *    - a pe_task is deleted
 */

/** @brief The next job number, and whether it still has to be spooled
 *
 * Job numbers must not repeat across a qmaster restart, so the counter is
 * spooled - but not on every submit, which would make a submit wait for a
 * disk write. Instead a block is reserved, and #changed says whether the
 * spooled value has fallen behind.
 */
typedef struct {
   uint32_t job_number;              ///< The next job number to hand out
   bool changed;                     ///< The spooled value is out of date
   bool wrapped;                     ///< The numbers started over with 1 since qmaster start (CS-3388)
   pthread_mutex_t job_number_mutex; ///< Guards the fields above
} job_number_t;

job_number_t job_number_control = {0, false, false, PTHREAD_MUTEX_INITIALIZER};   ///< @copybrief job_number_t

static int
mod_task_attributes(const ocs::gdi::Packet *packet, ocs::tom::Element<ocs::tom::JB> job,
                    ocs::tom::Element<ocs::tom::JAT> new_ja_task, ocs::tom::Element<ocs::tom::JAT> tep,
                    ocs::tom::ListPtr<ocs::tom::AN> *alpp, int *trigger, int is_array, int is_task_enrolled);

static int
mod_job_attributes(const ocs::gdi::Packet *packet, ocs::tom::Element<ocs::tom::JB> new_job,
                   ocs::tom::Element<ocs::tom::JB> jep, ocs::tom::ListPtr<ocs::tom::AN> *alpp, int *trigger);

static void
job_redebit(ocs::tom::ConstElement<ocs::tom::JB> old_job, ocs::tom::ConstElement<ocs::tom::JB> new_job,
            ocs::tom::ListPtr<ocs::tom::AN> *answer_list, uint32_t gdi_session);

static uint32_t
guess_highest_job_number();

static bool
contains_dependency_cycles(ocs::tom::ConstElement<ocs::tom::JB> new_job, uint32_t job_number,
                           ocs::tom::ListPtr<ocs::tom::AN> *alpp);

static int
verify_job_list_filter(const ocs::gdi::Packet *packet, ocs::tom::ListPtr<ocs::tom::AN> *alpp, int all_users_flag,
                       int all_jobs_flag, int jid_flag, int user_list_flag);

static void
empty_job_list_filter(const ocs::gdi::Packet *packet, ocs::tom::ListPtr<ocs::tom::AN> *alpp, int was_modify,
                      int user_list_flag,
                      ocs::tom::ConstList<ocs::tom::ST> user_list, int jid_flag, const char *jobid, int all_users_flag,
                      int all_jobs_flag, int is_array, uint32_t start, uint32_t end, uint32_t step);

static void
get_rid_of_schedd_job_messages(uint32_t job_number);

static bool
has_invalid_consumable_changes(ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::tom::ConstList<ocs::tom::CE> new_lp,
                               ocs::tom::ConstList<ocs::tom::CE> old_lp, bool when_now, bool &resources_decreased);

static ocs::tom::Where<ocs::tom::JB>
job_list_filter(ocs::tom::ConstList<ocs::tom::ST> user_list, const char *jobid);

static int
sge_delete_all_tasks_of_job(const ocs::gdi::Packet *packet, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                            ocs::tom::Element<ocs::tom::JB> job, uint32_t *r_start, uint32_t *r_end, uint32_t *step,
                            ocs::tom::ConstList<ocs::tom::RN> ja_structure, int *alltasks, uint32_t *deleted_tasks,
                            uint64_t start_time, monitoring_t *monitor, int forced, bool *deletion_time_reached);


/* when this character is modified, it has also be modified
   the JOB_NAME_DEL in clients/qalter/qalter.c
   */
static const char JOB_NAME_DEL = ':';

/**
 * @brief Add a submitted job to the master job list
 *
 * Verifies the job (also through JSV if enabled), spools it and its script, attaches it to a category,
 * adds a copy of it to the master job list and sends the events and job log records.
 *
 * @param jep the submitted job (JB); JSV may replace it, the caller keeps it in every case
 * @param alpp receives messages for the caller
 * @param lpp if not nullptr, receives a copy of the added job; a list is created if it holds none
 * @param packet the client request
 * @param task the GDI task being answered
 * @param monitor for monitoring qmaster threads
 * @return STATUS_OK on success, an error status otherwise
 *
 * @note MT-Note: it is thread safe. It is using the global lock to secure the none safe functions
 */
int
sge_gdi_add_job(ocs::tom::ElementPtr<ocs::tom::JB> &jep, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                ocs::tom::ListData **lpp, ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor) {
   DENTER(TOP_LAYER);
   int ret;
   bool lret;
   uint32_t start;
   uint32_t end;
   uint32_t step;
   //cl_thread_settings_t *tc = cl_thread_get_thread_config();
   std::string jsv_thread_name = "jsv_" + std::string(component_get_thread_name())
                               + "_" + std::to_string(component_get_thread_id());

   // CS-3368: phase timing of the job add, only while monitoring is on and in a packet the worker marked
   ocs::JobAddTiming::Job add_timing;

   // JSV verification if enabled
   if (jsv_is_enabled(jsv_thread_name.c_str())) {
      add_timing.set_kind(ocs::JobAddTiming::Kind::JSV);

      // job verification so that data that is passed to JSV is correct
      {
         const ocs::JobAddTiming::Scope timing(ocs::JobAddTiming::Phase::VERIFY_PRE);
         ret = sge_job_verify_adjust(jep.get(), alpp, lpp, packet, task, monitor);
      }
      if (ret != STATUS_OK) {
         DRETURN(ret);
      }

      // JSV verification with threshold handling
      struct timeval start_time{};
      struct timeval end_time{};
      gettimeofday(&start_time, nullptr);
      {
         const ocs::JobAddTiming::Scope timing(ocs::JobAddTiming::Phase::JSV);
         lret = jsv_do_verify(jsv_thread_name.c_str(), jep, alpp, true);
      }
      // taking the global lock back is part of jsv_do_verify(), it is booked apart
      ocs::JobAddTiming::move_wall(ocs::JobAddTiming::Phase::JSV, ocs::JobAddTiming::Phase::RELOCK,
                                   jsv_last_relock_ns());
      gettimeofday(&end_time, nullptr);
      int jsv_threshold = mconf_get_jsv_threshold();
      // CS-3422: stopping replaced JSV processes is not part of the runtime of the JSV for this job
      const long jsv_millis =
              std::max(0L, static_cast<long>((end_time.tv_sec - start_time.tv_sec) * 1000 +
                                             (end_time.tv_usec - start_time.tv_usec) / 1000) -
                           static_cast<long>(jsv_last_update_ns() / 1000000));
      if (jsv_millis > jsv_threshold || jsv_threshold == 0) {
         INFO(MSG_JSV_THRESHOLD_UU, jep->get<JB_job_number>(), static_cast<uint32_t>(jsv_millis));
      }
      if (!lret) {
         DRETURN(STATUS_EUNKNOWN);
      }
   }

   // JSV may have replaced the job
   const auto job = jep.get();

   // final job verification
   {
      const ocs::JobAddTiming::Scope timing(ocs::JobAddTiming::Phase::VERIFY);
      ret = sge_job_verify_adjust(job, alpp, lpp, packet, task, monitor);
   }
   if (ret != STATUS_OK) {
      DRETURN(ret);
   }

   // The messages of the spooling layer go to the messages file only, the client gets a message
   // saying that the job could not be written. They are about the spooling database, not about
   // the job, and may contain its connection parameters.
   ocs::tom::ListPtr<ocs::tom::AN> spool_answer_list;

   // the spooling transaction is opened and the script is written in one phase
   std::optional<ocs::JobAddTiming::Scope> script_timing;
   script_timing.emplace(ocs::JobAddTiming::Phase::SCRIPT_SPOOL);

   // open a spooling transaction
   if (!spool_transaction(&spool_answer_list, spool_get_default_context(), STC_begin)) {
      answer_list_output(&spool_answer_list);
      ERROR(MSG_JOB_NOWRITE_U, job.get<JB_job_number>());
      answer_list_add(alpp, SGE_EVENT, STATUS_EDISK, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EDISK);
   }

   // CS-3388: the script may have been written before the global lock was taken; a job that JSV turned into a
   // binary job does not keep it
   const bool has_script = job.get<JB_script_file>() && !JOB_TYPE_IS_BINARY(job.get<JB_type>());
   const bool prewritten = ocs::JobScriptPrewrite::is_claimed(task, job.get<JB_job_number>());

   // write script to file separately,  we do not want to hold it in memory
   if (!prewritten && has_script) {
      if (!spool_write_script(&spool_answer_list, job.get<JB_job_number>(), job)) {
         spool_transaction(&spool_answer_list, spool_get_default_context(), STC_rollback);
         answer_list_output(&spool_answer_list);
         ERROR(MSG_JOB_NOWRITE_U, job.get<JB_job_number>());
         answer_list_add(alpp, SGE_EVENT, STATUS_EDISK, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EDISK);
      }
   }
   job.set<JB_script_ptr>(nullptr);
   job.set<JB_script_size>(0);
   script_timing.reset();

   std::optional<ocs::JobAddTiming::Scope> category_timing;
   category_timing.emplace(ocs::JobAddTiming::Phase::CATEGORY);

   // create or assign a category
   const auto master_userset_list = ocs::DataStore::master_list<SGE_TYPE_USERSET>();
   const auto master_project_list = ocs::DataStore::master_list<SGE_TYPE_PROJECT>();
   const auto master_rqs_list = ocs::DataStore::master_list<SGE_TYPE_RQS>();
   const bool attached = ocs::CategoryQmaster::attach_job(job, master_userset_list, master_project_list,
                                                          master_rqs_list, true, packet->gdi_session);

   // link the job to its predecessors once; this also drops predecessors that have already ended
   // from its predecessor list, before the job is spooled and sent to the event clients
   job_suc_pre(job, true, packet->gdi_session);
   job_suc_pre_ad(job, true, packet->gdi_session);
   category_timing.reset();

   // Handle job spooling and event
   bool spooled;
   {
      const ocs::JobAddTiming::Scope timing(ocs::JobAddTiming::Phase::OBJECT_SPOOL);
      spooled = sge_event_spool(alpp, 0, sgeE_JOB_ADD,
                                job.get<JB_job_number>(), 0, nullptr, nullptr, nullptr,
                                job, nullptr, nullptr, true, true, packet->gdi_session);
   }
   if (!spooled) {
      job_suc_pre_remove(job, true, packet->gdi_session);
      job_suc_pre_ad_remove(job, true, packet->gdi_session);
      // CS-3216: the job does not enter the job list, so it must not keep its category alive
      if (attached) {
         ocs::CategoryQmaster::detach_job(job, true, packet->gdi_session);
      }
      spool_transaction(&spool_answer_list, spool_get_default_context(), STC_rollback);
      answer_list_output(&spool_answer_list);
      ERROR(MSG_JOB_NOWRITE_U, job.get<JB_job_number>());
      answer_list_add(alpp, SGE_EVENT, STATUS_EDISK, ANSWER_QUALITY_ERROR);
      // CS-3134: only the file qmaster named itself is removed; a script written before the lock is removed
      // after the request by ocs::JobScriptPrewrite::remove_unused() (CS-3388)
      if (!prewritten && ocs_job_exec_file_is_valid(job.get<JB_exec_file>(), job.get<JB_job_number>())) {
         unlink(job.get<JB_exec_file>());
      }
      job.set<JB_exec_file>(nullptr);
      DRETURN(STATUS_EDISK);
   }

   // CS-3388: the job is spooled, a script written before the lock belongs to it now and stays
   if (prewritten && has_script) {
      ocs::JobScriptPrewrite::set_added(task, job.get<JB_job_number>());
   }

   // close the spooling transaction
   bool committed;
   {
      const ocs::JobAddTiming::Scope timing(ocs::JobAddTiming::Phase::COMMIT);
      committed = spool_transaction(&spool_answer_list, spool_get_default_context(), STC_commit);
   }
   answer_list_output(&spool_answer_list);
   if (!committed) {
      ERROR(SFNMAX, MSG_PERSISTENCE_CLOSINGTRANSACTION_FAILED);
   }

   if (!job_is_array(job)) {
      DPRINTF("Added Job " sge_u32"\n", job.get<JB_job_number>());
   } else {
      std::tie(start, end, step) = job_get_submit_task_ids(job);
      DPRINTF("Added JobArray " sge_u32"." sge_u32"-" sge_u32":" sge_u32"\n", job.get<JB_job_number>(), start,
              end, step);
   }

   {
      const ocs::JobAddTiming::Scope timing(ocs::JobAddTiming::Phase::LINK);

      /* add into job list */
      // the master job list is created with its first job, as job_list_add_job() did; the list takes the copy over
      ocs::DataStore::master_list_create<SGE_TYPE_JOB>("master job list").push_back(job.clone());

      /** increase user counter */
      // the submit user list is created with its first user, as the free emplace_back() did
      suser_increase_job_counter(suser_list_add(ocs::DataStore::master_list_create<SGE_TYPE_SUSER>(""), nullptr,
                                                packet->user));
   }
   add_timing.set_added();

   /* JG: TODO: error handling:
    * if job can't be spooled, no event is sent (in sge_event_spool)
    * if job can't be added to master list, it remains spooled
    * make checks earlier
    */

   /*
   ** immediate jobs trigger scheduling immediately
   */
   if (JOB_TYPE_IS_IMMEDIATE(job.get<JB_type>())) {
      sge_deliver_events_immediately(EV_ID_SCHEDD);
   }

   if (!job_is_array(job)) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_SUBMITJOB_US,
               job.get<JB_job_number>(), job.get<JB_job_name>());
   } else {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_SUBMITJOBARRAY_UUUUS, job.get<JB_job_number>(),
               start, end, step, job.get<JB_job_name>());
   }
   answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);

   /* do job logging */
   ocs::ReportingFileWriter::create_new_job_records(nullptr, job);
   ocs::ReportingFileWriter::create_job_logs(nullptr, job.get<JB_submission_time>(),
                                             JL_PENDING, packet->user, packet->host,
                                             ocs::tom::ConstElement<ocs::tom::JR>(), job,
                                             ocs::tom::ConstElement<ocs::tom::JAT>(),
                                             ocs::tom::ConstElement<ocs::tom::PET>(), MSG_LOG_NEWJOB);

   /*
   **  add element to return list if necessary
   */
   if (lpp) {
      if (!*lpp) {
         *lpp = ocs::tom::ListPtr<ocs::tom::JB>::create("Job Return").release();
      }
      ocs::tom::List<ocs::tom::JB>(*lpp).push_back(job.clone());
   }

   DRETURN(STATUS_OK);
}



/**
 * @brief Delete the jobs or tasks a qdel request names
 *
 * ocs::gdi::Client::sge_gdi_delete_job
 *    - called in sge_c_gdi_del (possibly multiple times, e.g. qdel 1,2 will trigger 2 calls)
 * @param[in] idep ID element, can contain job ids, job names (with patterns), a user list (with patterns)
 * @param[out] alpp to return messages (INFO, WARNING, ERROR) to the caller
 * @param[in] packet the client request, carrying the user and host that executed qdel
 * @param[in] task the GDI task being answered
 * @param[in] cmd the command being executed
 * @param[in] sub_command sub command being part of the request (SGE_GDI_ALL_JOBS, SGE_GDI_ALL_USERS)
 * @param[in] monitor for monitoring qmaster threads
 * @return STATUS_OK on success, an error status otherwise
 */
int
sge_gdi_del_job(const ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::Element<ocs::tom::ID> idep,
                ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::gdi::Command cmd, ocs::gdi::SubCommand sub_command,
                monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   int all_jobs_flag;
   int all_users_flag;
   int jid_flag;
   int user_list_flag = false;
   const char *jid_str;
   ocs::tom::List<ocs::tom::ST> user_list;
   int njobs = 0;
   uint32_t deleted_tasks = 0;
   uint32_t r_start = 0;
   uint32_t r_end = 0;
   uint32_t step = 0;
   int alltasks = 1;
   bool forced = false;
   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
   const auto master_job_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();

   if (!idep) {
      CRITICAL(MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   if (idep.has<ID_force>()) {
      if (idep.get<ID_force>() == 1) {
         forced = true;
      }
   } else {
      CRITICAL(MSG_NMNOTINELEMENT_S, "ID_force");
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   /* first lets make sure they have permission if a force is involved */
   if (!mconf_get_enable_forced_qdel()) {/* Flag ENABLE_FORCED_QDEL in qmaster_params */
      if (forced && !manop_is_manager(packet)) {
         ERROR(MSG_JOB_FORCEDDELETEPERMS_S, packet->user);
         answer_list_add(alpp, SGE_EVENT, STATUS_EEXIST, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }
   }

   /* sub-commands */
   all_jobs_flag = ((sub_command & ocs::gdi::SubCommand::ALL_JOBS) == ocs::gdi::SubCommand::ALL_JOBS);
   all_users_flag = ((sub_command & ocs::gdi::SubCommand::ALL_USERS) == ocs::gdi::SubCommand::ALL_USERS);

   /* Did we get a user list or something else ? */
   if (idep.has<ID_user_list>()) {
      user_list = idep.get<ID_user_list>();
   } else {
      CRITICAL(MSG_NMNOTINELEMENT_S, "ID_user_list");
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   /* Did we get a user list? */
   if (!user_list.empty()) {
      for (const auto user : user_list) {
         if (strcmp(user.get<ST_name>(), "*") == 0) {
            all_users_flag = true;
         }
      }
      if (!all_users_flag) {
         user_list_flag = true;
      }
   }

   jid_str = idep.get<ID_str>();

   /* Did we get a valid jobid? */
   if (!all_jobs_flag && (jid_str != nullptr) && (strcmp(jid_str, "0") != 0)) {
      jid_flag = 1;
   } else {
      jid_flag = 0;
   }

   /* no user is set, thought only work on the jobs for the current user, if
      a job name is specified. We do not care for users, if we work on jid*/
   if (!all_users_flag && !user_list_flag && (jid_str != nullptr) &&
       !isdigit(jid_str[0])) {
      auto current_user = ocs::tom::ElementPtr<ocs::tom::ST>::create();

      if (!user_list) {
         user_list = idep.get_or_create<ID_user_list>("user list");
      }
      current_user->set<ST_name>(packet->user);
      user_list.push_back(std::move(current_user));
      user_list_flag = true;
   }

   if (verify_job_list_filter(packet, alpp, all_users_flag, all_jobs_flag, jid_flag, user_list_flag)) {
      DRETURN(STATUS_EUNKNOWN);
   }

   const auto job_where = job_list_filter(user_list_flag ? user_list : ocs::tom::List<ocs::tom::ST>(),
                                          jid_flag ? jid_str : nullptr);

   uint64_t start_time = sge_get_gmt64();

   /* See CS-415 speed up job deletion by reverse order
    * going over the job list in reverse order significantly lowers the probability of running into
    * a problematic behavior of mass job deletion (e.g. qdel "*"):
    * - the first bunch of jobs gets deleted,
    *   then deletion pauses after a certain time period and qdel has to repeat the request
    * - in the meantime scheduler sees free slots and starts the next pending jobs
    * - exactly these jobs are deleted next
    * - this repeats over and over again and drastically slows down the deletion (and might cause other issues as well)
    */
//#define DEL_JOB_REVERSE_ORDER
#if defined(DEL_JOB_REVERSE_ORDER)
   auto nxt = master_job_list.back();
#else
   auto nxt = master_job_list.front();
#endif
   while (const auto job = nxt) {
      uint32_t job_number = 0;
      bool deletion_time_reached = false;

#if defined(DEL_JOB_REVERSE_ORDER)
      nxt = job.prev();
#else
      nxt = job.next();
#endif

      if (job_where && !job.matches(job_where)) {
         continue;
      }
      job_number = job.get<JB_job_number>();

      /* Does user have privileges to delete the job/task? */
      if (job_check_owner(packet, job_number, master_job_list)) {
         ERROR(MSG_DELETEPERMS_SSU, packet->user, SGE_OBJ_JOB, job_number);
         answer_list_add(alpp, SGE_EVENT, STATUS_ENOTOWNER, ANSWER_QUALITY_ERROR);
         njobs++;
         /* continue with next job */
         continue;
      }

      njobs += sge_delete_all_tasks_of_job(packet, alpp, job, &r_start, &r_end, &step,
                                           idep.get<ID_ja_structure>(),
                                           &alltasks, &deleted_tasks, start_time, monitor, forced,
                                           &deletion_time_reached);

      if (deletion_time_reached) {
         DRETURN(STATUS_OK);
      }
   }

   if (!njobs && !deleted_tasks) {
      empty_job_list_filter(packet, alpp, 0, user_list_flag, user_list, jid_flag,
                            jid_flag ? idep.get<ID_str>() : "0", all_users_flag, all_jobs_flag,
                            alltasks == 0 ? 1 : 0, r_start, r_end, step);
      DRETURN(STATUS_EEXIST);
   }

   if (forced) {
      /* remove all orphaned queue intances, which are empty. */
      cqueue_list_del_all_orphaned(master_cqueue_list, alpp, nullptr, nullptr, packet->gdi_session);
   }

   DRETURN(STATUS_OK);
}


/**
 * @brief Figures out, if all slaves have been notified
 *
 * In case of tightly integrated pe jobs the slave execds have to be notified first.
 * Once all execds acknowledged the slave notification, the master can be sent.
 * This function figures out, if all slaves have acknowledged notification.
 *
 * @param jatep ja task in question
 *
 * @return true, if all slaves have acknowledged slave notification
 *
 * @note MT-NOTE: is_pe_master_task_send() is MT safe
 */
bool
is_pe_master_task_send(const ocs::tom::ConstElement<ocs::tom::JAT> jatep) {
   DENTER(TOP_LAYER);
   bool all_slaves_arrived = true;

   for (const auto gdil_ep : jatep.get<JAT_granted_destin_identifier_list>()) {
      if (gdil_ep.get<JG_tag_slave_job>() != 0) {
         all_slaves_arrived = false;
         break;
      }
   }

   DRETURN(all_slaves_arrived);
}


/**
 * @brief Have all slave jobs finished?
 *
 * Figures out if all slave jobs of a tightly integrated parallel
 * job have finished.
 * The first gdil element of a host is tagged as long as the execd
 * on this host didn't report the slave job finish.
 *
 * @param jatep the ja task of the running pe job
 *
 * @return true if all slave jobs finished, else false
 *
 * @note MT-NOTE: all_slave_jobs_finished() is MT safe
 *       TODO: can be merged with is_pe_master_task_send
 *
 * @see #is_pe_master_task_send
 */
bool
all_slave_jobs_finished(const ocs::tom::ConstElement<ocs::tom::JAT> jatep) {
   DENTER(TOP_LAYER);
   bool all_slaves_finished = true;

   /* Search gdil for tagged entries.
    * Tagged means, the slave execd did not yet report job finish.
    * The first entry of gdil is the master task - ignore it.
    * Only the first gdil_ep of a host is tagged.
    */
   const auto gdil = jatep.get<JAT_granted_destin_identifier_list>();
   for (const auto gdil_ep : gdil) {
      const char *host = gdil_ep.get<JG_qhostname>();
      const auto first_at_host = gdil.find_first<JG_qhostname>(ocs::tom::Host(host));
      if (gdil_ep == first_at_host && gdil_ep != gdil.front()) {
         if (gdil_ep.get<JG_tag_slave_job>() == 1) {
            all_slaves_finished = false;
            break;
         }
      }
   }

   DRETURN(all_slaves_finished);
}


/**
 * @brief Tag all hosts of a parallel job
 *
 * Sets a tag for all hosts of a tightly integrated parallel job.
 *
 * @param jatep the ja task of the parallel job
 *
 * @note MT-NOTE: tag_all_host_gdil() is MT safe
 */
void
tag_all_host_gdil(const ocs::tom::Element<ocs::tom::JAT> jatep) {
   DENTER(TOP_LAYER);
   const auto gdil = jatep.get<JAT_granted_destin_identifier_list>();

   for (const auto gdil_ep : gdil) {
      const char *host = gdil_ep.get<JG_qhostname>();
      /* only the first gdil_ep for a host is tagged
       * if the pe job spawns multiple queues there might be multiple entries per host
       */
      const auto first_at_host = gdil.find_first<JG_qhostname>(ocs::tom::Host(host));
      if (gdil_ep == first_at_host) {
         gdil_ep.set<JG_tag_slave_job>(1);
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Send an ACK to all slave hosts
 *
 * Sends an acknowledge message for a tighly integrated job to all
 * slave exec hosts.
 *
 * @param job_id job id
 * @param ja_task_id job array task id
 * @param ja_task the job array task
 * @param type which ACK to send, e.g. ACK_SIGNAL_SLAVE
 *
 * @note MT-NOTE: ack_all_slaves() is MT safe
 */
void
ack_all_slaves(const uint32_t job_id, const uint32_t ja_task_id, const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
               const uint32_t type) {
   DENTER(TOP_LAYER);
   const auto gdil = ja_task.get<JAT_granted_destin_identifier_list>();

   for (const auto gdil_ep : gdil) {
      const char *host = gdil_ep.get<JG_qhostname>();
      /* we only signal a slave host once
       * if the pe job spawns multiple queues there might be multiple entries per host
       */
      const auto first_at_host = gdil.find_first<JG_qhostname>(ocs::tom::Host(host));
      if (gdil_ep == first_at_host) {
         uint32_t dummymid = 0;
         sge_pack_buffer pb;

         ocs::tom::try_init_buffer(&pb, 256); /* this is more than sufficient */
         pack_ack(&pb, type, job_id, ja_task_id, nullptr);
         /*
          * Send the ack to slave exec host. No special error handling done.
          * In a huge parallel job, it is not unusual for a slave host being
          * down, we don't want to see tons of error messages in the messages
          * file. The caller of this functions has to handle this situation.
          */
         ocs::gdi::ClientServerBase::gdi_send_message_pb(0, to_cstr(EXECD), 1, host,
                                                         ocs::gdi::ClientServerBase::TAG_ACK_REQUEST, &pb, &dummymid);
         ocs::tom::clear_buffer(&pb);
      }
   }
   DRETURN_VOID;
}


/**
 * @brief Report that a delete or modify request matched no job
 *
 * @param packet the client request
 * @param alpp receives the error message
 * @param was_modify whether the request was a modification, else a deletion
 * @param user_list_flag whether the request named users
 * @param user_list the users the request named (ST), may be an empty handle
 * @param jid_flag whether the request named a job id or job name
 * @param jobid the job id or name of the request
 * @param all_users_flag whether the request was for all users
 * @param all_jobs_flag whether the request was for all jobs
 * @param is_array whether the request named a task range
 * @param start first task id of the range
 * @param end last task id of the range
 * @param step step of the range
 */
static void
empty_job_list_filter(const ocs::gdi::Packet *packet, ocs::tom::ListPtr<ocs::tom::AN> *alpp, const int was_modify,
                      const int user_list_flag,
                      const ocs::tom::ConstList<ocs::tom::ST> user_list, const int jid_flag, const char *jobid,
                      const int all_users_flag, const int all_jobs_flag, const int is_array,
                      const uint32_t start, const uint32_t end, const uint32_t step) {
   DENTER(TOP_LAYER);

   if (all_users_flag) {
      ERROR(SFNMAX, MSG_SGETEXT_THEREARENOJOBS);
   } else if (user_list_flag) {
      dstring user_list_string = DSTRING_INIT;

      sge_dstring_sprintf(&user_list_string, "");

      if (!user_list.empty()) {
         bool first = true;
         int umax = 20;

         for (const auto user : user_list) {
            if (!first) {
               sge_dstring_append(&user_list_string, ",");
            } else {
               first = false;
            }
            if (umax == 0) {
               sge_dstring_append(&user_list_string, "...");
               break;
            }
            sge_dstring_append(&user_list_string, user.get<ST_name>());
            umax--;
         }
      }
      if (jid_flag) {
         if (is_array) {
            if (start == end) {
               ERROR(MSG_SGETEXT_DOESNOTEXISTTASK_SUS, jobid, start, sge_dstring_get_string(&user_list_string));
            } else {
               ERROR(MSG_SGETEXT_DOESNOTEXISTTASKRANGE_SUUUS, jobid, start, end, step,
                     sge_dstring_get_string(&user_list_string));
            }
         } else {
            ERROR(MSG_SGETEXT_DEL_JOB_SS, jobid, sge_dstring_get_string(&user_list_string));
         }
      } else {
         ERROR(MSG_SGETEXT_THEREARENOXFORUSERS_SS, SGE_OBJ_JOB, sge_dstring_get_string(&user_list_string));
      }

      sge_dstring_free(&user_list_string);

   } else if (all_jobs_flag) {
      ERROR(MSG_SGETEXT_THEREARENOXFORUSERS_SS, SGE_OBJ_JOB, packet->user);
   } else if (jid_flag) {
      /* should not be possible */
      if (is_array) {
         if (start == end) {
            ERROR(MSG_SGETEXT_DOESNOTEXISTTASK_SU, jobid, start);
         } else {
            ERROR(MSG_SGETEXT_DOESNOTEXISTTASKRANGE_SUUU, jobid, start, end, step);
         }
      } else {
         ERROR(MSG_SGETEXT_DOESNOTEXIST_SS, SGE_OBJ_JOB, jobid);
      }
   } else {
      /* Should not be possible */
      ERROR(SFNMAX, was_modify ? MSG_SGETEXT_NOJOBSMODIFIED : MSG_SGETEXT_NOJOBSDELETED);
   }

   answer_list_add(alpp, SGE_EVENT, STATUS_EEXIST, ANSWER_QUALITY_ERROR);
   DRETURN_VOID;
}

/**
 * @brief Build filter for the joblist
 *
 * Builds the condition the jobs of a request have to fulfil: one of the users and the job id or name.
 *
 * @param user_list user list (ST), an empty handle if no user is given
 * @param jobid a job id or a job name or a pattern, or nullptr
 *
 * @return the condition, an empty one if neither users nor a job are given
 *
 * @note MT-NOTE: job_list_filter() is MT safe
 */
static ocs::tom::Where<ocs::tom::JB>
job_list_filter(const ocs::tom::ConstList<ocs::tom::ST> user_list, const char *jobid) {
   DENTER(TOP_LAYER);

   ocs::tom::Where<ocs::tom::JB> job_filter;

   if (user_list) {
      DPRINTF("Add all users given in userlist to filter\n");
      for (const auto user : user_list) {
         const char *user_name = user.get<ST_name>();
         auto new_where = ocs::is_pattern(user_name) ? ocs::tom::field<JB_owner>().like(user_name)
                                                     : ocs::tom::field<JB_owner>() == user_name;
         job_filter |= std::move(new_where);
      }
   }

   if (jobid != nullptr) {
      DPRINTF("Add jid %s to filter\n", jobid);
      // strict (CS-3438): only a whole number is a job id, "12abc" is a name pattern and no longer job 12
      uint32_t job_number = 0;
      auto new_where = isdigit(static_cast<unsigned char>(jobid[0])) && ocs::uti::parse_number(jobid, job_number)
                       ? ocs::tom::field<JB_job_number>() == job_number
                       : ocs::tom::field<JB_job_name>().like(jobid);
      job_filter &= std::move(new_where);
   }

   DRETURN(job_filter);
}

/*
   qalter -uall               => all_users_flag = true
   qalter ... <jid> ...       => jid_flag = true
   qalter -u <username> ...   => user_list_flag = true
   qalter ... all             => all_jobs_flag = true

   1) all_users_flag && all_jobs_flag     => all jobs of all users (requires
                                             manager pevileges)
   2) all_users_flag && jid_flag          => not valid
   3) all_users_flag                      => all jobs of all users (requires
                                             manager pevileges)
   4) user_list_flag && all_jobs_flag     => all jobs of all users given in
                                             <user_list>
   5) user_list_flag && jid_flag          => not valid
   6) user_list_flag                      => all jobs of all users given in
                                             <user_list>
   7) all_jobs_flag                       => all jobs of current user
   8) jid_flag                            => <jid>
   9) all_users_flag && user_list_flag    => not valid
*/

static int
verify_job_list_filter(const ocs::gdi::Packet *packet, ocs::tom::ListPtr<ocs::tom::AN> *alpp, int all_users_flag,
                       int all_jobs_flag, int jid_flag, int user_list_flag) {
   DENTER(TOP_LAYER);

   /* Reject incorrect requests */
   if (!all_users_flag && !all_jobs_flag && !jid_flag && !user_list_flag) {
      ERROR(MSG_SGETEXT_SPECIFYUSERORID_S, SGE_OBJ_JOB);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   /* case 9 */

   if (all_users_flag && user_list_flag) {
      ERROR(SFNMAX, MSG_SGETEXT_SPECIFYONEORALLUSER);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   /* case 1,3: Only manager can modify all jobs of all users */
   if (all_users_flag && !jid_flag && !manop_is_manager(packet)) {
      ERROR(MSG_SGETEXT_MUST_BE_MGR_TO_SS, packet->user, "modify all jobs");
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   DRETURN(0);
}

/**
 * @brief Remove a job from the scheduler's job messages
 *
 * A message naming more jobs only loses the job id, a message naming only this job is removed.
 *
 * @param job_number the job
 */
static void
get_rid_of_schedd_job_messages(const uint32_t job_number) {
   DENTER(TOP_LAYER);

   const auto master_job_schedd_info_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB_SCHEDD_INFO>();

   if (master_job_schedd_info_list) {
      const auto sme = master_job_schedd_info_list.front();
      const auto mes_list = sme.get<SME_message_list>();

      /*
      ** remove all messages for job_number
      */
      auto next = mes_list.front();
      while (const auto mes = next) {
         next = mes.next();

         const auto job_number_list = mes.get<MES_job_number_list>();
         if (const auto job_ulng = job_number_list.find_first<ULNG_value>(job_number)) {
            /*
            ** more than one job in list for this message => remove job id
            ** else => remove whole message
            */
            if (job_number_list.size() > 1) {
               job_number_list.erase(job_ulng);
               DPRINTF("Removed jobid " sge_u32" from list of scheduler messages\n", job_number);
            } else {
               mes_list.erase(mes);
               DPRINTF("Removed message from list of scheduler messages " sge_u32 "\n", job_number);
            }
         }
      }
   }
   DRETURN_VOID;
}

/** @brief Mail the job owner that their task was aborted
 * @param job the job (`JB`)
 * @param ja_task the array task
 * @param ruser who caused the abort
 * @param rhost where they did it
 * @param err_str why it was aborted
 */
void job_ja_task_send_abort_mail(const ocs::tom::ConstElement<ocs::tom::JB> job,
                                 const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                                 const char *ruser,
                                 const char *rhost,
                                 const char *err_str) {
   DENTER(TOP_LAYER);
   dstring subject = DSTRING_INIT;
   dstring body = DSTRING_INIT;
   uint32_t job_id;
   uint32_t ja_task_id;
   const char *job_name = nullptr;
   int send_abort_mail = 0;

   ja_task_id = ja_task.get<JAT_task_number>();
   job_name = job.get<JB_job_name>();
   job_id = job.get<JB_job_number>();
   const auto users = job.get<JB_mail_list>();
   send_abort_mail = VALID(MAIL_AT_ABORT, job.get<JB_mail_options>())
                     && !(ja_task.get<JAT_state>() & JDELETED);

   if (send_abort_mail) {
      if (job_is_array(job)) {
         sge_dstring_sprintf(&subject, MSG_MAIL_TASKKILLEDSUBJ_UUS,
                             job_id, ja_task_id, job_name);
         sge_dstring_sprintf(&body, MSG_MAIL_TASKKILLEDBODY_UUSSS,
                             job_id, ja_task_id, job_name, ruser, rhost);
      } else {
         sge_dstring_sprintf(&subject, MSG_MAIL_JOBKILLEDSUBJ_US,
                             job_id, job_name);
         sge_dstring_sprintf(&body, MSG_MAIL_JOBKILLEDBODY_USSS,
                             job_id, job_name, ruser, rhost);
      }
      if (err_str != nullptr) {
         sge_dstring_append(&body, "\n");
         sge_dstring_append(&body, MSG_MAIL_BECAUSE);
         sge_dstring_append(&body, err_str);
      }
      mail_to_users(QMASTER, users, sge_dstring_get_string(&subject),
                sge_dstring_get_string(&body), "job abortion");
   }

   sge_dstring_free(&subject);
   sge_dstring_free(&body);
   DRETURN_VOID;
}

/** @brief Remove a job because it was deleted, forcing it if asked
 *
 * A job whose execution host is unreachable can only be removed with
 * @p force, which drops it from qmaster without waiting for the host to
 * confirm - so the job may still be running out there.
 *
 * @param j the job (`JB`)
 * @param t the array task
 * @param answer_list receives messages for the caller
 * @param ruser who deleted it
 * @param force whether to remove it without waiting for the execution host
 * @param monitor for monitoring qmaster threads
 * @param gdi_session the session the change belongs to
 */
void get_rid_of_job_due_to_qdel(ocs::tom::Element<ocs::tom::JB> j,
                                const ocs::tom::Element<ocs::tom::JAT> t,
                                ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *ruser,
                                const int force,
                                monitoring_t *monitor, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   uint32_t job_number = j.get<JB_job_number>();
   uint32_t task_number = t.get<JAT_task_number>();
   bool is_array = job_is_array(j);

   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
   const auto qep = cqueue_list_locate_qinstance(master_cqueue_list, t.get<JAT_master_queue>());
   if (!qep) {
      ERROR(MSG_JOB_UNABLE2FINDQOFJOB_S, t.get<JAT_master_queue>());
      answer_list_add(answer_list, SGE_EVENT, STATUS_EEXIST, ANSWER_QUALITY_ERROR);
   }
   if (sge_signal_queue(SGE_SIGKILL, qep, j, t, monitor)) {
      if (force) {
         /* 3: JOB_FINISH reports aborted */
         sge_commit_job(j, t, ocs::tom::Element<ocs::tom::JR>(), COMMIT_ST_FINISHED_FAILED_EE,
                        COMMIT_DEFAULT | COMMIT_NEVER_RAN, monitor, gdi_session);
         cancel_job_resend(job_number, task_number);
         j = nullptr;

         if (is_array) {
            ERROR(MSG_JOB_FORCEDDELTASK_SUU, ruser, job_number, task_number);
         } else {
            ERROR(MSG_JOB_FORCEDDELJOB_SU, ruser, job_number);
         }
         answer_list_add(answer_list, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      } else {
         ERROR(MSG_COM_NOSYNCEXECD_SU, ruser, job_number);
         answer_list_add(answer_list, SGE_EVENT, STATUS_EEXIST, ANSWER_QUALITY_ERROR);
      }
   } else {
      if (force) {
         uint64_t now = sge_get_gmt64();
         const char *qualified_hostname = component_get_qualified_hostname();
         auto dummy_jr = ocs::tom::ElementPtr<ocs::tom::JR>::create();

         if (is_array) {
            ERROR(MSG_JOB_FORCEDDELTASK_SUU, ruser, job_number, task_number);
         } else {
            ERROR(MSG_JOB_FORCEDDELJOB_SU, ruser, job_number);
         }

         job_report_init_from_job_with_usage(*dummy_jr, j, t, nullptr, now);
         ocs::ReportingFileWriter::create_acct_records(nullptr, *dummy_jr, j, t, false);
         ocs::ReportingFileWriter::create_job_logs(nullptr, now, JL_DELETED, MSG_SCHEDD, qualified_hostname,
                                                   ocs::tom::ConstElement<ocs::tom::JR>(), j, t,
                                                   ocs::tom::ConstElement<ocs::tom::PET>(), MSG_LOG_DELFORCED);
         sge_commit_job(j, t, ocs::tom::Element<ocs::tom::JR>(), COMMIT_ST_FINISHED_FAILED_EE,
                        COMMIT_DEFAULT | COMMIT_NEVER_RAN, monitor, gdi_session);
         cancel_job_resend(job_number, task_number);
         dummy_jr.reset();
         j = nullptr;
      } else {
         /*
          * the job gets registered for deletion:
          * 0. send signal to execd
          * 1. JB_pending_signal = SGE_SIGKILL
          * 2. ACK from execd resets JB_pending_signal to 0
          *    Here we need a state for the job displaying its
          *    pending deletion
          * 3. execd signals shepherd and reaps job after job exit
          * 4. execd informs master of job exits and job is
          *    deleted from master lists
          */

         if (is_array) {
            INFO(MSG_JOB_REGDELTASK_SUU, ruser, job_number, task_number);
         } else {
            INFO(MSG_JOB_REGDELX_SSU, ruser, SGE_OBJ_JOB, job_number);
         }
      }
      answer_list_add(answer_list, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }
   job_mark_job_as_deleted(j, t);
   DRETURN_VOID;
}

/** @brief Mark a job as being deleted, so nothing else acts on it meanwhile
 *
 * Deleting a running job is not instantaneous - the execution host has to be
 * told and has to answer - and until it is done the job must not be scheduled,
 * modified or deleted again.
 *
 * @param j the job (`JB`)
 * @param t the array task
 */
void job_mark_job_as_deleted(const ocs::tom::Element<ocs::tom::JB> j, const ocs::tom::Element<ocs::tom::JAT> t) {
   DENTER(TOP_LAYER);

   if (j && t) {

      uint32_t state = t.get<JAT_state>();
      SETBIT(JDELETED, state);
      t.set<JAT_state>(state);
      t.set<JAT_stop_initiate_time>(sge_get_gmt64());

      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      sge_event_spool(&answer_list, 0, sgeE_JATASK_MOD, j.get<JB_job_number>(),
                      t.get<JAT_task_number>(), nullptr, nullptr, nullptr,
                      j, t, nullptr, true, true, 0);
      answer_list_output(&answer_list);
   }

   DRETURN_VOID;
}


/**
 * @brief Stores who deleted a job array task as "user@host" in its JAT_joker list.
 *
 * Called when a job is deleted by qdel or by qmaster master-limit enforcement
 * so that the originator can later be added to the accounting record.
 *
 * @param ja_task the array task being deleted (`JAT`)
 * @param user the user who triggered the deletion
 * @param host the host the deletion was requested from
 */
void
job_set_deleted_by(const ocs::tom::Element<ocs::tom::JAT> ja_task, const char *user, const char *host) {
   DENTER(TOP_LAYER);

   if (ja_task && user != nullptr && host != nullptr) {
      DSTRING_STATIC(buffer, MAX_STRING_SIZE);

      sge_dstring_sprintf(&buffer, "%s@%s", user, host);
      ja_task_set_deleted_by(ja_task, sge_dstring_get_string(&buffer));
   }

   DRETURN_VOID;
}

/*-------------------------------------------------------------------------*/
/* ocs::gdi::Client::sge_gdi_modify_job                                                    */
/*    called in sge_c_gdi_mod                                              */
/*-------------------------------------------------------------------------*/

/*
   this is our strategy:

   do common checks and search old job
   make a copy of the old job (this will be the new job)
   modify new job using reduced job as instruction
      on error: dispose new job
   store new job to disc
      on error: dispose new job
   create events
   replace old job by new job
*/

/** @brief actions to be done after successful saving to disk of a modified job
 *
 * A modification collects these as it goes and they are carried out once the
 * job has actually been spooled, so that nothing is announced to the event
 * clients that a crash could then undo.
 */
enum {
   MOD_EVENT = 1,            ///< Send a job modification event
   PRIO_EVENT = 2,           ///< Send a priority change event
   RECHAIN_JID_HOLD = 4,     ///< Re-link the job dependency holds
   RECHAIN_JA_AD_HOLD = 8,   ///< Re-link the array dependency holds
   VERIFY_EVENT = 16,        ///< Re-run the queue verification
   REDEBIT_JOB = 32          ///< Re-debit the job's resource usage
};

/** @brief Apply a `qalter` request to a job
 * @param packet the client request
 * @param task the GDI task being answered
 * @param jep the job as the client wants it to become
 * @param alpp receives messages for the caller
 * @param sub_command what kind of modification this is
 * @return STATUS_OK on success, an error status otherwise
 */
int
sge_gdi_mod_job(const ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::Element<ocs::tom::JB> jep,
                ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::gdi::SubCommand sub_command) {
   DENTER(TOP_LAYER);

   int user_list_flag;
   int njobs = 0, ret, jid_flag;
   int all_jobs_flag;
   int all_users_flag;
   bool job_name_flag = false;
   std::string job_mod_name;
   const char *job_name = nullptr;
   const auto job_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();

   if (!jep) {
      CRITICAL(MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   /* sub-commands */
   all_jobs_flag = ((sub_command & ocs::gdi::SubCommand::ALL_JOBS) == ocs::gdi::SubCommand::ALL_JOBS);
   all_users_flag = ((sub_command & ocs::gdi::SubCommand::ALL_USERS) == ocs::gdi::SubCommand::ALL_USERS);

   /* Did we get a user list? */
   const bool has_user_list = jep.has<JB_user_list>();
   if (has_user_list && !jep.get<JB_user_list>().empty()) {
      user_list_flag = 1;
   } else {
      user_list_flag = 0;
   }

   const bool has_job_name = jep.has<JB_job_name>();
   if (has_job_name) {
      job_name = jep.get<JB_job_name>();
   }

   /* Did we get a job - with a jobid? */
   const bool has_job_number = jep.has<JB_job_number>();
   if ((has_job_number && jep.get<JB_job_number>() > 0) ||
       ((job_name != nullptr) && (job_name_flag = (job_name[0] == JOB_NAME_DEL) ? true : false))) {
      jid_flag = 1;
   } else {
      jid_flag = 0;
   }

   if ((ret = verify_job_list_filter(packet, alpp, all_users_flag, all_jobs_flag,
                                     jid_flag, user_list_flag))) {
      DRETURN(ret);
   }

   if (jsv_is_modify_rejected(alpp, jep)) {
      // CS-3316: ret is still STATUS_OK from verify_job_list_filter(), the rejection must not report success
      DRETURN(STATUS_DENIED);
   }

   ocs::tom::Where<ocs::tom::JB> job_where;
   {
      const char *job_id_str = nullptr;
      char job_id[40];
      if (!job_name_flag) {
         // as lGetPosUlong() aborted for a missing field, get() throws for it
         snprintf(job_id, sizeof(job_id), sge_u32, jep.get<JB_job_number>());
         job_id_str = job_id;
      } else {
         /* format: <delimiter>old_name<delimiter>new_name */
         char *del_pos = nullptr;
         job_id_str = jep.get<JB_job_name>();
         job_id_str++;
         del_pos = strchr((char *) job_id_str, JOB_NAME_DEL);
         *del_pos = '\0';
         del_pos++;

         job_mod_name = job_id_str;
         job_id_str = job_mod_name.c_str();

         if (strlen(del_pos) > 0) {
            jep.set<JB_job_name>(del_pos);
         } else {
            jep.set<JB_job_name>(nullptr);
         }
      }

      job_where = job_list_filter(user_list_flag ? jep.get<JB_user_list>() : ocs::tom::List<ocs::tom::ST>(),
                                  jid_flag ? job_id_str : nullptr);
   }

   auto nxt = job_list.front();
   while (const auto jobep = nxt) {
      uint32_t jobid = 0;
      ocs::tom::ListPtr<ocs::tom::AN> tmp_alp;
      int trigger = 0;
      nxt = jobep.next();

      if (job_where && !jobep.matches(job_where)) {
         continue;
      }

      /* Ignore modify requests if all job tasks are already JFINISHED and
       * no task id remains in not-yet-ran task id lists. Under CS-1908
       * retention this branch is reachable for as long as the retention
       * window holds the finished JB (previously the JFINISHED window was
       * microseconds and the skip was defensive), so emit an INFO answer
       * so the user knows why nothing was modified. */
      if (job_get_not_enrolled_ja_tasks(jobep) == 0) {
         bool all_finished = true;
         for (const auto ja_task : jobep.get<JB_ja_tasks>()) {
            if (ja_task.get<JAT_status>() != JFINISHED) {
               all_finished = false;
               break;
            }
         }
         if (all_finished) {
            INFO(MSG_JOB_ALREADYFINISHED_NOMOD_U, jobep.get<JB_job_number>());
            answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
            continue;
         }
      }

      njobs++;
      jobid = jobep.get<JB_job_number>();

      /* general check whether ruser is allowed to modify this job */
      if (strcmp(packet->user, jobep.get<JB_owner>())
          && !manop_is_operator(packet)
          && !manop_is_manager(packet)) {
         ERROR(MSG_SGETEXT_MUST_BE_JOB_OWN_TO_SUS, packet->user, jobid, MSG_JOB_CHANGEATTR);
         answer_list_add(alpp, SGE_EVENT, STATUS_ENOTOWNER, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_ENOTOWNER);
      }

      /* operate on a copy of the job */
      auto new_job_ptr = jobep.clone();
      const auto new_job = new_job_ptr.get();
      int lret = mod_job_attributes(packet, new_job, jep, &tmp_alp, &trigger);
      if (lret != STATUS_OK) {
         if (*alpp == nullptr) {
            *alpp = ocs::tom::ListPtr<ocs::tom::AN>::create("answer");
         }
         (*alpp)->splice(std::move(tmp_alp));
         DRETURN(lret);
      }

      if (!(trigger & VERIFY_EVENT)) {
         // @todo CS-1156: Why not also for PRIO_EVENT, RECHAIN_JID_HOLD and RECHAIN_JA_AD_HOLD
         if (trigger & MOD_EVENT) {
            new_job.set<JB_version>(new_job.get<JB_version>() + 1);
         }

         // open a spooling transaction. A event transaction is open automatically within worker threads
         // The messages of the spooling layer go to the messages file only, the client gets a
         // message saying that the modification could not be written.
         ocs::tom::ListPtr<ocs::tom::AN> answer_list;
         if (!spool_transaction(&answer_list, spool_get_default_context(), STC_begin)) {
            answer_list_output(&answer_list);
            ERROR(MSG_JOB_NOALTERNOWRITE_U, jobid);
            answer_list_add(alpp, SGE_EVENT, STATUS_EDISK, ANSWER_QUALITY_ERROR);
            tmp_alp.reset();
            DRETURN(STATUS_EDISK);
         }

         // if the job changed then check if also the category changed. The category string is built before the
         // job is written, because building it sorts the queue and resource request lists of the job
         bool category_changed = false;
         if ((trigger & (PRIO_EVENT | MOD_EVENT)) > 0) {
            dstring category_str = DSTRING_INIT;
            ocs::Category::build_string(&category_str, new_job, ocs::DataStore::master_list<SGE_TYPE_USERSET>(),
                                        ocs::DataStore::master_list<SGE_TYPE_PROJECT>(),
                                        ocs::DataStore::master_list<SGE_TYPE_RQS>());
            const char *cat_str = sge_dstring_get_string(&category_str);

            // CS-3149: a job whose category does not exist is not detached but only attached anew, instead of
            // reading the string of an empty handle
            const auto old_category =
               ocs::DataStore::master_list<SGE_TYPE_CATEGORY>().find_first<CT_id>(new_job.get<JB_category_id>());
            category_changed = !old_category || sge_strnullcmp(old_category.get<CT_str>(), cat_str) != 0;
            sge_dstring_free(&category_str);
         }

         /* all job modifications to be saved on disk must be made in new_job */
         dstring buffer = DSTRING_INIT;
         bool dbret = spool_write_object(&answer_list, spool_get_default_context(), new_job,
                                         job_get_key(jobid, 0, nullptr, &buffer), SGE_TYPE_JOB);
         answer_list_output(&answer_list);
         if (!dbret) {
            // roll back the spooling transaction
            spool_transaction(&answer_list, spool_get_default_context(), STC_rollback);
            answer_list_output(&answer_list);

            ERROR(MSG_JOB_NOALTERNOWRITE_U, jobid);
            answer_list_add(alpp, SGE_EVENT, STATUS_EDISK, ANSWER_QUALITY_ERROR);
            sge_dstring_free(&buffer);
            tmp_alp.reset();
            DRETURN(STATUS_EDISK);
         }
         sge_dstring_free(&buffer);

         // CS-3363: the resources move to the changed request only once it is written, so that a rejected
         // modification leaves the debits of the running tasks untouched; a verification (-w v) changes nothing
         if (trigger & REDEBIT_JOB) {
            INFO("re-debiting job " sge_u32 " after modifying resource requests with -when now", jobid);
            job_redebit(jobep, new_job, &tmp_alp, packet->gdi_session);
         }

         // CS-3216: the category list is shared, so the job moves to its new category only once the modification
         // is written; a failed write must leave the list untouched (the category id is not spooled)
         if (category_changed) {
            ocs::CategoryQmaster::detach_job_if_categorized(new_job, true, packet->gdi_session);
            ocs::CategoryQmaster::attach_job(new_job, ocs::DataStore::master_list<SGE_TYPE_USERSET>(),
                                             ocs::DataStore::master_list<SGE_TYPE_PROJECT>(),
                                             ocs::DataStore::master_list<SGE_TYPE_RQS>(), true, packet->gdi_session);
            trigger |= MOD_EVENT;
         }

         /* all elems in tmp_alp need to be appended to alpp */
         if (!*alpp) {
            *alpp = ocs::tom::ListPtr<ocs::tom::AN>::create("answer");
         }
         (*alpp)->splice(std::move(tmp_alp));

         if (trigger & MOD_EVENT) {
            sge_add_job_event(sgeE_JOB_MOD, new_job, ocs::tom::Element<ocs::tom::JAT>(), packet->gdi_session);
            for (const auto jatep : new_job.get<JB_ja_tasks>()) {
               sge_add_jatask_event(sgeE_JATASK_MOD, new_job, jatep, packet->gdi_session);
            }
         }
         if (trigger & PRIO_EVENT) {
            sge_add_job_event(sgeE_JOB_MOD, new_job, ocs::tom::Element<ocs::tom::JAT>(), packet->gdi_session);
         }

         /* remove all existing trigger links -
            this has to be done using the old
            jid_predecessor_list */

         if (trigger & RECHAIN_JID_HOLD) {
            job_suc_pre_remove(jobep, true, packet->gdi_session);
         }

         if (trigger & RECHAIN_JA_AD_HOLD) {
            job_suc_pre_ad_remove(jobep, true, packet->gdi_session);
         }

         /* write data back into job list  */
         {
            const auto prev = jobep.prev();

            job_list.erase(jobep);
            // the old lInsertElem(list, nullptr, ...) put the job first when it had no predecessor
            if (prev) {
               job_list.insert_after(prev, std::move(new_job_ptr));
            } else {
               job_list.push_front(std::move(new_job_ptr));
            }
         }
         /* no need to spool these mods */
         if (trigger & RECHAIN_JID_HOLD) {
            job_suc_pre(new_job, true, packet->gdi_session);
         }
         if (trigger & RECHAIN_JA_AD_HOLD) {
            job_suc_pre_ad(new_job, true, packet->gdi_session);
         }

         // close the spooling transaction
         bool committed = spool_transaction(&answer_list, spool_get_default_context(), STC_commit);
         answer_list_output(&answer_list);
         if (!committed) {
            ERROR(SFNMAX, MSG_PERSISTENCE_CLOSINGTRANSACTION_FAILED);
         }

         INFO(MSG_SGETEXT_MODIFIEDINLIST_SSUS, packet->user, packet->host, jobid, MSG_JOB_JOB);
      }
   }
   if (!njobs) {
      const char *job_id_str = nullptr;
      char job_id[40];
      if (!job_name_flag) {
         snprintf(job_id, sizeof(job_id), sge_u32, jep.get<JB_job_number>());
         job_id_str = job_id;
      } else {
         job_id_str = job_mod_name.c_str();
      }

      empty_job_list_filter(packet, alpp, 1, user_list_flag,
                            user_list_flag ? jep.get<JB_user_list>() : ocs::tom::List<ocs::tom::ST>(),
                            jid_flag, jid_flag ? job_id_str : "0",
                            all_users_flag, all_jobs_flag, 0, 0, 0, 0);
      DRETURN(STATUS_EEXIST);
   }

   DRETURN(STATUS_OK);
}


/** @brief Announce a change to a whole job to the event clients
 * @param type which event
 * @param jep the job (`JB`)
 * @param jatask the array task, or an empty handle
 * @param gdi_request the request the change belongs to
 */
void sge_add_job_event(const ev_event type, const ocs::tom::Element<ocs::tom::JB> jep,
                       const ocs::tom::ConstElement<ocs::tom::JAT> jatask, const uint64_t gdi_request) {
   DENTER(TOP_LAYER);
   sge_add_event(0, type, jep.get<JB_job_number>(),
                 jatask ? jatask.get<JAT_task_number>() : 0,
                 nullptr, nullptr, jep.get<JB_session>(), jep, gdi_request);
   DRETURN_VOID;
}

/**
 * @brief sge_add_job_event() for a job handle and no array task
 *
 * Keeps a call with a job handle and nullptr unambiguous next to the untyped overload.
 *
 * @param type which event
 * @param jep the job (`JB`)
 * @param gdi_request the request the change belongs to
 */
void sge_add_job_event(const ev_event type, const ocs::tom::Element<ocs::tom::JB> jep, std::nullptr_t,
                       const uint64_t gdi_request) {
   DENTER(TOP_LAYER);
   sge_add_job_event(type, jep, ocs::tom::ConstElement<ocs::tom::JAT>(), gdi_request);
   DRETURN_VOID;
}


/** @brief Announce a change to one array task to the event clients
 * @param type which event
 * @param jep the job (`JB`)
 * @param jatask the array task
 * @param gdi_request the request the change belongs to
 */
void sge_add_jatask_event(const ev_event type, const ocs::tom::ConstElement<ocs::tom::JB> jep,
                          const ocs::tom::Element<ocs::tom::JAT> jatask, const uint64_t gdi_request) {
   DENTER(TOP_LAYER);
   sge_add_event(0, type, jep.get<JB_job_number>(),
                 jatask.get<JAT_task_number>(),
                 nullptr, nullptr, jep.get<JB_session>(), jatask, gdi_request);
   DRETURN_VOID;
}

/**
 * @brief Build up the hold links of a job's dependencies
 *
 * Adds the job to the successor list of each predecessor that has not exited yet, and removes
 * predecessors that exited or do not exist from the job's predecessor list.
 *
 * The successor lists are not spooled, they are rebuilt at qmaster startup. The event clients
 * get them with the job: for each predecessor whose successor list changed, a sgeE_JOB_MOD event
 * is sent when send_events is true (CS-3293). The event of the dependent job itself is sent by
 * the caller.
 *
 * @tparam PRE the predecessor list field, JB_jid_predecessor_list or JB_ja_ad_predecessor_list
 * @tparam SUC the successor list field of the predecessor, JB_jid_successor_list or JB_ja_ad_successor_list
 * @param jep         the dependent job
 * @param send_events true to send a sgeE_JOB_MOD event for each changed predecessor
 * @param gdi_session the GDI session of the request that made the change
 *
 * @note MT-NOTE: job_suc_pre_doit() is MT safe if the caller holds the global lock
 */
template <auto PRE, auto SUC>
static void job_suc_pre_doit(const ocs::tom::Element<ocs::tom::JB> jep, const bool send_events,
                             const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   const auto master_job_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();

   /*
    * here we check whether every job
    * in the predecessor list has exited
    */
   auto prep = jep.get<PRE>().front();
   while (prep) {
      uint32_t pre_ident = prep.template get<JRE_job_number>();

      const auto parent_jep = master_job_list.find_first<JB_job_number>(pre_ident);
      if (parent_jep) {
         bool Exited = true;

         if (parent_jep.get<JB_ja_n_h_ids>() ||
             parent_jep.get<JB_ja_u_h_ids>() ||
             parent_jep.get<JB_ja_o_h_ids>() ||
             parent_jep.get<JB_ja_a_h_ids>() ||
             parent_jep.get<JB_ja_s_h_ids>()) {
            Exited = false;
         }
         if (Exited) {
            for (const auto ja_task : parent_jep.get<JB_ja_tasks>()) {
               if (ja_task.get<JAT_status>() != JFINISHED) {
                  Exited = false;
                  break;
               }
               for (const auto task : ja_task.get<JAT_task_list>()) {
                  /* skip the pseudo pe task used for summing up the usage
                   * of already finished tasks
                   */
                  if (strcmp(task.get<PET_id>(), PE_TASK_PAST_USAGE_CONTAINER) != 0) {
                     if (task.get<PET_status>() != JFINISHED) {
                        /* at least one running pe task exists */
                        Exited = false;
                        break;
                     }
                  }
               }
               if (!Exited) {
                  break;
               }
            }
         }
         if (!Exited) {
            DPRINTF("adding jid " sge_u32" into successor list of job " sge_u32"\n",
                    jep.get<JB_job_number>(), pre_ident);

            /* add jid to successor_list of parent job */
            parent_jep.emplace_back_in<SUC, JRE_job_number>(jep.get<JB_job_number>());
            if (send_events) {
               sge_add_job_event(sgeE_JOB_MOD, parent_jep, nullptr, gdi_session);
            }

            prep = prep.next();
         } else {
            DPRINTF("job " sge_u32 " from predecessor list already exited - ignoring it\n", pre_ident);

            prep = prep.next();
            jep.erase_in<PRE, JRE_job_number>(pre_ident);
         }
      } else {
         DPRINTF("predecessor job " sge_u32 " does not exist\n", pre_ident);
         prep = prep.next();
         jep.erase_in<PRE, JRE_job_number>(pre_ident);
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Build the -hold_jid links of a job
 *
 * Adds the job to the successor list of each of its -hold_jid predecessors, see
 * job_suc_pre_doit().
 *
 * @param jep         the dependent job
 * @param send_events true to send a sgeE_JOB_MOD event for each changed predecessor, false
 *                    while the qmaster reads in the jobs at startup
 * @param gdi_session the GDI session of the request that made the change
 *
 * @note MT-NOTE: job_suc_pre() is MT safe if the caller holds the global lock
 *
 * @see `job_suc_pre_doit()`, #job_suc_pre_ad
 */
void job_suc_pre(const ocs::tom::Element<ocs::tom::JB> jep, const bool send_events,
                 const uint64_t gdi_session) {
   DENTER(TOP_LAYER);
   job_suc_pre_doit<JB_jid_predecessor_list, JB_jid_successor_list>(jep, send_events, gdi_session);
   DRETURN_VOID;
}


/**
 * @brief Build the -hold_jid_ad links of a job
 *
 * Adds the job to the array successor list of each of its -hold_jid_ad predecessors, see
 * job_suc_pre_doit().
 *
 * @param jep         the dependent job
 * @param send_events true to send a sgeE_JOB_MOD event for each changed predecessor, false
 *                    while the qmaster reads in the jobs at startup
 * @param gdi_session the GDI session of the request that made the change
 *
 * @note MT-NOTE: job_suc_pre_ad() is MT safe if the caller holds the global lock
 *
 * @see `job_suc_pre_doit()`, #job_suc_pre
 */
void job_suc_pre_ad(const ocs::tom::Element<ocs::tom::JB> jep, const bool send_events,
                    const uint64_t gdi_session) {
   DENTER(TOP_LAYER);
   job_suc_pre_doit<JB_ja_ad_predecessor_list, JB_ja_ad_successor_list>(jep, send_events,
                                                                        gdi_session);
   DRETURN_VOID;
}

/**
 * @brief Remove a job from the successor lists of its predecessors
 *
 * Undoes job_suc_pre_doit(): the job is removed once from the successor list of every job in
 * its predecessor list, so a predecessor listed twice loses both entries. Without this a
 * predecessor keeps one entry for every dependent job that was deleted or ended while it was
 * still in the qmaster (CS-3276).
 *
 * The links are not spooled. For each predecessor whose successor list changed, a sgeE_JOB_MOD
 * event is sent when send_events is true, so that the event clients see the change (CS-3293).
 *
 * @tparam PRE the predecessor list field, JB_jid_predecessor_list or JB_ja_ad_predecessor_list
 * @tparam SUC the successor list field of the predecessor, JB_jid_successor_list or
 *             JB_ja_ad_successor_list
 * @param jep         the dependent job
 * @param send_events true to send a sgeE_JOB_MOD event for each changed predecessor
 * @param gdi_session the GDI session of the request that made the change
 *
 * @note MT-NOTE: job_suc_pre_remove_doit() is MT safe if the caller holds the global lock
 */
template <auto PRE, auto SUC>
static void job_suc_pre_remove_doit(const ocs::tom::ConstElement<ocs::tom::JB> jep,
                                    const bool send_events, const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   const uint32_t jobid = jep.get<JB_job_number>();
   const auto master_job_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();

   for (const auto pre : jep.get<PRE>()) {
      const uint32_t pre_ident = pre.template get<JRE_job_number>();
      const auto pre_jep = master_job_list.find_first<JB_job_number>(pre_ident);
      if (pre_jep && pre_jep.find_first_in<SUC, JRE_job_number>(jobid)) {
         DPRINTF("removing job " sge_u32 " from the successor list of job " sge_u32 "\n", jobid,
                 pre_ident);
         pre_jep.erase_in<SUC, JRE_job_number>(jobid);
         if (send_events) {
            sge_add_job_event(sgeE_JOB_MOD, pre_jep, nullptr, gdi_session);
         }
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Remove a job from the successor lists of its -hold_jid predecessors
 *
 * Counterpart of job_suc_pre(), called when the job is finished and before its -hold_jid links
 * are rebuilt.
 *
 * @param jep         the dependent job
 * @param send_events true to send a sgeE_JOB_MOD event for each changed predecessor, false
 *                    while the qmaster reads in the jobs at startup
 * @param gdi_session the GDI session of the request that made the change
 *
 * @note MT-NOTE: job_suc_pre_remove() is MT safe if the caller holds the global lock
 */
void job_suc_pre_remove(const ocs::tom::ConstElement<ocs::tom::JB> jep, const bool send_events,
        const uint64_t gdi_session) {
   DENTER(TOP_LAYER);
   job_suc_pre_remove_doit<JB_jid_predecessor_list, JB_jid_successor_list>(jep, send_events,
                                                                           gdi_session);
   DRETURN_VOID;
}

/**
 * @brief Remove a job from the successor lists of its -hold_jid_ad predecessors
 *
 * Counterpart of job_suc_pre_ad(), called when the job is finished and before its -hold_jid_ad
 * links are rebuilt.
 *
 * @param jep         the dependent job
 * @param send_events true to send a sgeE_JOB_MOD event for each changed predecessor, false
 *                    while the qmaster reads in the jobs at startup
 * @param gdi_session the GDI session of the request that made the change
 *
 * @note MT-NOTE: job_suc_pre_ad_remove() is MT safe if the caller holds the global lock
 */
void job_suc_pre_ad_remove(const ocs::tom::ConstElement<ocs::tom::JB> jep, const bool send_events,
        const uint64_t gdi_session) {
   DENTER(TOP_LAYER);
   job_suc_pre_remove_doit<JB_ja_ad_predecessor_list, JB_ja_ad_successor_list>(jep, send_events,
                                                                               gdi_session);
   DRETURN_VOID;
}


/**
 * @brief Handle all per task attributes which are changeable from outside using gdi requests
 *
 * @param packet the client request
 * @param job the job
 * @param new_ja_task new task structure DST; the task template for not enrolled tasks (not dispatched)
 * @param tep reduced task element SRC; a hold the user may not change is taken out of it
 * @param alpp receives messages for the caller
 * @param trigger receives the actions to be done after spooling the job
 * @param is_array whether the job is an array job
 * @param is_task_enrolled whether the task is enrolled
 * @return 0 on success, an error status otherwise
 */
static int
mod_task_attributes(const ocs::gdi::Packet *packet, const ocs::tom::Element<ocs::tom::JB> job,
                    ocs::tom::Element<ocs::tom::JAT> new_ja_task, const ocs::tom::Element<ocs::tom::JAT> tep,
                    ocs::tom::ListPtr<ocs::tom::AN> *alpp, int *trigger, const int is_array,
                    const int is_task_enrolled) {
   DENTER(TOP_LAYER);

   uint32_t jobid = job.get<JB_job_number>();
   uint32_t jataskid = new_ja_task.get<JAT_task_number>();

   if (is_task_enrolled) {

      /* --- JAT_fshare */
      if (tep.has<JAT_fshare>()) {
         uint32_t uval;

         /* need to be operator */
         if (!manop_is_operator(packet)) {
            ERROR(MSG_SGETEXT_MUST_BE_OPR_TO_SS, packet->user, MSG_JOB_CHANGESHAREFUNC);
            answer_list_add(alpp, SGE_EVENT, STATUS_ENOOPR, ANSWER_QUALITY_ERROR);
            DRETURN(STATUS_ENOOPR);
         }
         uval = tep.get<JAT_fshare>();
         if (uval != new_ja_task.get<JAT_fshare>()) {
            new_ja_task.set<JAT_fshare>(uval);
            DPRINTF("JAT_fshare = " sge_u32 "\n", uval);
            *trigger |= MOD_EVENT;
         }

         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_SETSHAREFUNC_SSUUU,
                  packet->user, packet->host, jobid, jataskid, uval);
         answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      }

   }

   /* --- JAT_hold */
   if (tep.has<JAT_hold>()) {
      uint32_t op_code_and_hold = tep.get<JAT_hold>();
      uint32_t op_code = op_code_and_hold & ~MINUS_H_TGT_ALL;
      uint32_t target = op_code_and_hold & MINUS_H_TGT_ALL;
      int is_sub_op_code = (op_code == MINUS_H_CMD_SUB);
      uint32_t old_hold = job_get_hold_state(job, jataskid);
      uint32_t new_hold;

      if (!is_task_enrolled) {
         new_ja_task = job_get_ja_task_template_pending(job, jataskid);
      }

      switch (op_code) {
         case MINUS_H_CMD_SUB:
            new_hold = old_hold & ~target;
            break;
         case MINUS_H_CMD_ADD:
            new_hold = old_hold | target;
            break;
         case MINUS_H_CMD_SET:
            new_hold = target;
            break;
         default:
            new_hold = old_hold;
            break;
      }

      if (new_hold != old_hold) {
         if ((target & MINUS_H_TGT_SYSTEM) == MINUS_H_TGT_SYSTEM) {
            if (!manop_is_manager(packet)) {
               uint32_t new_mask = op_code_and_hold & ~MINUS_H_TGT_SYSTEM;
               tep.set<JAT_hold>(new_mask);
               ERROR(MSG_SGETEXT_MUST_BE_MGR_TO_SS, packet->user,
                     is_sub_op_code ? MSG_JOB_RMHOLDMNG : MSG_JOB_SETHOLDMNG);
               answer_list_add(alpp, SGE_EVENT, STATUS_ENOOPR, ANSWER_QUALITY_ERROR);
               DRETURN(STATUS_ENOOPR);
            }
         }

         if ((target & MINUS_H_TGT_OPERATOR) == MINUS_H_TGT_OPERATOR) {
            if (!manop_is_operator(packet)) {
               uint32_t new_mask = op_code_and_hold & ~MINUS_H_TGT_OPERATOR;
               tep.set<JAT_hold>(new_mask);

               ERROR(MSG_SGETEXT_MUST_BE_OPR_TO_SS, packet->user,
                     is_sub_op_code ? MSG_JOB_RMHOLDOP : MSG_JOB_SETHOLDOP);
               answer_list_add(alpp, SGE_EVENT, STATUS_ENOOPR, ANSWER_QUALITY_ERROR);
               DRETURN(STATUS_ENOOPR);
            }
         }


         if ((target & MINUS_H_TGT_USER) == MINUS_H_TGT_USER) {
            if (strcmp(packet->user, job.get<JB_owner>()) &&
                !manop_is_operator(packet)) {
               uint32_t new_mask = op_code_and_hold & ~MINUS_H_TGT_USER;
               tep.set<JAT_hold>(new_mask);
               ERROR(MSG_SGETEXT_MUST_BE_JOB_OWN_TO_SUS, packet->user, jobid,
                     is_sub_op_code ? MSG_JOB_RMHOLDUSER : MSG_JOB_SETHOLDUSER);
               answer_list_add(alpp, SGE_EVENT, STATUS_ENOOPR, ANSWER_QUALITY_ERROR);
               DRETURN(STATUS_ENOOPR);
            }
         }
      }

      job_set_hold_state(job, nullptr, jataskid, new_hold);
      *trigger |= MOD_EVENT;

      if (new_hold != old_hold) {
         if (is_array) {
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JATASK_SUU, MSG_JOB_HOLD, jobid, jataskid);
         } else {
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_HOLD, jobid);
         }
         answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      }
   }

   DRETURN(0);
}

/**
 * @brief Validates changes to consumable resource requests for running jobs
 *
 * This function checks whether modifications to consumable resource requests are valid
 * when altering a job. For running jobs, it enforces restrictions on consumable changes:
 * - New consumable requests cannot be added
 * - Existing consumable request amounts cannot be increased
 * - With -when now, consumables can be removed or their amounts decreased
 * - Without -when now (default: -when on_reschedule), consumable amounts must remain unchanged
 *
 * @param[out] alpp Pointer to answer list for error messages
 * @param[in] new_lp New hard resource list (CE) with requested changes
 * @param[in] old_lp Old hard resource list (CE) from the existing job
 * @param[in] when_now True if -when now was specified, false for -when on_reschedule
 * @param[out] resources_decreased Set to true if any consumable resource amounts are decreased
 *
 * @return true if invalid changes are detected (job modification should be rejected),
 *         false if changes are valid
 */
static bool
has_invalid_consumable_changes(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::ConstList<ocs::tom::CE> new_lp,
                               const ocs::tom::ConstList<ocs::tom::CE> old_lp, const bool when_now,
                               bool &resources_decreased) {
   DENTER(TOP_LAYER);

   /* Check if requests of the original job are missing in the new job.
    * In case of when_now, this is OK, e.g., we do no longer need a certain license.
    * Otherwise, we reject the change.
    */
   for (const auto old_entry : old_lp) {
      // ignore non-consumables
      if (old_entry.get<CE_consumable>() == CONSUMABLE_NO) {
         continue;
      }

      const char *name = old_entry.get<CE_name>();
      // search it in the new hard resource list
      if (!new_lp.find_first<CE_name>(name)) {
         if (when_now) {
            // the request has been removed, this is OK
            resources_decreased = true;
         } else {
            ERROR(MSG_JOB_MOD_MISSINGRUNNINGJOBCONSUMABLE_S, name);
            answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            DRETURN(true);
         }
      }
   }

   /* Ensure all new resource requests implying consumable debitation
    * were also contained in the old resource request list.
    * We do not allow new consumable requests.
    * For requests which are contained in both old and new job we verify the requested amount:
    * In case of when_now, we allow decreasing of the amount.
    * Otherwise, the requests have to be identical.
    */
   for (const auto new_entry : new_lp) {
      // ignore non-consumables
      if (new_entry.get<CE_consumable>() == CONSUMABLE_NO) {
         continue;
      }
      const char *name = new_entry.get<CE_name>();

      // search it in the old hard resource list
      const auto old_entry = old_lp.find_first<CE_name>(name);
      if (!old_entry) {
         ERROR(MSG_JOB_MOD_ADDEDRUNNINGJOBCONSUMABLE_S, name);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(true);
      }

      // compare the request in old_entry with new_entry
      DPRINTF("request: \"%s\" old: %f new: %f\n", name,
              old_entry.get<CE_doubleval>(),
              new_entry.get<CE_doubleval>());

      double old_value = old_entry.get<CE_doubleval>();
      double new_value = new_entry.get<CE_doubleval>();
      if (when_now) {
         if (new_value > old_value) {
            ERROR(MSG_JOB_MOD_ONLYDECRUNNINGJOBCONSUMABLE_S, name);
            answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            DRETURN(true);
         } else if (new_value < old_value) {
            // allow decreasing of the amount
            resources_decreased = true;
         }
      } else {
         if (old_value != new_value) {
            ERROR(MSG_JOB_MOD_CHANGEDRUNNINGJOBCONSUMABLE_S, name);
            answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            DRETURN(true);
          }
      }
   }

   DRETURN(false);
}

/**
 * @brief Deny soft consumables
 *
 * Find out if consumables are requested and deny them.
 *
 * @param alpp answer list pointer pointer
 * @param srl jobs JB_soft_resource_list
 * @param master_centry_list the master centry list
 *
 * @return 0 request can pass !=0 consumables requested soft
 */
int deny_soft_consumables(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::ConstList<ocs::tom::CE> srl,
                          const ocs::tom::ConstList<ocs::tom::CE> master_centry_list) {
   DENTER(TOP_LAYER);

   /* ensure no consumables are requested in JB_soft_resource_list */
   for (const auto entry : srl) {
      const char *name = entry.get<CE_name>();

      const auto dcep = centry_list_locate(master_centry_list, name);
      if (!dcep) {
         ERROR(MSG_ATTRIB_MISSINGATTRIBUTEXINCOMPLEXES_S, name);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(-1);
      }

      /* ignore non-consumables */
      if (dcep.get<CE_consumable>()) {
         ERROR(MSG_JOB_MOD_SOFTREQCONSUMABLE_S, name);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(-1);
      }
   }

   DRETURN(0);
}

/**
 * @brief Apply the attributes of a qalter request to a copy of the job
 *
 * @param packet the client request
 * @param new_job the copy of the job that receives the changes
 * @param jep the request, a reduced job holding the attributes to change
 * @param alpp receives messages for the caller
 * @param[out] trigger receives the events and actions the change calls for
 *
 * @return STATUS_OK if every change was applied, another status if one was
 *         rejected, STATUS_ESYNTAX among others when a unique attribute of the
 *         modified job holds a key twice
 */
static int
mod_job_attributes(const ocs::gdi::Packet *packet, const ocs::tom::Element<ocs::tom::JB> new_job,
                   const ocs::tom::Element<ocs::tom::JB> jep, ocs::tom::ListPtr<ocs::tom::AN> *alpp, int *trigger) {
   DENTER(TOP_LAYER);

   bool is_running{false}, may_not_be_running{false};
   uint32_t uval;
   uint32_t jobid = new_job.get<JB_job_number>();

   const auto master_cqueue_list = ocs::DataStore::master_list<SGE_TYPE_CQUEUE>();
   const auto master_hgroup_list = ocs::DataStore::master_list<SGE_TYPE_HGROUP>();
   const auto master_centry_list = ocs::DataStore::master_list<SGE_TYPE_CENTRY>();

   const auto master_userset_list = ocs::DataStore::master_list<SGE_TYPE_USERSET>();
   const auto master_ckpt_list = ocs::DataStore::master_list<SGE_TYPE_CKPT>();
   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();
   const auto master_pe_list = ocs::DataStore::master_list<SGE_TYPE_PE>();

   /* is job running? */
   {
      for (const auto ja_task : new_job.get<JB_ja_tasks>()) {
         if (ja_task_is_running(ja_task)) {
            is_running = true;
            break;
         }
      }
   }

   // is it a qalter -when now request?
   bool when_now = job_is_when_now(jep);

   /*
    * ---- JB_ja_tasks
    *      Do we have per task change request?
    */
   if (jep.has<JB_ja_tasks>()) {
      const auto ja_task_list = jep.get<JB_ja_tasks>();
      const auto ja_task = ja_task_list.front();
      int new_job_is_array = job_is_array(new_job);
      uint32_t jep_ja_task_number = ja_task_list.size();

      /*
       * Is it a valid per task request:
       *    - at least one task element
       *    - task id field
       *    - multi tasks requests are only valid for array jobs
       */
      if (!ja_task) {
         ERROR(MSG_SGETEXT_NEEDONEELEMENT_SS, ocs::tom::FieldTraits<JB_ja_tasks>::info.name, __func__);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }
      if (!ja_task.has<JAT_task_number>()) {
         ERROR(MSG_SGETEXT_MISSINGFIELD_SS, ocs::tom::FieldTraits<JAT_task_number>::info.name, __func__);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }
      if (!new_job_is_array && jep_ja_task_number > 1) {
         ERROR(MSG_JOB_NOJOBARRAY_U, jobid);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }

      /*
       * Visit tasks
       */
      if (ja_task_list) {
         uint32_t handle_all_tasks = !ja_task.get<JAT_task_number>();

         if (handle_all_tasks) {
            /*
             * Visit all unenrolled tasks; each id list is copied when its turn comes,
             * as changing the hold state of a task moves its id between the lists
             */
            const auto visit_unenrolled = [&]<auto F>() {
               const auto range_list = new_job.get<F>().clone("task_id_range");

               for (const auto range : *range_list) {
                  for (uint32_t id = range.template get<RN_min>();
                       id <= range.template get<RN_max>();
                       id += range.template get<RN_step>()) {
                     const auto dst_ja_task = job_get_ja_task_template_pending(new_job, id);

                     mod_task_attributes(packet, new_job, dst_ja_task, ja_task,
                                         alpp, trigger, job_is_array(new_job), 0);
                  }
               }
            };
            visit_unenrolled.template operator()<JB_ja_n_h_ids>();
            visit_unenrolled.template operator()<JB_ja_u_h_ids>();
            visit_unenrolled.template operator()<JB_ja_o_h_ids>();
            visit_unenrolled.template operator()<JB_ja_s_h_ids>();

            /*
             * Visit enrolled tasks
             */
            for (const auto dst_ja_task : new_job.get<JB_ja_tasks>()) {
               mod_task_attributes(packet, new_job, dst_ja_task, ja_task, alpp,
                                   trigger, job_is_array(new_job), 1);
            }
         } else {
            for (const auto req_ja_task : ja_task_list) {
               uint32_t ja_task_id = req_ja_task.get<JAT_task_number>();
               int is_defined = job_is_ja_task_defined(new_job, ja_task_id);

               if (is_defined) {
                  int is_enrolled = 1;

                  auto dst_ja_task = job_search_task(new_job, nullptr, ja_task_id);
                  if (!dst_ja_task) {
                     is_enrolled = 0;
                     dst_ja_task = job_get_ja_task_template_pending(new_job, ja_task_id);
                  }
                  mod_task_attributes(packet, new_job, dst_ja_task, req_ja_task, alpp,
                                      trigger, job_is_array(new_job), is_enrolled);
               } else { ; /* Ignore silently */
               }
            }
         }
      }
   }


   /* ---- JB_override_tickets
           A attribute that must be allowed to
           be changed when job is running
   */
   if (jep.has<JB_override_tickets>()) {
      uval = jep.get<JB_override_tickets>();

      /* need to be operator */
      if (!manop_is_operator(packet)) {
         ERROR(MSG_SGETEXT_MUST_BE_OPR_TO_SS, packet->user, MSG_JOB_CHANGEOVERRIDETICKS);
         answer_list_add(alpp, SGE_EVENT, STATUS_ENOOPR, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_ENOOPR);
      }

      /* ok, do it */
      if (uval != new_job.get<JB_override_tickets>()) {
         new_job.set<JB_override_tickets>(uval);
         *trigger |= MOD_EVENT;
      }

      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_SETOVERRIDETICKS_SSUU, packet->user, packet->host, jobid, uval);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_priority */
   if (jep.has<JB_priority>()) {
      uint32_t old_priority;
      uval = jep.get<JB_priority>();
      if (uval > (old_priority = new_job.get<JB_priority>())) {
         /* need to be at least operator */
         if (!manop_is_operator(packet)) {
            ERROR(MSG_SGETEXT_MUST_BE_OPR_TO_SS, packet->user, MSG_JOB_PRIOINC);
            answer_list_add(alpp, SGE_EVENT, STATUS_ENOOPR, ANSWER_QUALITY_ERROR);
            DRETURN(STATUS_ENOOPR);
         }
      }
      /* ok, do it */
      if (uval != old_priority) {
         *trigger |= MOD_EVENT;
      }

      job_normalize_priority(new_job, uval);

      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_PRIOSET_SSUI, packet->user, packet->host, jobid,
               ((int) (uval)) - BASE_PRIORITY);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_jobshare */
   if (jep.has<JB_jobshare>()) {
      uint32_t old_jobshare;
      uval = jep.get<JB_jobshare>();
      if (uval != (old_jobshare = new_job.get<JB_jobshare>())) {
         /* need to be owner or at least operator */
         if (strcmp(packet->user, new_job.get<JB_owner>()) &&
             !manop_is_operator(packet)) {
            ERROR(MSG_SGETEXT_MUST_BE_OPR_TO_SS, packet->user, MSG_JOB_CHANGEJOBSHARE);
            answer_list_add(alpp, SGE_EVENT, STATUS_ENOOPR, ANSWER_QUALITY_ERROR);
            DRETURN(STATUS_ENOOPR);
         }
      }
      /* ok, do it */
      if (uval != old_jobshare)
         *trigger |= PRIO_EVENT;

      new_job.set<JB_jobshare>(uval);

      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_JOBSHARESET_SSUU, packet->user, packet->host, jobid, uval);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_ar */
   if (jep.has<JB_ar>()) {
      uint32_t ar_id = new_job.get<JB_ar>();
      uval = jep.get<JB_ar>();
      if (uval != ar_id) {
         /* need to be owner or at least operator */
         if (strcmp(packet->user, new_job.get<JB_owner>()) &&
             !manop_is_operator(packet)) {
            ERROR(MSG_SGETEXT_MUST_BE_OPR_TO_SS, packet->user, MSG_JOB_CHANGEJOBAR);
            answer_list_add(alpp, SGE_EVENT, STATUS_ENOOPR, ANSWER_QUALITY_ERROR);
            DRETURN(STATUS_ENOOPR);
         }
         *trigger |= PRIO_EVENT;
         may_not_be_running = true;
      }
      /* ok, do it */
      new_job.set<JB_ar>(uval);

      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_JOBARSET_SSUU, packet->user, packet->host, jobid, uval);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }


   /* ---- JB_deadline */
   /* If it is a deadline job the user has to be a deadline user */
   if (jep.has<JB_deadline>()) {
      if (!user_is_deadline_user(packet, master_userset_list)) {
         ERROR(MSG_JOB_NODEADLINEUSER_S, packet->user);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      } else {
         new_job.set<JB_deadline>(jep.get<JB_deadline>());
         *trigger |= MOD_EVENT;
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_DEADLINETIME, jobid);
         answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      }
   }


   /* ---- JB_execution_time */
   if (jep.has<JB_execution_time>()) {
      DPRINTF("got new JB_execution_time\n");
      new_job.set<JB_execution_time>(jep.get<JB_execution_time>());
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_STARTTIME, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_account */
   if (jep.has<JB_account>()) {
      DPRINTF("got new JB_account\n");
      if (verify_str_key(alpp, jep.get<JB_account>(), MAX_VERIFY_STRING,
                         "account string", QSUB_TABLE) != STATUS_OK) {
         DRETURN(STATUS_EUNKNOWN);
      }
      new_job.set<JB_account>(jep.get<JB_account>());
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_ACCOUNT, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_cwd, with the path aliases that translate it on the execution host */
   if (jep.has<JB_cwd>()) {
      DPRINTF("got new JB_cwd\n");
      // the same check as job_verify() does at submission (CS-3355); a request carries JB_cwd only when it
      // sets a working directory, so an empty one (which unpacks as nullptr) is rejected instead of clearing the cwd
      if (!path_verify(jep.get<JB_cwd>(), alpp, "cwd", false)) {
         DRETURN(STATUS_ESYNTAX);
      }
      // qalter -wd and -cwd send the path aliases of the qalter host, as qsub does at submission (CS-3355)
      if (jep.has<JB_path_aliases>()) {
         if (!path_alias_verify(jep.get<JB_path_aliases>(), alpp)) {
            DRETURN(STATUS_ESYNTAX);
         }
         new_job.set<JB_path_aliases>(jep.get<JB_path_aliases>().clone(""));
      }
      new_job.set<JB_cwd>(jep.get<JB_cwd>());
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_WD, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_checkpoint_name */
   if (jep.has<JB_checkpoint_name>()) {
      const char *ckpt_name;

      DPRINTF("got new JB_checkpoint_name\n");
      ckpt_name = jep.get<JB_checkpoint_name>();
      if (ckpt_name && !master_ckpt_list.find_first<CK_name>(ckpt_name)) {
         ERROR(MSG_SGETEXT_DOESNOTEXIST_SS, MSG_OBJ_CKPT, ckpt_name);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }
      new_job.set<JB_checkpoint_name>(ckpt_name);
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_OBJ_CKPT, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_stderr_path_list */
   if (jep.has<JB_stderr_path_list>()) {
      int status;
      DPRINTF("got new JB_stderr_path_list\n");

      if ((status = job_resolve_host_for_path_list(jep.get<JB_stderr_path_list>(), alpp)) != STATUS_OK) {
         DRETURN(status);
      }
      new_job.set<JB_stderr_path_list>(jep.get<JB_stderr_path_list>().clone(""));
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_STDERRPATHLIST, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_stdin_path_list */
   if (jep.has<JB_stdin_path_list>()) {
      int status;
      DPRINTF("got new JB_stdin_path_list\n");

      if ((status = job_resolve_host_for_path_list(jep.get<JB_stdin_path_list>(), alpp)) != STATUS_OK) {
         DRETURN(status);
      }
      new_job.set<JB_stdin_path_list>(jep.get<JB_stdin_path_list>().clone(""));
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_STDINPATHLIST, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_reserve */
   if (jep.has<JB_reserve>()) {
      DPRINTF("got new JB_reserve\n");
      new_job.set<JB_reserve>(jep.get<JB_reserve>());
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_RESERVE, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_merge_stderr */
   if (jep.has<JB_merge_stderr>()) {
      DPRINTF("got new JB_merge_stderr\n");
      new_job.set<JB_merge_stderr>(jep.get<JB_merge_stderr>());
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_MERGEOUTPUT, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_pe - need to do it *before* JB_request_set_list */
   if (jep.has<JB_pe>()) {
      const char *pe_name;

      DPRINTF("got new JB_pe\n");
      pe_name = jep.get<JB_pe>();
      if (pe_name && !pe_list_find_matching(master_pe_list, pe_name)) {
         ERROR(MSG_SGETEXT_DOESNOTEXIST_SS, MSG_OBJ_PE, pe_name);
         answer_list_add(alpp, SGE_EVENT, STATUS_EEXIST, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }
      new_job.set<JB_pe>(pe_name);
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_OBJ_PE, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_pe_range */
   if (jep.has<JB_pe_range>() && jep.get<JB_pe_range>()) {
      const char *pe_name;
      DPRINTF("got new JB_pe_range\n");

      /* reject PE ranges change requests for jobs without PE request */
      if (!(pe_name = new_job.get<JB_pe>())) {
         ERROR(SFNMAX, MSG_JOB_PERANGE_ONLY_FOR_PARALLEL);
         answer_list_add(alpp, SGE_EVENT, STATUS_EEXIST, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }

      auto pe_range = jep.get<JB_pe_range>().clone("");
      if (object_verify_pe_range(alpp, pe_name, *pe_range, SGE_OBJ_JOB) != STATUS_OK) {
         pe_range.reset();
         DRETURN(STATUS_EUNKNOWN);
      }
      new_job.set<JB_pe_range>(std::move(pe_range));

      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_SLOTRANGE, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   // ---- JB_request_set_list

   // need to loop over all JB_request_set_list elements and check the entries
   if (jep.has<JB_request_set_list>()) {
      DPRINTF("got new JB_request_set_list\n");
      for (const auto jrs : jep.get<JB_request_set_list>()) {
         uint32_t scope = jrs.get<JRS_scope>();
         DPRINTF("request set of scope " sge_u32 "\n", scope);

         // ---- JRS_hard_resource_list
         const auto resource_list = jrs.get<JRS_hard_resource_list>();
         if (resource_list) {
            DPRINTF("got new JRS_hard_resource_list\n");
            if (centry_list_fill_request(resource_list, alpp, master_centry_list, false, true, false)) {
               DRETURN(STATUS_EUNKNOWN);
            }
            if (compress_ressources(alpp, resource_list, SGE_OBJ_JOB)) {
               DRETURN(STATUS_EUNKNOWN);
            }
            if (!centry_list_is_correct(resource_list, alpp)) {
               DRETURN(STATUS_EUNKNOWN);
            }

            /* to prevent inconsistent consumable management:
             * - deny resource requests changes on consumables for running jobs
             *    - if qalter is called without -when now (= -when on_reschedule)
             *    - with -when now
             *       - if the requested amount shall be increased
             *       - if new requests are done
             * - do re-debiting of resources if with -when now resource requests are reduced
             * - a better solution would be to store for each running job the amount of resources
             *   @todo we have this now in the JAT_granted_resources_list
             */
            const auto old_resource_list = job_get_hard_resource_list(new_job, scope);
            bool resources_decreased{false};
            if (is_running) {
               if (has_invalid_consumable_changes(alpp, resource_list, old_resource_list,
                                                                 when_now, resources_decreased)) {
                  DRETURN(STATUS_EUNKNOWN);
               }
            }

            if (when_now && resources_decreased) {
               *trigger |= REDEBIT_JOB;
            }

            job_set_hard_resource_list(new_job, resource_list.clone(), scope);
            *trigger |= MOD_EVENT;
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_HARDRESOURCELIST, jobid);
            answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
         }


         // ---- JRS_soft_resource_list
         const auto resource_list_ce = jrs.get<JRS_soft_resource_list>();
         if (resource_list_ce) {
            DPRINTF("got new JRS_soft_resource_list\n");
            if (centry_list_fill_request(resource_list_ce, alpp, master_centry_list, false, true, false)) {
               DRETURN(STATUS_EUNKNOWN);
            }
            if (compress_ressources(alpp, resource_list_ce, SGE_OBJ_JOB)) {
               DRETURN(STATUS_EUNKNOWN);
            }
            if (deny_soft_consumables(alpp, resource_list_ce, master_centry_list)) {
               DRETURN(STATUS_EUNKNOWN);
            }
            if (!centry_list_is_correct(resource_list_ce, alpp)) {
               DRETURN(STATUS_EUNKNOWN);
            }
            job_set_soft_resource_list(new_job, resource_list_ce.clone(), scope);
            *trigger |= MOD_EVENT;
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_SOFTRESOURCELIST, jobid);
            answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
         }


         // JRS_hard_queue_list
         const auto queue_list = jrs.get<JRS_hard_queue_list>();
         if (queue_list) {
            DPRINTF("got new JRS_hard_queue_list\n");
            if (!qref_list_is_valid(queue_list, alpp, master_cqueue_list, master_hgroup_list,
                                    master_centry_list)) {
               DRETURN(STATUS_EUNKNOWN);
            }
            job_set_hard_queue_list(new_job, queue_list.clone(), scope);
            *trigger |= MOD_EVENT;
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_HARDQLIST, jobid);
            answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
         }


         // JRS_soft_queue_list
         const auto queue_list_qr = jrs.get<JRS_soft_queue_list>();
         if (queue_list_qr) {
            DPRINTF("got new JRS_soft_queue_list\n");
            if (!qref_list_is_valid(queue_list_qr, alpp, master_cqueue_list, master_hgroup_list,
                                    master_centry_list)) {
               DRETURN(STATUS_EUNKNOWN);
            }
            job_set_soft_queue_list(new_job, queue_list_qr.clone(), scope);
            *trigger |= MOD_EVENT;
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_SOFTQLIST, jobid);
            answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
         }

         // JRS_allocation_rule
         const char *allocation_rule = jrs.get<JRS_allocation_rule>();
         if (allocation_rule != nullptr) {
            if (!pe_validate_allocation_rule(alpp, allocation_rule, true)) {
               DRETURN(STATUS_EUNKNOWN);
            }
            job_set_allocation_rule(new_job, allocation_rule, scope);
            *trigger |= MOD_EVENT;
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_ALLOCATION_RULE, jobid);
            answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
         }
      } // foreach scope

      if (!job_verify_adjust_request_set(alpp, new_job, master_centry_list)) {
         DRETURN(STATUS_EUNKNOWN);
      }
   } // JB_request_set_list

   /* ---- JB_mail_options */
   if (jep.has<JB_mail_options>()) {
      DPRINTF("got new JB_mail_options\n");
      new_job.set<JB_mail_options>(jep.get<JB_mail_options>());
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_MAILOPTIONS, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_mail_list */
   if (jep.has<JB_mail_list>()) {
      DPRINTF("got new JB_mail_list\n");
      new_job.set<JB_mail_list>(jep.get<JB_mail_list>().clone(""));
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_MAILLIST, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_job_name */
   if (jep.has<JB_job_name>() && jep.get<JB_job_name>()) {
/*      uint32_t succ_jid;*/
      const char *new_name = jep.get<JB_job_name>();

      DPRINTF("got new JB_job_name\n");

      /* preform checks only if job name _really_ changes */
      if (strcmp(new_name, new_job.get<JB_job_name>())) {
         char job_descr[100];
         const char *job_name;

         snprintf(job_descr, sizeof(job_descr), "job " sge_u32, jobid);
         job_name = new_job.get<JB_job_name>();
         new_job.set<JB_job_name>(new_name);
         if (object_verify_name<JB_job_name>(new_job, alpp)) {
            new_job.set<JB_job_name>(job_name);
            DRETURN(STATUS_EUNKNOWN);
         }
      }

      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_JOBNAME, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_jid_predecessor_list */
   if (jep.has<JB_jid_request_list>() && jep.get<JB_jid_request_list>()) {
      ocs::tom::ListPtr<ocs::tom::JRE> exited_pre_list;

      if (jep.has<JB_ja_tasks>()) {
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_OPTIONONLEONJOBS_U, jobid);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);

         DRETURN(STATUS_EUNKNOWN);
      }

      DPRINTF("got new JB_jid_predecessor_list\n");

      ocs::tom::ListPtr<ocs::tom::JRE> req_list;
      if (!jep.get<JB_jid_request_list>().empty()) {
         req_list = jep.get<JB_jid_request_list>().clone("requested_jid_list");
      }

      // the job gets the requested list and no predecessors, the old lists are kept to restore them
      req_list = new_job.exchange<JB_jid_request_list>(std::move(req_list));
      auto pred_list = new_job.exchange<JB_jid_predecessor_list>(nullptr);

      if (job_verify_predecessors(new_job, alpp)) {
         req_list = new_job.exchange<JB_jid_request_list>(std::move(req_list));
         pred_list = new_job.exchange<JB_jid_predecessor_list>(std::move(pred_list));
         DRETURN(STATUS_EUNKNOWN);
      }

      req_list.reset();
      pred_list.reset();

      auto new_pre_list = new_job.get<JB_jid_predecessor_list>();

      /* remove jobid's of all no longer existing jobs from this
         new job - this must be done before event is sent to schedd */
      auto nxt = new_pre_list.front();
      while (const auto pre = nxt) {
         int move_to_exited = 0;
         uint32_t pre_ident = pre.get<JRE_job_number>();

         nxt = pre.next();
         DPRINTF("jid: " sge_u32 "\n", pre_ident);

         const auto job = master_job_list.find_first<JB_job_number>(pre_ident);

         /* in SGE jobs are exited when they dont exist */
         if (!job) {
            move_to_exited = 1;
         }

         if (move_to_exited) {
            if (!exited_pre_list) {
               exited_pre_list = ocs::tom::ListPtr<ocs::tom::JRE>::create("exited list");
            }
            exited_pre_list->push_back(new_pre_list.extract(pre));
         }
      }

      if (new_pre_list.empty()) {
         new_job.set<JB_jid_predecessor_list>(nullptr);
         new_pre_list = nullptr;
      } else if (contains_dependency_cycles(new_job, new_job.get<JB_job_number>(), alpp)) {
         DRETURN(STATUS_EUNKNOWN);
      }

      *trigger |= (RECHAIN_JID_HOLD | MOD_EVENT);

      /* added primarily for own debugging purposes */
      {
         char str_predec[256], str_exited[256];
         const char *delis[] = {nullptr, ",", ""};

         int fields[] = {JRE_job_number, 0};
         uni_print_list(nullptr, str_predec, sizeof(str_predec) - 1, new_pre_list, fields, delis, 0);
         uni_print_list(nullptr, str_exited, sizeof(str_exited) - 1, exited_pre_list.get(), fields, delis, 0);
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_HOLDLISTMOD_USS, jobid, str_predec, str_exited);
         answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      }
   }

   /* ---- JB_ja_ad_predecessor_list */
   if (jep.has<JB_ja_ad_request_list>() && jep.get<JB_ja_ad_request_list>()) {
      ocs::tom::ListPtr<ocs::tom::JRE> exited_pre_list;

      if (jep.has<JB_ja_tasks>()) {
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_OPTIONONLEONJOBS_U, jobid);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);

         DRETURN(STATUS_EUNKNOWN);
      }

      DPRINTF("got new JB_ja_ad_predecessor_list\n");

      ocs::tom::ListPtr<ocs::tom::JRE> req_list;
      if (!jep.get<JB_ja_ad_request_list>().empty()) {
         req_list = jep.get<JB_ja_ad_request_list>().clone("requested_ja_ad_list");
      }

      // the job gets the requested list and no predecessors, the old lists are kept to restore them
      req_list = new_job.exchange<JB_ja_ad_request_list>(std::move(req_list));
      auto pred_list = new_job.exchange<JB_ja_ad_predecessor_list>(nullptr);

      if (job_verify_predecessors_ad(new_job, alpp, packet->gdi_session)) {
         req_list = new_job.exchange<JB_ja_ad_request_list>(std::move(req_list));
         pred_list = new_job.exchange<JB_ja_ad_predecessor_list>(std::move(pred_list));
         DRETURN(STATUS_EUNKNOWN);
      }

      req_list.reset();
      pred_list.reset();

      auto new_pre_list = new_job.get<JB_ja_ad_predecessor_list>();

      /* remove jobid's of all no longer existing jobs from this
         new job - this must be done before event is sent to schedd */
      auto nxt = new_pre_list.front();
      while (const auto pre = nxt) {
         int move_to_exited = 0;
         uint32_t pre_ident = pre.get<JRE_job_number>();

         nxt = pre.next();
         DPRINTF("jid: " sge_u32"\n", pre_ident);

         const auto job = master_job_list.find_first<JB_job_number>(pre_ident);

         /* in SGE jobs are exited when they dont exist */
         if (!job) {
            move_to_exited = 1;
         }

         if (move_to_exited) {
            if (!exited_pre_list) {
               exited_pre_list = ocs::tom::ListPtr<ocs::tom::JRE>::create("exited list");
            }
            exited_pre_list->push_back(new_pre_list.extract(pre));
         }
      }

      if (new_pre_list.empty()) {
         new_job.set<JB_ja_ad_predecessor_list>(nullptr);
         new_pre_list = nullptr;
      } else if (contains_dependency_cycles(new_job, new_job.get<JB_job_number>(), alpp)) {
         DRETURN(STATUS_EUNKNOWN);
      }

      *trigger |= (RECHAIN_JA_AD_HOLD | MOD_EVENT);

      /* added primarily for debugging purposes */
      {
         char str_predec[256], str_exited[256];
         const char *delis[] = {nullptr, ",", ""};

         int fields[] = {JRE_job_number, 0};
         uni_print_list(nullptr, str_predec, sizeof(str_predec) - 1, new_pre_list, fields, delis, 0);
         uni_print_list(nullptr, str_exited, sizeof(str_exited) - 1, exited_pre_list.get(), fields, delis, 0);
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_HOLDARRAYLISTMOD_USS, jobid, str_predec, str_exited);
         answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      }
   }

   /* ---- JB_notify */
   if (jep.has<JB_notify>()) {
      DPRINTF("got new JB_notify\n");
      new_job.set<JB_notify>(jep.get<JB_notify>());
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_NOTIFYBEHAVIOUR, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_stdout_path_list */
   if (jep.has<JB_stdout_path_list>()) {
      int status;
      DPRINTF("got new JB_stdout_path_list?\n");

      if ((status = job_resolve_host_for_path_list(jep.get<JB_stdout_path_list>(), alpp)) != STATUS_OK) {
         DRETURN(status);
      }
      new_job.set<JB_stdout_path_list>(jep.get<JB_stdout_path_list>().clone(""));
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_STDOUTPATHLIST, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_project */
   if (jep.has<JB_project>()) {
      int ret;
      int changed;
      const char *new_project = jep.get<JB_project>();
      const char *old_project = new_job.get<JB_project>();

      if (old_project == nullptr && new_project == nullptr) {
         changed = 0;
      } else {
         if (old_project == nullptr || new_project == nullptr) {
            changed = 1;
         } else {
            changed = strcmp(old_project, new_project);
         }
      }
      if (changed) {
         DPRINTF("got new JB_project\n");

         ret = job_verify_project(jep, alpp, new_job.get<JB_owner>(), new_job.get<JB_group>(),
                                  new_job.get<JB_grp_list>());
         if (ret != STATUS_OK) {
            DRETURN(ret);
         }

         new_job.set<JB_project>(new_project);
         may_not_be_running = true;
         *trigger |= MOD_EVENT;
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_PROJECT, jobid);
         answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      }
   }

   /* ---- JB_binding */
   if (jep.has<JB_binding>()) {
      DPRINTF("got new JB_binding\n");

      const auto old_binding_elem = new_job.get<JB_binding>();
      const auto new_binding_elem = jep.get<JB_binding>();
      if (!old_binding_elem) {
         new_job.set<JB_binding>(new_binding_elem ? new_binding_elem.clone()
                                                             : ocs::tom::ElementPtr<ocs::tom::BN>());
         *trigger |= MOD_EVENT;
      } else {
         if (new_binding_elem) {
            // copy new amount but only if it is not UNINITIALIZED and different from the old one
            uint32_t new_amount = new_binding_elem.get<BN_amount>();
            if (new_amount != static_cast<uint32_t>(-1)) {
               uint32_t old_amount = ocs::Job::binding_get_amount(new_job);
               if (old_amount != new_amount) {
                  old_binding_elem.set<BN_amount>(new_amount);
                  *trigger |= MOD_EVENT;
               }
            }

            // copy new instance but only if it is not UNINITIALIZED and different from the old one
            auto new_instance =
                    static_cast<ocs::BindingInstance::Instance>(new_binding_elem.get<BN_instance>());
            if (new_instance != ocs::BindingInstance::Instance::UNINITIALIZED) {
               ocs::BindingInstance::Instance old_instance = ocs::Job::binding_get_instance(new_job);
               if (old_instance != new_instance) {
                  old_binding_elem.set<BN_instance>(new_instance);
                  *trigger |= MOD_EVENT;
               }
            }

            // copy new unit but only if it is not UNINITIALIZED and different from the old one
            auto new_unit = static_cast<ocs::BindingUnit::Unit>(new_binding_elem.get<BN_unit>());
            if (new_unit != ocs::BindingUnit::Unit::UNINITIALIZED) {
               ocs::BindingUnit::Unit old_unit = ocs::Job::binding_get_unit(new_job);
               if (old_unit != new_unit) {
                  old_binding_elem.set<BN_unit>(new_unit);
                  *trigger |= MOD_EVENT;
               }
            }

            // copy new type but only if it is not UNINITIALIZED and different from the old one
            auto new_type = static_cast<ocs::BindingType::Type>(new_binding_elem.get<BN_new_type>());
            if (new_type != ocs::BindingType::Type::UNINITIALIZED) {
               ocs::BindingType::Type old_type = ocs::Job::binding_get_type(new_job);
               if (old_type != new_type) {
                  old_binding_elem.set<BN_new_type>(new_type);
                  *trigger |= MOD_EVENT;
               }
            }

            // copy new filter but only if it is not UNINITIALIZED and different from the old one
            const char *new_filter = new_binding_elem.get<BN_filter>();
            if (new_filter != nullptr) {
               std::string old_filter = ocs::Job::binding_get_filter(new_job);
               if (strcmp(old_filter.c_str(), new_filter) != 0) {
                  old_binding_elem.set<BN_filter>(new_filter);
                  *trigger |= MOD_EVENT;
               }
            }

            // copy new sort but only if it is not UNINITIALIZED and different from the old one
            const char *new_sort = new_binding_elem.get<BN_sort>();
#if !defined(WITH_EXTENSIONS)
            if (new_sort != nullptr) {
               snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFN2, MSG_SGETEXT_BINDING_NOT_AVAILABLE);
               answer_list_add(alpp, SGE_EVENT, STATUS_ENOTAVAILABLE, ANSWER_QUALITY_ERROR);
               DRETURN(STATUS_ENOTAVAILABLE);
            }
#endif
            if (new_sort != nullptr) {
               std::string old_sort = ocs::Job::binding_get_sort(new_job);
               if (old_sort != new_sort) {
                  old_binding_elem.set<BN_sort>(new_sort);
                  *trigger |= MOD_EVENT;
               }
            }

            // copy new start but only if it is not UNINITIALIZED and different from the old one
            auto new_start = static_cast<ocs::BindingStart::Start>(new_binding_elem.get<BN_start>());
#if !defined(WITH_EXTENSIONS)
            // in OCS binding start is not available
            if (new_start != ocs::BindingStart::UNINITIALIZED && new_start != ocs::BindingStart::NONE) {
               ERROR(SFN2, MSG_SGETEXT_BINDING_NOT_AVAILABLE);
               answer_list_add(alpp, SGE_EVENT, STATUS_ENOTAVAILABLE, ANSWER_QUALITY_ERROR);
               DRETURN(STATUS_ENOTAVAILABLE);
            }
#endif
            if (new_start != ocs::BindingStart::Start::UNINITIALIZED) {
               ocs::BindingStart::Start old_start = ocs::Job::binding_get_start(new_job);
               if (old_start != new_start) {
                  old_binding_elem.set<BN_start>(new_start);
                  *trigger |= MOD_EVENT;
               }
            }

            // copy new end but only if it is not UNINITIALIZED and different from the old one
            auto new_stop = static_cast<ocs::BindingStop::Stop>(new_binding_elem.get<BN_stop>());
#if !defined(WITH_EXTENSIONS)
            // in OCS binding start is not available
            if (new_stop != ocs::BindingStop::UNINITIALIZED && new_stop != ocs::BindingStop::NONE) {
               ERROR(SFN2, MSG_SGETEXT_BINDING_NOT_AVAILABLE);
               answer_list_add(alpp, SGE_EVENT, STATUS_ENOTAVAILABLE, ANSWER_QUALITY_ERROR);
               DRETURN(STATUS_ENOTAVAILABLE);
            }
#endif
            if (new_stop != ocs::BindingStop::Stop::UNINITIALIZED) {
               ocs::BindingStop::Stop old_stop = ocs::Job::binding_get_stop(new_job);
               if (old_stop != new_stop) {
                  old_binding_elem.set<BN_stop>(new_stop);
                  *trigger |= MOD_EVENT;
               }
            }

            // copy new strategy but only if it is not UNINITIALIZED and different from the old one
            auto new_strategy =
                    static_cast<ocs::BindingStrategy::Strategy>(new_binding_elem.get<BN_strategy>());
            if (new_strategy != ocs::BindingStrategy::Strategy::UNINITIALIZED) {
               ocs::BindingStrategy::Strategy old_strategy = ocs::Job::binding_get_strategy(new_job);
               if (old_strategy != new_strategy) {
                  old_binding_elem.set<BN_strategy>(new_strategy);
                  *trigger |= MOD_EVENT;
               }
            }
         }

         // if the new binding has no amount, we remove binding completely
         if (ocs::Job::binding_get_amount(new_job) == 0) {
            new_job.set<JB_binding>(nullptr);
            *trigger |= MOD_EVENT;
         }
      }

      if (new_job.get<JB_binding>()) {
         ocs::Job::binding_set_missing_defaults(new_job, alpp);

         // new binding set
         *trigger |= MOD_EVENT;
      }

      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_BINDING, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_restart */
   if (jep.has<JB_restart>()) {
      DPRINTF("got new JB_restart\n");
      new_job.set<JB_restart>(jep.get<JB_restart>());
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_RESTARTBEHAVIOR, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_shell_list */
   if (jep.has<JB_shell_list>()) {
      int status;
      DPRINTF("got new JB_shell_list\n");

      if ((status = job_resolve_host_for_path_list(jep.get<JB_shell_list>(), alpp)) != STATUS_OK) {
         DRETURN(status);
      }
      new_job.set<JB_shell_list>(jep.get<JB_shell_list>().clone(""));
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_SHELLLIST, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_env_list */
   if (jep.has<JB_env_list>()) {
      ocs::tom::ListPtr<ocs::tom::VA> prefix_vars;

      DPRINTF("got new JB_env_list\n");

      /* check for qsh without DISPLAY set */
      if (JOB_TYPE_IS_QSH(new_job.get<JB_type>())) {
         int ret = job_check_qsh_display(jep, alpp, false);
         if (ret != STATUS_OK) {
            DRETURN(ret);
         }
      }

      /* save existing prefix env vars from being overwritten; they replace
         a variable of the same name in the request, so none appears twice (CS-3053) */
      var_list_split_prefix_vars(new_job.get<JB_env_list>(), prefix_vars, VAR_PREFIX);
      new_job.set<JB_env_list>(jep.get<JB_env_list>().clone(""));
      if (prefix_vars) {
         // takes the elements of prefix_vars and frees the list itself
         var_list_add_as_set(new_job.get_or_create<JB_env_list>(""), std::move(prefix_vars));
      }
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_ENVLIST, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);

      /*
       * The loader and interpreter variables are not removed here any more: the job runs
       * as its owner. The shepherd drops them for the procedures which run as another
       * user, see dangerous_env_vars[] in builtin_starter.cc (CS-2764).
       */
   }

   /* ---- JB_job_args */
   if (jep.has<JB_job_args>()) {
      DPRINTF("got new JB_job_args\n");
      new_job.set<JB_job_args>(jep.get<JB_job_args>().clone(""));
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_SCRIPTARGS, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_verify_suitable_queues */
   if (jep.has<JB_verify_suitable_queues>()) {
      int ret;
      new_job.set<JB_verify_suitable_queues>(
                jep.get<JB_verify_suitable_queues>());
      ret = verify_suitable_queues(alpp, new_job, trigger, true);
      if (new_job.get<JB_verify_suitable_queues>() == JUST_VERIFY ||
          new_job.get<JB_verify_suitable_queues>() == POKE_VERIFY || ret != 0) {
         DRETURN(ret);
      }
   }

   /* ---- JB_context and JB_context_change */
   // a context sent as such replaces the job's context, the instructions of -ac, -sc and -dc change it (CS-3058)
   bool context_modified = false;
   {
      // CS-3319: as at submission, a line break in a context name or value is rejected
      const auto has_line_break = [](const char *s) { return s != nullptr && strpbrk(s, "\n\r") != nullptr; };
      if (jep.has<JB_context>()) {
         for (const auto ep : jep.get<JB_context>()) {
            if (has_line_break(ep.get<VA_variable>()) || has_line_break(ep.get<VA_value>())) {
               answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JOB_CONTEXT_LINEBREAK_S,
                                       ep.get<VA_variable>());
               DRETURN(STATUS_ESYNTAX);
            }
         }
      }
      if (jep.has<JB_context_change>()) {
         for (const auto ep : jep.get<JB_context_change>()) {
            if (has_line_break(ep.get<CX_variable>()) || has_line_break(ep.get<CX_value>())) {
               answer_list_add_sprintf(alpp, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_JOB_CONTEXT_LINEBREAK_S,
                                       ep.get<CX_variable>());
               DRETURN(STATUS_ESYNTAX);
            }
         }
      }
   }
   if (jep.has<JB_context>()) {
      DPRINTF("got new JB_context\n");
      new_job.set<JB_context>(jep.get<JB_context>().clone("context_list"));
      context_modified = true;
   }
   if (jep.has<JB_context_change>()) {
      DPRINTF("got new JB_context_change\n");
      set_context(jep.get<JB_context_change>(), new_job);
      context_modified = true;
   }
   if (context_modified) {
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_CONTEXT, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* ---- JB_ja_task_concurrency */
   if (jep.has<JB_ja_task_concurrency>()) {
      uint32_t task_concurrency;
      DPRINTF("got new JB_ja_task_concurrency\n");
      task_concurrency = jep.get<JB_ja_task_concurrency>();

      if (task_concurrency > 0 && !job_is_array(new_job)) {
         ERROR(MSG_PARSE_INVALIDOPTIONARGUMENTX_S, MSG_JOB_TASK_CONCURRENCY);
         answer_list_add(alpp, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }

      new_job.set<JB_ja_task_concurrency>(task_concurrency);
      *trigger |= MOD_EVENT;
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_MOD_JOBS_SU, MSG_JOB_TASK_CONCURRENCY, task_concurrency);
      answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
   }

   /* deny certain modifications of running jobs */
   if (may_not_be_running && is_running) {
      ERROR(MSG_SGETEXT_CANT_MOD_RUNNING_JOBS_U, jobid);
      answer_list_add(alpp, SGE_EVENT, STATUS_EEXIST, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EEXIST);
   }

   // no unique attribute of the modified job may hold a key twice (CS-3053)
   const std::string job_name = std::string("job ") + std::to_string(jobid);
   if (!ocs_object_verify_unique_keys(new_job, alpp, job_name.c_str())) {
      DRETURN(STATUS_ESYNTAX);
   }

   // the advance reservation of the job is checked like at submission, after all modifications:
   // a changed reservation, h_rt limit or start time has to fit
   if (jep.has<JB_ar>() || jep.has<JB_request_set_list>() || jep.has<JB_execution_time>()) {
      const int ar_ret = job_verify_ar(new_job, alpp);
      if (ar_ret != STATUS_OK) {
         // nothing was modified: drop the messages about the single modifications
         answer_list_remove_quality(*alpp, ANSWER_QUALITY_INFO);
         DRETURN(ar_ret);
      }
   }

   DRETURN(STATUS_OK);
}

/**
 * @brief Detects cycles in the job dependencies
 *
 * This function follows the deep search allgorithm, to look for cycles
 * in the job dependency list. It stops, when the first cycle is found. It
 * only performes the cycle check for a given job and not for all jobs in
 * the system.
 *
 * @param new_job job, which dependency have to be evaludated
 * @param job_number job number, of the first job
 * @param alpp answer list
 *
 * @return true, if there is a dependency cycle Is not thread save. Reads from the global Job-List
 *
 * @note MT-NOTE
 */
static bool contains_dependency_cycles(const ocs::tom::ConstElement<ocs::tom::JB> new_job, const uint32_t job_number,
                                       ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   DENTER(TOP_LAYER);

   bool is_cycle = false;
   const auto predecessor_list = new_job.get<JB_jid_predecessor_list>();
   const auto predecessor_list_ad = new_job.get<JB_ja_ad_predecessor_list>();
   uint32_t pre_nr;
   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();

   for (const auto pre_elem : predecessor_list) {
      pre_nr = pre_elem.get<JRE_job_number>();
      if (pre_nr == job_number) {
         uint32_t temp = new_job.get<JB_job_number>();
         ERROR(MSG_JOB_DEPENDENCY_CYCLE_UU, job_number, temp);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);

         is_cycle = true;
      } else {
         is_cycle = contains_dependency_cycles(master_job_list.find_first<JB_job_number>(pre_nr), job_number, alpp);
      }
      if (is_cycle) {
         break;
      }
   }

   for (const auto pre_elem : predecessor_list_ad) {
      pre_nr = pre_elem.get<JRE_job_number>();
      if (pre_nr == job_number) {
         uint32_t temp = new_job.get<JB_job_number>();
         ERROR(MSG_JOB_DEPENDENCY_CYCLE_UU, job_number, temp);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);

         is_cycle = true;
      } else {
         is_cycle = contains_dependency_cycles(master_job_list.find_first<JB_job_number>(pre_nr), job_number, alpp);
      }
      if (is_cycle) {
         break;
      }
   }

   DRETURN(is_cycle);
}

/**
 * @brief Verify -hold_jid list of a job
 *
 * These checks are done:
 *   #1 Ensure the job will not become it's own predecessor
 *   #2 resolve job names and regulare expressions. The
 *      job ids will be stored in JB_jid_predecessor_list
 *
 * @param job JB element (JB_job_number may be 0 if not yet know (at submit time)
 * @param alpp the answer list
 *
 * @return returns != 0 if there is a problem with predecessors
 */
int job_verify_predecessors(const ocs::tom::Element<ocs::tom::JB> job, ocs::tom::ListPtr<ocs::tom::AN> *alpp) {
   DENTER(TOP_LAYER);

   uint32_t jobid = job.get<JB_job_number>();
   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();

   const auto predecessors_req = job.get<JB_jid_request_list>();
   auto predecessors_id = ocs::tom::ListPtr<ocs::tom::JRE>::create("job_predecessors");

   for (const auto pre : predecessors_req) {
      const char *pre_ident = pre.get<JRE_job_name>();

      if (isdigit(pre_ident[0])) {
         // strict (CS-3438): a predecessor that starts with a digit must be a job id, "12abc" was job 12;
         // the check for a task id ("12.3") stays first for its own message
         uint32_t pre_number = 0;
         if (strchr(pre_ident, '.') || !ocs::uti::parse_number(pre_ident, pre_number)) {
            DPRINTF("a job cannot wait for a task to finish\n");
            ERROR(MSG_JOB_MOD_UNKNOWNJOBTOWAITFOR_S, pre_ident);
            answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            DRETURN(STATUS_EUNKNOWN);
         }
         if (pre_number == jobid) {
            DPRINTF("got my own jobid in JRE_job_name\n");
            ERROR(MSG_JOB_MOD_GOTOWNJOBIDINHOLDJIDOPTION_U, jobid);
            answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            DRETURN(STATUS_EUNKNOWN);
         }
         auto pre_temp = ocs::tom::ElementPtr<ocs::tom::JRE>::create();
         pre_temp->set<JRE_job_number>(pre_number);
         predecessors_id->push_back(std::move(pre_temp));

      } else {
         const char *owner = job.get<JB_owner>();

         for (const auto user_job : master_job_list.find_all<JB_owner>(owner)) {
            const char *job_name = user_job.get<JB_job_name>();
            int result = string_base_cmp(ocs::CEntry::Type::RESTR, pre_ident, job_name);

            if (!result) {
               if (user_job.get<JB_job_number>() != jobid) {
                  auto pre_temp = ocs::tom::ElementPtr<ocs::tom::JRE>::create();
                  pre_temp->set<JRE_job_number>(user_job.get<JB_job_number>());
                  predecessors_id->push_back(std::move(pre_temp));
               }
            }
         }

         /* if no matching job has been found we have to assume
            the job finished already */
      }
   }
   if (predecessors_id->empty()) {
      predecessors_id.reset();
   }

   job.set<JB_jid_predecessor_list>(std::move(predecessors_id));

   DRETURN(0);
}

/**
 * @brief Verify -hold_jid_ad list of a job
 *
 * These checks are done:
 *   #1 Ensure the job will not become it's own predecessor
 *   #2 Resolve job names and regulare expressions. The
 *      job ids will be stored in JB_ja_ad_predecessor_list
 *   #3 Ensure the jobs in the predecessor list are equivalent array jobs
 *   #4 Update JB_ja_a_h_ids and JB_ja_a_n_ids according to the
 *       predecessors list
 *
 * @param job JB element (JB_job_number may be 0 if not yet know (at submit time)
 * @param alpp the answer list
 * @param gdi_session the session the change belongs to
 *
 * @return returns != 0 if there is a problem with predecessors
 */
int job_verify_predecessors_ad(const ocs::tom::Element<ocs::tom::JB> job, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                               const uint64_t gdi_session) {
   DENTER(TOP_LAYER);

   uint32_t jobid = job.get<JB_job_number>();
   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();

   const auto predecessors_req = job.get<JB_ja_ad_request_list>();
   auto predecessors_id = ocs::tom::ListPtr<ocs::tom::JRE>::create("job_predecessors_ad");

   /* only verify -hold_jid_ad option if predecessors are requested */
   if (!predecessors_req.empty()) {
      /* verify -t option was used to create this job */
      if (!job_is_array(job)) {
         DPRINTF("could not create array dependence for non-array job\n");
         ERROR(SFNMAX, MSG_JOB_MOD_CANONLYSPECIFYHOLDJIDADWITHADOPT);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }
   }

   for (const auto pre : predecessors_req) {
      const char *pre_ident = pre.get<JRE_job_name>();
      if (isdigit(pre_ident[0])) {
         // strict (CS-3438): a predecessor that starts with a digit must be a job id, "12abc" was job 12;
         // the check for a task id ("12.3") stays first for its own message
         uint32_t pre_number = 0;
         if (strchr(pre_ident, '.') || !ocs::uti::parse_number(pre_ident, pre_number)) {
            DPRINTF("a job cannot wait for a task to finish\n");
            ERROR(MSG_JOB_MOD_UNKNOWNJOBTOWAITFOR_S, pre_ident);
            answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            DRETURN(STATUS_EUNKNOWN);
         }
         if (pre_number == jobid) {
            DPRINTF("got my own jobid in JRE_job_name\n");
            ERROR(MSG_JOB_MOD_GOTOWNJOBIDINHOLDJIDOPTION_U, jobid);
            answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            DRETURN(STATUS_EUNKNOWN);
         }
         auto pre_temp = ocs::tom::ElementPtr<ocs::tom::JRE>::create();
         pre_temp->set<JRE_job_number>(pre_number);
         predecessors_id->push_back(std::move(pre_temp));
      } else {
         const char *owner = job.get<JB_owner>();

         for (const auto user_job : master_job_list.find_all<JB_owner>(owner)) {
            const char *job_name = user_job.get<JB_job_name>();
            int result = string_base_cmp(ocs::CEntry::Type::RESTR, pre_ident, job_name);
            if (!result) {
               if (user_job.get<JB_job_number>() != jobid) {
                  auto pre_temp = ocs::tom::ElementPtr<ocs::tom::JRE>::create();
                  pre_temp->set<JRE_job_number>(user_job.get<JB_job_number>());
                  predecessors_id->push_back(std::move(pre_temp));
               }
            }
         }

         /* if no matching job has been found we have to assume
            the job finished already */
      }
   }

   /* to prevent iterating over task ids when no predecessors are matched */
   if (predecessors_id->empty()) {
      predecessors_id.reset();
      job.set<JB_ja_ad_predecessor_list>(std::move(predecessors_id));
      /* flush task dependency state for empty predecessors list */
      sge_task_depend_flush(job, alpp, gdi_session);
      DRETURN(0);
   }

   /* verify the predecessor list before we try to calculate dependency info */
   for (const auto pre : *predecessors_id) {
      /* locate the job id in the master list, if not found we can't do much here */
      const auto pred_job = master_job_list.find_first<JB_job_number>(pre.get<JRE_job_number>());
      if (!pred_job) {
         continue;
      }
      /* verify this job is an array job */
      if (!job_is_array(pred_job)) {
         DPRINTF("could not create array dependence on non-array job\n");
         ERROR(SFNMAX, MSG_JOB_MOD_CANONLYSPECIFYHOLDJIDADWITHADOPT);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }
      /* verify this job has the same range of dependent sub-tasks */
      if (!sge_task_depend_is_same_range(pred_job, job)) {
         DPRINTF("could not create array dependence for jobs with different sub-task range\n");
         ERROR(SFNMAX, MSG_JOB_MOD_ARRAYJOBMUSTHAVESAMERANGEWITHADOPT);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         DRETURN(STATUS_EUNKNOWN);
      }
   }

   /* this obviously needs to be done before we call the update function */
   job.set<JB_ja_ad_predecessor_list>(std::move(predecessors_id));

   /* recalculate dependence information for each task of this job */
   sge_task_depend_init(job, alpp, gdi_session);

   DRETURN(0);
}

/** @brief Hand out the next job number
 *
 * At qmaster start the counter is set above the highest number of a job in the master job list (see
 * sge_init_job_number()), and every job added later gets its number from here or from ocs_get_fresh_job_number().
 * When the highest number is reached, the numbers start over with 1; from then on a number may be held by a job
 * that is still there, and the caller has to check the master job list under the global lock.
 *
 * @param monitor for monitoring qmaster threads
 * @return the job number
 */
uint32_t
sge_get_job_number(monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   uint32_t job_nr;
   bool is_store_job = false;

   ocs::uti::ScopedMutex job_number_lock("job_number_mutex", &job_number_control.job_number_mutex);

   if (job_number_control.job_number >= std::numeric_limits<uint32_t>::max()) {
      DPRINTF("highest job number std::numeric_limits<uint32_t>::max() " sge_u32 " reached, starting over with 1\n", std::numeric_limits<uint32_t>::max());
      job_number_control.job_number = 0;
      job_number_control.wrapped = true;
      is_store_job = true;
      /*
       * We need to sleep at least for one second to make sure
       * that _this_ job's submission time is unique given the
       * current time resolution of one second. This will allow
       * scheduler proper sorting in case of job ID rollover.
       */
      sge_usleep(1000000);
   }
   job_number_control.job_number++;
   job_number_control.changed = true;
   job_nr = job_number_control.job_number;

   job_number_lock.unlock();

   if (is_store_job) {
      sge_store_job_number(nullptr, monitor);
   }

   DRETURN(job_nr);
}

/** @brief Hand out the next job number only if no job can hold it (CS-3388)
 *
 * A number handed out before the numbers start over with 1 for the first time since qmaster start is held by no
 * job, so the job script can be written under it before the global lock is taken. Once the numbers started over -
 * or would start over with this number - the function hands out nothing and leaves the counter as it is: the
 * number is then handed out under the global lock by sge_get_job_number(), which also does the start over.
 *
 * @return the job number, or 0 if the numbers started over or the highest number is reached
 */
uint32_t
ocs_get_fresh_job_number() {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex job_number_lock("job_number_mutex", &job_number_control.job_number_mutex);

   if (job_number_control.wrapped || job_number_control.job_number >= std::numeric_limits<uint32_t>::max()) {
      DRETURN(0);
   }
   job_number_control.job_number++;
   job_number_control.changed = true;

   DRETURN(job_number_control.job_number);
}

/** @brief Give back a job number that ocs_get_fresh_job_number() handed out and that no job got (CS-3388)
 *
 * The number is taken back only if it is still the last one handed out, so that the next job gets it and the
 * numbers stay without a gap. If another number was handed out meanwhile, the number stays unused.
 *
 * @param job_number the job number to give back
 * @return true if the number was taken back
 */
bool
ocs_release_job_number(const uint32_t job_number) {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex job_number_lock("job_number_mutex", &job_number_control.job_number_mutex);

   if (job_number == 0 || job_number_control.wrapped || job_number_control.job_number != job_number) {
      DRETURN(false);
   }
   job_number_control.job_number--;
   job_number_control.changed = true;

   DRETURN(true);
}

/** @brief Read the next job number back from the spool at startup
 *
 * A restart must not hand out a number a previous qmaster already used. The number is read with
 * ocs_read_number() (CS-3409): text after it, or a number out of the range of uint32_t, makes the file
 * unreadable, and the number is then guessed from the spooled jobs only.
 */
void sge_init_job_number() {
   DENTER(TOP_LAYER);

   FILE *fp = nullptr;
   uint32_t job_nr = 0;
   uint32_t guess_job_nr;

   if ((fp = fopen(SEQ_NUM_FILE, "r"))) {
      if (!ocs_read_number(fp, job_nr)) {
         ERROR(MSG_NOSEQNRREAD_SSS, SGE_OBJ_JOB, SEQ_NUM_FILE, ocs_strerror(errno));
      }
      FCLOSE(fp);
      FCLOSE_ERROR:
      fp = nullptr;
   } else {
      WARNING(MSG_NOSEQFILEOPEN_SSS, SGE_OBJ_JOB, SEQ_NUM_FILE, ocs_strerror(errno));
   }

   guess_job_nr = guess_highest_job_number();
   job_nr = MAX(job_nr, guess_job_nr);

   ocs::uti::ScopedMutex job_number_lock("job_number_mutex", &job_number_control.job_number_mutex);
   job_number_control.job_number = job_nr;
   job_number_control.changed = true;
   job_number_lock.unlock();

   DRETURN_VOID;
}

/** @brief Spool the next job number, on the timer
 *
 * Registered as a #TYPE_JOB_NUMBER_EVENT rather than done per submit, so a
 * submit never waits for a disk write.
 *
 * @param anEvent the timed event that fired
 * @param monitor for monitoring qmaster threads
 */
void sge_store_job_number(te_event_t anEvent, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   uint32_t job_nr = 0;
   bool changed = false;

   ocs::uti::ScopedMutex job_number_lock("job_number_mutex", &job_number_control.job_number_mutex);
   if (job_number_control.changed) {
      job_nr = job_number_control.job_number;
      job_number_control.changed = false;
      changed = true;
   }
   job_number_lock.unlock();

   /* here we got a race condition that can (very unlikely)
      cause concurrent writing of the sequence number file  */
   if (changed) {
      FILE *fp = fopen(SEQ_NUM_FILE, "w");

      if (fp == nullptr) {
         ERROR(MSG_NOSEQFILECREATE_SSS, SGE_OBJ_JOB, SEQ_NUM_FILE, ocs_strerror(errno));
      } else {
         FPRINTF((fp, sge_u32"\n", job_nr));
         FCLOSE(fp);
      }
   }
   DRETURN_VOID;

   FPRINTF_ERROR:
   FCLOSE_ERROR:
   ERROR(MSG_NOSEQFILECLOSE_SSS, SGE_OBJ_JOB, SEQ_NUM_FILE, ocs_strerror(errno));
   DRETURN_VOID;
}

/**
 * @brief The highest job number in the master job list
 *
 * Called during qmaster startup, so that a lost or outdated job number file
 * does not hand out a number of a job that still exists.
 *
 * @return the highest job number, 0 if there is no job
 */
static uint32_t guess_highest_job_number() {
   DENTER(TOP_LAYER);

   uint32_t maxid = 0;

   /* this function is called during qmaster startup and not while it is running,
      we do not need to monitor this lock */

   ocs::uti::ScopedLock global_lock(LOCK_GLOBAL, LOCK_READ);

   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();

   for (const auto jep : master_job_list) {
      maxid = MAX(maxid, jep.get<JB_job_number>());
   }

   global_lock.unlock();

   DRETURN(maxid);
}

/* all modifications are done now verify schedulability */
/** @brief Is there any queue this job could ever run in?
 *
 * Answers `qsub -w`, and rejects at submit time a job that could never be
 * scheduled anywhere rather than leaving it pending forever.
 *
 * @param alpp receives messages for the caller
 * @param jep the job (`JB`)
 * @param[out] trigger receives what has to happen next
 * @param is_modify whether this is a modification rather than a submit
 * @return 0 when a suitable queue exists
 */
int verify_suitable_queues(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::Element<ocs::tom::JB> jep,
                           int *trigger, const bool is_modify) {
   DENTER(TOP_LAYER);

   int verify_mode = jep.get<JB_verify_suitable_queues>();
   bool verify_only = (verify_mode == JUST_VERIFY || verify_mode == POKE_VERIFY) ? true : false;
   const auto master_ckpt_list = ocs::DataStore::master_list<SGE_TYPE_CKPT>();
   const auto master_centry_list = ocs::DataStore::master_list<SGE_TYPE_CENTRY>();
   const auto master_userset_list = ocs::DataStore::master_list<SGE_TYPE_USERSET>();
   const auto master_hgroup_list = ocs::DataStore::master_list<SGE_TYPE_HGROUP>();
   const auto master_cqueue_list = ocs::DataStore::master_list<SGE_TYPE_CQUEUE>();
   // sge_select_parallel_environment() takes the PE list writable
   const auto master_pe_list = ocs::DataStore::master_list_rw<SGE_TYPE_PE>();
   const auto master_ar_list = ocs::DataStore::master_list_rw<SGE_TYPE_AR>();
   const auto master_ehost_list = ocs::DataStore::master_list_rw<SGE_TYPE_EXECHOST>();
   const auto master_rqs_list = ocs::DataStore::master_list_rw<SGE_TYPE_RQS>();

   if (verify_mode == SKIP_VERIFY) {
      DPRINTF("skip expensive verification of schedulability\n");
      DRETURN(0);
   }

   if (verify_only) {
      answer_list_remove_quality(*alpp, ANSWER_QUALITY_INFO);
   }

   /* can happen only from qalter -w ... */
   if (is_modify && job_count_pending_tasks(jep, false) == 0) {
      /* since we can rule out a finished jobs it can be running only */
      answer_list_add(alpp, MSG_JOB_VERIFYRUNNING, STATUS_OK, ANSWER_QUALITY_INFO);
      DRETURN(0);
   }

   {
      ocs::tom::ListPtr<ocs::tom::AN> talp;
      int try_it = 1;
      const char *ckpt_name;
      const auto job_hard_queue_list = job_get_hard_queue_list(jep);
      const char *pe_name = jep.get<JB_pe>();

      sge_assignment_t a{};

      assignment_init(&a, jep, nullptr, nullptr);
      assignment_init_ar(&a, master_ar_list);

      DPRINTF("verify schedulability = %c\n", OPTION_VERIFY_STR[verify_mode]);

      /* checkpointing */
      if ((ckpt_name = jep.get<JB_checkpoint_name>())) {
         if (!(a.ckpt = master_ckpt_list.find_first<CK_name>(ckpt_name))) {
            try_it = 0;
         }
      }

      /* parallel */
      if (try_it) {
         ocs::tom::ConstList<ocs::tom::JG> ar_granted_slots = nullptr;

         if (a.ar_id != 0) {
            if (a.ar) {
               ar_granted_slots = a.ar.get<AR_granted_slots>();
            }
         }

         a.host_list = master_ehost_list;
         a.centry_list = master_centry_list;
         a.acl_list = master_userset_list;
         a.hgrp_list = master_hgroup_list;
         if (jep.get<JB_ar>() == 0) {
            a.rqs_list = master_rqs_list;
         } else {
            a.ar_list = master_ar_list;
         }
         // the global host is an EH element of the host list, host_list_locate() has no typed form
         a.gep = ocs::tom::Element<ocs::tom::EH>::from_typed(host_list_locate(master_ehost_list, SGE_GLOBAL_NAME));
         a.start = DISPATCH_TIME_NOW;
         /* in reservation scheduling mode a non-zero duration always must be defined */
         job_get_duration(&a.duration, jep);
         a.is_job_verify = true;

         if (verify_only) {
            a.monitor_alpp = &talp;
         }

         /* we will assume this time as start time for now assignments */
         a.now = sge_get_gmt64();

         /*
          * Current scheduler code expects all queue instances in a plain list. We use
          * a copy of all queue instances that needs to be free'd explicitely after
          * deciding about assignment. This is because assignment_release() sees
          * queue_list only as a list pointer.
          */
         auto queue_copy = ocs::tom::ListPtr<ocs::tom::QU>::create("");
         a.queue_list = queue_copy.get();

         /* imagine qs is empty */
         if (verify_mode != POKE_VERIFY) {
            sconf_set_qs_state(QS_STATE_EMPTY);
         }

         for (const auto cqueue : master_cqueue_list) {
            const char *cqname = cqueue.get<CQ_name>();

            /* we sort out explicit -q -l requests on queues */
            if (cqueue_match_static(cqname, &a) != DISPATCH_OK) {
               continue;
            }

            for (const auto qinstance : cqueue.get<CQ_qinstances>()) {
               /*
                * When we are in POKE_VERIFY mode (qalter -w p) we may work on
                * a reduced set of queues (the actual status of the cluster).
                * Filter the queues that cannot be used, i.e (ALARM/SUS/DIS/UNK/ERR)
                *
                * Otherwise (qsub -w e|w|v) we assume an empty cluster with all
                * resources available.
                */
               if (verify_mode == POKE_VERIFY) {
                  uint32_t qi_state = qinstance.get<QU_state>();
                  if ((qi_state & QI_CAL_SUSPENDED) ||
                      (qi_state & QI_CAL_DISABLED) ||
                      (qi_state & QI_SUSPENDED) ||
                      (qi_state & QI_SUSPENDED_ON_SUBORDINATE) ||
                      (qi_state & QI_ERROR) ||
                      (qi_state & QI_UNKNOWN) ||
                      (qi_state & QI_DISABLED) ||
                      (qi_state & QI_AMBIGUOUS)
                          ) {
                     schedd_mes_add(a.monitor_alpp, a.monitor_next_run, a.job_id,
                                    SCHEDD_INFO_QUEUENOTAVAIL_, qinstance.get<QU_full_name>());
                     continue;
                  }
               }

               /* we only have to consider requested queues or hosts*/
               if (job_hard_queue_list) {
                  if (qref_list_cq_rejected(job_hard_queue_list, cqname,
                                            qinstance.get<QU_qhostname>(), a.hgrp_list)) {
                     schedd_mes_add(a.monitor_alpp, a.monitor_next_run, a.job_id, SCHEDD_INFO_NOTINHARDQUEUELST_S,
                                    qinstance.get<QU_full_name>());
                     continue;
                  }
               }

               if (ar_granted_slots) {
                  if (!ar_granted_slots.find_first<JG_qname>(qinstance.get<QU_full_name>())) {
                     continue;
                  }
               }

               /* we only have to consider queues containing the requested pe */
               if (pe_name != nullptr) {
                  bool found = false;

                  for (const auto pe_ref : qinstance.get<QU_pe_list>()) {
                     if (pe_name_is_matching(pe_ref.get<ST_name>(), pe_name)) {
                        found = true;
                        break;
                     }
                  }
                  if (!found) {
                     continue;
                  }

               }

               /* add this QIs to the probable list of QIs for the job */
               a.queue_list.push_back(qinstance.clone());
            }
         }

         // in case of running in an AR, we swap resources to the AR state
         sge_ar_swap_resource_lists(a);

         /* check if this job can be actually scheduled */
         if (pe_name) {
            sge_select_parallel_environment(&a, master_pe_list);
         } else {
            sge_sequential_assignment(&a);
         }

         // in case of running in an AR, we swap resources back to the normal state
         sge_ar_swap_resource_lists(a);

         /* stop dreaming */
         if (verify_mode != POKE_VERIFY) {
            sconf_set_qs_state(QS_STATE_FULL);
         }

         queue_copy.reset();
         a.queue_list = nullptr;
      }


      /* consequences */
      if (!try_it || !a.slots) {
         /* copy error msgs from talp into alpp */
         if (verify_only) {
            if (!*alpp) {
               *alpp = ocs::tom::ListPtr<ocs::tom::AN>::create("answer");
            }
            (*alpp)->splice(std::move(talp));
         } else {
            talp.reset();
         }
         if (verify_only) {
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_NOSUITABLEQ_S, MSG_JOB_VERIFYVERIFY);
         } else if (verify_mode == ERROR_VERIFY) {
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_NOSUITABLEQ_S, MSG_JOB_VERIFYERROR);
         } else {
            snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_JOB_NOSUITABLEQ_S, MSG_JOB_VERIFYWARN);
         }

         if (verify_mode == WARNING_VERIFY) {
            answer_list_add(alpp, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_WARNING);
         } else {
            answer_list_add(alpp, SGE_EVENT, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
         }

         if (verify_mode == ERROR_VERIFY) {
            answer_list_remove_quality(*alpp, ANSWER_QUALITY_INFO);
         }

         if (verify_mode != WARNING_VERIFY) {
            assignment_release(&a);
            DRETURN(STATUS_ESEMANTIC);
         }
      }
      talp.reset();
      a.monitor_alpp = nullptr;

      if (verify_only) {
         if (trigger) {
            *trigger |= VERIFY_EVENT;
         }
         if (!a.pe) {
            answer_list_add(alpp, MSG_JOB_VERIFYFOUNDQ, STATUS_OK, ANSWER_QUALITY_INFO);
         } else {
            answer_list_add_sprintf(alpp, STATUS_OK, ANSWER_QUALITY_INFO, MSG_JOB_VERIFYFOUNDSLOTS_I, a.slots);
         }
         assignment_release(&a);
         DRETURN(STATUS_ESEMANTIC);
      }
      assignment_release(&a);
   }

   DRETURN(0);
}

/** @brief Submit a new job as a copy of an existing one
 *
 * What `qsub -clearp` and `qresub` do: the stored job is the template, so the
 * copy inherits everything that was not overridden.
 *
 * @param jep the job to copy from, and the overrides
 * @param alpp receives messages for the caller
 * @param lpp receives the new job
 * @param packet the client request
 * @param task the GDI task being answered
 * @param monitor for monitoring qmaster threads
 * @return STATUS_OK on success, an error status otherwise
 */
int sge_gdi_copy_job(const ocs::tom::Element<ocs::tom::JB> jep, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                     ocs::tom::ListData **lpp, ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   uint32_t seek_jid;
   int ret;
   int dummy_trigger = 0;
   const auto master_job_list = ocs::DataStore::master_list<SGE_TYPE_JOB>();

   if (!jep) {
      CRITICAL(MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   /* seek job */
   seek_jid = jep.get<JB_job_number>();
   DPRINTF("SEEK jobid " sge_u32 " for COPY operation\n", seek_jid);

   const auto old_jep = master_job_list.find_first<JB_job_number>(seek_jid);
   if (!old_jep) {
      ERROR(MSG_SGETEXT_DOESNOTEXIST_SU, SGE_OBJ_JOB, seek_jid);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   /* ensure copy is allowed */
   if (strcmp(packet->user, old_jep.get<JB_owner>()) && !manop_is_manager(packet)) {
      ERROR(MSG_JOB_NORESUBPERMS_SSS, packet->user, packet->host, old_jep.get<JB_owner>());
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(STATUS_EUNKNOWN);
   }

   auto new_jep = old_jep.clone();

   /* read script from old job and reuse it */
   if (new_jep->get<JB_exec_file>() && !JOB_TYPE_IS_BINARY(new_jep->get<JB_type>())) {
      if (!spool_read_script(alpp, seek_jid, new_jep.get())) {
         DRETURN(STATUS_EUNKNOWN);
      }
   }

   job_initialize_id_lists(new_jep.get(), nullptr);

   /* override settings of old job with new settings of jep */
   int lret = mod_job_attributes(packet, new_jep.get(), jep, alpp, &dummy_trigger);
   if (lret != STATUS_OK) {
      DRETURN(lret);
   }

   /* reset the job number. we will get a new one when we add the job */
   new_jep->set<JB_job_number>(0);

   /* call add() method */
   ret = sge_gdi_add_job(new_jep, alpp, lpp, packet, task, monitor);

   DRETURN(ret);
}


/**
 * @brief Write job script
 *
 * The function stores the script of a '-b n' job into a file.
 *
 * @param jobid job id (needed for Dtrace only)
 * @param jep the job
 * @param answer_list receives messages for the caller
 *
 * @return true on success
 *
 * @note MT-NOTE: spool_write_script() is MT safe
 *
 * @see #spool_delete_script, #spool_read_script
 */
bool spool_write_script(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const uint32_t jobid,
                        const ocs::tom::ConstElement<ocs::tom::JB> jep) {
   DENTER(TOP_LAYER);

   bool ret = true;
   dstring buffer = DSTRING_INIT;

   PROF_START_MEASUREMENT(SGE_PROF_JOBSCRIPT);
   /* The whole job object is needed for spooling classic */
   ret = spool_write_object(answer_list, spool_get_default_context(),
                            jep, jobscript_get_key(jep, &buffer),
                            SGE_TYPE_JOBSCRIPT);
   PROF_STOP_MEASUREMENT(SGE_PROF_JOBSCRIPT);
   sge_dstring_free(&buffer);

   DRETURN(ret);
}

/**
 * @brief Read job script
 *
 * The function reads the script of a '-b n' job from file.
 *
 * @param answer_list receives messages for the caller
 * @param jobid job id (needed for Dtrace only)
 * @param jep the job
 *
 * @return true on success
 *
 * @note MT-NOTE: spool_read_script() is MT safe
 *
 * @see #spool_write_script, #spool_delete_script
 */
bool spool_read_script(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const uint32_t jobid,
                       const ocs::tom::Element<ocs::tom::JB> jep) {
   DENTER(TOP_LAYER);

   bool ret = true;
   dstring buffer = DSTRING_INIT;
   PROF_START_MEASUREMENT(SGE_PROF_JOBSCRIPT);
   // the spooling layer reads a job script as an STU element, so the type is known without a check
   auto script_el = ocs::tom::ElementPtr<ocs::tom::STU>::from_typed(
           spool_read_object(answer_list, spool_get_default_context(), SGE_TYPE_JOBSCRIPT,
                             jobscript_get_key(jep, &buffer)));
   PROF_STOP_MEASUREMENT(SGE_PROF_JOBSCRIPT);
   /* The spooled out structure must be restored */
   if (script_el) {
      // the string moves from the script element into the job without a copy
      char *script = const_cast<char *>(script_el->get<STU_name>());
      int len = strlen(script);
      char *previous = jep.exchange<JB_script_ptr>(script);
      // the job owns the string now; what the script element gives back is that string
      static_cast<void>(script_el->exchange<STU_name>(nullptr));
      // the job held no script before; should it have held one, it is freed here instead of leaking
      sge_free(&previous);
      script_el.reset();
      jep.set<JB_script_size>(len);
   } else {
      ret = false;
   }
   sge_dstring_free(&buffer);
   DRETURN(ret);
}


/**
 * @brief Delete job script
 *
 * The function removes the file where the script of a '-b n' job is stored.
 *
 * @param jobid job id (needed for Dtrace only)
 * @param jep the job
 * @param answer_list receives messages for the caller
 *
 * @return true on success
 *
 * @note MT-NOTE: spool_delete_script() is MT safe
 *
 * @see #spool_write_script, #spool_read_script
 */
bool spool_delete_script(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const uint32_t jobid,
                         const ocs::tom::Element<ocs::tom::JB> jep) {
   DENTER(TOP_LAYER);

   bool ret = true;
   dstring buffer = DSTRING_INIT;
   PROF_START_MEASUREMENT(SGE_PROF_JOBSCRIPT);
   ret = spool_delete_object(answer_list, spool_get_default_context(),
                             SGE_TYPE_JOBSCRIPT, jobscript_get_key(jep, &buffer));
   PROF_STOP_MEASUREMENT(SGE_PROF_JOBSCRIPT);
   sge_dstring_free(&buffer);
   jep.set<JB_exec_file>(nullptr);
   jep.set<JB_script_file>(nullptr);
   jep.set<JB_script_size>(0);
   DRETURN(ret);
}


/**
 * @brief Delete the requested tasks of a job, or the whole job
 *
 * @param packet the client request
 * @param alpp receives messages for the caller
 * @param job the job; it may be freed in here, when its last task is buried
 * @param r_start receives the first task id of the range last handled
 * @param r_end receives the last task id of the range last handled
 * @param step receives the step of the range last handled
 * @param ja_structure the task id ranges to delete (RN), an empty list or handle for all tasks
 * @param alltasks receives whether all tasks were requested
 * @param deleted_tasks receives the number of deleted unenrolled tasks
 * @param start_time when the deletion request started, for the deletion time limit
 * @param monitor for monitoring qmaster threads
 * @param forced whether the deletion is forced
 * @param deletion_time_reached receives whether the deletion time limit was reached
 * @return the number of jobs or tasks handled
 */
static int sge_delete_all_tasks_of_job(const ocs::gdi::Packet *packet, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                                       ocs::tom::Element<ocs::tom::JB> job, uint32_t *r_start, uint32_t *r_end,
                                       uint32_t *step, const ocs::tom::ConstList<ocs::tom::RN> ja_structure,
                                       int *alltasks, uint32_t *deleted_tasks, const uint64_t start_time,
                                       monitoring_t *monitor, int forced, bool *deletion_time_reached) {
   DENTER(TOP_LAYER);

   int njobs = 0;
   int deleted_unenrolled_tasks;
   uint32_t task_number = 0;
   uint32_t existing_tasks;
   ocs::tom::ListPtr<ocs::tom::RN> range_list;
   uint32_t job_number = job.get<JB_job_number>();
   const auto master_cqueue_list = ocs::DataStore::master_list<SGE_TYPE_CQUEUE>();
   const auto master_pe_list = ocs::DataStore::master_list<SGE_TYPE_PE>();
   uint64_t max_job_deletion_time = sge_gmt32_to_gmt64(mconf_get_max_job_deletion_time());
   bool get_enable_forced_qdel_if_unknown = mconf_get_enable_forced_qdel_if_unknown();
   bool simulate_execds = mconf_get_simulate_execds();
   /* CS-1908: when both retention tunables are 0 the feature is off and
    * sge_commit_job(_EE) buries the ja_task (and the JB, if last enrolled)
    * inline as before — the `job` element passed to sge_commit_job may be
    * freed on return. When retention is on, sge_commit_job leaves the JAT
    * on JB_ja_tasks with JAT_status == JFINISHED and the JB is not touched.
    * Snapshot the effective mode here so the qdel loop can decide whether
    * the ja_task was buried WITHOUT dereferencing the possibly-freed
    * `job` element after the commit. */
   bool retention_enabled = (mconf_get_finished_jobs_keep_time() > 0 || mconf_get_finished_jobs_max() > 0);

   /*
    * Repeat until all requested taskid ranges are handled
    */
   auto rn = ja_structure.front();
   do {
      int showmessage = 0;
      uint32_t enrolled_start = 0;
      uint32_t enrolled_end = 0;
      uint32_t unenrolled_start = 0;
      uint32_t unenrolled_end = 0;

      /*
       * delete tasks or the whole job?
       * if ja_structure not empty delete specified tasks
       * otherwise delete whole job
       */
      unenrolled_start = job_get_smallest_unenrolled_task_id(job);
      unenrolled_end = job_get_biggest_unenrolled_task_id(job);
      enrolled_start = job_get_smallest_enrolled_task_id(job);
      enrolled_end = job_get_biggest_enrolled_task_id(job);

      if (rn) {
         *r_start = rn.get<RN_min>();
         *r_end = rn.get<RN_max>();

         *step = rn.get<RN_step>();
         if (!(*step)) {
            *step = 1;
         }

         if (*r_start > unenrolled_start) {
            unenrolled_start = (*r_start);
         } else {
            uint32_t temp_start;

            /* we have to figure out the first task we can delete and we do want     */
            /* to start with the first existing task. For that, we compute:          */
            /*                                                                       */
            /* - the delta between the requested task id and the first existing one  */
            /* - we devide the delta by the step size, to get the number of steps we */
            /*   need ot get there.                                                  */
            /* - the number of steps multiplied by the step size + the start value   */
            /*   will get us the first task, or a very close. If we just right befor */
            /*   it, we add another step to get there.                               */
            temp_start = ((unenrolled_start - (*r_start)) / (*step)) * (*step) + (*r_start);

            if (temp_start < unenrolled_start) {
               unenrolled_start = temp_start + (*step);
            } else {
               unenrolled_start = temp_start;
            }
         }

         unenrolled_end = std::min(*r_end, unenrolled_end);


         if ((*r_start) > enrolled_start) {
            enrolled_start = *r_start;
         } else {
            uint32_t temp_start;

            temp_start = ((enrolled_start - *r_start) / (*step)) * (*step) + (*r_start);

            if (temp_start < enrolled_start) {
               enrolled_start = temp_start + (*step);
            } else {
               enrolled_start = temp_start;
            }
         }

         enrolled_end = std::min(*r_end, enrolled_end);

         *alltasks = 0;
      } else {
         *step = 1;
         *alltasks = 1;
      }

      DPRINTF("Request: alltasks = %d, start = %d, end = %d, step = %d\n",
              *alltasks, *r_start, *r_end, *step);
      DPRINTF("unenrolled ----> start = %d, end = %d, step = %d\n",
              unenrolled_start, unenrolled_end, *step);
      DPRINTF("enrolled   ----> start = %d, end = %d, step = %d\n",
              enrolled_start, enrolled_end, *step);

      showmessage = 0;

      /*
       * Delete all unenrolled pending tasks
       */
      deleted_unenrolled_tasks = 0;
      *deleted_tasks = 0;
      existing_tasks = job_get_ja_tasks(job);

      if (*alltasks == 1 && existing_tasks == 0) {
         /*
          * This job has no pending and no running tasks.
          */
         const auto tmp_task = job_get_ja_task_template_pending(job, task_number);

         sge_commit_job(job, tmp_task, ocs::tom::Element<ocs::tom::JR>(), COMMIT_ST_FINISHED_FAILED,
                        COMMIT_UNENROLLED_TASK | COMMIT_NEVER_RAN, monitor, packet->gdi_session);

         INFO(MSG_JOB_DELETEX_SSU, packet->user, SGE_OBJ_JOB, job_number);
         answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
         njobs++;
         continue;
      }

      for (task_number = unenrolled_start;
           task_number <= unenrolled_end;
           task_number += *step) {
         bool is_defined;

         is_defined = job_is_ja_task_defined(job, task_number);

         if (is_defined && !job_is_enrolled(job, task_number)) {
            const auto tmp_task = job_get_ja_task_template_pending(job, task_number);

            (*deleted_tasks)++;

            ocs::ReportingFileWriter::create_job_logs(nullptr, sge_get_gmt64(), JL_DELETED,
                                                      packet->user, packet->host,
                                                      ocs::tom::ConstElement<ocs::tom::JR>(), job, tmp_task,
                                                      ocs::tom::ConstElement<ocs::tom::PET>(), MSG_LOG_DELETED);
            sge_commit_job(job, tmp_task, ocs::tom::Element<ocs::tom::JR>(), COMMIT_ST_FINISHED_FAILED,
                           COMMIT_NO_SPOOLING | COMMIT_UNENROLLED_TASK | COMMIT_NEVER_RAN, monitor,
                           packet->gdi_session);
            deleted_unenrolled_tasks = 1;
            showmessage = 1;
            if (!*alltasks && showmessage) {
               range_list_insert_id(range_list, nullptr, task_number);
            }
         }
      }

      if (deleted_unenrolled_tasks) {
         if (existing_tasks > *deleted_tasks) {
            dstring buffer = DSTRING_INIT;
            /* write only the common part - pass only the jobid, no jatask or petask id */
            ocs::tom::ListPtr<ocs::tom::AN> answer_list;
            spool_write_object(&answer_list, spool_get_default_context(),
                               job, job_get_job_key(job_number, &buffer),
                               SGE_TYPE_JOB);
            answer_list_output(&answer_list);
            sge_dstring_free(&buffer);
         }
      }

      /*
       * Delete enrolled ja tasks
       *
       * CS-1239 hazard: sge_commit_job(COMMIT_ST_FINISHED_FAILED_EE) and the
       * forced get_rid_of_job_due_to_qdel() path both synchronously bury the
       * ja_task. When the last enrolled ja_task is buried, sge_bury_job()
       * removes the whole `job` element from the master job list; any further
       * dereference of `job` (including by the outer do-while head at
       * job_get_smallest_unenrolled_task_id() etc.) would be UAF. Track the
       * remaining enrolled count and bail out when it hits zero.
       */
      if (existing_tasks > *deleted_tasks) {
         uint32_t remaining_enrolled = job_get_enrolled_ja_tasks(job);
         for (task_number = enrolled_start;
              task_number <= enrolled_end && remaining_enrolled > 0;
              task_number += *step) {
            int is_defined = job_is_ja_task_defined(job, task_number);

            if (is_defined) {
               const auto tmp_task = job.get<JB_ja_tasks>().find_first<JAT_task_number>(task_number);

               if (!tmp_task) {
                  /* ja task does not exist anymore - ignore silently */
                  continue;
               }

               njobs++;

               /*
                * if ENABLE_FORCED_QDEL_IF_UNKNOWN is enabled and a user send a qdel (not forced)
                * then we will handle it as a forced request if the job (master-task) is running
                * on a host in unknown state.
                */
               if (get_enable_forced_qdel_if_unknown) {
                  const auto gdil_ep = tmp_task.get<JAT_granted_destin_identifier_list>().front();

                  if (gdil_ep) {
                     const auto qinstance =
                             cqueue_list_locate_qinstance(master_cqueue_list, gdil_ep.get<JG_qname>());

                     if (qinstance) {
                        /*
                         * is the queue (=host) in unknown state, then make the qdel request a forced request
                         * otherwise check if we have a tight pe job. in that case a pe slave tasks will be tagged
                         * where the corresponding execution node can't be contacted so that a regular
                         * qdel will delete the job (code part of the qmaster<->execd protocol)
                         */
                        if (qinstance_state_is_unknown(qinstance)) {
                           INFO(MSG_JOB_CHGFORCED_UU, job_number, task_number);
                           forced = true;
                        } else {
                           if (job_is_tight_parallel(job, master_pe_list)) {
                              for (const auto pe_task : tmp_task.get<JAT_task_list>()) {
                                 const auto pe_gdil_ep =
                                         pe_task.get<PET_granted_destin_identifier_list>().front();

                                 if (pe_gdil_ep) {
                                    const auto pe_qinstance = cqueue_list_locate_qinstance(
                                            master_cqueue_list, pe_gdil_ep.get<JG_qname>());

                                    if (pe_qinstance && qinstance_state_is_unknown(pe_qinstance)) {
                                       pe_task.set<PET_do_contact>(false);
                                    }
                                 }
                              }
                           }
                        }
                     }
                  }
               }

               /*
                * if task is already in status deleted and was signaled
                * only recently and deletion is not forced, do nothing
                */
               if ((tmp_task.get<JAT_status>() & JFINISHED) ||
                   (simulate_execds && tmp_task.get<JAT_state>() & JDELETED) ||
                   (tmp_task.get<JAT_state>() & JDELETED &&
                    tmp_task.get<JAT_pending_signal_delivery_time>() > sge_get_gmt64() &&
                    !forced)) {
                  INFO(MSG_JOB_ALREADYDELETED_U, job_number);
                  answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
                  continue;
               }

               /* If job has large array of tasks, and time to delete the array
                * of jobs is greater than MAX_JOB_DELETION_TIME, break out of
                * qdel and delete remaining jobs later
                */
               if ((njobs > 0 || (*deleted_tasks) > 0) && ((sge_get_gmt64() - start_time) > max_job_deletion_time)) {
                  INFO(MSG_JOB_DISCONTTASKTRANS_SUU, packet->user, job_number, task_number);
                  answer_list_add(alpp, SGE_EVENT, STATUS_OK_DOAGAIN, ANSWER_QUALITY_INFO);
                  *deletion_time_reached = true;
                  DRETURN(njobs);
               }

               ocs::ReportingFileWriter::create_job_logs(nullptr, sge_get_gmt64(), JL_DELETED,
                                                         packet->user, packet->host,
                                                         ocs::tom::ConstElement<ocs::tom::JR>(), job, tmp_task,
                                                         ocs::tom::ConstElement<ocs::tom::PET>(), MSG_LOG_DELETED);

               /* remember who deleted the job - added to the accounting record later */
               job_set_deleted_by(tmp_task, packet->user, packet->host);

               bool ja_task_buried = false;
               if (tmp_task.get<JAT_master_queue>() && is_pe_master_task_send(tmp_task)) {
                  job_ja_task_send_abort_mail(job, tmp_task, packet->user, packet->host, nullptr);
                  get_rid_of_job_due_to_qdel(job, tmp_task, alpp, packet->user, forced, monitor,
                                             packet->gdi_session);
                  /* get_rid_of_job_due_to_qdel only buries on the forced paths;
                   * the unforced paths just register the job for deletion. */
                  ja_task_buried = forced;
               } else {
                  sge_commit_job(job, tmp_task, ocs::tom::Element<ocs::tom::JR>(), COMMIT_ST_FINISHED_FAILED_EE,
                                 COMMIT_DEFAULT | COMMIT_NEVER_RAN, monitor, packet->gdi_session);
                  /* CS-1908: retention-off preserves pre-9.2 semantics
                   * (sge_commit_job buries the ja_task and may free `job`);
                   * retention-on leaves the ja_task on JB_ja_tasks as
                   * JFINISHED and `job` untouched. We must not dereference
                   * `job` or `tmp_task` here — they may be freed under
                   * retention-off — so use the config snapshot taken at
                   * function entry to decide the outcome. */
                  ja_task_buried = !retention_enabled;
                  showmessage = 1;
                  if (!*alltasks && showmessage) {
                     range_list_insert_id(range_list, nullptr, task_number);
                  }
               }

               if (ja_task_buried && --remaining_enrolled == 0) {
                  /* Last enrolled ja_task buried -> `job` element has been
                   * removed from the master job list and is no longer valid.
                   * Under CS-1908 retention this branch does not fire because
                   * ja_task_buried is false when the JAT stays retained. */
                  job = nullptr;
                  break;
               }
            } else { ; /* Task did never exist! - Ignore silently */
            }
         }
      }

      if (range_list && showmessage) {
         if (range_list_get_number_of_ids(range_list.get()) > 1) {
            dstring tid_string = DSTRING_INIT;

            range_list_sort_uniq_compress(range_list.get(), nullptr, true);
            range_list_print_to_string(range_list.get(), &tid_string, false, false, false);
            INFO(MSG_JOB_DELETETASKS_SSU, packet->user, sge_dstring_get_string(&tid_string), job_number);
            sge_dstring_free(&tid_string);
         } else {
            uint32_t task_id = range_list_get_first_id(range_list.get(), nullptr);

            INFO(MSG_JOB_DELETETASK_SUU, packet->user, job_number, task_id);
         }
         answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      }

      if ((*alltasks) && showmessage) {
         get_rid_of_schedd_job_messages(job_number);
         INFO(MSG_JOB_DELETEX_SSU, packet->user, SGE_OBJ_JOB, job_number);
         answer_list_add(alpp, SGE_EVENT, STATUS_OK, ANSWER_QUALITY_INFO);
      }

      if ((njobs > 0 || (*deleted_tasks) > 0) && ((sge_get_gmt64() - start_time) > max_job_deletion_time)) {
         INFO(MSG_JOB_DISCONTINUEDTRANS_SU, packet->user, job_number);
         answer_list_add(alpp, SGE_EVENT, STATUS_OK_DOAGAIN, ANSWER_QUALITY_INFO);
         *deletion_time_reached = true;
         DRETURN(njobs);
      }

      /* If the enrolled-ja_task loop above buried the last task, `job` was
       * removed from the master job list and is dangling; the next pass of
       * the do-while would call job_get_smallest_unenrolled_task_id(job)
       * on freed memory. Remaining range entries (if any) belong to a job
       * that no longer exists, so stop here. */
      if (!job) {
         break;
      }

      rn = rn.next();
   } while (rn);

   /* free task id range list of this iteration */
   range_list.reset();

   DRETURN(njobs);
}

/**
 * @brief Verify the JB_project of a job
 *
 * Does verifications on the JB_project field of a job.
 * Is called when qmaster gets a new job (sge_gdi_add_job),
 * or when a job is modified (sge_gdi_mod_job).
 * Verifies the project:
 *    - global config projects/xprojects
 *    - enforce_project
 *    - exists in project list
 *
 * @param job the job containing JB_project
 * @param alpp answer list to pass back error messages
 * @param user job owner / job submitter
 * @param group job owners group
 * @param grp_list see the brief above
 *
 * @return STATUS_OK on success, else STATUS_* error code
 *
 * @note MT-NOTE: job_verify_project() is MT safe, if caller holds the global lock.
 */
int
job_verify_project(const ocs::tom::ConstElement<ocs::tom::JB> job, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                   const char *user, const char *group, const ocs::tom::ConstList<ocs::tom::ST> grp_list) {
   DENTER(TOP_LAYER);

   int ret = STATUS_OK;
   const char *project = job.get<JB_project>();
   const auto projects = mconf_get_projects();
   const auto master_userset_list = ocs::DataStore::master_list<SGE_TYPE_USERSET>();
   const auto master_project_list = ocs::DataStore::master_list<SGE_TYPE_PROJECT>();

   /* job requests a project, verify existance, access rights, ... */
   if (project != nullptr) {
      /* make sure the requested project exists at all */
      const auto pep = master_project_list.find_first<PR_name>(project);
      if (!pep) {
         ERROR(MSG_JOB_PRJUNKNOWN_S, project);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         ret = STATUS_EUNKNOWN;
      }

      if (ret == STATUS_OK) {
         /* ensure user belongs to this project */
         if (!sge_has_access_(user, group, grp_list, pep.get<PR_acl>(), pep.get<PR_xacl>(),
                              master_userset_list)) {
            ERROR(MSG_SGETEXT_NO_ACCESS2PRJ4USER_SS, project, user);
            answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            ret = STATUS_EUNKNOWN;
         }
      }

      if (ret == STATUS_OK) {
         /* verify project can use SGE cluster according to global config projects/xprojects */
         const auto xprojects = mconf_get_xprojects();

         if ((xprojects && xprojects->find_first<PR_name>(project)) ||
             (projects && !projects->find_first<PR_name>(project))) {
            ERROR(MSG_JOB_PRJNOSUBMITPERMS_S, project);
            answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            ret = STATUS_EUNKNOWN;
         }
      }
   } else {
      /*
       * job does not request a project - verify project enforcement
       *
       * when we have a projects list in the global config,
       * every job *must* request a project
       */
      if (!projects->empty()) {
         ERROR(SFNMAX, MSG_JOB_PRJREQUIRED);
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         ret = STATUS_EUNKNOWN;
      }

      if (ret == STATUS_OK) {
         const std::optional<std::string> enforce_project = mconf_get_enforce_project();

         if (enforce_project && strcasecmp(enforce_project->c_str(), "true") == 0) {
            ERROR(SFNMAX, MSG_SGETEXT_NO_PROJECT);
            answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
            ret = STATUS_EUNKNOWN;
         }
      }
   }

   DRETURN(ret);
}

/*
* NOTES
*     MT-NOTE: reporting_get_job_log_name() is MT-safe
*/
/** @brief The name a job log event is recorded under
 * @param type the event
 * @return its name
 */
const char *
get_job_log_name(const job_log_t type) {
   const char *ret;

   switch (type) {
      case JL_UNKNOWN:
         ret = MSG_JOBLOG_ACTION_UNKNOWN;
         break;
      case JL_PENDING:
         ret = MSG_JOBLOG_ACTION_PENDING;
         break;
      case JL_SENT:
         ret = MSG_JOBLOG_ACTION_SENT;
         break;
      case JL_RESENT:
         ret = MSG_JOBLOG_ACTION_RESENT;
         break;
      case JL_DELIVERED:
         ret = MSG_JOBLOG_ACTION_DELIVERED;
         break;
      case JL_RUNNING:
         ret = MSG_JOBLOG_ACTION_RUNNING;
         break;
      case JL_SUSPENDED:
         ret = MSG_JOBLOG_ACTION_SUSPENDED;
         break;
      case JL_UNSUSPENDED:
         ret = MSG_JOBLOG_ACTION_UNSUSPENDED;
         break;
      case JL_HELD:
         ret = MSG_JOBLOG_ACTION_HELD;
         break;
      case JL_RELEASED:
         ret = MSG_JOBLOG_ACTION_RELEASED;
         break;
      case JL_RESTART:
         ret = MSG_JOBLOG_ACTION_RESTART;
         break;
      case JL_MIGRATE:
         ret = MSG_JOBLOG_ACTION_MIGRATE;
         break;
      case JL_DELETED:
         ret = MSG_JOBLOG_ACTION_DELETED;
         break;
      case JL_FINISHED:
         ret = MSG_JOBLOG_ACTION_FINISHED;
         break;
      case JL_ERROR:
         ret = MSG_JOBLOG_ACTION_ERROR;
         break;
      default:
         ret = "!!!! unknown job state !!!!";
         break;
   }

   return ret;
}

/**
 * @brief Debits or undebits consumable resources for a job array task
 *
 * This function performs resource debiting (or undebiting when factor is -1) for a running
 * job array task. It updates consumable resource availability in:
 * - Global and execution hosts
 * - Queue instances
 * - Resource quota sets (RQS)
 * - Advance reservations (AR) if the job runs in an AR
 *
 * The function processes all granted destination identifiers (queue assignments) for the
 * job array task and debits/undebits the allocated slots from each resource container.
 * Events are generated for modified objects to notify event clients.
 *
 * @param[in] job The job object (JB) containing the job array task
 * @param[in] ja_task The job array task (JAT) for which to debit/credit resources
 * @param[out] answer_list Pointer to answer list for error messages and reporting records
 * @param gdi_session the session the change belongs to
 * @param[in] factor Multiplication factor: 1 for debiting (default), -1 for undebiting
 *
 * @return true; no path reports a failure so far (critical errors abort in debug builds)
 *
 * @note Thread-safe: Requires the global lock to be held by the caller
 * @todo Optionally also debit from PE? Not needed for -when now, but when we want to use
 *       the function in other places
 * @todo Check the ja_task state? It could be an enrolled pending ja_task after re-scheduling
 *
 * @see job_ja_task_undebit()
 * @see job_redebit()
 */
bool
job_ja_task_debit(const ocs::tom::ConstElement<ocs::tom::JB> job, const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                  ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const uint32_t gdi_session, const int factor = 1) {
   DENTER(TOP_LAYER);

   bool ret = true;
   uint64_t now = sge_get_gmt64();

   // the hosts, queues, resource quotas and advance reservations are debited, so their lists are taken writable
   const auto master_ar_list = ocs::DataStore::master_list_rw<SGE_TYPE_AR>();
   const auto master_centry_list = ocs::DataStore::master_list<SGE_TYPE_CENTRY>();
   const auto master_cqueue_list = ocs::DataStore::master_list_rw<SGE_TYPE_CQUEUE>();
   const auto master_exechost_list = ocs::DataStore::master_list<SGE_TYPE_EXECHOST>();
   const auto master_hgroup_list = ocs::DataStore::master_list<SGE_TYPE_HGROUP>();
   const auto master_rqs_list = ocs::DataStore::master_list_rw<SGE_TYPE_RQS>();
   const auto master_userset_list = ocs::DataStore::master_list<SGE_TYPE_USERSET>();

   uint32_t job_id = job.get<JB_job_number>();

   // host_list_locate() has no typed form; it finds EH elements of the host list
   const auto global_host_ep =
           ocs::tom::Element<ocs::tom::EH>::from_typed(host_list_locate(master_exechost_list, SGE_GLOBAL_NAME));
   const auto pe = ja_task.get<JAT_pe_object>();
   bool do_per_global_host_booking = true;

   uint32_t ar_id = job.get<JB_ar>();
   ocs::tom::Element<ocs::tom::AR> ar = nullptr;
   ocs::tom::Element<ocs::tom::EH> ar_global_host = nullptr;
   if (ar_id != 0) {
      ar = master_ar_list.find_first<AR_id>(ar_id);
      if (!ar) {
         CRITICAL(MSG_CONFIG_CANTFINDARXREFERENCEDINJOBY_UU, ar_id, job_id);
#if defined (ENABLE_DEBUG_CHECKS)
         ocs::TerminationManager::trigger_abort();
#endif
      } else {
         ar_global_host = ar.find_first_in_rw<AR_reserved_hosts, EH_name>(SGE_GLOBAL_NAME);
      }
   }

   bool master_task = true;
   const char *last_hostname = nullptr;
   for (const auto gdil_ep : ja_task.get<JAT_granted_destin_identifier_list>()) {
      const char *queue_name = gdil_ep.get<JG_qname>();
      const auto queue = cqueue_list_locate_qinstance(master_cqueue_list, queue_name);
      if (!queue) {
         CRITICAL(MSG_CONFIG_CANTFINDQUEUEXREFERENCEDINJOBY_SU, queue_name, job_id);
#if defined (ENABLE_DEBUG_CHECKS)
         ocs::TerminationManager::trigger_abort();
#endif
      } else {
         const auto granted_resources_list = ja_task.get<JAT_granted_resources_list>();
         const char *queue_hostname = queue.get<QU_qhostname>();
         bool do_per_host_booking = host_do_per_host_booking(&last_hostname, queue_hostname);
         int slots = gdil_ep.get<JG_slots>() * factor;

         /* debit consumable resources from global host */
         if (debit_host_consumable(job, ja_task, granted_resources_list, pe, global_host_ep, master_centry_list, slots,
                                   master_task, do_per_global_host_booking, nullptr) > 0) {
            /* this info is not spooled */
            sge_add_event(0, sgeE_EXECHOST_MOD, 0, 0,
                          SGE_GLOBAL_NAME, nullptr, nullptr, global_host_ep, gdi_session);
            ocs::ReportingFileWriter::create_host_consumable_records(answer_list, global_host_ep, job, now);
         }
         const auto host =
                 ocs::tom::Element<ocs::tom::EH>::from_typed(host_list_locate(master_exechost_list, queue_hostname));
         if (host) {
            if (debit_host_consumable(job, ja_task, granted_resources_list, pe, host, master_centry_list, slots,
                                      master_task, do_per_host_booking, nullptr) > 0) {
               /* this info is not spooled */
               sge_add_event(0, sgeE_EXECHOST_MOD, 0, 0,
                             queue_hostname, nullptr, nullptr, host, gdi_session);
               ocs::ReportingFileWriter::create_host_consumable_records(answer_list, host, job, now);
            }
         }
         qinstance_debit_consumable(queue, job, pe, master_centry_list, slots, master_task,
                                    do_per_host_booking, nullptr);
         ocs::ReportingFileWriter::create_queue_consumable_records(answer_list, host, queue, job, now);
         /* this info is not spooled */
         qinstance_add_event(queue, sgeE_QINSTANCE_MOD, gdi_session);

         if (ar_id == 0) {
            /* debit resource quota set */
            for (const auto rqs : master_rqs_list) {
               if (rqs_debit_consumable(rqs, job, gdil_ep, pe, master_centry_list, master_userset_list,
                                        master_hgroup_list, slots, master_task, do_per_host_booking) > 0) {
                  /* this info is not spooled */
                  sge_add_event(0, sgeE_RQS_MOD, 0, 0, rqs.get<RQS_name>(), nullptr, nullptr, rqs,
                                gdi_session);
               }
            }
         } else if (ar) {
            /* debit in advance reservation */
            int bookings = 0;
            const auto ar_queue = ar.find_first_in_rw<AR_reserved_queues, QU_full_name>(queue_name);
            if (ar_queue) {
               bookings += qinstance_debit_consumable(ar_queue, job, pe, master_centry_list, slots, master_task,
                                                      do_per_host_booking, nullptr) > 0;
            }
            if (ar_global_host) {
               bookings += debit_host_consumable(job, ja_task, granted_resources_list, pe, ar_global_host,
                                                 master_centry_list, slots, master_task, do_per_global_host_booking,
                                                 nullptr) > 0;
            }
            const auto ar_host = ar.find_first_in_rw<AR_reserved_hosts, EH_name>(queue_hostname);
            if (ar_host) {
               bookings += debit_host_consumable(job, ja_task, granted_resources_list, pe, ar_host, master_centry_list,
                                                 slots, master_task, do_per_host_booking, nullptr) > 0;
            }
            if (bookings > 0) {
               DSTRING_STATIC(buffer, 32);
               /* this info is not spooled */
               sge_dstring_sprintf(&buffer, sge_u32, ar_id);
               sge_add_event(0, sgeE_AR_MOD, ar_id, 0, sge_dstring_get_string(&buffer), nullptr, nullptr, ar,
                             gdi_session);
            }
         }
      }
      master_task = false;
      do_per_global_host_booking = false;
   }

   DRETURN(ret);
}

/**
 * @brief Undebits consumable resources for a job array task
 *
 * This is a convenience wrapper around job_ja_task_debit() that credits back
 * (undebits) consumable resources previously debited for a job array task.
 * It calls job_ja_task_debit() with a factor of -1 to reverse the debiting.
 *
 * This function is typically used when:
 * - A job's resource requests are reduced with qalter -when now
 * - Resources need to be freed before re-debiting with new amounts
 *
 * @param[in] job The job object (JB) containing the job array task
 * @param[in] ja_task The job array task (JAT) for which to credit resources
 * @param[out] answer_list Pointer to answer list for error messages and reporting records
 * @param[in] gdi_session the session the change belongs to
 *
 * @return the result of job_ja_task_debit(), true so far
 *
 * @note Thread-safe: Requires the global lock to be held by the caller
 *
 * @see job_ja_task_debit()
 * @see job_redebit()
 */
bool
job_ja_task_undebit(const ocs::tom::ConstElement<ocs::tom::JB> job, const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                    ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const uint32_t gdi_session) {
   DENTER(TOP_LAYER);
   DRETURN(job_ja_task_debit(job, ja_task, answer_list, gdi_session, -1));
}

/**
 * @brief Re-debits consumable resources after job modification with -when now
 *
 * This function handles the re-debiting of consumable resources when a running job's
 * resource requests are modified using qalter -when now. It performs a two-step process:
 * 1. Undebits (credits back) resources using the old job's resource requests
 * 2. Debits resources using the new job's modified resource requests
 *
 * This ensures that the resource accounting remains consistent when resource requests
 * are decreased (e.g., reducing the number of licenses or memory requested).
 *
 * Debiting cannot fail: job_ja_task_debit() and job_ja_task_undebit() return true on every path (or abort on
 * critical errors in debug builds), so there is nothing to report and no caller needs a rollback (CS-3375).
 *
 * @param[in] old_job The job object (JB) with original resource requests
 * @param[in] new_job The job object (JB) with modified resource requests
 * @param[out] answer_list Pointer to answer list for error messages and reporting records
 * @param gdi_session the session the change belongs to
 *
 * @note Thread-safe: Requires the global lock to be held by the caller
 * @note This function processes all job array tasks (JB_ja_tasks) of the job
 *
 * @see job_ja_task_debit()
 * @see job_ja_task_undebit()
 * @see has_invalid_consumable_changes()
 */
static void
job_redebit(const ocs::tom::ConstElement<ocs::tom::JB> old_job, const ocs::tom::ConstElement<ocs::tom::JB> new_job,
            ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const uint32_t gdi_session) {
   DENTER(TOP_LAYER);

   // undebit old job
   for (const auto ja_task : old_job.get<JB_ja_tasks>()) {
      if (ja_task_is_running(ja_task)) {
         job_ja_task_undebit(old_job, ja_task, answer_list, gdi_session);
      }
   }

   // debit new job
   for (const auto ja_task : new_job.get<JB_ja_tasks>()) {
      if (ja_task_is_running(ja_task)) {
         job_ja_task_debit(new_job, ja_task, answer_list, gdi_session);
      }
   }

   DRETURN_VOID;
}
