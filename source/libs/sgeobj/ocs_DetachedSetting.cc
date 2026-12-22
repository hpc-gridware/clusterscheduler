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

#include <string>

#include "basis_types.h"
#include "uti/ocs_string_format.h"

#include "sgeobj/ocs_DetachedSetting.h"
#include "sgeobj/msg_sgeobjlib.h"

namespace {
   /** @brief A function that appends the plain sentence of one finding, without the line end */
   using DetachedPlainFormatter = void (*)(std::string &out, const ocs::DetachedSetting &setting);

   /** @brief The fixed facts of one finding type */
   struct DetachedFindingInfo {
      ocs::DetachedFinding finding;           ///< the finding type
      const char *name;                       ///< its `finding` value in the JSON form and the schema
      DetachedPlainFormatter append_plain;    ///< its sentence in the plain form
   };

   /** @brief Return a reference as a C string for a message argument
    * @param value the reference, may be unset
    * @return its text, an empty string when it is unset
    */
   const char *
   detached_text(const std::optional<std::string> &value) {
      return value.has_value() ? value->c_str() : "";
   }

   /** @brief The finding types: their JSON name and the message that renders them in the plain form
    *
    * The messages and their arguments are those the report used before it was built from records, so the
    * plain form is unchanged.
    */
   constexpr DetachedFindingInfo detached_finding_table[] = {
      {ocs::DetachedFinding::HOST_NOT_IN_HOSTLIST, "host_not_in_hostlist",
       [](std::string &out, const ocs::DetachedSetting &setting) {
          ocs::uti::sprintf_append(out, MSG_CQUEUE_UNUSEDATTRSETTING_SSS, setting.attribute.c_str(),
                                   detached_text(setting.host), setting.object.c_str());
       }},
      {ocs::DetachedFinding::HOSTGROUP_NOT_COVERED, "hostgroup_not_covered",
       [](std::string &out, const ocs::DetachedSetting &setting) {
          const char *hostgroup = detached_text(setting.hostgroup);
          ocs::uti::sprintf_append(out, MSG_CQUEUE_DEFOVERWRITTEN_SSSSS, setting.attribute.c_str(), hostgroup,
                                   setting.object.c_str(), hostgroup, setting.object.c_str());
       }},
   };

   /** @brief Find the row of a finding type
    * @param finding the finding type
    * @return its row, nullptr for a value without one
    */
   const DetachedFindingInfo *
   detached_finding_info(const ocs::DetachedFinding finding) {
      for (const auto &info : detached_finding_table) {
         if (info.finding == finding) {
            return &info;
         }
      }
      return nullptr;
   }
}

/** @brief The `finding` value of a finding type in the JSON form
 * @param finding the finding type
 * @return its name, `unknown` for a value without a row in the finding table
 */
const char *
ocs_detached_finding_name(const ocs::DetachedFinding finding) {
   const auto *info = detached_finding_info(finding);
   return (info != nullptr) ? info->name : "unknown";
}

/** @brief Append the plain sentence of one finding, without the line end
 *
 * The sentence is the translated message of the finding type, see the finding table.
 *
 * @param out receives the sentence, appended
 * @param setting the finding
 * @return none
 */
void
ocs_detached_setting_append_plain(std::string &out, const ocs::DetachedSetting &setting) {
   if (const auto *info = detached_finding_info(setting.finding); info != nullptr) {
      info->append_plain(out, setting);
   }
}
