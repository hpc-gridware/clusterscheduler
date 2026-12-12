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
 * @brief Plain text rendering of `qquota`
 */

#include <format>
#include <string>

#include "uti/sge_rmon_macros.h"
#include "uti/ocs_string_format.h"
#include "uti/ocs_FormatText.h"

#include "sgeobj/sge_ulong.h"

#include "ocs_QQuotaViewBase.h"
#include "ocs_QQuotaViewPlain.h"

#include "msg_qquota.h"

/** @brief Build the plain text view
 * @param parameter the call's parameters
 */
ocs::QQuotaViewPlain::QQuotaViewPlain(const QQuotaParameter &parameter) : QQuotaViewBase(parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

ocs::QQuotaViewPlain::~QQuotaViewPlain() = default;

void
ocs::QQuotaViewPlain::report_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QQuotaViewPlain::report_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void
ocs::QQuotaViewPlain::report_limit_rule_begin(OutputBuffer &out, const char *rqs_name, const char *rule_name) {
   DENTER(TOP_LAYER);
   if (print_header) {
      print_header = false;
      out.format("{:<20.20} ", ocs::ascii_width(MSG_HEADER_RULE))
         .format("{:<20.20} ", ocs::ascii_width(MSG_HEADER_LIMIT)).append(MSG_HEADER_FILTER).append("\n");
      out.append(80, '-').append("\n");
   }

   const std::string rule = std::format("{}/{}", rqs_name ? rqs_name : "", rule_name ? rule_name : "");
   out.format("{:<20.20} ", ocs::ascii_width(rule));
   DRETURN_VOID;
}

void
ocs::QQuotaViewPlain::report_limit_string_value(OutputBuffer &out, const char *name, const char *value,
                                                const bool exclude) {
   DENTER(TOP_LAYER);
   if (last_name != name) {
      filter_type_changed = true;
   }
   if (filter_type_changed) {
      if (first_filter_type) {
         first_filter_type = false;
      } else {
         filter_text += ' ';
      }
      filter_text += name;
      filter_text += ' ';
      filter_text += exclude ? "!" : "";
      filter_text += value != nullptr ? value : "";
      filter_type_changed = false;
   } else {
      filter_text += ',';
      filter_text += exclude ? "!" : "";
      filter_text += value != nullptr ? value : "";
   }
   last_exclude = exclude;
   last_name = name;
   DRETURN_VOID;
}

void
ocs::QQuotaViewPlain::report_limit_rule_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   if (filter_text.empty()) {
      out.append("-");
   } else {
      out.append(filter_text);
      filter_text.clear();
      last_name = "";
      first_filter_type = true;
   }
   out.append("\n");
   DRETURN_VOID;
}

/**
 * @brief Report the limit of a resource and what of it is used, as `<resource>=[<used>/]<max>`
 *
 * @param out buffer to write to
 * @param resource the name of the resource
 * @param type the type of the resource, deciding how memory and time values are written
 * @param max the limit
 * @param used what of the limit is used; 0 omits the part
 * @return nothing
 */
void
ocs::QQuotaViewPlain::report_resource_value(OutputBuffer &out, const char *resource, CEntry::Type type, uint64_t max,
                                            uint64_t used) {
   DENTER(TOP_LAYER);
   // Format memory and time values human-readably by attribute type (e.g. memory ->
   // "4.000G", time -> "01:00:00"); everything else is a whole uint64, printed as a plain
   // integer - NOT via ocs_double_append()'s "%f", which would render slots=10 as
   // "10.000000". Do not truncate the field (the previous "{:<20.20}" cut a large value
   // like 4294967296 to "42949672", making a 4 GiB limit look like ~43 million) (CS-2348).
   auto value_append = [type](std::string &target, const uint64_t v) {
      if (type == CEntry::Type::MEM || type == CEntry::Type::TIME) {
         ocs_double_append(target, static_cast<double>(v), type);
      } else {
         ocs::uti::append_number(target, v);
      }
   };
   std::string text(resource != nullptr ? resource : "");
   text.push_back('=');
   if (used != 0) {
      value_append(text, used);
      text.push_back('/');
   }
   value_append(text, max);
   out.format("{:<20} ", ocs::ascii_width(text));
   DRETURN_VOID;
}


