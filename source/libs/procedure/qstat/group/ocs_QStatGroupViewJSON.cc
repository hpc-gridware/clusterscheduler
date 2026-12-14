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
 * @brief JSON rendering of `qstat -g c`
 */

#include <format>

#include "uti/ocs_Bits.h"
#include "uti/sge_rmon_macros.h"

#include "qstat/group/ocs_QStatGroupViewJSON.h"

#include "qstat/ocs_QStatParameter.h"

void ocs::QStatGroupViewJSON::report_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   out.indent(indent).append("{\n");

   indent++;
   out.indent(indent).append("\"$schema\": \"https://json-schema.org/draft/2020-12/schema\",\n");
   out.indent(indent)
      .append("\"$id\": \"https://raw.githubusercontent.com/hpc-gridware/clusterscheduler/master/source/dist/util/resources/json-schemas/v9.2/ocs-qstat-cqueue.schema.json\",\n");

   out.indent(indent).append("\"queues\": [\n");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatGroupViewJSON::report_finished(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (!first_queue) {
      out.append("\n");
   }
   // final close object
   indent--;
   out.indent(indent).append("]\n");
   indent--;
   out.indent(indent).append("}\n");
   DRETURN_VOID;
}

void ocs::QStatGroupViewJSON::report_cqueue(OutputBuffer &out, const char* cq_name, Summary *summary,
                                            QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (!first_queue) {
      out.append(",\n");
   } else {
      first_queue = false;
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(cq_name)).append(",\n");
   if (summary->is_load_available) {
      out.indent(indent).append("\"load\": ").format("{:g}", summary->load).append(",\n");
   }
   out.indent(indent).append("\"used\": ").format("{}", summary->used).append(",\n");
   out.indent(indent).append("\"resv\": ").format("{}", summary->resv).append(",\n");
   out.indent(indent).append("\"available\": ").format("{}", summary->available).append(",\n");
   out.indent(indent).append("\"total\": ").format("{}", summary->total).append(",\n");
   out.indent(indent).append("\"temp_disabled\": ").format("{}", summary->temp_disabled).append(",\n");
   out.indent(indent).append("\"manual_intervention\": ").format("{}", summary->manual_intervention);

   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_EXTENDED)) {
      out.append(",\n");
      out.indent(indent).append("\"suspend_manual\": ").format("{}", summary->suspend_manual).append(",\n");
      out.indent(indent).append("\"suspend_threshold\": ").format("{}", summary->suspend_threshold).append(",\n");
      out.indent(indent).append("\"suspend_on_subordinate\": ").format("{}", summary->suspend_on_subordinate)
         .append(",\n");
      out.indent(indent).append("\"suspend_calendar\": ").format("{}", summary->suspend_calendar).append(",\n");
      out.indent(indent).append("\"unknown\": ").format("{}", summary->unknown).append(",\n");
      out.indent(indent).append("\"load_alarm\": ").format("{}", summary->load_alarm).append(",\n");
      out.indent(indent).append("\"disabled_manual\": ").format("{}", summary->disabled_manual).append(",\n");
      out.indent(indent).append("\"disabled_calendar\": ").format("{}", summary->disabled_calendar).append(",\n");
      out.indent(indent).append("\"ambiguous\": ").format("{}", summary->ambiguous).append(",\n");
      out.indent(indent).append("\"orphaned\": ").format("{}", summary->orphaned).append(",\n");
      out.indent(indent).append("\"error\": ").format("{}", summary->error).append("\n");
   } else {
      out.append("\n");
   }

   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}
