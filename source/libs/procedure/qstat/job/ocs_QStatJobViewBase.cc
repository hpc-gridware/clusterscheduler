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
 * @brief Base view of `qstat -j`, and the interface the three output formats implement
 */

#include <algorithm>
#include <sstream>
#include <vector>

#include "uti/ocs_Bits.h"
#include "uti/sge_rmon_macros.h"

#include "tom/ocs_Types.h"

#include "sgeobj/ocs_BindingIo.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_pe_task.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_usage.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_PET.h"
#include "sgeobj/tom/ocs_tom_SME.h"
#include "sgeobj/tom/ocs_tom_UA.h"

#include "parse_qsub.h"

#include "qstat/job/ocs_QStatJobViewBase.h"

/** @brief Report the selected jobs, and why the pending ones are waiting
 * @param out buffer to write to
 * @param parameter the call's parameters
 * @param model the fetched lists
 * @return none
 */
void ocs::QStatJobViewBase::show_jobs_and_reasons(OutputBuffer &out, QStatParameter &parameter, QStatModelBase &model) {
   DENTER(TOP_LAYER);
   bool first_job = true;

   /* print scheduler job information and global scheduler info */
   const ocs::tom::ConstList<ocs::tom::SME> ilp = *model.ilp;
   for (const ocs::tom::ConstElement<ocs::tom::JB> job : *model.jlp) {
      // the jobs are not filtered with job_is_visible() as in the default view: qstat -j shows every requested
      // job, the same as the legacy Grid Engine (CS-1991)

      if (first_job) {
         report_jobs_started(out, parameter);
         first_job = false;
      }

      report_job_separator(out, parameter);

      report_job_started(out, parameter);
      show_job(out, ilp, job, 0);
      report_job_finished(out, parameter);
   }
   if (!first_job) {
      report_jobs_finished(out, parameter);
      first_job = false;
   }

   DRETURN_VOID;
}


/** @brief Report one job, one hook call per row
 * @param out buffer to write to
 * @param ilp the scheduler job info list, holding the reasons a job is not running
 * @param job the job (`JB`)
 * @param flags which parts of the listing were requested; with FLG_QALTER the job is a qalter request, which
 *              shows neither the job number nor the task rows, but its context change
 * @return none
 */
