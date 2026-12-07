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

#include <algorithm>
#include <strings.h>

#include "comm/ocs_HostAliasList.h"

namespace ocs::comm {

   namespace {

      /**
       * @brief Compare two names ignoring case, as strcasecmp() did on the old table
       * @param a one name
       * @param b the other name
       * @return true if they are equal ignoring case
       */
      bool
      equal_ignoring_case(const std::string_view a, const std::string_view b) {
         return a.size() == b.size() && strncasecmp(a.data(), b.data(), a.size()) == 0;
      }

   } // namespace

   /** @brief Add an alias, unless the resolved name has one already
    *
    * The check and the insert happen under one lock; on the old table a second thread could add an alias for the
    * same name between them.
    *
    * @param resolved_name the name the resolver returns
    * @param alias_name the name the cluster uses instead
    * @return true if the alias was added, false if the resolved name has an alias already
    * @throw std::bad_alloc if the table cannot grow
    */
   bool
   HostAliasList::add(const std::string_view resolved_name, const std::string_view alias_name) {
      const std::lock_guard<std::mutex> guard(mutex_);
      const bool exists = std::any_of(entries_.begin(), entries_.end(), [resolved_name](const HostAlias &entry) {
         return equal_ignoring_case(entry.resolved_name, resolved_name);
      });
      if (exists) {
         return false;
      }

#if 0
      /* CR:
       *
       * enable this code for 1:1 mapping or for virtual host mapping
       * (e.g. my_virtual_hostname real_host_name in alias file )
       *
       * DO NOT FORGET TO ALSO ENABLE CODE IN cl_com_cached_gethostbyname()
       */
      if (std::any_of(entries_.begin(), entries_.end(), [alias_name](const HostAlias &entry) {
         return equal_ignoring_case(entry.alias_name, alias_name);
      })) {
         // hostname for alias exists already
         return false;
      }
#endif

      entries_.push_back({std::string(resolved_name), std::string(alias_name)});
      return true;
   }

   /** @brief Remove the first entry with this alias
    * @param alias_name the alias, compared exactly
    * @return the removed entry, or std::nullopt if no entry has this alias
    */
   std::optional<HostAlias>
   HostAliasList::remove_alias(const std::string_view alias_name) {
      const std::lock_guard<std::mutex> guard(mutex_);
      const auto found = std::find_if(entries_.begin(), entries_.end(), [alias_name](const HostAlias &entry) {
         return entry.alias_name == alias_name;
      });
      if (found == entries_.end()) {
         return std::nullopt;
      }
      HostAlias removed = std::move(*found);
      entries_.erase(found);
      return removed;
   }

   /** @brief The alias of a resolved name
    * @param resolved_name the resolved name, compared ignoring case
    * @return the alias, or std::nullopt if the name has none
    */
   std::optional<std::string>
   HostAliasList::alias_of(const std::string_view resolved_name) const {
      const std::lock_guard<std::mutex> guard(mutex_);
      for (const HostAlias &entry : entries_) {
         if (equal_ignoring_case(entry.resolved_name, resolved_name)) {
            return entry.alias_name;
         }
      }
      return std::nullopt;
   }

   /** @brief The resolved name behind an alias
    * @param alias_name the alias, compared ignoring case
    * @return the resolved name, or std::nullopt if no entry has this alias
    */
   std::optional<std::string>
   HostAliasList::resolved_name_of(const std::string_view alias_name) const {
      const std::lock_guard<std::mutex> guard(mutex_);
      for (const HostAlias &entry : entries_) {
         if (equal_ignoring_case(entry.alias_name, alias_name)) {
            return entry.resolved_name;
         }
      }
      return std::nullopt;
   }

   /** @brief A copy of every entry
    * @return the entries in the order they were added
    */
   std::vector<HostAlias>
   HostAliasList::entries() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return entries_;
   }

   /** @brief The number of entries
    * @return the number
    */
   std::size_t
   HostAliasList::size() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return entries_.size();
   }

} // namespace ocs::comm
