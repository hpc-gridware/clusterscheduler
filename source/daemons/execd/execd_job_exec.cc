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
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *   Copyright: 2001 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2011-2012 Univa Corporation
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Handling qmaster's request to start a job, as master or as slave host
 */
#include <cerrno>
#include <climits>
#include <pwd.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <string>

#include "uti/ocs_Bits.h"
#include "uti/ocs_string_format.h"
#include "uti/ocs_Systemd.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/sge_hostname.h"
#include "uti/sge_io.h"
#include "uti/sge_log.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/ocs_PriorityData.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_pe_task.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "sgeobj/sge_var.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_ckpt.h"
#include "sgeobj/sge_report.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_AN.h"
#include "sgeobj/tom/ocs_tom_CK.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_JR.h"
#include "sgeobj/tom/ocs_tom_PA.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_PET.h"
#include "sgeobj/tom/ocs_tom_PETR.h"
#include "sgeobj/tom/ocs_tom_PN.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_VA.h"


#include "spool/classic/read_write_job.h"

#include "execd.h"
#include "ocs_execd_systemd.h"
#include "reaper_execd.h"
#include "job_report_execd.h"
#include "execd_job_exec.h"
#include "exec_job.h"
#include "execution_states.h"
#include "get_path.h"
#include "msg_common.h"
#include "msg_execd.h"
#include "tom/ocs_PackCore.h"

extern volatile int jobs_to_start;

static int handle_job(ocs::tom::ElementPtr<ocs::tom::JB> &owned_job, ocs::tom::Element<ocs::tom::JAT> jatep,
                      int slave);
static int handle_task(ocs::tom::ConstElement<ocs::tom::PETR> petrep, char *commproc, char *host, u_short id,
                       sge_pack_buffer *apb);

/** @brief Handle qmaster's request to start a job on this host
 * @param aMsg the received message
 * @param apb the buffer the answer is packed into
 * @param from_qmaster whether the request came from qmaster rather than from a peer execd
 * @return 0 on success
 */
int do_job_exec(ocs::gdi::ClientServerBase::struct_msg_t *aMsg, sge_pack_buffer *apb, bool from_qmaster) {
   DENTER(TOP_LAYER);

   int ret = 1;

   /* if request comes from qmaster: start a job
    * else it is a request to start a pe task
    */
   if (from_qmaster) {
      // raw out parameters of object_unpack_elem_verify() and of the answer list functions
      ocs::tom::ElementData *job_raw = nullptr;
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;


      if (!object_unpack_elem_verify(&answer_list, &(aMsg->buf), &job_raw, ocs::tom::JB::descriptor.e)) {
         answer_list_output(&answer_list);
         ERROR(SFNMAX, MSG_COM_UNPACKJOB);
         DRETURN(0);
      }
      // freed when leaving this block, unless handle_job() put it into the job list
      ocs::tom::ElementPtr<ocs::tom::JB> job(job_raw);

      if (!job_verify_execd_job(*job, &answer_list, component_get_qualified_hostname())) {
         const char *err_str = ocs::tom::ConstList<ocs::tom::AN>(answer_list).front().get<AN_text>();
         const auto ja_task = job->get<JB_ja_tasks>().front();

         /* set the job into error state */
         execd_job_start_failure(*job, ja_task, nullptr, err_str, GFSTATE_JOB);

         /* error output to messages file, cleanup */
         answer_list_output(&answer_list);
         ERROR(MSG_EXECD_INVALIDJOBREQUEST_SS, aMsg->snd_name, aMsg->snd_host);
         DRETURN(0);
      }

      /* we expect one jatask to start per request */
      const auto ja_task = job->get<JB_ja_tasks>().front();
      if (ja_task) {
         DPRINTF("new job %ld.%ld\n", (long) job->get<JB_job_number>(),
                 (long) ja_task.get<JAT_task_number>());
         ret = handle_job(job, ja_task, 0);
      }
   } else {
      /* start a pe task */
      // raw out parameters of object_unpack_elem_verify() and of the answer list functions
      ocs::tom::ElementData *petrep_raw = nullptr;
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;

      if (!object_unpack_elem_verify(&answer_list, &(aMsg->buf), &petrep_raw, ocs::tom::PETR::descriptor.e)) {
         answer_list_output(&answer_list);
         ERROR(SFNMAX, MSG_COM_UNPACKJOB);
         DRETURN(0);
      }
      const ocs::tom::ElementPtr<ocs::tom::PETR> petrep(petrep_raw);

      if (!pe_task_verify_request(*petrep, &answer_list)) {
         answer_list_output(&answer_list);
         ERROR(MSG_EXECD_INVALIDTASKREQUEST_SS, aMsg->snd_name, aMsg->snd_host);
         DRETURN(0);
      }

      DPRINTF("new pe task for job: %ld.%ld\n", (long) petrep->get<PETR_jobid>(),
              (long) petrep->get<PETR_jataskid>());

      ret = handle_task(*petrep, aMsg->snd_name, aMsg->snd_host, aMsg->snd_id, apb);
   }

   if (ret == 0) {
      jobs_to_start = 1;
   }

   DRETURN(0);
}

