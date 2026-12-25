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
 * @brief What the order of a bulk write or delete compares and follows (CS-3701, CS-3702)
 *
 * Host groups, roles and cluster queues refer to objects of their own type, so
 * the objects of one request are applied in the order of those references, see
 * ocs::dependency_order(). The write and the delete action share how a name is
 * compared and which references an object holds.
 */

#include <cctype>
#include <string>
#include <type_traits>
#include <vector>

#include "sgeobj/tom/ocs_tom_all.h"
#include "uti/ocs_Pattern.h"

/** @brief Whether the objects of a type refer to objects of their own type
 *
 * @tparam T the object type
 */
template <typename T>
inline constexpr bool ocs_qconf_refers_to_own_type =
   std::is_same_v<T, ocs::tom::HGRP> || std::is_same_v<T, ocs::tom::RL> || std::is_same_v<T, ocs::tom::CQ>;

/** @brief The name of an object as the order of a request compares it
 *
 * The name as the type's modifier compares it: host group names case-insensitively,
 * like sge_hostcmp() and every lookup of a member group, all other names as they
 * are. Folded once here, ocs::dependency_order() can compare plain strings, and
 * `@B` in a member list meets the group `@b` of the same request.
 *
 * @tparam T the object type
 * @param name the name, may be nullptr
 * @return the name to compare by; empty for nullptr
 */
template <typename T>
std::string
ocs_qconf_order_key(const char *name) {
   std::string key = name != nullptr ? name : "";
   if constexpr (std::is_same_v<T, ocs::tom::HGRP>) {
      for (char &c : key) {
         c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      }
   }
   return key;
}

/** @brief The objects of its own type an object refers to
 *
 * A host group refers to the host groups among its members, a role to its parent
 * roles, a cluster queue to its subordinate queues. Every other type refers to
 * none of its own type.
 *
 * @tparam T the object type
 * @param ep the object
 * @return the names as the object holds them, owned by @p ep; empty for other types
 */
template <typename T>
std::vector<const char *>
ocs_qconf_own_type_references(const ocs::tom::ConstElement<T> ep) {
   std::vector<const char *> names;
   if constexpr (std::is_same_v<T, ocs::tom::HGRP>) {
      for (const auto member : ep.template get<HGRP_host_list>()) {
         const char *name = member.template get<HR_name>();
         if (name != nullptr && ocs::is_hgroup_name(name)) {
            names.push_back(name);
         }
      }
   } else if constexpr (std::is_same_v<T, ocs::tom::RL>) {
      for (const auto parent : ep.template get<RL_parent_role_list>()) {
         if (const char *name = parent.template get<ST_name>(); name != nullptr) {
            names.push_back(name);
         }
      }
   } else if constexpr (std::is_same_v<T, ocs::tom::CQ>) {
      for (const auto aso : ep.template get<CQ_subordinate_list>()) {
         for (const auto so : aso.template get<ASOLIST_value>()) {
            if (const char *name = so.template get<SO_name>(); name != nullptr) {
               names.push_back(name);
            }
         }
      }
   }
   return names;
}
