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
 * @brief JSON rendering of `qstat -j`
 */

#include "sgeobj/tom/ocs_tom_JRS.h"

#include "ocs_QStatJobViewBase.h"
#include "qstat/ocs_QStatModelBase.h"

namespace ocs {
   /** @brief Renders `qstat -j` as JSON
    *
    * A comma belongs between two members of a JSON object but not before the
    * first, and the hooks do not say which one they are, so the view remembers
    * whether it has already written something at each level.
    *
    * The private `report_X_*` helpers exist because most of the eighty hooks do
    * the same thing - read one field and emit it under a name - and only
    * differ in the field and its type.
    *
    * @ingroup libprocedure
    */
   class QStatJobViewJSON : public QStatJobViewBase {
      int indent{0};                    ///< Current indentation depth
      bool first_job{true};             ///< Whether no job of the jobs array has been written yet
      bool first_attribute{true};       ///< Whether no attribute of the current job has been written yet
      bool first_task{true};            ///< Whether no task of the current job has been written yet
      bool first_task_attribute{true};  ///< Whether no attribute of the current task has been written yet

      template <auto F>
      void report_X_path_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job, const char *name);
      template <auto F>
      void report_X_boolean(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job, const char *name);
      template <auto F>
      void report_X_uint32(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job, const char *name);
      template <auto F>
      void report_X_string(OutputBuffer &out, ocs::tom::ConstElement<typename ocs::tom::FieldTraits<F>::Type> elem,
                           const char *name);
      template <auto F>
      void report_X_ISO_8601_timestamp(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job, const char *name);
      template <auto F>
      void report_X_task_ISO_8601_timestamp(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JAT> task,
                                            const char *name);
      template <auto F>
      void report_X_resource_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JRS> jrs, const char *name);
      template <auto F>
      void report_X_queue_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JRS> jrs, const char *name);
      template <auto LF, auto VF>
      void report_X_string_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job, const char *name);
      template <auto LF, auto VF>
      void report_X_uint32_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job, const char *name);
      template <auto F>
      void report_X_env_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job, const char *name);
      template <auto F, auto SF, auto UF>
      void report_X_task_str_uint32_list(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JAT> task,
                                         const char *name,
                                         const char *str_name, const char *uint32_name);
   public:
      /** @brief Build the JSON view
       * @param parameter the call's parameters
       */
      explicit QStatJobViewJSON(const ProcedureParameter &parameter) : QStatJobViewBase(parameter) {
      } ;

      ~QStatJobViewJSON() override = default;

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
