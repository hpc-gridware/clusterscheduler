#pragma once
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
 * @brief Base view of `qstat -j`, and the interface the three output formats implement
 */

#include <ostream>
#include <string>
#include <vector>

#include "uti/ocs_OutputBuffer.h"

#include "tom/ocs_Types.h"

#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_SME.h"

#include "ocs_ProcedureView.h"
#include "qstat/ocs_QStatModelBase.h"

namespace ocs {
   /** @brief Base view for `qstat -j`, and the interface the three formats implement
    *
    * `qstat -j` prints one row per job attribute, and there is one hook per
    * row. The base decides which rows a job produces and in which order;
    * #QStatJobViewPlain, #QStatJobViewXML and #QStatJobViewJSON decide what a
    * row looks like. Adding an output format means implementing the hooks and
    * touching none of the row selection, which is why all three formats report
    * the same attributes.
    *
    * @ingroup libprocedure
    */
   class QStatJobViewBase : public ProcedureView {
   public:
      /** @brief The usage of a job, summed over its tasks
       *
       * A job's usage is not stored as a total - it is reported per task, and
       * per PE task within a task - so it has to be added up before it can be
       * printed. #accumulate_usage() does that.
       */
      struct Usage {
         double wallclock{0.0};   ///< Wallclock time
         double cpu{0.0};         ///< CPU time
         double mem{0.0};         ///< Integral memory usage
         double io{0.0};          ///< Data transferred
         double ioops{0.0};       ///< I/O operations
         double iow{0.0};         ///< Time spent waiting for I/O
         double vmem{0.0};        ///< Virtual memory in use
         double maxvmem{0.0};     ///< Highest virtual memory seen
         double rss{0.0};         ///< Resident set size
         double maxrss{0.0};      ///< Highest resident set size seen

         // In case we have execd_params ENABLE_MEM_DETAILS set, output these values as well.
         bool have_mem_details{false};   ///< Whether the fields below were collected at all
         double pss{0.0};                ///< Proportional set size
         double maxpss{0.0};             ///< Highest proportional set size seen
         double pmem{0.0};               ///< Private memory
         double smem{0.0};               ///< Shared memory
      };

   protected:
      static void accumulate_usage(ocs::tom::ConstElement<ocs::tom::JAT> task, Usage &usage);

      static uint32_t count_pending_tasks(ocs::tom::ConstElement<ocs::tom::JB> job);

      static std::vector<std::string> task_host_names(ocs::tom::ConstElement<ocs::tom::JAT> task);
   public:
      /** @brief Build a view for one `qstat -j` call
       * @param parameter the call's parameters
       */
      explicit QStatJobViewBase(const ProcedureParameter &parameter) : ProcedureView(parameter) {};

      ~QStatJobViewBase() override = default;

      virtual void show_jobs_and_reasons(OutputBuffer &out, QStatParameter &parameter, QStatModelBase &model);
      /** @brief Report why the pending jobs are not running
       * @param out buffer to write to
       * @param parameter the call's parameters
       * @param model the fetched lists
       */
      virtual void show_reasons(OutputBuffer &out, QStatParameter &parameter, QStatModelBase &model) = 0;
      virtual void show_job(OutputBuffer &out, ocs::tom::ConstList<ocs::tom::SME> ilp,
                            ocs::tom::ConstElement<ocs::tom::JB> job, int flags);

      /** @brief Begin the report
       * @param out buffer to write to
       * @param parameter the call's parameters
       */
      virtual void report_started(OutputBuffer &out, QStatParameter &parameter) = 0;
      /** @brief End the report
       * @param out buffer to write to
       * @param parameter the call's parameters
       */
      virtual void report_finished(OutputBuffer &out, QStatParameter &parameter) = 0;

      /** @brief Begin the list of jobs
       * @param out buffer to write to
       * @param parameter the call's parameters
       */
      virtual void report_jobs_started(OutputBuffer &out, QStatParameter &parameter) = 0;
      /** @brief End the list of jobs
       * @param out buffer to write to
       * @param parameter the call's parameters
       */
      virtual void report_jobs_finished(OutputBuffer &out, QStatParameter &parameter) = 0;
      /** @brief Separate one job from the next
       * @param out buffer to write to
       * @param parameter the call's parameters
       */
      virtual void report_job_separator(OutputBuffer &out, QStatParameter &parameter) = 0;
      /** @brief Begin one job
       * @param out buffer to write to
       * @param parameter the call's parameters
       */
      virtual void report_job_started(OutputBuffer &out, QStatParameter &parameter) = 0;
      /** @brief End the current job
       * @param out buffer to write to
       * @param parameter the call's parameters
       */
      virtual void report_job_finished(OutputBuffer &out, QStatParameter &parameter) = 0;

