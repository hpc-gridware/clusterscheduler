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
ocs::QHostViewXML::start(std::ostream &os) {
   os << "<?xml version='1.0'?>" << std::endl;
   os << "<qhost xmlns:xsd=\"https://github.com/hpc-gridware/clusterscheduler/raw/master/source/dist/util/resources/schemas/qhost/qhost.xsd\">" << std::endl;
   indent_++;
}

void
ocs::QHostViewXML::end(std::ostream &os) {
   indent_--;
   os << "</qhost>" << std::endl;
}

void
ocs::QHostViewXML::host_start(std::ostream &os, const char* host_name) {
   os << std::string(indent_ * 3, ' ');
   os << "<host name='" << EscapedString(host_name) << "'>" << std::endl;
   indent_++;
}

void
ocs::QHostViewXML::host_end(std::ostream &os) {
   indent_--;
   os << std::string(indent_ * 3, ' ');
   os << "</host>" << std::endl;
}

void
ocs::QHostViewXML::host_value(std::ostream &os, const char *format, const char *name, const char *value) {
   os << std::string(indent_ * 3, ' ');
   os << "<hostvalue name='" << EscapedString(name) << "'>" << EscapedString(value) << "</hostvalue>" << std::endl;
}

void
ocs::QHostViewXML::host_value(std::ostream &os, const char *format_str, const char* name, const uint64_t value) {
   os << std::string(indent_ * 3, ' ');
   os << "<hostvalue name='" << EscapedString(name) << "'>" << value << "</hostvalue>" << std::endl;
}

void
ocs::QHostViewXML::host_value(std::ostream &os, const char *format_str, const char* name, const double value) {
   os << std::string(indent_ * 3, ' ');
   os << "<hostvalue name='" << EscapedString(name) << "'>" << value << "</hostvalue>" << std::endl;
}

void
ocs::QHostViewXML::queue_start(std::ostream &os, const char *format_str, const char* qname) {
   os << std::string(indent_ * 3, ' ');
   os << "<queue name='" << EscapedString(qname) << "'>" << std::endl;
   indent_++;
}

void
ocs::QHostViewXML::queue_end(std::ostream &os) {
   indent_--;
   os << std::string(indent_ * 3, ' ');
   os << "</queue>" << std::endl;
}

void
ocs::QHostViewXML::queue_value(std::ostream &os, const char* qname, const char *format_str, const char* name, const char *value) {
   os << std::string(indent_ * 3, ' ');
   os << "<queuevalue qname='" << EscapedString(qname) << "' name='" << EscapedString(name) << "'>" << EscapedString(value) << "</queuevalue>" << std::endl;
}

void
ocs::QHostViewXML::queue_value(std::ostream &os, const char* qname, const char *format_str, const char* name, const uint32_t value) {
   os << std::string(indent_ * 3, ' ');
   os << "<queuevalue qname='" << EscapedString(qname) << "' name='" << EscapedString(name) << "'>" << value << "</queuevalue>" << std::endl;
}

void
ocs::QHostViewXML::job_start(std::ostream &os, const char *format_str, const uint32_t jid) {
   os << std::string(indent_ * 3, ' ');
   os << "<job name='" << jid << "'>" << std::endl;
   indent_++;
}

void
ocs::QHostViewXML::job_end(std::ostream &os) {
   indent_--;
   os << std::string(indent_ * 3, ' ');
   os << "</job>" << std::endl;
}

void
ocs::QHostViewXML::job_value(std::ostream &os, const uint32_t jid, const char *format_str, const char* name, const char *value) {
   if (name != nullptr && value != nullptr) {
      os << std::string(indent_ * 3, ' ');
      os << "<jobvalue jobid='" << jid << "' name='" << EscapedString(name) << "'>" << EscapedString(value) << "</jobvalue>" << std::endl;
   }
}

void
ocs::QHostViewXML::job_value(std::ostream &os, const uint32_t jid, const char *format_str, const char* name, const uint64_t value, bool as_timestamp) {
   if (name != nullptr) {
      os << std::string(indent_ * 3, ' ');
      os << "<jobvalue jobid='" << jid << "' name='" << EscapedString(name) << "'>" << value << "</jobvalue>" << std::endl;
   }
}

/**
 * @brief Write a floating point value of a job as a jobvalue element
 *
 * The value is written with the precision of the plain output: the format of the plain column is applied and
 * the padding is stripped, so the XML output shows exactly the digits qhost shows (CS-913).
 *
 * @param os stream to write to
 * @param jid the job id
 * @param format_str the std::format specification of the plain column, or nullptr for 6 decimals
 * @param name the attribute name; nothing is written for nullptr
 * @param value the value
 */
void
ocs::QHostViewXML::job_value(std::ostream &os, const uint32_t jid, const char *format_str, const char *name,
                             const double value) {
   if (name != nullptr) {
      const std::string text = format_str != nullptr ? format_plain_value(format_str, value)
                                                     : std::format("{:.6f}", value);
      os << std::string(indent_ * 3, ' ');
      os << "<jobvalue jobid='" << jid << "' name='" << EscapedString(name) << "'>" << text << "</jobvalue>"
         << std::endl;
   }
}

void
ocs::QHostViewXML::resource_value(std::ostream &os, const char* dominance, const char* name, const char* value, const char *details, bool as_string) {
   if (name != nullptr && value != nullptr) {
      os << std::string(indent_ * 3, ' ');
      os << "<resourcevalue name='" << EscapedString(name) << "' dominance='" << EscapedString(dominance) << "'>" << EscapedString(value) << "</resourcevalue>" << std::endl;
   }
}

void
ocs::QHostViewXML::resource_value(std::ostream &os, const char* dominance, const char* name, uint64_t value, const char *details, bool as_string) {
   if (name != nullptr) {
      os << std::string(indent_ * 3, ' ');
      os << "<resourcevalue name='" << EscapedString(name) << "' dominance='" << EscapedString(dominance) << "'>" << value << "</resourcevalue>" << std::endl;
   }
}

void
ocs::QHostViewXML::resource_value(std::ostream &os, const char* dominance, const char* name, double value, const char *details, bool as_string) {
   if (name != nullptr) {
      os << std::string(indent_ * 3, ' ');
      os << "<resourcevalue name='" << EscapedString(name) << "' dominance='" << EscapedString(dominance) << "'>" << value << "</resourcevalue>" << std::endl;
   }
}