void ocs::QStatJobViewBase::show_job(OutputBuffer &out, const ocs::tom::ConstList<ocs::tom::SME> ilp,
                                     const ocs::tom::ConstElement<ocs::tom::JB> job, int flags) {
   DENTER(TOP_LAYER);

   if (job == nullptr) {
      DRETURN_VOID;
   }

   report_job_id(out, job, flags);
   report_category_id(out, job);
   report_exec_file(out, job);
   report_submission_time(out, job);
   report_deadline_time(out, job);
   report_submit_cmd_line(out, job);
   report_effective_submit_cmd_line(out, job);
   report_ownership(out, job);
   report_env_core(out, job);
   report_execution_time(out, job);
   report_account(out, job);
   report_checkpoint(out, job);
   report_cwd(out, job);
   report_path_aliases(out, job);
   report_directive_prefix(out, job);
   report_stdin_path_list(out, job);
   report_stdout_path_list(out, job);
   report_stderr_path_list(out, job);
   report_reserve(out, job);
   report_merge_stderr(out, job);
   report_request_set_list(out, job);
   report_mail_options(out, job);
   report_mail_list(out, job);
   report_notify(out, job);
   report_name(out, job);
   report_priority(out, job);
   report_job_share(out, job);
   report_restart(out, job);
   report_shell_list(out, job);
   report_env_list(out, job);
   report_verify(out, job);
   report_job_args(out, job);
   report_script_size(out, job);
   report_script_file(out, job);
   // no report_script_ptr(): the script is not subscribed and not available in the worker
   report_pe(out, job);
   report_jid_request_list(out, job);
   report_jid_predecessor_list(out, job);
   report_jid_successor_list(out, job);
   report_ja_ad_request_list(out, job);
   report_ja_ad_predecessor_list(out, job);
   report_ja_ad_successor_list(out, job);
   report_verify_suitable_queues(out, job);
   // no report_soft/hard_wallclock_gmt(): that data exists only in execd
   report_version(out, job);
   report_override_tickets(out, job);
   report_ar(out, job);
   report_project(out, job);
   report_department(out, job);
   report_sync_options(out, job);
   report_ja_structure(out, job);
   report_pending_tasks(out, job);
   report_ja_task_concurrency(out, job);
   report_ctx_list(out, job);
   if (ocs::uti::has_all(flags, FLG_QALTER)) {
      // a qalter request carries the context change instructions, not the job's context (CS-3351); its hold
      // change differs per job id and is shown by qalter for every request (QStatJobViewPlain::show_hold_change())
      report_context_change(out, job);
   }
   report_binding(out, job);

   // start task specific output
   // the tasks of a qalter request (FLG_QALTER) are hold changes that carry only JAT_task_number and JAT_hold, not
   // tasks of the job: the task rows, which read state, times and resources, are not shown for them
   report_task_list_started(out, job);
   if (job.has<JB_ja_tasks>() && !ocs::uti::has_all(flags, FLG_QALTER)) {
      // the tasks in the order of their numbers; the job is the caller's and is not sorted itself
      std::vector<ocs::tom::ConstElement<ocs::tom::JAT>> ja_tasks;
      for (const ocs::tom::ConstElement<ocs::tom::JAT> ja_task : job.get<JB_ja_tasks>()) {
         ja_tasks.push_back(ja_task);
      }
      std::ranges::sort(ja_tasks, {}, [](const ocs::tom::ConstElement<ocs::tom::JAT> ja_task) {
         return ja_task.get<JAT_task_number>();
      });

      for (const ocs::tom::ConstElement<ocs::tom::JAT> ja_task : ja_tasks) {
         report_task_started(out, job, ja_task);

         report_task_id(out, job, ja_task);
         report_task_state(out, job, ja_task);
         report_task_usage(out, job, ja_task);
         report_task_exec_binding_list(out, job, ja_task);
         report_task_exec_queue_list(out, job, ja_task);
         report_task_exec_host_list(out, job, ja_task);
         report_task_start_time(out, job, ja_task);
         report_task_end_time(out, job, ja_task);
         report_task_granted_devices(out, job, ja_task);
         report_task_resource_map(out, job, ja_task);
         report_task_error_reason(out, job, ja_task);

         report_task_finished(out, job, ja_task);
      }
   }
   report_task_list_finished(out, job);

   // switch back to job specific output
   report_schedd_job_info(out, ilp, job);

   DRETURN_VOID;
}

/** @brief The hosts a task runs on, each once, in the order of its granted queues
 *
 * @param task the task (`JAT`)
 * @return the host names, empty for a task that has not been scheduled
 */
std::vector<std::string>
ocs::QStatJobViewBase::task_host_names(const ocs::tom::ConstElement<ocs::tom::JAT> task) {
   DENTER(TOP_LAYER);

   std::vector<std::string> host_names;
   if (task.has<JAT_granted_destin_identifier_list>()) {
      const auto gdil = task.get<JAT_granted_destin_identifier_list>();
      if (const auto gdil_unique = gdil_make_host_unique(gdil)) {
         for (const ocs::tom::ConstElement<ocs::tom::JG> gdil_ep : *gdil_unique) {
            host_names.emplace_back(gdil_ep.get<JG_qhostname>());
         }
      }
   }

   DRETURN(host_names);
}

/** @brief Count the tasks of an array job that have not started yet
 *
 * Sums the ids in the five JB_ja_*_h_ids hold lists and adds the number of
 * enrolled ja_tasks in JB_ja_tasks whose JAT_status is JIDLE. Enrolled tasks
 * that already have the JERROR bit set in JAT_state are excluded. A hold list
 * the (reduced) job does not hold counts nothing.
 *
 * @param job the job (`JB`)
 * @return the number of pending tasks
 */
uint32_t ocs::QStatJobViewBase::count_pending_tasks(const ocs::tom::ConstElement<ocs::tom::JB> job) {
   DENTER(TOP_LAYER);
   uint32_t pending = 0;
   // the ids of one hold list, nothing if the (reduced) job does not hold it
   const auto hold_ids = [job]<auto F>() -> uint32_t {
      return job.has<F>() ? range_list_get_number_of_ids(job.get<F>()) : 0;
   };
   pending += hold_ids.template operator()<JB_ja_n_h_ids>();
   pending += hold_ids.template operator()<JB_ja_u_h_ids>();
   pending += hold_ids.template operator()<JB_ja_s_h_ids>();
   pending += hold_ids.template operator()<JB_ja_o_h_ids>();
   pending += hold_ids.template operator()<JB_ja_a_h_ids>();

   if (job.has<JB_ja_tasks>()) {
      for (const ocs::tom::ConstElement<ocs::tom::JAT> ja_task : job.get<JB_ja_tasks>()) {
         if (ja_task.get<JAT_status>() == JIDLE && !ocs::uti::has_all(ja_task.get<JAT_state>(), JERROR)) {
            pending++;
         }
      }
   }

   DRETURN(pending);
}