/** @brief Handle the request to prepare this host as a slave of a parallel job
 *
 * A slave host holds the job's slots and runs its PE tasks, but the master
 * host is the one that starts the job script.
 *
 * @param aMsg the received message
 * @return 0 on success
 */
int do_job_slave(ocs::gdi::ClientServerBase::struct_msg_t *aMsg) {
   DENTER(TOP_LAYER);

   // raw out parameters of object_unpack_elem_verify() and of the answer list functions
   ocs::tom::ElementData *jelem_raw = nullptr;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   /*
   ** the check if the request has admin/root credentials is done by
   ** the dispatcher in authorize_dpe()
   ** so no additional check needed here like in execd_job_exec()
   */

   /* ------- job */
   if (!object_unpack_elem_verify(&answer_list, &(aMsg->buf), &jelem_raw, ocs::tom::JB::descriptor.e)) {
      answer_list_output(&answer_list);
      ERROR(SFNMAX, MSG_COM_UNPACKJOB);
      DRETURN(0);
   }
   answer_list.reset();
   // freed on return, unless handle_job() put it into the job list; a failure keeps it here
   ocs::tom::ElementPtr<ocs::tom::JB> jelem(jelem_raw);

   for (const auto ja_task : jelem->get<JB_ja_tasks>()) {
      // the job list took the job over with the array task started before
      if (!jelem) {
         break;
      }
      DPRINTF("Job: " sge_u32 " Task: " sge_u32 "\n", jelem->get<JB_job_number>(),
              ja_task.get<JAT_task_number>());
      handle_job(jelem, ja_task, 1);
   }

   DRETURN(0);
}

/**
 * @brief Accept an array task of a job delivered by qmaster, as master or as slave host
 *
 * Checks the queues of the array task, writes the job script and spools the job, adds the job
 * report and puts the job into the execd's job list.
 *
 * @param owned_job the job; on success the job list takes it over and the handle is empty afterwards,
 *        otherwise it stays with the caller
 * @param jatep the array task of the job to start
 * @param slave whether this host is a slave host of the job
 * @return 0 on success, -1 if the job was rejected or ignored
 */
