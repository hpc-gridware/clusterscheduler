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
 * @brief XML rendering of `qquota`
 */

#include <format>
#include <string>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_EscapedString.h"

#include "ocs_QQuotaViewBase.h"
#include "ocs_QQuotaViewXML.h"


/** @brief Build the XML view
 * @param parameter the call's parameters
 */
ocs::QQuotaViewXML::QQuotaViewXML(const QQuotaParameter &parameter) : QQuotaViewBase(parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

ocs::QQuotaViewXML::~QQuotaViewXML() {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QQuotaViewXML::report_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("<?xml version='1.0'?>\n");
   out.append("<qquota_result xmlns=\"https://github.com/hpc-gridware/clusterscheduler/raw/master/source/dist/util/resources/schemas/qquota/qquota.xsd\">\n");
   DRETURN_VOID;
}

void
ocs::QQuotaViewXML::report_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("</qquota_result>\n");
   DRETURN_VOID;
}

void
ocs::QQuotaViewXML::report_limit_rule_begin(OutputBuffer &out, const char* rqs_name, const char *rule_name) {
   DENTER(TOP_LAYER);
   const std::string rule = std::format("{}/{}", rqs_name ? rqs_name : "", rule_name ? rule_name : "");
   out.append(" <qquota_rule name='").append(xml_escaped(rule.c_str())).append("'>\n");
   DRETURN_VOID;
}

void
ocs::QQuotaViewXML::report_limit_string_value(OutputBuffer &out, const char *name, const char *value,
                                              const bool exclude) {
   DENTER(TOP_LAYER);
   if (exclude) {
      out.append("   <x").append(xml_escaped(name)).append(">");
   } else {
      out.append("   <").append(xml_escaped(name)).append(">");
   }
   out.append(xml_escaped(value));
   if (exclude) {
      out.append("</x").append(xml_escaped(name)).append(">\n");
   } else {
      out.append("</").append(xml_escaped(name)).append(">\n");
   }
   DRETURN_VOID;
}

void
ocs::QQuotaViewXML::report_limit_rule_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append(" </qquota_rule>\n");
   DRETURN_VOID;
}

void
ocs::QQuotaViewXML::report_resource_value(OutputBuffer &out, const char *resource, CEntry::Type /*type*/, uint64_t max,
                                          uint64_t used) {
   DENTER(TOP_LAYER);
   out.append("   <limit resource='").append(xml_escaped(resource)).append("' ");
   out.append("limit='").format("{}", max).append("'");

   out.append(" value='").format("{}", used).append("'");
   out.append("/>\n");
   DRETURN_VOID;
}