/** @brief Add one task's usage to a running total
 * @param task the task whose usage is added
 * @param usage the total, updated in place
 */
void ocs::QStatJobViewBase::accumulate_usage(const ocs::tom::ConstElement<ocs::tom::JAT> task, Usage &usage) {
   DENTER(TOP_LAYER);
   usage.have_mem_details =
      static_cast<bool>(task.find_first_in<JAT_scaled_usage_list, UA_name>(USAGE_ATTR_PSS));

   /* display online job usage separately for each array job but summarized over all pe_tasks */
   // adds one value of a scaled usage list to a total; an attribute the list does not hold adds nothing
   const auto sum_up = [](const ocs::tom::ConstList<ocs::tom::UA> usage_list, double &dst, const char *attr) {
      if (ocs::tom::ConstElement<ocs::tom::UA> uep = usage_list.find_first<UA_name>(attr)) {
         dst += uep.get<UA_value>();
      }
   };

   /* master task */
   const auto ja_task_usage = task.get<JAT_scaled_usage_list>();
   sum_up(ja_task_usage, usage.wallclock, USAGE_ATTR_WALLCLOCK);
   sum_up(ja_task_usage, usage.cpu, USAGE_ATTR_CPU);
   sum_up(ja_task_usage, usage.mem, USAGE_ATTR_MEM);
   sum_up(ja_task_usage, usage.io, USAGE_ATTR_IO);
   sum_up(ja_task_usage, usage.ioops, USAGE_ATTR_IOOPS);
   sum_up(ja_task_usage, usage.iow, USAGE_ATTR_IOW);
   sum_up(ja_task_usage, usage.vmem, USAGE_ATTR_VMEM);
   sum_up(ja_task_usage, usage.maxvmem, USAGE_ATTR_MAXVMEM);
   sum_up(ja_task_usage, usage.rss, USAGE_ATTR_RSS);
   sum_up(ja_task_usage, usage.maxrss, USAGE_ATTR_MAXRSS);
   if (usage.have_mem_details) {
      sum_up(ja_task_usage, usage.pss, USAGE_ATTR_PSS);
      sum_up(ja_task_usage, usage.maxpss, USAGE_ATTR_MAXPSS);
      sum_up(ja_task_usage, usage.pmem, USAGE_ATTR_PMEM);
      sum_up(ja_task_usage, usage.smem, USAGE_ATTR_SMEM);
   }

   /* slave tasks */
   for (const ocs::tom::ConstElement<ocs::tom::PET> pe_task_ep : task.get<JAT_task_list>()) {
      // we do not sum up wallclock usage per pe task; a PE task keeps its usage in its own list
      const auto pe_task_usage = pe_task_ep.get<PET_scaled_usage>();
      sum_up(pe_task_usage, usage.cpu, USAGE_ATTR_CPU);
      sum_up(pe_task_usage, usage.mem, USAGE_ATTR_MEM);
      sum_up(pe_task_usage, usage.io, USAGE_ATTR_IO);
      sum_up(pe_task_usage, usage.ioops, USAGE_ATTR_IOOPS);
      sum_up(pe_task_usage, usage.iow, USAGE_ATTR_IOW);
      sum_up(pe_task_usage, usage.vmem, USAGE_ATTR_VMEM);
      sum_up(pe_task_usage, usage.maxvmem, USAGE_ATTR_MAXVMEM);
      sum_up(pe_task_usage, usage.rss, USAGE_ATTR_RSS);
      sum_up(pe_task_usage, usage.maxrss, USAGE_ATTR_MAXRSS);
      if (usage.have_mem_details) {
         sum_up(pe_task_usage, usage.pss, USAGE_ATTR_PSS);
         sum_up(pe_task_usage, usage.maxpss, USAGE_ATTR_MAXPSS);
         sum_up(pe_task_usage, usage.pmem, USAGE_ATTR_PMEM);
         sum_up(pe_task_usage, usage.smem, USAGE_ATTR_SMEM);
      }
   }
   DRETURN_VOID;
}