      /** @brief Report the job number
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param flags which parts of the listing were requested
       */
      virtual void report_job_id(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job, int flags) = 0;
      /** @brief Report the scheduling category the job was sorted into
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_category_id(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the job script as it was spooled
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_exec_file(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report when the job was submitted
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_submission_time(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the deadline of a deadline job
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_deadline_time(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the command line the job was submitted with
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_submit_cmd_line(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the command line after defaults and `sge_request` files were applied
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_effective_submit_cmd_line(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the submitting user and group
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_ownership(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the parts of the environment the system itself sets
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_env_core(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the earliest time the job may start
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_execution_time(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the accounting string
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_account(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the checkpointing environment
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_checkpoint(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the working directory
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_cwd(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the path aliases in effect
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_path_aliases(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the prefix that marks directives in the job script
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_directive_prefix(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report where standard input comes from
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_stdin_path_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report where standard output goes
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_stdout_path_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report where standard error goes
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_stderr_path_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report whether the job reserves resources while it waits
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_reserve(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report whether standard error is merged into standard output
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_merge_stderr(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the hard and soft resource requests
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_request_set_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report which job events trigger a mail
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_mail_options(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report who is mailed about the job
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_mail_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report whether the job is warned before it is signalled
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_notify(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the job name
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_name(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the priority the job was submitted with
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_priority(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the share the job was submitted with
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_job_share(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report whether the job may be restarted after a failure
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_restart(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the shell the job runs under, per host
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_shell_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the environment variables passed to the job
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_env_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the verification mode the job was submitted with
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_verify(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the arguments passed to the job script
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_job_args(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the tasks of an array job that were selected
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_job_identifier_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the size of the spooled job script
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_script_size(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the name of the job script
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_script_file(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the job script itself, for a script read from standard input
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_script_ptr(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the parallel environment and the slot range requested
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_pe(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the jobs this one was asked to wait for, as they were named
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_jid_request_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the jobs this one is still waiting for
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_jid_predecessor_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the jobs waiting for this one
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_jid_successor_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the array dependencies as they were named
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_ja_ad_request_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the array jobs whose tasks this one is waiting for
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_ja_ad_predecessor_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the array jobs whose tasks wait for this one
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_ja_ad_successor_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report which queues the job could run in
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_verify_suitable_queues(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the soft wallclock limit
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_soft_wallclock_gmt(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the hard wallclock limit
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_hard_wallclock_gmt(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the job version, which counts how often the job was modified
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_version(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the tickets a manager granted the job
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_override_tickets(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the advance reservation the job runs in
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_ar(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the project the job is accounted to
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_project(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the department the submitting user belongs to
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_department(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report whether the client waits for the job
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_sync_options(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the task range of an array job
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_ja_structure(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report how many tasks of an array job have not started yet
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_pending_tasks(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report how many tasks of an array job may run at once
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_ja_task_concurrency(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the job context
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_ctx_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the requested core binding
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_binding(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Report the context change (`-ac`, `-dc`, `-sc`) of a qalter request
       *
       * Called for a qalter request (FLG_QALTER) only. `qalter -verify` renders its request with the plain view
       * and has no XML or JSON output, so the default reports nothing and only the plain view overrides it.
       *
       * @param out buffer to write to
       * @param job the qalter request (`JB`), a reduced job
       */
      virtual void report_context_change([[maybe_unused]] OutputBuffer &out,
                                         [[maybe_unused]] ocs::tom::ConstElement<ocs::tom::JB> job) {}
      /** @brief Report why the job has not been scheduled yet
       * @param out buffer to write to
       * @param ilp the scheduler job info list, holding the reasons a job is not running
       * @param job the job (`JB`)
       */
      virtual void report_schedd_job_info(OutputBuffer &out, ocs::tom::ConstList<ocs::tom::SME> ilp,
                                          ocs::tom::ConstElement<ocs::tom::JB> job) = 0;

      /** @brief Begin the tasks of the current job
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_task_list_started(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief End the task list
       * @param out buffer to write to
       * @param job the job (`JB`)
       */
      virtual void report_task_list_finished(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) = 0;
      /** @brief Begin one task
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_started(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                       ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief End the current task
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_finished(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                        ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief Report the task number
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_id(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                  ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief Report the state of the task
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_state(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                     ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief Report the resources the task has consumed
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_usage(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                     ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief Report the cores the task was bound to
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_exec_binding_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                                 ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief Report the queue instances the task runs in
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_exec_queue_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                               ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief Report the hosts the task runs on
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_exec_host_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                              ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief Report when the task started
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_start_time(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                          ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /* CS-1908 retention: end_time row for JAT_status == JFINISHED rows. */
      /** @brief Report when the task finished
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_end_time(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                        ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief Report the devices the task may access on its hosts (CS-2712)
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_granted_devices(OutputBuffer &out,
                                               ocs::tom::ConstElement<ocs::tom::JB> job,
                                               ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief Report the resource map ids the task was granted
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_resource_map(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                            ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
      /** @brief Report why the task failed
       * @param out buffer to write to
       * @param job the job (`JB`)
       * @param task the task of the job the row is about
       */
      virtual void report_task_error_reason(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                            ocs::tom::ConstElement<ocs::tom::JAT> task) = 0;
   };
}
