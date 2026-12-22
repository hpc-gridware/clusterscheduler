#pragma once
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
 * @brief Detached settings: settings the qmaster accepts but that can never take effect (CS-3680)
 *
 * `qconf -sds` reports them. A finding is a record rather than a sentence, so that the plain form and the
 * JSON form are two renderings of the same facts. The record is generic: the common fields name the object
 * and its attribute, the finding type says what is wrong, and the typed references carry the names the
 * finding is about. Which references are set is decided by the finding type alone; a renderer that writes
 * whichever references are set needs no knowledge of the finding types.
 *
 * A new kind of finding adds a value to ocs::DetachedFinding, a row to the finding table in
 * ocs_DetachedSetting.cc and, if it needs one, a new typed reference; in the schema
 * ocs-qconf-detached_settings-list.schema.json it adds the enum value, a $defs entry and its reference in the
 * items oneOf. A new object type only uses a new ocs::DetachedSetting::object_type value.
 */

#include <optional>
#include <string>
#include <vector>

namespace ocs {
   /** @brief What makes a setting detached; decides which references a finding carries */
   enum class DetachedFinding {
      HOST_NOT_IN_HOSTLIST,    ///< a host entry for a host the host list does not contain; sets `host`
      HOSTGROUP_NOT_COVERED,   ///< a host group entry with hosts missing from the host list; sets `hostgroup`
                               ///< and `uncovered_hosts`
   };

   /** @brief One detached setting */
   struct DetachedSetting {
      std::string object_type;       ///< the object type as the JSON schemas name it, e.g. `cqueue`
      std::string object;            ///< the name of the object holding the setting
      std::string attribute;         ///< the attribute holding the setting
      DetachedFinding finding{};     ///< what makes the setting detached

      std::optional<std::string> host;                       ///< the host the setting names
      std::optional<std::string> hostgroup;                  ///< the host group the setting names
      std::optional<std::vector<std::string>> uncovered_hosts;   ///< the hosts of the group the object lacks
   };

   /** @brief The findings of one report, in the order they were found */
   using DetachedSettingList = std::vector<DetachedSetting>;

   /** @brief The object type of the cluster queue findings, as the JSON schemas name it */
   inline constexpr const char *DETACHED_OBJECT_CQUEUE = "cqueue";
}

const char *ocs_detached_finding_name(ocs::DetachedFinding finding);

void ocs_detached_setting_append_plain(std::string &out, const ocs::DetachedSetting &setting);