static int handle_job(ocs::tom::ElementPtr<ocs::tom::JB> &owned_job, const ocs::tom::Element<ocs::tom::JAT> jatep,
                      const int slave) {
   DENTER(TOP_LAYER);

   const auto jelem = owned_job.get();
   std::string err_str;
   uint32_t jobid, jataskid;
   int general = GFSTATE_QUEUE;
   const char *qnm;
   bool report_job_error = true;   /* send job report on error? */

   DPRINTF("got %s job " sge_u32 "\n", slave ?"slave ":"", jelem.get<JB_job_number>());

   jobid = jelem.get<JB_job_number>();
   jataskid = jatep.get<JAT_task_number>();

   /*
    * Sometimes the rescheduled job from qmaster which is
    * sent synchronuously arrives earlier than the ack
    * reporting that qmaster got job exit message from run before
    *
    * We can ignore this job because job is resend by qmaster.
    */
   for (const auto jep : ocs::DataStore::master_list<SGE_TYPE_JOB>()
                            .find_all<JB_job_number>(jobid)) {
      if (job_search_task(jep, nullptr, jataskid) != nullptr) {
         // qmaster resends the job when it did not get the acknowledgement of a delivery in
         // time, then the job is already here. It can also be the slave container of a
         // previous run of a rescheduled tightly integrated job, which is still waiting for
         // its pe tasks to exit. The delivery is dropped either way, so say so: a job whose
         // start keeps being dropped hangs in the transferring state.
         WARNING(MSG_EXECD_JOBALREADYKNOWN_UU, jobid, jataskid);
         goto Ignore;   /* don't set queue in error state */
      }
   }

   /* initialize state - prevent slaves from getting started */
   jatep.set<JAT_status>(slave?JSLAVE:JIDLE);

   /* now we have a queue and a job filled */
   DPRINTF("===>JOB_EXECUTION: >" sge_u32 "." sge_u32 "< with " sge_u32 " tickets\n", jobid, jataskid,
           static_cast<uint32_t>(ocs_ja_task_get_tickets<JTIX_tix>(jatep)));

   /* initialize job */
   for (const auto gdil_ep : jatep.get<JAT_granted_destin_identifier_list>()) {
      // raw out parameter of qinstance_verify()
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      int slots;

      const ocs::tom::Element<ocs::tom::QU> qep = gdil_ep.get_as<JG_queue, ocs::tom::QU>();
      if (!qep) {
         qnm = gdil_ep.get<JG_qname>();
         ocs::uti::sprintf_append(err_str, MSG_JOB_MISSINGQINGDIL_SU, qnm, jelem.get<JB_job_number>());
         goto Error;
      }

      /*
       * Verify the queue list sent with the job start order.
       * If it is incorrect, we reject the job start.
       * We do not send a job report for this job - this would trigger
       * rescheduling in qmaster ...
       */
      if (!qinstance_verify(qep, &answer_list)) {
         answer_list_output(&answer_list);
         report_job_error = false;
         goto Error;
      }
      answer_list.reset();

      /* clear any queue state that might be set from qmaster */
      qep.set<QU_state>(0);

      /* store number of slots we got in this queue for this job */
      slots = gdil_ep.get<JG_slots>();
      qep.set<QU_job_slots>(slots);
      qinstance_set_slots_used(qep, 0);
   }

   /* ------- optionally pe */
   if (jatep.get<JAT_granted_pe>()) {
      ocs::tom::Element<ocs::tom::PE> pelem = jatep.get<JAT_pe_object>();

      if (pelem != nullptr && pelem.get<PE_control_slaves>() && !pelem.get<PE_job_is_first_task>()) {
         int slots;
         const ocs::tom::Element<ocs::tom::QU> mq =
            jatep.get<JAT_granted_destin_identifier_list>().front().get_as<JG_queue, ocs::tom::QU>();
         slots = mq.get<QU_job_slots>() + 1;
         DPRINTF("Increasing job slots in master queue \"%s\" to %d because job is not first task\n",
                 mq.get<QU_qname>(), slots);
         mq.set<QU_job_slots>(slots);
      }
   }

   if (sge_make_ja_task_active_dir(jelem, jatep, err_str) == nullptr) {
      goto Error;
   }

   if (!JOB_TYPE_IS_BINARY(jelem.get<JB_type>())) {
      /* interactive jobs and slave jobs do not have a script file */
      if (!slave && jelem.get<JB_script_file>()) {
         int nwritten;
         uint32_t job_id = jelem.get<JB_job_number>();

         if (!mconf_get_simulate_jobs()) {
            /*
             * Is another array task of the same job already here?
             * In this case it is not necessary to spool the jobscript.
             *
             * But it is not enough, just to look for another array task. we have
             * check wether there is another master task of the same job running
             * on this host. This is important in case of array pe-jobs.
             */
             if (count_master_tasks(ocs::DataStore::master_list<SGE_TYPE_JOB>(),
                                    job_id) == 0) {
               int fd;

               /* CS-3134: only the file qmaster named itself is written */
               if (!ocs_job_exec_file_is_valid(jelem.get<JB_exec_file>(), job_id)) {
                  const std::string job_str = std::to_string(job_id);
                  err_str.clear();
                  ocs::uti::sprintf_append(err_str, MSG_JOB_INVALIDEXECFILE_SS,
                                           jelem.get<JB_exec_file>() != nullptr ? jelem.get<JB_exec_file>() : "",
                                           job_str.c_str());
                  goto Error;
               }

               /* We run as the admin user here. Make the script readable and executable for the job owner,
                  so shepherd can open (execute) it after changing to the user. */
               fd = SGE_OPEN3(jelem.get<JB_exec_file>(), O_CREAT | O_WRONLY, 0755);
               if (fd < 0) {
                  err_str.clear();
                  ocs::uti::sprintf_append(err_str, MSG_ERRORWRITINGFILE_SS,
                                           jelem.get<JB_exec_file>(),
                                           ocs_strerror(errno));
                  goto Error;
               }

               nwritten = sge_writenbytes(fd, jelem.get<JB_script_ptr>(), jelem.get<JB_script_size>());
               if (nwritten != (int)jelem.get<JB_script_size>()) {
                  DPRINTF("errno: %d\n", errno);
                  err_str.clear();
                  ocs::uti::sprintf_append(err_str, MSG_EXECD_NOWRITESCRIPT_SIUS,
                                           jelem.get<JB_exec_file>(), nwritten,
                                           jelem.get<JB_script_size>(),
                                           ocs_strerror(errno));
                  close(fd);
                  goto Error;
               }
               close(fd);
            }
            jelem.set<JB_script_ptr>(nullptr);
         }
      }
   }

#if defined (OCS_WITH_SYSTEMD)
   // Store the slice name before the ja_task is spooled below. The slice of a
   // tightly integrated job is removed by execd_delete_tight_pe_slice(), which
   // reads the name back from JAT_systemd_slice. If the execd goes down while
   // the job is still known and the job ends in the meantime, the restarted
   // execd only has what was spooled - a name set after the write would be lost
   // and the slice would stay behind forever. The master task path does the same
   // (exec_job.cc), where the store is followed by the spool in
   // execd_ck_to_do.cc.
   if (slave) {
      bool enable_systemd = ocs::execd::execd_use_systemd();
      if (enable_systemd) {
         ocs::execd::execd_store_tight_pe_slice(jelem, jatep);
      }
   }
#endif

   if (!mconf_get_simulate_jobs()) {
      jelem.set<JB_script_size>(0);
      if (job_write_spool_file(jelem, jataskid, nullptr, SPOOL_WITHIN_EXECD)) {
         /* SGE_EVENT is written by job_write_spool_file() */
         err_str = SGE_EVENT;
         goto Error;
      }
   }

   {
      // the job reports belong to job_report_execd.cc
      const auto report = add_job_report(jobid, jataskid, nullptr, jelem);

      flush_job_report(report);
   }

   /* check if job has queue limits and increase global flag if necessary */
   modify_queue_limits_flag_for_job(component_get_qualified_hostname(), jelem, true);

   /* put into job list */
   ocs::DataStore::master_list_rw<SGE_TYPE_JOB>().push_back(std::move(owned_job));

   DRETURN(0);

Error:
   if (report_job_error) {
      // nullptr when no error text was written, as before CS-3463 (only for an empty job or
      // array task handle in sge_make_ja_task_active_dir(), or an empty SGE_EVENT)
      execd_job_start_failure(jelem, jatep, nullptr, err_str.empty() ? nullptr : err_str.c_str(), general);
   }

Ignore:
   DRETURN(-1);
}

