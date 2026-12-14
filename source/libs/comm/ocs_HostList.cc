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
 * @brief The host name cache of the commlib, on a std::list with a hash index (CS-3262)
 */

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

#include "comm/lists/cl_log_list.h"
#include "comm/lists/cl_util.h"
#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/ocs_HostList.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_or_null.h"

namespace {

   /**
    * @brief Pick a time of the cache at its creation
    *
    * 0 takes the environment variable if it is set, else the default; a value above the maximum gets the default.
    *
    * @param name the name of the time for log messages
    * @param env_name the environment variable
    * @param requested the requested time, 0 for none
    * @param default_value the default
    * @param max_value the maximum
    * @return the time to use
    */
   unsigned long
   pick_initial_time(const char *name, const char *env_name, const unsigned long requested,
                     const unsigned long default_value, const unsigned long max_value) {
      unsigned long value = requested;
      if (value == 0) {
         value = cl_util_get_ulong_value(getenv(env_name));
         if (value > 0) {
            DPRINTF_LAYER(COMMD_LAYER, "environment variable is set: %s", ocs::uti::or_null(env_name));
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "using default value for %s", ocs::uti::or_null(name));
            value = default_value;
         }
      }
      if (value > max_value) {
         DPRINTF_LAYER(COMMD_LAYER, "time exceeds its maximum, using the default value for %s",
                       ocs::uti::or_null(name));
         value = default_value;
      }
      return value;
   }

} // namespace

namespace ocs::comm {

   void
   HostSpecDeleter::operator()(cl_com_host_spec_t *spec) const noexcept {
      if (spec != nullptr) {
         cl_com_free_hostspec(&spec);
      }
   }

   HostSpecPtr
   copy_host_spec(const cl_com_host_spec_t &spec) {
      // the entry holds everything by value, so its copy constructor makes a deep copy
      return HostSpecPtr(new cl_com_host_spec_t(spec));
   }

