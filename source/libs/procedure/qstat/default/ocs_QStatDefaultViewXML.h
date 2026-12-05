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
 * @brief XML rendering of plain `qstat`
 */

#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_XMLE.h"

#include "ocs_QStatDefaultViewBase.h"

namespace ocs {
   /** @brief Renders plain `qstat` as XML
    *
    * Unlike the other two formats this one does not write as it goes: it builds
    * a tree from the hook calls and lets the generic XML writer serialise
    * it at the end. The members below are the nodes currently being filled.
    *
    * @ingroup libprocedure
    */
   class QStatDefaultViewXML : public QStatDefaultViewBase {
      ocs::tom::ElementPtr<ocs::tom::XMLE> queue_list_elem;   ///< The element holding all queue instances
      ocs::tom::ElementPtr<ocs::tom::XMLE> queue_elem;        ///< The queue instance being filled

      ocs::tom::ElementPtr<ocs::tom::XMLE> job_list_elem;     ///< The element holding the job sections
      ocs::tom::ListPtr<ocs::tom::XMLE> job_list;             ///< The jobs of the current section
      ocs::tom::ElementPtr<ocs::tom::XMLE> job_elem;          ///< The job being filled


      void qstat_xml_create_job_list();

      void qstat_xml_finish_job_list(const char *state, ocs::tom::List<ocs::tom::XMLE> target_list);
   public:
      /** @brief Build the XML view
       * @param parameter the call's parameters
       */
      explicit QStatDefaultViewXML(const ProcedureParameter& parameter) : QStatDefaultViewBase(parameter) {};
      ~QStatDefaultViewXML() override = default;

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