/**
 * @brief Set queue to use for task
 *
 * Extend the task structure of task `jatask` by a
 * JAT_granted_destin_identifier list, which contains
 * the queue `qname` and uses one slot.
 *
 * @param qualified_hostname name of host
 * @param qname name of queue to set
 * @param petep task structure
 *
 * @return the new created JAT_granted_destin_identifier list
 */
static ocs::tom::List<ocs::tom::JG>
job_set_queue_info_in_task(const char *qualified_hostname, const char *qname,
                           const ocs::tom::Element<ocs::tom::PET> petep) {
   DENTER(TOP_LAYER);


   const auto jge = petep.emplace_back_in<PET_granted_destin_identifier_list, JG_qname>(qname);
   jge.set<JG_qhostname>(ocs::tom::Host(qualified_hostname));
   jge.set<JG_slots>(1);
   DPRINTF("selected queue %s for task\n", qname);

   DRETURN(petep.get<PET_granted_destin_identifier_list>());
}

/**
 * @brief Find Q with already exited task
 *
 * tries to find a pe task in the job (array task) `jatep` that has
 * already exited, but which is not yet cleaned up by the execd.
 * On exit of a qrsh pe task, the shepherd creates a file
 * "shepherd_about_to_exit" in the active_jobs directory of the pe task.
 * This function tries to find this file, if it exists, the slot of
 * the exited task can be reused before being freed by the execd.
 * The check is done for all running tasks of the job, if one is found,
 * the corresponding queue is set to be used by the new task.
 *
 * @param jep the job
 * @param jatep the actual job (substructure job array task)
 * @param petep the new pe task
 * @param qualified_hostname this host
 * @param queuename optional: request a certain queue
 *
 * @return on success, the JAT_granted_destin_identifier list of the new pe task else an empty handle
 *
 * @see #job_set_queue_info_in_task
 */
