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
 * @brief The host alias table, on a std::vector (CS-3262)
 */

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ocs::comm {

   /** @brief One line of the host alias file
    *
    * An alias lets a cluster refer to a host by a name the resolver does not give back, which is how hosts with
    * several interfaces or a renamed domain stay one endpoint rather than two.
    */
   struct HostAlias {
      std::string resolved_name;  ///< The name the resolver returns
      std::string alias_name;     ///< The name the cluster uses instead
   };

   /**
    * @brief The host alias table of a host list
    *
    * Replaces the host alias list on top of the raw list. The table is small (one entry per line of the alias file)
    * and is searched linearly in the order the aliases were added, as before. Names are compared ignoring case,
    * except when an alias is removed, which compares exactly, as before. Every member function takes the table's
    * mutex for its whole duration and hands out copies only, so the mutex is a leaf lock: no other lock is taken
    * while it is held.
    */
   class HostAliasList {
   public:
      /**
       * @brief Add an alias, unless the resolved name has one already
       * @param resolved_name the name the resolver returns
       * @param alias_name the name the cluster uses instead
       * @return true if the alias was added, false if the resolved name has an alias already
       * @throw std::bad_alloc if the table cannot grow
       */
      bool add(std::string_view resolved_name, std::string_view alias_name);

      /**
       * @brief Remove the first entry with this alias
       * @param alias_name the alias, compared exactly
       * @return the removed entry, or std::nullopt if no entry has this alias
       */
      std::optional<HostAlias> remove_alias(std::string_view alias_name);

      /**
       * @brief The alias of a resolved name
       * @param resolved_name the resolved name, compared ignoring case
       * @return the alias, or std::nullopt if the name has none
       */
      [[nodiscard]] std::optional<std::string> alias_of(std::string_view resolved_name) const;

      /**
       * @brief The resolved name behind an alias
       * @param alias_name the alias, compared ignoring case
       * @return the resolved name, or std::nullopt if no entry has this alias
       */
      [[nodiscard]] std::optional<std::string> resolved_name_of(std::string_view alias_name) const;

      /**
       * @brief A copy of every entry
       * @return the entries in the order they were added
       */
      [[nodiscard]] std::vector<HostAlias> entries() const;

      /**
       * @brief The number of entries
       * @return the number
       */
      [[nodiscard]] std::size_t size() const;

   private:
      mutable std::mutex mutex_;        ///< guards entries_
      std::vector<HostAlias> entries_;  ///< the aliases in the order they were added
   };

} // namespace ocs::comm
