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
 * @brief The known endpoints of the commlib, on a std::list with a hash index (CS-3262)
 */

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>

#include <sys/time.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/ocs_EndpointList.h"

namespace ocs::comm {

   namespace {

      /**
       * @brief The key of an endpoint, as cl_create_endpoint_string() builds it
       * @param addr the address
       * @param comp_name the component name, may be nullptr
       * @param comp_id the component id
       * @return the key
       */
      std::string
      make_key(const struct in_addr &addr, const char *comp_name, const unsigned long comp_id) {
         return std::to_string(static_cast<unsigned long>(addr.s_addr)) + ":" +
                (comp_name != nullptr ? comp_name : "(null)") + ":" + std::to_string(comp_id);
      }

      /**
       * @brief Compare an entry with an endpoint as cl_com_compare_endpoints() does
       * @param entry the entry
       * @param comp_host host of the endpoint, may be nullptr
       * @param comp_name component name of the endpoint, may be nullptr
       * @param comp_id component id of the endpoint
       * @return true if id and name are equal and the hosts compare equal
       */
      bool
      same_endpoint(const EndpointEntry &entry, const char *comp_host, const char *comp_name,
                    const unsigned long comp_id) {
         return entry.comp_id == comp_id && comp_host != nullptr && comp_name != nullptr &&
                entry.comp_name == comp_name &&
                cl_com_compare_hosts(entry.comp_host.c_str(), comp_host) == CL_RETVAL_OK;
      }

      /**
       * @brief The current time in seconds
       * @return the time
       */
      long
      seconds_now() {
         struct timeval now{};
         gettimeofday(&now, nullptr);
         return now.tv_sec;
      }

   } // namespace

   /** @brief Create an empty list
    * @param entry_life_time seconds an unused non-static entry survives, 0 for the default
    * @param refresh_interval seconds between two sweeps for expired entries, 0 for the default
    */
   EndpointList::EndpointList(const long entry_life_time, const long refresh_interval)
      : entry_life_time_(entry_life_time), refresh_interval_(refresh_interval), last_refresh_time_(seconds_now()) {
      if (entry_life_time_ == 0) {
         CL_LOG(CL_LOG_INFO, "using default value for entry_life_time");
         entry_life_time_ = CL_ENDPOINT_LIST_DEFAULT_LIFE_TIME;
      }
      if (refresh_interval_ == 0) {
         CL_LOG(CL_LOG_INFO, "using default value for refresh_interval");
         refresh_interval_ = CL_ENDPOINT_LIST_DEFAULT_REFRESH_TIME;
      }
      CL_LOG_INT(CL_LOG_INFO, "entry_life_time is: ", static_cast<int>(entry_life_time_));
      CL_LOG_INT(CL_LOG_INFO, "refresh_interval is:", static_cast<int>(refresh_interval_));
   }

   /** @brief Find the entry of an endpoint; the caller holds the mutex
    *
    * Uses the index when the endpoint has a key, else searches the list as cl_com_compare_endpoints() compares.
    *
    * @param endpoint who it is
    * @return the entry, or end() if there is none
    */
   EndpointList::Entries::iterator
   EndpointList::find_locked(const cl_com_endpoint_t &endpoint) {
      if (endpoint.hash_id != nullptr) {
         const auto found = index_.find(endpoint.hash_id);
         return found != index_.end() ? found->second : entries_.end();
      }
      const auto found = std::find_if(entries_.begin(), entries_.end(), [&endpoint](const EndpointEntry &entry) {
         return same_endpoint(entry, endpoint.comp_host, endpoint.comp_name, endpoint.comp_id);
      });
      if (found != entries_.end()) {
         return found;
      }
      // the key the endpoint would be stored under, so that define(), find() and undefine() agree
      const auto indexed = index_.find(make_key(endpoint.addr, endpoint.comp_name, endpoint.comp_id));
      return indexed != index_.end() ? indexed->second : entries_.end();
   }

   /** @brief Find the entry for an entry of another list; the caller holds the mutex
    * @param entry the other list's entry
    * @return the entry, or end() if there is none
    */
   EndpointList::Entries::iterator
   EndpointList::find_locked(const EndpointEntry &entry) {
      if (!entry.hash_id.empty()) {
         const auto found = index_.find(entry.hash_id);
         return found != index_.end() ? found->second : entries_.end();
      }
      const auto found = std::find_if(entries_.begin(), entries_.end(), [&entry](const EndpointEntry &known) {
         return same_endpoint(known, entry.comp_host.c_str(), entry.comp_name.c_str(), entry.comp_id);
      });
      if (found != entries_.end()) {
         return found;
      }
      // the key the entry would be stored under, so that define(), find() and undefine() agree
      const auto indexed = index_.find(make_key(entry.addr, entry.comp_name.c_str(), entry.comp_id));
      return indexed != index_.end() ? indexed->second : entries_.end();
   }

   /** @brief Update or append an entry; the caller holds the mutex
    * @param found the entry of the endpoint, or end() to append
    * @param entry the new data; its key must not be empty
    * @param now the current time, the entry's last-used time
    * @throw std::bad_alloc if the list cannot grow
    */
   void
   EndpointList::define_locked(const Entries::iterator found, EndpointEntry &&entry, const long now) {
      if (found != entries_.end()) {
         found->last_used = now;
         found->service_port = entry.service_port;
         found->autoclose = entry.autoclose;
         // a static entry stays static
         found->is_static = found->is_static || entry.is_static;
         return;
      }
      entry.last_used = now;
      entries_.push_back(std::move(entry));
      const auto added = std::prev(entries_.end());
      bool indexed = false;
      try {
         indexed = index_.emplace(added->hash_id, added).second;
      } catch (...) {
         entries_.erase(added);
         throw;
      }
      if (!indexed) {
         // cannot happen: find_locked() looked the key up under the same lock; keep list and index in step
         entries_.erase(added);
      }
   }