static ocs::tom::List<ocs::tom::JG>
job_get_queue_with_task_about_to_exit(const ocs::tom::ConstElement<ocs::tom::JB> jep,
                                      const ocs::tom::ConstElement<ocs::tom::JAT> jatep,
                                      const ocs::tom::Element<ocs::tom::PET> petep, const char *qualified_hostname,
                                      const char *queuename) {
   DENTER(TOP_LAYER);

   for (const auto petask : jatep.get<JAT_task_list>()) {
      const auto pe_task_queue = petask.get<PET_granted_destin_identifier_list>().front();
      if (pe_task_queue) {
         /* if a certain queue is requested, skip non matching tasks */
         if (queuename != nullptr && strcmp(queuename, pe_task_queue.get<JG_qname>()) != 0) {
            continue;
         } else {
            SGE_STRUCT_STAT stat_buffer;
            uint32_t jobid;
            uint32_t jataskid;
            const char *petaskid = nullptr;

            jobid = jep.get<JB_job_number>();
            jataskid = jatep.get<JAT_task_number>();
            petaskid = petask.get<PET_id>();

            const std::string shepherd_about_to_exit =
               ocs_active_job_file_path(jobid, jataskid, petaskid, "shepherd_about_to_exit");
            DPRINTF("checking for file %s\n", shepherd_about_to_exit.c_str());

            if (SGE_STAT(shepherd_about_to_exit.c_str(), &stat_buffer) == 0) {
               const auto jat_gdil = job_set_queue_info_in_task(qualified_hostname,
                                                                pe_task_queue.get<JG_qname>(), petep);
               DPRINTF("task %s of job %d.%d already exited, using its slot for new task\n", petaskid, jobid, jataskid);
               DRETURN(jat_gdil);
            }
         }
      }
   }

   DRETURN(nullptr);
}

/**
 * @brief Find a queue suited for task execution
 *
 * Search for a queue, that
 *    - may be used by job in which new task shall be started
 *    - resides on the host of this execd
 *    - has free slots for the job in which new task shall be started
 * If a suited queue is found, it is set to be used by the new task.
 *
 * @param job_id the job
 * @param ja_task_id the array task
 * @param jatep the actual job (substructure job array task)
 * @param petep the new pe task
 * @param qualified_hostname qualfied hostname
 * @param queuename optional: request a certain queue
 *
 * @return on success, the JAT_granted_destin_identifier list of the new pe task else an empty handle
 *
 * @see #job_set_queue_info_in_task
 */
static ocs::tom::List<ocs::tom::JG>
job_get_queue_for_task(const uint32_t job_id, const uint32_t ja_task_id,
                       const ocs::tom::ConstElement<ocs::tom::JAT> jatep, const ocs::tom::Element<ocs::tom::PET> petep,
                       const char *qualified_hostname, const char *queuename) {
   DENTER(TOP_LAYER);

   bool on_master_host = jatep.get<JAT_status>() == JSLAVE ? false : true;
   const auto pe = jatep.get<JAT_pe_object>();
   if (!pe) {
      // can not really happen, we start a task for a tightly integrated parallel job
      DRETURN(nullptr);
   }

   // if we are on the master host and master_forks_slaves is set, not a single qrsh -inherit is allowed
   if (on_master_host && pe.get<PE_master_forks_slaves>()) {
      WARNING(MSG_REJECT_TASK_MASTER_FORKS_UU, job_id, ja_task_id);
      DRETURN(nullptr);
   }

   const auto gdil = jatep.get<JAT_granted_destin_identifier_list>();

   // in case of daemon_forks_slaves we have to check if we may start more tasks
   if (pe.get<PE_daemon_forks_slaves>()) {
      int max_slots;
      if (on_master_host) {
         // on the master host we can have the job script itself + one daemon starting slave tasks
         max_slots = 2;
      } else {
         // on a slave host we can only have the daemon starting slave task
         max_slots = 1;
      }

      // we can have multiple queue instances on the host
      // count how many slots are used in total
      // and check if we may still start more
      int total_slots_used = 0;
      for (const auto gdil_ep : gdil.find_all<JG_qhostname>(ocs::tom::Host(qualified_hostname))) {
         const ocs::tom::ConstElement<ocs::tom::QU> queue = gdil_ep.get_as<JG_queue, ocs::tom::QU>();
         if (queue) {
            total_slots_used += qinstance_slots_used(queue);
            if (total_slots_used >= max_slots) {
               // all possible tasks are already running
               WARNING(MSG_REJECT_TASK_NOT_ENOUGH_SLOTS_UUII, job_id, ja_task_id, max_slots, total_slots_used);
               DRETURN(nullptr);
            }
         }
      }
   }

   // if we get here we may still start tasks
   // select a queue
   for (const auto gdil_ep : gdil.find_all<JG_qhostname>(ocs::tom::Host(qualified_hostname))) {
      // if a specific queue is requested, skip non matching queues
      if (queuename != nullptr && sge_strnullcmp(queuename, gdil_ep.get<JG_qname>()) != 0) {
         continue;
      }

      const ocs::tom::ConstElement<ocs::tom::QU> queue = gdil_ep.get_as<JG_queue, ocs::tom::QU>();
      if (queue) {
         /* Queue must have free slots */
         if (qinstance_slots_used(queue) < (int)queue.get<QU_job_slots>()) {
            const auto jat_gdil = job_set_queue_info_in_task(qualified_hostname, gdil_ep.get<JG_qname>(),
                                                             petep);
            if (!jat_gdil) {
               WARNING(MSG_REJECT_TASK_OUT_OF_MEMORY_UU, job_id, ja_task_id);
            }
            DRETURN(jat_gdil);
         } else {
            WARNING(MSG_REJECT_TASK_SLOTS_IN_USE_UUIUS, job_id, ja_task_id, qinstance_slots_used(queue),
                    queue.get<QU_job_slots>(), queue.get<QU_qname>());
         }
      }
   }

   // if we get here we didn't find a queue instance with free slots
   WARNING(MSG_REJECT_TASK_NO_FREE_SLOT_FOUND_UU, job_id, ja_task_id);
   DRETURN(nullptr);
}


