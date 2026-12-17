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
 * @brief Plain text rendering of `qstat -j`
 */

#include "qstat/ocs_QStatModelBase.h"

#include "sgeobj/tom/ocs_tom_CE.h"

#include "ocs_QStatJobViewBase.h"
#include "ocs_ProcedureParameter.h"


namespace ocs {
   /** @brief Renders `qstat -j` as the two column plain text a terminal expects
    *
    * Every row is an attribute name padded to a fixed width, then its value, so
    * the values line up down the page.
    *
    * @ingroup libprocedure
    */
   class QStatJobViewPlain : public QStatJobViewBase {
      const int left_width_short = 19;                          ///< Width of the name column on a task row
      const int mid_width = 11;                                 ///< Width the task id occupies on a task row
      const int left_width = left_width_short + mid_width + 2;  ///< Width of the name column on a job row
      const char *delis[3] = {nullptr, ",", "\n"};              ///< Separators for the three nesting levels of a list value

      static void show_ce_type_list(OutputBuffer &out, ocs::tom::ConstList<ocs::tom::CE> cel, const char *indent,
                                    const char *separator);
      void report_hold_change(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job);
   public:
      /** @brief Build the plain text view
       * @param parameter the call's parameters
       */
      explicit QStatJobViewPlain(const ProcedureParameter &parameter) : QStatJobViewBase(parameter) {
      } ;

      ~QStatJobViewPlain() override = default;

      static void show_job_details(OutputBuffer &out, ocs::tom::ConstList<ocs::tom::SME> ilp,
                                   ocs::tom::ConstElement<ocs::tom::JB> job, int flags);
      static void show_hold_change(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> request);
      void show_reasons(OutputBuffer &out, QStatParameter &parameter, QStatModelBase &model) override;

      void report_started(OutputBuffer &out, QStatParameter &parameter) override;
      void report_finished(OutputBuffer &out, QStatParameter &parameter) override;

      void report_jobs_started(OutputBuffer &out, QStatParameter &parameter) override;
      void report_jobs_finished(OutputBuffer &out, QStatParameter &parameter) override;
      void report_job_separator(OutputBuffer &out, QStatParameter &parameter) override;
      void report_job_started(OutputBuffer &out, QStatParameter &parameter) override;
      void report_job_finished(OutputBuffer &out, QStatParameter &parameter) override;

      void report_job_id(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job, int flags) override;
      void report_category_id(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_exec_file(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_submission_time(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_deadline_time(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_submit_cmd_line(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_effective_submit_cmd_line(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_ownership(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_env_core(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_execution_time(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_account(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_checkpoint(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_cwd(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_path_aliases(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_directive_prefix(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_stdin_path_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_stdout_path_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_stderr_path_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_reserve(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_merge_stderr(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_request_set_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_mail_options(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_mail_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_notify(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_name(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_priority(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_job_share(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_restart(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_shell_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_env_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_verify(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_job_args(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_job_identifier_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_script_size(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_script_file(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_script_ptr(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_pe(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_jid_request_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_jid_predecessor_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_jid_successor_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_ja_ad_request_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_ja_ad_predecessor_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_ja_ad_successor_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_verify_suitable_queues(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_soft_wallclock_gmt(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_hard_wallclock_gmt(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_version(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_override_tickets(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_ar(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_project(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_department(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_sync_options(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_ja_structure(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_pending_tasks(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_ja_task_concurrency(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_ctx_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_context_change(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_binding(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_schedd_job_info(OutputBuffer &out, ocs::tom::ConstList<ocs::tom::SME> ilp,
                                  ocs::tom::ConstElement<ocs::tom::JB> job) override;

      void report_task_list_started(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_task_list_finished(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job) override;
      void report_task_started(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                               ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_finished(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_id(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                          ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_state(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                             ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_usage(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                             ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_exec_binding_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                         ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_exec_queue_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                       ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_exec_host_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                      ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_start_time(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                  ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_end_time(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_granted_devices(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                       ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_resource_map(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                    ocs::tom::ConstElement<ocs::tom::JAT> task) override;
      void report_task_error_reason(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                                    ocs::tom::ConstElement<ocs::tom::JAT> task) override;
   };
}
