#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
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
 * @brief Plain text rendering of plain `qstat`
 */

#include "ocs_QStatDefaultViewBase.h"

namespace ocs {
   /** @brief Renders plain `qstat` as the columnar text a terminal expects
    *
    * A section header is written lazily, the first time the section turns out
    * to have an entry, so an empty section prints nothing at all - hence the
    * `*_header_printed` flags. The `*_count` members serve the same purpose one
    * level down: a list gets its own header only once, before its first entry.
    *
    * @ingroup libprocedure
    */
   class QStatDefaultViewPlain : public QStatDefaultViewBase {
      bool pending_header_printed = false;    ///< Whether the pending section already has its header
      bool finished_header_printed = false;   ///< Whether the finished section already has its header
      bool error_header_printed = false;      ///< Whether the error section already has its header
      bool header_printed = false;            ///< Whether the queue table already has its header
      bool job_header_printed = false;        ///< Whether the job table already has its header

      int  sub_task_count = 0;                      ///< Tasks written for the current job
      int  hard_resource_count = 0;                 ///< Hard resource requests written for the current job
      int  soft_resource_count = 0;                 ///< Soft resource requests written for the current job
      int  hard_requested_queue_count = 0;          ///< Hard queue requests written for the current job
      int  soft_requested_queue_count = 0;          ///< Soft queue requests written for the current job
      int  predecessor_requested_count = 0;         ///< Requested predecessors written for the current job
      int  predecessor_count = 0;                   ///< Predecessors written for the current job
      int  ad_predecessor_requested_count = 0;      ///< Requested array predecessors written for the current job
      int  ad_predecessor_count = 0;                ///< Array predecessors written for the current job

      void show_header_with_title(OutputBuffer &out, const QStatParameter &parameter, const char *title);

      static void show_header_with_subtitle(OutputBuffer &out, job_additional_info_t subtitle, const char *name, const char *value);

      static void show_queues_or_resource_started(OutputBuffer &out, int scope, bool queue, bool hard);
   public:
      /** @brief Build the plain text view
       * @param parameter the call's parameters
       */
      explicit QStatDefaultViewPlain(const ProcedureParameter &parameter) : QStatDefaultViewBase(parameter) {};
      ~QStatDefaultViewPlain() override = default;

      // region General report handling
      void report_started(OutputBuffer &out, QStatParameter &parameter) override;
      void report_finished(OutputBuffer &out, QStatParameter &parameter) override;
      void report_queue_section_started(OutputBuffer &out, QStatParameter &parameter) override;
      void report_queue_section_finished(OutputBuffer &out, QStatParameter &parameter) override;
      void report_queue_summary(OutputBuffer &out, const char* qname,  queue_summary_t *summary, QStatParameter &parameter) override;
      void report_queue_started(OutputBuffer &out, const char* qname, QStatParameter &parameter) override;
      void report_queue_load_alarm(OutputBuffer &out, const char* qname, const char* reason) override;
      void report_queue_suspend_alarm(OutputBuffer &out, const char* qname, const char* reason) override;
      void report_queue_message(OutputBuffer &out, const char* qname, const char *message) override;
      void report_queue_resource_started(OutputBuffer &out, const char* name) override;
      void report_queue_resource_finished(OutputBuffer &out, const char* name) override;
      void report_queue_resource(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::CE> resource,
                                 const char *dom, const char *name, const char *value, const char *details) override;
      void report_queue_finished(OutputBuffer &out, const char* qname, QStatParameter &parameter) override;
      void report_queue_jobs_started(OutputBuffer &out, const char* qname, QStatParameter &parameter) override;
      void report_queue_jobs_finished(OutputBuffer &out, const char* qname, QStatParameter &parameter) override;
      void report_pending_jobs_started(OutputBuffer &out, QStatParameter &parameter) override;
      void report_pending_jobs_finished(OutputBuffer &out) override;
      void report_finished_jobs_started(OutputBuffer &out, QStatParameter &parameter) override;
      void report_finished_jobs_finished(OutputBuffer &out) override;
      void report_error_jobs_started(OutputBuffer &out, QStatParameter &parameter) override;
      void report_error_jobs_finished(OutputBuffer &out) override;
      // endregion

      // region Job handling
      void report_job(OutputBuffer &out, uint32_t jid, job_summary_t *summary, QStatParameter &parameter, QStatModelBase &model) override;
      void report_sub_tasks_started(OutputBuffer &out) override;
      void report_sub_task(OutputBuffer &out, task_summary_t *summary) override;
      void report_sub_tasks_finished(OutputBuffer &out) override;
      void report_additional_info(OutputBuffer &out, job_additional_info_t name, const char* value) override;
      void report_requested_pe(OutputBuffer &out, const char* pe_name, const char* pe_range) override;
      void report_granted_pe(OutputBuffer &out, const char* pe_name, int pe_slots) override;
      void report_default_request_started(OutputBuffer &out) override;
      void report_default_request_finished(OutputBuffer &out) override;
      void report_default_request(OutputBuffer &out, const char* name, const char* value) override;
      void report_hard_resources_started(OutputBuffer &out, int scope) override;
      void report_hard_resource(OutputBuffer &out, int scope, ocs::tom::ConstElement<ocs::tom::CE> resource,
                                const char *name, const char *value, double uc) override;
      void report_hard_resources_finished(OutputBuffer &out) override;
      void report_soft_resources_started(OutputBuffer &out, int scope) override;
      void report_soft_resource(OutputBuffer &out, int scope, ocs::tom::ConstElement<ocs::tom::CE> resource,
                                const char *name, const char *value, double uc) override;
      void report_soft_resources_finished(OutputBuffer &out) override;
      void report_hard_requested_queues_started(OutputBuffer &out, int scope) override;
      void report_hard_requested_queue(OutputBuffer &out, int scope, const char* name) override;
      void report_hard_requested_queues_finished(OutputBuffer &out) override;
      void report_soft_requested_queues_started(OutputBuffer &out, int scope) override;
      void report_soft_requested_queue(OutputBuffer &out, int scope, const char* name) override;
      void report_soft_requested_queues_finished(OutputBuffer &out) override;
      void report_predecessors_requested_started(OutputBuffer &out) override;
      void report_predecessor_requested(OutputBuffer &out, const char* name) override;
      void report_predecessors_requested_finished(OutputBuffer &out) override;
      void report_predecessors_started(OutputBuffer &out) override;
      void report_predecessor(OutputBuffer &out, uint32_t jid) override;
      void report_predecessors_finished(OutputBuffer &out) override;
      void report_ad_predecessors_requested_started(OutputBuffer &out) override;
      void report_ad_predecessor_requested(OutputBuffer &out, const char* name) override;
      void report_ad_predecessors_requested_finished(OutputBuffer &out) override;
      void report_ad_predecessors_started(OutputBuffer &out) override;
      void report_ad_predecessor(OutputBuffer &out, uint32_t jid) override;
      void report_ad_predecessors_finished(OutputBuffer &out) override;
      void report_binding_started(OutputBuffer &out) override;
      void report_binding(OutputBuffer &out, const char *binding) override;
      void report_binding_attribute(OutputBuffer &out, const char *name, const char *value) override;
      void report_binding_attribute(OutputBuffer &out, const char *name, uint32_t value) override;
      void report_binding_finished(OutputBuffer &out) override;
      void report_job_finished(OutputBuffer &out, uint32_t jid) override;
      // endregion

   };
}