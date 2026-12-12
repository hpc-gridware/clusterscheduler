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
 * @brief XML rendering of `qrstat`
 */

#include <algorithm>
#include <format>
#include <string>

#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

#include "sgeobj/sge_advance_reservation.h"
#include "sgeobj/ocs_EscapedString.h"

#include "ocs_QRStatParameterClient.h"
#include "qrstat/ocs_QRStatViewXML.h"

/** @brief Build the XML view
 * @param parameter the call's parameters
 */
ocs::QRStatViewXML::QRStatViewXML(const QRStatParameter &parameter) : QRStatViewBase(parameter) {
}

void
ocs::QRStatViewXML::report_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("<?xml version='1.0'?>\n");
   out.append("<qrstat xmlns:xsd=\"https://github.com/hpc-gridware/clusterscheduler/raw/master/source/dist/util/resources/schemas/qrstat/qrstat.xsd\">\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("</qrstat>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_ar_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("   <ar_summary>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_ar_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("   </ar_summary>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_ar_node_ulong(OutputBuffer &out, const char *name, uint32_t value) {
   DENTER(TOP_LAYER);
   out.append("      <").append(name).append(">").format("{}", value).append("</").append(name).append(">\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_ar_node_duration(OutputBuffer &out, const char *name, u_long value) {
   DENTER(TOP_LAYER);
   const uint32_t value32 = sge_gmt64_to_gmt32(value);
   const uint32_t days    = value32 / 86400;
   const uint32_t hours   = (value32 / 3600) % 24;
   const uint32_t minutes = (value32 / 60) % 60;
   const uint32_t seconds = value32 % 60;

   out.append("      <").append(name).append(">");
   if (days > 0) {
      out.format("{}:{:02}:{:02}:{:02}", days, hours, minutes, seconds);
   } else {
      out.format("{:02}:{:02}:{:02}", hours, minutes, seconds);
   }
   out.append("</").append(name).append(">\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_ar_node_string(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   // an element name must not contain blanks, e.g. the name master hard queue_list
   std::string element{name};
   std::ranges::replace(element, ' ', '_');
   if (value != nullptr) {
      out.append("      <").append(element).append(">").append(xml_escaped(value)).append("</").append(element)
         .append(">\n");
   } else {
      out.append("      <").append(element).append("/>\n");
   }
   DRETURN_VOID;
}

/** @brief Write a time attribute of an advance reservation as an XML element
 * @param out buffer to write to
 * @param name the name of the attribute, used as element name
 * @param value the time in microseconds since the epoch
 * @return nothing
 */
void ocs::QRStatViewXML::report_ar_node_time(OutputBuffer &out, const char *name, uint64_t value) {
   DENTER(TOP_LAYER);
   out.append("      <").append(name).append(">").append(ocs_ctime64(value, true)).append("</")
      .append(name).append(">\n");
   DRETURN_VOID;
}

/**
 * @brief Report the state of an advance reservation as its letter
 *
 * @param out buffer to write to
 * @param name the name of the attribute
 * @param state the AR state (`ar_state_t`)
 * @return nothing
 */
void ocs::QRStatViewXML::report_ar_node_state(OutputBuffer &out, const char *name, uint32_t state) {
   DENTER(TOP_LAYER);
   out.append("      <").append(name).append(">").append(ocs_ar_state_letter(static_cast<ar_state_t>(state)))
      .append("</").append(name).append(">\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_resource_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      <resource_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_resource_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      </resource_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_resource_list_node_str(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   out.append("         <resource name=\"").append(xml_escaped(name)).append("\" type=\"")
      .append(xml_escaped(value)).append("\"/>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_resource_list_node_double(OutputBuffer &out, const char *name, const double value) {
   DENTER(TOP_LAYER);
   out.append("         <resource name=\"").append(xml_escaped(name)).append("\" type=\"").format("{:g}", value)
      .append("\"/>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_resource_list_node_uint64(OutputBuffer &out, const char *name, const uint64_t value) {
   DENTER(TOP_LAYER);
   out.append("         <resource name=\"").append(xml_escaped(name)).append("\" type=\"").format("{}", value)
      .append("\"/>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_resource_list_node_bool(OutputBuffer &out, const char *name, bool value) {
   DENTER(TOP_LAYER);
   out.append("         <resource name=\"").append(xml_escaped(name)).append("\" type=\"")
      .format("{}", static_cast<int>(value))
      .append("\"/>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_ar_node_boolean(OutputBuffer &out, const char *name, bool value) {
   DENTER(TOP_LAYER);
   out.append("      <").append(name).append(">").append(value ? "true" : "false").append("</").append(name)
      .append(">\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_exec_queue_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      <exec_queue_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_exec_queue_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      </exec_queue_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_exec_queue_list_node(OutputBuffer &out, const char *name, u_int value) {
   DENTER(TOP_LAYER);
   out.append("         <exec_queue><queue_instance>").append(xml_escaped(name)).append("</queue_instance><slots>")
      .format("{}", value).append("</slots></exec_queue>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_exec_binding_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      <exec_binding_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_exec_binding_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      </exec_binding_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_exec_binding_list_node(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   out.append("         <exec_binding><exec_host>").append(xml_escaped(name)).append("</exec_host><binding>")
      .append(xml_escaped(value)).append("</binding></exec_binding>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_granted_resource_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      <granted_resource_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_granted_resource_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      </granted_resource_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_granted_resource_list_node(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   out.append("         <granted_resource><exec_host>").append(xml_escaped(name))
      .append("</exec_host><resource_map>").append(xml_escaped(value)).append("</resource_map></granted_resource>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_granted_parallel_environment_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      <granted_parallel_environment>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_granted_parallel_environment_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      </granted_parallel_environment>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_granted_parallel_environment_node(OutputBuffer &out, const char *name,
                                                                  const char *slots_range) {
   DENTER(TOP_LAYER);
   out.append("         <parallel_environment>").append(xml_escaped(name)).append("</parallel_environment>\n");
   out.append("         <slots>").append(xml_escaped(slots_range)).append("</slots>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_mail_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      <mail_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_mail_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      </mail_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_mail_list_node(OutputBuffer &out, const char *name, const char *host) {
   DENTER(TOP_LAYER);
   out.append("         <mail  user=\"").append(xml_escaped(name)).append("\" host=\"").append(xml_escaped(host))
      .append("\"/>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_acl_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      <acl_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_acl_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      </acl_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_acl_list_node(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   out.append("         <acl  user=\"").append(xml_escaped(name)).append("\"/>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_xacl_list_start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      <xacl_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_xacl_list_finish(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("      </xacl_list>\n");
   DRETURN_VOID;
}

void ocs::QRStatViewXML::report_xacl_list_node(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   out.append("         <acl  user=\"").append(xml_escaped(name)).append("\"/>\n");
   DRETURN_VOID;
}