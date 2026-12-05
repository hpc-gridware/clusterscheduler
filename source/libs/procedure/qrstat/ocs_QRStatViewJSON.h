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
 * @brief JSON rendering of `qrstat`
 */

#include "ocs_QRStatViewBase.h"
#include "tom/ocs_Types.h"

namespace ocs {
   /** @brief Renders the `qrstat` report as JSON
    *
    * A comma belongs between the entries of a JSON array but not before the
    * first one, and the hooks do not announce which entry they are, so the view
    * remembers per list whether it has already written something.
    *
    * @ingroup libprocedure
    */
   class QRStatViewJSON : public QRStatViewBase {
      bool first_ar = true;         ///< Whether no reservation has been written yet
      bool first_ar_attr = true;    ///< Whether no attribute of the current reservation has been written yet
      bool first_resource = true;   ///< Whether no resource has been written yet
      bool first_queue = true;      ///< Whether no granted queue has been written yet
      bool first_binding = true;    ///< Whether no core binding has been written yet
      bool first_granted_resource = true;    ///< Whether no core binding has been written yet
      bool first_mail = true;       ///< Whether no mail recipient has been written yet
      bool first_acl = true;        ///< Whether no allowed user has been written yet
      bool first_xacl = true;       ///< Whether no barred user has been written yet
      int indent = 0;               ///< Current indentation depth
   public:
      explicit QRStatViewJSON(const QRStatParameter &parameter);
      ~QRStatViewJSON() override = default;

      void report_start(OutputBuffer &out) override;
      void report_finish(OutputBuffer &out) override;
      void report_ar_start(OutputBuffer &out) override;
      void report_ar_finish(OutputBuffer &out) override;
      void report_ar_node_ulong(OutputBuffer &out, const char *name, uint32_t value) override;

      void report_ar_node_duration(OutputBuffer &out, const char *name, uint64_t value) override;
      void report_ar_node_string(OutputBuffer &out, const char *name, const char *value) override;
      void report_ar_node_time(OutputBuffer &out, const char *name, uint64_t value) override;
      void report_ar_node_state(OutputBuffer &out, const char *name, uint32_t state) override;
      void report_resource_list_start(OutputBuffer &out) override;
      void report_resource_list_finish(OutputBuffer &out) override;
      void report_resource_list_node_str(OutputBuffer &out, const char *name, const char *value) override;
      void report_resource_list_node_double(OutputBuffer &out, const char *name, double value) override;
      void report_resource_list_node_uint64(OutputBuffer &out, const char *name, uint64_t value) override;
      void report_resource_list_node_bool(OutputBuffer &out, const char *name, bool value) override;
      void report_ar_node_boolean(OutputBuffer &out, const char *name, bool value) override;
      void report_exec_queue_list_start(OutputBuffer &out) override;
      void report_exec_queue_list_finish(OutputBuffer &out) override;
      void report_exec_queue_list_node(OutputBuffer &out, const char *name, uint32_t value) override;
      void report_exec_binding_list_start(OutputBuffer &out) override;
      void report_exec_binding_list_finish(OutputBuffer &out) override;
      void report_exec_binding_list_node(OutputBuffer &out, const char *name, const char *value) override;
      void report_granted_resource_list_start(OutputBuffer &out) override;
      void report_granted_resource_list_finish(OutputBuffer &out) override;
      void report_granted_resource_list_node(OutputBuffer &out, const char *name, const char *value) override;
      void report_granted_parallel_environment_start(OutputBuffer &out) override;
      void report_granted_parallel_environment_finish(OutputBuffer &out) override;
      void report_granted_parallel_environment_node(OutputBuffer &out, const char *name,
                                                    const char *slots_range) override;
      void report_mail_list_start(OutputBuffer &out) override;
      void report_mail_list_finish(OutputBuffer &out) override;
      void report_mail_list_node(OutputBuffer &out, const char *name, const char *host) override;
      void report_acl_list_start(OutputBuffer &out) override;
      void report_acl_list_finish(OutputBuffer &out) override;
      void report_acl_list_node(OutputBuffer &out, const char *name) override;
      void report_xacl_list_start(OutputBuffer &out) override;
      void report_xacl_list_finish(OutputBuffer &out) override;
      void report_xacl_list_node(OutputBuffer &out, const char *name) override;
   };
}