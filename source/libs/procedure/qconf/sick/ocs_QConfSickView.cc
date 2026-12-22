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
 * @brief See the header (CS-3680)
 */

#include <optional>
#include <string>
#include <vector>

#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

#include "ocs_QConfSickView.h"

namespace {
   using DetachedJsonWriter = rapidjson::PrettyWriter<rapidjson::StringBuffer>;

   /** @brief Write a string reference of a finding, if it is set
    * @param writer the JSON writer
    * @param key the member name
    * @param value the reference; an unset one writes nothing, not even the key
    * @return none
    */
   void
   detached_json_reference(DetachedJsonWriter &writer, const char *key, const std::optional<std::string> &value) {
      if (value.has_value()) {
         writer.Key(key);
         writer.String(value->c_str(), static_cast<rapidjson::SizeType>(value->size()));
      }
   }

   /** @brief Write a name list reference of a finding, if it is set
    * @param writer the JSON writer
    * @param key the member name
    * @param value the reference; an unset one writes nothing, not even the key
    * @return none
    */
   void
   detached_json_reference(DetachedJsonWriter &writer, const char *key,
                           const std::optional<std::vector<std::string>> &value) {
      if (value.has_value()) {
         writer.Key(key);
         writer.StartArray();
         for (const auto &name : *value) {
            writer.String(name.c_str(), static_cast<rapidjson::SizeType>(name.size()));
         }
         writer.EndArray();
      }
   }
}

/** @brief Write the findings in the requested format
 *
 * The plain form writes nothing for an empty report, the JSON form an envelope with an empty array
 * (CS-2324). The exit status is not the view's business: the model has set it already.
 *
 * @param out buffer to write to
 * @param settings the findings, empty when no setting is detached
 * @return none
 */
void
ocs::QConfSickView::show_report(OutputBuffer &out, const DetachedSettingList &settings) {
   if (output_format_ == ProcedureParameter::OutputFormat::JSON) {
      show_report_json(out, settings);
   } else {
      show_report_plain(out, settings);
   }
}

/** @brief Write one translated sentence per finding
 *
 * The sentences are those of the finding table in libs/sgeobj, so the output is the one `-sds` wrote before
 * the report was built from records.
 *
 * @param out buffer to write to
 * @param settings the findings
 * @return none
 */
void
ocs::QConfSickView::show_report_plain(OutputBuffer &out, const DetachedSettingList &settings) {
   std::string text;
   for (const auto &setting : settings) {
      ocs_detached_setting_append_plain(text, setting);
      text.push_back('\n');
   }
   out.append(text);
}

/** @brief Write the findings as the `detached_settings` array
 *
 * Generic on purpose: every finding gets the common fields and whichever typed references are set, so a new
 * finding type needs no change here. Which references a finding carries is defined by its finding type, see
 * ocs::DetachedFinding and the schema `ocs-qconf-detached_settings-list.schema.json`.
 *
 * @param out buffer to write to
 * @param settings the findings
 * @return none
 */
void
ocs::QConfSickView::show_report_json(OutputBuffer &out, const DetachedSettingList &settings) {
   rapidjson::StringBuffer sb;
   DetachedJsonWriter writer(sb);
   writer.SetIndent(' ', 3);

   writer.StartObject();
   writer.Key("$schema");
   writer.String("https://json-schema.org/draft/2020-12/schema");
   writer.Key("$id");
   writer.String("https://raw.githubusercontent.com/hpc-gridware/clusterscheduler/master/source/dist/util/resources/"
                 "json-schemas/v9.2/ocs-qconf-detached_settings-list.schema.json");
   writer.Key("detached_settings");
   writer.StartArray();
   for (const auto &setting : settings) {
      writer.StartObject();
      writer.Key("object_type");
      writer.String(setting.object_type.c_str(), static_cast<rapidjson::SizeType>(setting.object_type.size()));
      writer.Key("object");
      writer.String(setting.object.c_str(), static_cast<rapidjson::SizeType>(setting.object.size()));
      writer.Key("attribute");
      writer.String(setting.attribute.c_str(), static_cast<rapidjson::SizeType>(setting.attribute.size()));
      writer.Key("finding");
      writer.String(ocs_detached_finding_name(setting.finding));
      detached_json_reference(writer, "host", setting.host);
      detached_json_reference(writer, "hostgroup", setting.hostgroup);
      detached_json_reference(writer, "uncovered_hosts", setting.uncovered_hosts);
      writer.EndObject();
   }
   writer.EndArray();
   writer.EndObject();

   std::string document = sb.GetString();
   document.push_back('\n');
   out.append(document);
}