/**
 * @brief Reports the failed start of a PE task which sge_execd has not started yet.
 *
 * The task stays in the task list of its job until sge_qmaster acknowledges the failure report.
 * It is marked as exiting, so that sge_execd never starts it. Its slot is counted, because
 * remove_acked_job_exit() gives the slot back when the failure report is acknowledged. Without
 * the count, the failed task took a slot of its job (CS-3291).
 *
 * @param jep       the job
 * @param jatep     the array task of the job
 * @param petep     the PE task, it has already been put into the task list of jatep
 * @param error_str the reason why the task can't be started
 * @param general   the failure is a general one, see execd_job_start_failure()
 */
static void
handle_task_start_failure(const ocs::tom::Element<ocs::tom::JB> jep, const ocs::tom::Element<ocs::tom::JAT> jatep,
                          const ocs::tom::Element<ocs::tom::PET> petep, const char *error_str, const int general) {
   DENTER(TOP_LAYER);

   petep.set<PET_status>(JEXITING);

   const auto master_q = responsible_queue(jep, jatep, petep);
   if (master_q) {
      const int used_slots = qinstance_slots_used(master_q);
      DPRINTF("%s: used slots increased from %d to %d\n", master_q.get<QU_full_name>(), used_slots,
              used_slots + 1);
      qinstance_set_slots_used(master_q, used_slots + 1);
   }

   execd_job_start_failure(jep, jatep, petep, error_str, general);

   DRETURN_VOID;
}

/**
 * @brief Start a PE task of a tightly integrated parallel job, as qrsh -inherit requests it
 *
 * Creates the PE task in the array task of the job, selects a queue for it, spools the job and
 * adds the job report, which acknowledges the request. The answer packed into @p apb is the id
 * of the new PE task, or "none" if it was rejected.
 *
 * @param petrep the PE task request
 * @param commproc the name of the sender of the request
 * @param host the host of the sender
 * @param id the id of the sender
 * @param apb the buffer the answer is packed into
 * @return 0 on success, -1 if the request was rejected
 */
