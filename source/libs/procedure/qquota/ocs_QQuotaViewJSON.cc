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
 * @brief JSON rendering of `qquota`
 */

#include <ostream>

#include "ocs_QQuotaViewJSON.h"

#include <ranges>

#include "ocs_QQuotaViewBase.h"

/** @brief Build the JSON view
 * @param parameter the call's parameters
 * @return none
 */
ocs::QQuotaViewJSON::QQuotaViewJSON(const QQuotaParameter &parameter) : QQuotaViewBase(parameter) {
}

ocs::QQuotaViewJSON::~QQuotaViewJSON() = default;

void
ocs::QQuotaViewJSON::report_started(OutputBuffer &out) {
   // start
   out.indent(indent).append("{\n");
   indent++;

   // header
   out.indent(indent).append("\"$schema\": \"https://json-schema.org/draft/2020-12/schema\",\n");
   out.indent(indent)
      .append("\"$id\": \"https://raw.githubusercontent.com/hpc-gridware/clusterscheduler/master/source/dist/util/resources/json-schemas/v9.2/ocs-qquota-root.schema.json\",\n");

   // start of quota usage array
   out.indent(indent).append("\"quota_usage\": [\n");
   indent++;
}

void
ocs::QQuotaViewJSON::report_finished(OutputBuffer &out) {
   // terminate last rule if there was one
   if (!first_rule) {
      out.append("\n");
   }

   // end of quota array
   indent--;
   out.indent(indent).append("]\n");

   // end of json output
   indent--;
   out.indent(indent).append("}\n");
}

/** @brief Begin a JSON rule object, emitting the RQS and rule names.
 *
 * Both names are server-supplied object data routed through raw2quotedJSON()
 * (escapes and quotes the value, CWE-116). NULL is rendered as an empty string
 * to avoid constructing std::string(nullptr) (CS-2338).
 *
 * @param out        buffer to write to
 * @param rqs_name   resource-quota-set name (RQS_name); server-supplied, may be NULL
 * @param rule_name  rule name (RQR_name); server-supplied, may be NULL
 * @return none
 */
void
ocs::QQuotaViewJSON::report_limit_rule_begin(OutputBuffer &out, const char *rqs_name, const char *rule_name) {
   // terminate last rule  if there was one
   if (!first_rule) {
      out.append(",\n");
   } else {
      first_rule = false;
   }

   // start of rule
   out.indent(indent).append("{\n");
   indent++;

   // rule attributes
   out.indent(indent).append("\"rqs_name\": ").append(raw2quotedJSON(rqs_name)).append(",\n");
   out.indent(indent).append("\"rule_name\": ").append(raw2quotedJSON(rule_name));
}

void
ocs::QQuotaViewJSON::report_limit_rule_finished(OutputBuffer &out) {
   // terminate still open filter
   if (!last_filter_name.empty()) {
      out.append("\n");
      indent--;
      out.indent(indent).append("]\n");
      indent--;
      out.indent(indent).append("}");
   }
   last_filter_name.clear();
}

/** @brief Emit one filter scope value as a JSON object into the filter array.
 *
 * The value is server-supplied object data (RQS scope name, ST_name), so it is
 * always routed through raw2quotedJSON() - which adds the surrounding quotes and
 * escapes embedded quotes/backslashes/control characters - so it cannot break out
 * of the JSON string (CWE-116, CS-2338). A NULL value renders as an empty
 * string. Both the same-filter (append) and new-filter branches escape identically.
 *
 * @param out        buffer to write to
 * @param filter_name  filter keyword (e.g. "users"); fixed literal, not user data
 * @param value        scope name to emit; server-supplied, may be NULL
 * @param exclude      true for an xscope (excluded) entry, false otherwise
 * @return none
 */
void
ocs::QQuotaViewJSON::report_limit_string_value(OutputBuffer &out, const char *filter_name, const char *value,
                                               const bool exclude) {

   if (last_filter_name == filter_name) {
      // if we have the same filer as previously, then just append the name to the array
      out.append(",\n");
      out.indent(indent).append("{\n");
      indent++;
      out.indent(indent).append("\"exclude\": ").append(exclude ? "true" : "false").append(",\n");
      out.indent(indent).append("\"name\": ").append(raw2quotedJSON(value)).append("\n");
      indent--;
      out.indent(indent).append("}");
   } else {
      // new filter then close the last one if we had one
      if (!last_filter_name.empty()) {
         out.append("\n");
         indent--;
         out.indent(indent).append("]");

      }
      out.append(",\n");
      out.indent(indent).append("\"").append(filter_name).append("\": [\n");
      indent++;
      out.indent(indent).append("{\n");
      indent++;
      out.indent(indent).append("\"exclude\": ").append(exclude ? "true" : "false").append(",\n");
      out.indent(indent).append("\"name\": ").append(raw2quotedJSON(value)).append("\n");
      indent--;
      out.indent(indent).append("}");
   }
   last_filter_name = filter_name;
}

/** @brief Emit a resource limit (name, optional usage, max) as JSON.
 *
 * The resource name is server-supplied and routed through raw2quotedJSON()
 * (escapes and quotes the value, CWE-116). NULL is rendered as an empty string
 * to avoid constructing std::string(nullptr) (CS-2338).
 *
 * @param out        buffer to write to
 * @param resource  resource name; server-supplied, may be NULL
 * @param type      the resource's type; not used by this format
 * @param max       configured limit value
 * @param used      current usage; 0 means omit (e.g. static non-consumable limits)
 * @return none
 */
void
ocs::QQuotaViewJSON::report_resource_value(OutputBuffer &out, const char* resource, CEntry::Type /*type*/,
                                           const uint64_t max, const uint64_t used) {
   // show the resource and the max limit.
   // `used` is optional. not available for static limits (non-consumables)
   out.append(",\n");
   out.indent(indent).append("\"resource\": ").append(raw2quotedJSON(resource)).append(",\n");
   if (used != 0) {
      out.indent(indent).append("\"used\": ").format("{}", used).append(",\n");
   }
   out.indent(indent).append("\"max\": ").format("{}", max);
}