   /** @brief Record what is known about an endpoint
    * @param endpoint who it is; the list keeps its own copy
    * @param service_port the port it listens on
    * @param autoclose whether its connections may be closed to make room
    * @param is_static true for an entry that must never expire
    * @param now the current time, the entry's last-used time
    * @throw std::bad_alloc if the list cannot grow
    */
   void
   EndpointList::define(const cl_com_endpoint_t &endpoint, const int service_port,
                        const cl_xml_connection_autoclose_t autoclose, const bool is_static, const long now) {
      EndpointEntry entry;
      entry.comp_host = endpoint.comp_host != nullptr ? endpoint.comp_host : "";
      entry.comp_name = endpoint.comp_name != nullptr ? endpoint.comp_name : "";
      entry.comp_id = endpoint.comp_id;
      entry.addr = endpoint.addr;
      entry.hash_id = endpoint.hash_id != nullptr ? std::string(endpoint.hash_id)
                                                  : make_key(endpoint.addr, endpoint.comp_name, endpoint.comp_id);
      entry.service_port = service_port;
      entry.autoclose = autoclose;
      entry.is_static = is_static;

      const std::lock_guard<std::mutex> guard(mutex_);
      define_locked(find_locked(endpoint), std::move(entry), now);
   }

   /** @brief Record an entry taken from another list
    * @param entry the entry; its port, autoclose mode and static flag are taken over
    * @param now the current time, the entry's last-used time
    * @throw std::bad_alloc if the list cannot grow
    */
   void
   EndpointList::define(const EndpointEntry &entry, const long now) {
      EndpointEntry copy = entry;
      if (copy.hash_id.empty()) {
         copy.hash_id = make_key(copy.addr, copy.comp_name.c_str(), copy.comp_id);
      }
      const std::lock_guard<std::mutex> guard(mutex_);
      define_locked(find_locked(entry), std::move(copy), now);
   }

   /** @brief Forget an endpoint
    * @param endpoint who it is
    * @return true if it was removed, false if the list holds no entry for it or a static one
    */
   bool
   EndpointList::undefine(const cl_com_endpoint_t &endpoint) {
      const std::lock_guard<std::mutex> guard(mutex_);
      const auto found = find_locked(endpoint);
      if (found == entries_.end() || found->is_static) {
         return false;
      }
      index_.erase(found->hash_id);
      entries_.erase(found);
      return true;
   }

   /** @brief The entry of an endpoint
    * @param endpoint who it is
    * @return a copy of the entry, or std::nullopt if the list holds none
    */
   std::optional<EndpointEntry>
   EndpointList::find(const cl_com_endpoint_t &endpoint) const {
      const std::lock_guard<std::mutex> guard(mutex_);
      // find_locked() changes nothing; it is non-const only because it hands out a mutable iterator
      const auto found = const_cast<EndpointList *>(this)->find_locked(endpoint);
      if (found == entries_.end()) {
         return std::nullopt;
      }
      return *found;
   }

   /** @brief Remove the non-static entries unused for longer than the entry life time
    * @param now the current time
    * @return the removed entries, in list order; empty until the refresh interval has passed since the last sweep
    */
   std::vector<EndpointEntry>
   EndpointList::refresh(const long now) {
      std::vector<EndpointEntry> removed;
      const std::lock_guard<std::mutex> guard(mutex_);
      if (now < refresh_interval_ + last_refresh_time_) {
         return removed;
      }
      last_refresh_time_ = now;
      for (auto it = entries_.begin(); it != entries_.end();) {
         if (!it->is_static && it->last_used + entry_life_time_ < now) {
            removed.push_back(*it);
            index_.erase(it->hash_id);
            it = entries_.erase(it);
         } else {
            ++it;
         }
      }
      return removed;
   }

   /** @brief Change how long an unused non-static entry survives
    * @param entry_life_time the time in seconds
    */
   void
   EndpointList::set_entry_life_time(const long entry_life_time) {
      const std::lock_guard<std::mutex> guard(mutex_);
      entry_life_time_ = entry_life_time;
   }

   /** @brief How long an unused non-static entry survives
    * @return the time in seconds
    */
   long
   EndpointList::entry_life_time() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return entry_life_time_;
   }

   /** @brief The time between two sweeps for expired entries
    * @return the time in seconds
    */
   long
   EndpointList::refresh_interval() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return refresh_interval_;
   }

   /** @brief When the last sweep ran
    * @return the time in seconds since the epoch
    */
   long
   EndpointList::last_refresh_time() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return last_refresh_time_;
   }

   /** @brief A copy of every entry
    * @return the entries in the order they were defined
    */
   std::vector<EndpointEntry>
   EndpointList::entries() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return {entries_.begin(), entries_.end()};
   }

   /** @brief The number of entries
    * @return the number
    */
   std::size_t
   EndpointList::size() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return entries_.size();
   }

} // namespace ocs::comm