static int handle_task(const ocs::tom::ConstElement<ocs::tom::PETR> petrep, char *commproc, char *host,
                       const u_short id, sge_pack_buffer *apb) {
   DENTER(TOP_LAYER);

   uint32_t jobid, jataskid;
   // the objects belong to the execd's job list
   ocs::tom::Element<ocs::tom::JB> jep;
   ocs::tom::Element<ocs::tom::PE> pe    = nullptr;
   ocs::tom::Element<ocs::tom::JAT> jatep;
   // the new PE task, until the task list of the array task takes it over
   ocs::tom::ElementPtr<ocs::tom::PET> new_petep;
   ocs::tom::Element<ocs::tom::PET> petep;
   const char *requested_queue;
   char new_task_id[1024];
   ocs::tom::List<ocs::tom::JG> gdil;
   int tid = 0;
   const char *qualified_hostname = component_get_qualified_hostname();
   const char *unqualified_hostname = component_get_unqualified_hostname();


   jobid    = petrep.get<PETR_jobid>();
   jataskid = petrep.get<PETR_jataskid>();

   if (!execd_get_job_ja_task(jobid, jataskid, &jep, &jatep, false)) {
      goto Error;
   }

/*
 * Verify that it is actually the job owner starting a pe task: compare the
 * pe task request owner against the job owner.
 */
   if (strcmp(jep.get<JB_owner>(), petrep.get<PETR_owner>()) != 0) {
      WARNING(MSG_DENIED_PETASKREQUEST_WRONG_USER_SS, petrep.get<PETR_owner>(), jep.get<JB_owner>());
      goto Error;
   }

   /* do not accept the task if job is not parallel or 'control_slaves' is not active */
   if (!(pe=jatep.get<JAT_pe_object>()) || !pe.get<PE_control_slaves>()) {
      ERROR(MSG_JOB_TASKNOSUITABLEJOB_U, jobid);
      goto Error;
   }

   /* do not accept the task if job is in deletion */
   if (ocs::uti::has_all(jatep.get<JAT_state>(), JDELETED)) {
      DPRINTF("received task exec request while job is in deletion or exiting\n");
      goto Error;
   }

   /*
    * The environment of a parallel task is not filtered any more (Issue GE-3761): the task
    * runs as the job owner. The shepherd drops the loader and interpreter variables for the
    * procedures which run as another user, see dangerous_env_vars[] in builtin_starter.cc
    * (CS-2764).
    */

   /* generate unique task id by combining consecutive number 1-max(uint32_t) */
   tid = std::max(1u, jatep.get<JAT_next_pe_task_id>());
   snprintf(new_task_id, sizeof(new_task_id), "%d.%s", tid, unqualified_hostname);
   DPRINTF("using pe_task_id_str %s for job " sge_u32 "." sge_u32"\n", new_task_id, jobid, jataskid);
   new_petep = ocs::tom::ElementPtr<ocs::tom::PET>::create();
   petep = new_petep.get();
   petep.set<PET_id>(new_task_id);

   /* set taskid for next task to be started */
   jatep.set<JAT_next_pe_task_id>(tid + 1);

   petep.set<PET_name>("petask");
   petep.set<PET_submission_time>(petrep.get<PETR_submission_time>());
   petep.set<PET_cwd>(petrep.get<PETR_cwd>());
   petep.set<PET_environment>(petrep.get<PETR_environment>().clone("petask environment"));
   petep.set<PET_path_aliases>(
                                   petrep.get<PETR_path_aliases>().clone("petask path_aliases"));
#if defined(OCS_WITH_OPENSSL)
   petep.set<PET_cred>(petrep.get<PETR_cred>());
#endif

   requested_queue = petrep.get<PETR_queuename>();

   DPRINTF("got task (" sge_u32 "/%s) from (%s/%s/%d) %s queue selection\n",
           jobid, new_task_id,
           commproc, host, id, requested_queue != nullptr ? "with" : "without");

   gdil = job_get_queue_for_task(jobid, jataskid, jatep, petep, qualified_hostname, requested_queue);

   if (!gdil) { /* ran through list without finding matching queue */
      gdil = job_get_queue_with_task_about_to_exit(jep, jatep, petep, qualified_hostname, requested_queue);

      if (!gdil) {  /* also no already exited task found -> no way to start new task */
         ERROR(MSG_JOB_NOFREEQ_USSS, jobid, petrep.get<PETR_owner>(), host, qualified_hostname);
         new_petep.reset();
         goto Error;
      }
   }

   // Make the active job directory of the task before the task joins its job. When this fails,
   // nothing of the task is left behind. A task left in the task list was started later on,
   // although its sender had been told that the start failed (CS-3291).
   if (sge_make_pe_task_active_dir(jep, jatep, petep) == nullptr) {
      new_petep.reset();
      goto Error;
   }

   /* put task into task_list of slave/master job */
   petep = jatep.get_or_create<JAT_task_list>("task_list").push_back(std::move(new_petep));

   if (!mconf_get_simulate_jobs()) {
      if (job_write_spool_file(jep, jataskid, nullptr, SPOOL_WITHIN_EXECD)) {
         // a copy, SGE_EVENT may be overwritten while the failure is handled
         const std::string err_str = SGE_EVENT;
         handle_task_start_failure(jep, jatep, petep, err_str.c_str(), 1);
         goto Error;
      }
   }

   /*
    * At this time we are sure that we have the task on disk.
    * Now add a new "running" element for this job to the job
    * report which is used as ACK for this job send request.
    * Add the submission time for the task here.
    */
   {
      // the job reports belong to job_report_execd.cc
      const auto jr = add_job_report(jobid, jataskid, new_task_id, jep);

      add_usage(jr, "submission_time", nullptr, petep.get<PET_submission_time>());

      /* if we are not interested in online usage per task, suppress sending of this job report */
      if (mconf_get_sharetree_reserved_usage() && pe.get<PE_accounting_summary>()) {
         jr.set<JR_no_send>(true);
      }
   }

   /* for debugging: never start job but report a failure */
   if (getenv("FAILURE_BEFORE_START") != nullptr) {
      handle_task_start_failure(jep, jatep, petep, "FAILURE_BEFORE_START", 0);
      goto Error;
   }

   /* send ack to sender of task */
   if (tid) {
      DPRINTF("sending tid %s\n", new_task_id);
      ocs::tom::try_put_str(apb, new_task_id);
   }

   DRETURN(0);

Error:
   // A task which is in the task list of its job at this point has been reported as failed
   // by handle_task_start_failure(), it is removed when sge_qmaster acknowledges the report.
   /* send nack to sender of task */
   DPRINTF("sending nack\n");
   ocs::tom::try_put_str(apb, OCS_PE_TASK_ID_NONE);

   DRETURN(-1);
}