   int
   HostList::create(HostList **list, const cl_host_resolve_method_t method, const char *host_alias_file,
                    const char *local_domain_name, const unsigned long entry_life_time,
                    const unsigned long entry_update_time, const unsigned long entry_reresolve_time) {
      if (list == nullptr) {
         return CL_RETVAL_PARAMS;
      }
      *list = nullptr;

      if (local_domain_name == nullptr && method == CL_LONG) {
         DPRINTF_LAYER(COMMD_LAYER, "can't compare short host names without default domain when method is CL_LONG");
      }

      HostListConfig config;
      config.resolve_method = method;
      config.entry_life_time = pick_initial_time("entry_life_time", "SGE_COMMLIB_HOST_LIST_LIFE_TIME",
                                                 entry_life_time, CL_HOST_LIST_DEFAULT_LIFE_TIME,
                                                 CL_HOST_LIST_MAX_LIFE_TIME);
      config.entry_update_time = pick_initial_time("entry_update_time", "SGE_COMMLIB_HOST_LIST_UPDATE_TIME",
                                                   entry_update_time, CL_HOST_LIST_DEFAULT_UPDATE_TIME,
                                                   CL_HOST_LIST_MAX_UPDATE_TIME);
      config.entry_reresolve_time = pick_initial_time("entry_reresolve_time", "SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME",
                                                      entry_reresolve_time, CL_HOST_LIST_DEFAULT_RERESOLVE_TIME,
                                                      CL_HOST_LIST_MAX_RERESOLVE_TIME);

      if (config.entry_life_time <= config.entry_update_time ||
          config.entry_life_time <= config.entry_reresolve_time) {
         DPRINTF_LAYER(COMMD_LAYER, "entry_life_time must be >= entry_update_time and >= entry_reresolve_time");
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS,
                                           "SGE_COMMLIB_HOST_LIST_LIFE_TIME must be >= "
                                           "SGE_COMMLIB_HOST_LIST_UPDATE_TIME and >= "
                                           "SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME");
         return CL_RETVAL_PARAMS;
      }
      if (config.entry_update_time <= config.entry_reresolve_time) {
         DPRINTF_LAYER(COMMD_LAYER, "entry_update_time must be >= entry_reresolve_time");
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS,
                                           "SGE_COMMLIB_HOST_LIST_UPDATE_TIME must be >= "
                                           "SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME");
         return CL_RETVAL_PARAMS;
      }

      if (host_alias_file != nullptr) {
         config.host_alias_file = host_alias_file;
      }
      if (local_domain_name != nullptr) {
         config.local_domain_name = local_domain_name;
      }

      switch (config.resolve_method) {
         case CL_SHORT:
            DPRINTF_LAYER(COMMD_LAYER, "using short hostname for host compare operations");
            break;
         case CL_LONG:
            DPRINTF_LAYER(COMMD_LAYER, "using long hostname for host compare operations");
            break;
         default:
            DPRINTF_LAYER(COMMD_LAYER, "undefined resolving method");
            break;
      }
      if (!config.host_alias_file.empty()) {
         DPRINTF_LAYER(COMMD_LAYER, "using host alias file: %s", config.host_alias_file.c_str());
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "no host alias file specified");
      }
      if (!config.local_domain_name.empty()) {
         DPRINTF_LAYER(COMMD_LAYER, "using local domain name: %s", config.local_domain_name.c_str());
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "no local domain specified");
      }
      DPRINTF_LAYER(COMMD_LAYER, "entry_life_time is %d", static_cast<int>(config.entry_life_time));
      DPRINTF_LAYER(COMMD_LAYER, "entry_update_time is %d", static_cast<int>(config.entry_update_time));
      DPRINTF_LAYER(COMMD_LAYER, "entry_reresolve_time is %d", static_cast<int>(config.entry_reresolve_time));

      auto *new_list = new HostList();
      new_list->alias_file_changed_ = !config.host_alias_file.empty();
      new_list->config_ = std::move(config);
      *list = new_list;
      return CL_RETVAL_OK;
   }

   void
   HostList::check_held(const Lock &lock) const {
      if (!lock.owns_lock() || lock.mutex() != &mutex_) {
         ERROR("commlib: host list used without holding its lock");
         std::abort();
      }
   }

   HostList::Entries::iterator
   HostList::erase(const Entries::iterator it) {
      if (const std::string &name = (*it)->unresolved_name; !name.empty()) {
         // only if the index points at this entry: a newer entry of the same name stays findable
         if (const auto indexed = by_name_.find(name); indexed != by_name_.end() && indexed->second == it) {
            by_name_.erase(indexed);
         }
      }
      return entries_.erase(it);
   }

   HostList::Lock
   HostList::lock() const {
      return Lock(mutex_);
   }

   HostListConfig &
   HostList::config(const Lock &lock) {
      check_held(lock);
      return config_;
   }

   cl_com_host_spec_t *
   HostList::find(const Lock &lock, const std::string_view unresolved_name) const {
      check_held(lock);
      if (unresolved_name.empty()) {
         return nullptr;
      }
      const auto found = by_name_.find(LookupName(unresolved_name));
      return found != by_name_.end() ? found->second->get() : nullptr;
   }

   cl_com_host_spec_t *
   HostList::find_address(const Lock &lock, const in_addr &addr) const {
      check_held(lock);
      const auto found = std::find_if(entries_.begin(), entries_.end(), [&addr](const HostSpecPtr &spec) {
         return spec->address && memcmp(&*spec->address, &addr, sizeof(in_addr)) == 0;
      });
      return found != entries_.end() ? found->get() : nullptr;
   }

   cl_com_host_spec_t *
   HostList::append(const Lock &lock, HostSpecPtr spec) {
      check_held(lock);
      cl_com_host_spec_t *added = spec.get();
      entries_.push_back(std::move(spec));
      if (!added->unresolved_name.empty()) {
         try {
            by_name_[added->unresolved_name] = std::prev(entries_.end());
         } catch (...) {
            entries_.pop_back();
            throw;
         }
      }
      return added;
   }

   std::size_t
   HostList::remove_if(const Lock &lock, const std::function<bool(const cl_com_host_spec_t &)> &select) {
      check_held(lock);
      std::size_t removed = 0;
      for (auto it = entries_.begin(); it != entries_.end();) {
         if (select(**it)) {
            it = erase(it);
            removed++;
         } else {
            ++it;
         }
      }
      return removed;
   }

   const HostList::Entries &
   HostList::entries(const Lock &lock) const {
      check_held(lock);
      return entries_;
   }

   std::vector<HostSpecPtr>
   HostList::copy_entries(const Lock &lock) const {
      check_held(lock);
      std::vector<HostSpecPtr> copies;
      copies.reserve(entries_.size());
      for (const HostSpecPtr &spec : entries_) {
         copies.push_back(copy_host_spec(*spec));
      }
      return copies;
   }

   void
   HostList::merge_refreshed(const Lock &lock, std::vector<HostSpecPtr> &copies) {
      check_held(lock);
      std::unordered_map<std::string_view, Entries::iterator> by_name;
      std::unordered_multimap<in_addr_t, Entries::iterator> by_addr;
      for (auto it = entries_.begin(); it != entries_.end(); ++it) {
         const cl_com_host_spec_t &spec = **it;
         if (!spec.unresolved_name.empty()) {
            by_name.emplace(spec.unresolved_name, it);
         } else if (spec.address) {
            by_addr.emplace(spec.address->s_addr, it);
         }
      }

      for (HostSpecPtr &copy : copies) {
         if (copy == nullptr) {
            continue;
         }
         auto original = entries_.end();
         if (!copy->unresolved_name.empty()) {
            if (const auto found = by_name.find(copy->unresolved_name); found != by_name.end()) {
               original = found->second;
               by_name.erase(found);
            }
         } else if (copy->address) {
            if (const auto found = by_addr.find(copy->address->s_addr); found != by_addr.end()) {
               original = found->second;
               by_addr.erase(found);
            }
         }
         if (original == entries_.end() || (*original)->last_resolve_time > copy->last_resolve_time) {
            continue;
         }
         // the copy takes the place of its original at the end of the list, as before
         erase(original);
         append(lock, std::move(copy));
      }
   }

   std::size_t
   HostList::size(const Lock &lock) const {
      check_held(lock);
      return entries_.size();
   }

} // namespace ocs::comm
