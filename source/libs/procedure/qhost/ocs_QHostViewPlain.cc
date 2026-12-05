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
 * @brief Plain text rendering of `qhost`
 */

#include <ostream>
#include <iomanip>
#include <format>

#include "uti/sge_rmon_macros.h"
#include "uti/ocs_FormatText.h"

#include "qhost/ocs_QHostViewPlain.h"

#include "msg_qhost.h"

void
ocs::QHostViewPlain::start(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::end(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("\n");
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::host_start(OutputBuffer &out, const char* host_name) {
   DENTER(TOP_LAYER);
   if (print_host_header) {
      print_host_header = false;

      out.format("{:<23} {:<13.13} {:>4.4} {:>5.5} {:>5.5} {:>5.5} {:>6.6} {:>7.7} {:>7.7} {:>7.7} {:>7.7}\n",
                 ocs::ascii_width(MSG_HEADER_HOSTNAME), ocs::ascii_width(MSG_HEADER_ARCH),
                 ocs::ascii_width(MSG_HEADER_NPROC), ocs::ascii_width(MSG_HEADER_NSOC),
                 ocs::ascii_width(MSG_HEADER_NCOR), ocs::ascii_width(MSG_HEADER_NTHR),
                 ocs::ascii_width(MSG_HEADER_LOAD), ocs::ascii_width(MSG_HEADER_MEMTOT),
                 ocs::ascii_width(MSG_HEADER_MEMUSE), ocs::ascii_width(MSG_HEADER_SWAPTO),
                 ocs::ascii_width(MSG_HEADER_SWAPUS))
         .append(23 + 13 + 4 + 5 + 5 + 5 + 6 + 7 + 7 + 7 + 7 + 10*1, '-');
   }
   out.append("\n");
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::host_end(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::host_value(OutputBuffer &out, const char *format_str, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   const auto text = ocs::ascii_width(value);
   out.append(std::vformat(format_str, std::make_format_args(text)));
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::host_value(OutputBuffer &out, const char *format_str, const char* name, const uint64_t value) {
   DENTER(TOP_LAYER);
   out.append(std::vformat(format_str, std::make_format_args(value)));
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::host_value(OutputBuffer &out, const char *format_str, const char* name, double value) {
   DENTER(TOP_LAYER);
   out.append(std::vformat(format_str, std::make_format_args(value)));
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::queue_start(OutputBuffer &out, const char *format_str, const char *qname) {
   DENTER(TOP_LAYER);
   const auto text = ocs::ascii_width(qname);
   out.append("\n").append(std::vformat(format_str, std::make_format_args(text)));
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::queue_end(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::queue_value(OutputBuffer &out, const char* qname, const char *format_str, const char* name,
                                 const char *value) {
   DENTER(TOP_LAYER);
   const auto text = ocs::ascii_width(value);
   out.append(std::vformat(format_str, std::make_format_args(text)));
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::queue_value(OutputBuffer &out, const char* qname, const char *format_str, const char* name,
                                 const uint32_t value) {
   DENTER(TOP_LAYER);
   out.append(std::vformat(format_str, std::make_format_args(value)));
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::job_start(OutputBuffer &out, const char *format_str, const uint32_t jid) {
   DENTER(TOP_LAYER);
   if (format_str != nullptr) {
      out.append("\n").format("{}", format_str);
   }
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::job_end(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::job_value(OutputBuffer &out, const uint32_t jid, const char *format_str, const char* name,
                               const char *value) {
   DENTER(TOP_LAYER);
   if (format_str != nullptr) {
      const auto text = ocs::ascii_width(value);
      out.append(std::vformat(format_str, std::make_format_args(text)));
   }
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::job_value(OutputBuffer &out, const uint32_t jid, const char *format_str, const char* name,
                               uint64_t value, bool as_time_stamp) {
   DENTER(TOP_LAYER);
   if (format_str != nullptr) {
      out.append(std::vformat(format_str, std::make_format_args(value)));
   }
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::job_value(OutputBuffer &out, const uint32_t jid, const char *format_str, const char* name,
                               double value) {
   DENTER(TOP_LAYER);
   if (format_str != nullptr) {
      out.append(std::vformat(format_str, std::make_format_args(value)));
   }
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::resource_value(OutputBuffer &out, const char* dominance, const char* name, const char* value,
                                    const char *details, bool as_string) {
   DENTER(TOP_LAYER);
   out.append("\n").format("\t{}:{}={}", dominance, name, value);
   if (details != nullptr) {
      out.format(" ({})", details);
   }
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::resource_value(OutputBuffer &out, const char* dominance, const char* name, uint64_t value,
                                    const char *details, bool as_string) {
   DENTER(TOP_LAYER);
   out.append("\n").format("\t{}:{}={}", dominance, name, value);
   if (details != nullptr) {
      out.format(" ({})", details);
   }
   DRETURN_VOID;
}

void
ocs::QHostViewPlain::resource_value(OutputBuffer &out, const char* dominance, const char* name, double value,
                                    const char *details, bool as_string) {
   DENTER(TOP_LAYER);
   out.append("\n").format("\t{}:{}={}", dominance, name, value);
   if (details != nullptr) {
      out.format(" ({})", details);
   }
   DRETURN_VOID;
}