/**
 * @brief Verify a job entering execd
 *
 * Verifies a job object entering execd.
 * Does generic tests by calling job_verify, like verifying the list
 * structure, and makes sure a number of job attributes are set
 * correctly.
 *
 * @param job the job to verify
 * @param answer_list answer list to pass back error messages
 * @param qualified_hostname this host, as the cluster knows it
 *
 * @return true on success, false on error with error message in answer_list
 *
 * @note MT-NOTE: job_verify_execd_job() is MT safe
 *
 * @bug The function is far from being complete.
 *      Currently, only the structure is verified, not the contents.
 *
 * @see `job_verify()`
 */
bool job_verify_execd_job(const ocs::tom::ConstElement<ocs::tom::JB> job, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                          const char *qualified_hostname) {
   DENTER(TOP_LAYER);

   bool ret = true;

   ret = job_verify(job, answer_list, false);

   /*
    * A job entering execd must have some additional properties:
    *    - correct state
    *    - JB_job_number > 0
    *    - JB_job_name != nullptr
    *    - JB_exec_file etc. ???
    *    - JB_submission_time, JB_execution_time??
    *    - JB_owner != nullptr
    *    - JB_cwd != nullptr??
    */

   if (ret) {
      ret = object_verify_ulong_not_null<JB_job_number>(job, answer_list);
   }

   if (ret) {
      ret = object_verify_string_not_null<JB_job_name>(job, answer_list);
   }

   if (ret) {
      ret = object_verify_string_not_null<JB_owner>(job, answer_list);
   }

   if (ret) {
      const auto ckpt = job.get<JB_checkpoint_object>();
      if (ckpt) {
         if (ckpt_validate(ckpt, answer_list) != STATUS_OK) {
            ret = false;
         }
      }
   }

   /* for job execution, we need exactly one ja task */
   if (ret) {
      const auto ja_tasks = job.get<JB_ja_tasks>();

      if (!ja_tasks || ja_tasks.size() != 1) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                           MSG_JOB_INVALIDJATASK_REQUEST);
         ret = false;
      }

      /* verify the ja task structure */
      if (ret) {
         ret = ja_task_verify_execd_job(ja_tasks.front(), answer_list);
      }
   }

   /*
    * JB_stdout_path_list, JB_stderr_path_list, JB_stdin_path_list
    * validate, stdin may not be the same as stdout or stderr
    * except, when it is "/dev/null".
    */
   if (ret) {
      char stdin_path[SGE_PATH_MAX];
      char stdout_path[SGE_PATH_MAX];
      char stderr_path[SGE_PATH_MAX];
      uint32_t job_id = job.get<JB_job_number>();
      uint32_t ja_task_id = job.get<JB_ja_tasks>().front().get<JAT_task_number>();

      sge_get_path(qualified_hostname,
                   job.get<JB_stdin_path_list>(), "",
                   job.get<JB_owner>(),
                   job.get<JB_job_name>(),
                   job_id,
                   job_is_array(job) ? ja_task_id : 0,
                   SGE_STDIN, stdin_path, SGE_PATH_MAX);
      sge_get_path(qualified_hostname,
                   job.get<JB_stdout_path_list>(), "",
                   job.get<JB_owner>(),
                   job.get<JB_job_name>(),
                   job_id,
                   job_is_array(job) ? ja_task_id : 0,
                   SGE_STDOUT, stdout_path, SGE_PATH_MAX);
      sge_get_path(qualified_hostname,
                   job.get<JB_stderr_path_list>(), "",
                   job.get<JB_owner>(),
                   job.get<JB_job_name>(),
                   job_id,
                   job_is_array(job) ? ja_task_id : 0,
                   SGE_STDERR, stderr_path, SGE_PATH_MAX);
      if (strcmp(stdin_path, "/dev/null") != 0) {
         if (strcmp(stdin_path, stdout_path) == 0) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_JOB_SAMEPATHSFORINPUTANDOUTPUT_SSS, stdin_path, "stdout", stdout_path);
            ret = false;
         } else if (strcmp(stdin_path, stderr_path) == 0) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_JOB_SAMEPATHSFORINPUTANDOUTPUT_SSS, stdin_path, "stderr", stderr_path);
            ret = false;
         }
      }
   }

   DRETURN(ret);
}
