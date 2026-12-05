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
 * @brief XML rendering of `qhost`
 */

#include <ostream>
#include <format>
#include <iomanip>
#include <string>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_EscapedString.h"

#include "qhost/ocs_QHostViewXML.h"

void
ocs::QHostViewXML::start(OutputBuffer &out) {
   out.append("<?xml version='1.0'?>").append('\n');
   out.append("<qhost xmlns:xsd=\"https://github.com/hpc-gridware/clusterscheduler/raw/master/source/dist/util/resources/schemas/qhost/qhost.xsd\">")
      .append('\n');
   indent_++;
}

void
ocs::QHostViewXML::end(OutputBuffer &out) {
   indent_--;
   out.append("</qhost>").append('\n');
}

void
ocs::QHostViewXML::host_start(OutputBuffer &out, const char* host_name) {
   out.indent(indent_);
   out.append("<host name='").append(xml_escaped(host_name)).append("'>").append('\n');
   indent_++;
}

void
ocs::QHostViewXML::host_end(OutputBuffer &out) {
   indent_--;
   out.indent(indent_);
   out.append("</host>").append('\n');
}

void
ocs::QHostViewXML::host_value(OutputBuffer &out, const char *format, const char *name, const char *value) {
   out.indent(indent_);
   out.append("<hostvalue name='").append(xml_escaped(name)).append("'>").append(xml_escaped(value))
      .append("</hostvalue>").append('\n');
}

void
ocs::QHostViewXML::host_value(OutputBuffer &out, const char *format_str, const char* name, const uint64_t value) {
   out.indent(indent_);
   out.append("<hostvalue name='").append(xml_escaped(name)).append("'>").format("{}", value).append("</hostvalue>")
      .append('\n');
}

void
ocs::QHostViewXML::host_value(OutputBuffer &out, const char *format_str, const char* name, const double value) {
   out.indent(indent_);
   out.append("<hostvalue name='").append(xml_escaped(name)).append("'>").format("{:g}", value).append("</hostvalue>")
      .append('\n');
}

void
ocs::QHostViewXML::queue_start(OutputBuffer &out, const char *format_str, const char* qname) {
   out.indent(indent_);
   out.append("<queue name='").append(xml_escaped(qname)).append("'>").append('\n');
   indent_++;
}

void
ocs::QHostViewXML::queue_end(OutputBuffer &out) {
   indent_--;
   out.indent(indent_);
   out.append("</queue>").append('\n');
}

void
ocs::QHostViewXML::queue_value(OutputBuffer &out, const char* qname, const char *format_str, const char* name,
                               const char *value) {
   out.indent(indent_);
   out.append("<queuevalue qname='").append(xml_escaped(qname)).append("' name='").append(xml_escaped(name))
      .append("'>").append(xml_escaped(value)).append("</queuevalue>").append('\n');
}

void
ocs::QHostViewXML::queue_value(OutputBuffer &out, const char* qname, const char *format_str, const char* name,
                               const uint32_t value) {
   out.indent(indent_);
   out.append("<queuevalue qname='").append(xml_escaped(qname)).append("' name='").append(xml_escaped(name))
      .append("'>").format("{}", value).append("</queuevalue>").append('\n');
}

void
ocs::QHostViewXML::job_start(OutputBuffer &out, const char *format_str, const uint32_t jid) {
   out.indent(indent_);
   out.append("<job name='").format("{}", jid).append("'>").append('\n');
   indent_++;
}

void
ocs::QHostViewXML::job_end(OutputBuffer &out) {
   indent_--;
   out.indent(indent_);
   out.append("</job>").append('\n');
}

void
ocs::QHostViewXML::job_value(OutputBuffer &out, const uint32_t jid, const char *format_str, const char* name,
                             const char *value) {
   if (name != nullptr && value != nullptr) {
      out.indent(indent_);
      out.append("<jobvalue jobid='").format("{}", jid).append("' name='").append(xml_escaped(name)).append("'>")
         .append(xml_escaped(value)).append("</jobvalue>").append('\n');
   }
}

void
ocs::QHostViewXML::job_value(OutputBuffer &out, const uint32_t jid, const char *format_str, const char* name,
                             const uint64_t value, bool as_timestamp) {
   if (name != nullptr) {
      out.indent(indent_);
      out.append("<jobvalue jobid='").format("{}", jid).append("' name='").append(xml_escaped(name)).append("'>")
         .format("{}", value).append("</jobvalue>").append('\n');
   }
}

/**
 * @brief Write a floating point value of a job as a jobvalue element
 *
 * The value is written with the precision of the plain output: the format of the plain column is applied and
 * the padding is stripped, so the XML output shows exactly the digits qhost shows (CS-913).
 *
 * @param out buffer to write to
 * @param jid the job id
 * @param format_str the std::format specification of the plain column, or nullptr for 6 decimals
 * @param name the attribute name; nothing is written for nullptr
 * @param value the value
 */
void
ocs::QHostViewXML::job_value(OutputBuffer &out, const uint32_t jid, const char *format_str, const char *name,
                             const double value) {
   if (name != nullptr) {
      const std::string text = format_str != nullptr ? format_plain_value(format_str, value)
                                                     : std::format("{:.6f}", value);
      out.indent(indent_);
      out.append("<jobvalue jobid='").format("{}", jid).append("' name='").append(xml_escaped(name)).append("'>")
         .append(text).append("</jobvalue>").append('\n');
   }
}

void
ocs::QHostViewXML::resource_value(OutputBuffer &out, const char* dominance, const char* name, const char* value,
                                  const char *details, bool as_string) {
   if (name != nullptr && value != nullptr) {
      out.indent(indent_);
      out.append("<resourcevalue name='").append(xml_escaped(name)).append("' dominance='")
         .append(xml_escaped(dominance)).append("'>").append(xml_escaped(value)).append("</resourcevalue>")
         .append('\n');
   }
}

void
ocs::QHostViewXML::resource_value(OutputBuffer &out, const char* dominance, const char* name, uint64_t value,
                                  const char *details, bool as_string) {
   if (name != nullptr) {
      out.indent(indent_);
      out.append("<resourcevalue name='").append(xml_escaped(name)).append("' dominance='")
         .append(xml_escaped(dominance)).append("'>").format("{}", value).append("</resourcevalue>").append('\n');
   }
}

void
ocs::QHostViewXML::resource_value(OutputBuffer &out, const char* dominance, const char* name, double value,
                                  const char *details, bool as_string) {
   if (name != nullptr) {
      out.indent(indent_);
      out.append("<resourcevalue name='").append(xml_escaped(name)).append("' dominance='")
         .append(xml_escaped(dominance)).append("'>").format("{:g}", value).append("</resourcevalue>").append('\n');
   }
}

