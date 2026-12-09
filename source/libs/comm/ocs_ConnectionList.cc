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
 * @brief The connections of a commlib handle, on a std::list with an endpoint index (CS-3262)
 */

#include <cstdlib>
#include <iterator>
#include <new>
#include <utility>

#include "comm/lists/cl_errors.h"
#include "comm/lists/cl_log_list.h"
#include "comm/cl_communication.h"
#include "comm/ocs_ConnectionList.h"
#include "uti/ocs_FaultPoint.h"

namespace ocs::comm {

   void
   ConnectionList::check_held(const Lock &lock) const {
      if (!lock.owns_lock() || lock.mutex() != &mutex_) {
         CL_LOG(CL_LOG_ERROR, "connection list used without holding its lock");
         std::abort();
      }
   }

   void
   ConnectionList::log_no_memory(const char *function) {
      CL_LOG_STR(CL_LOG_ERROR, "connection list got no memory in", function);
   }

   const char *
   ConnectionList::endpoint_key(const cl_com_connection_t *connection) {
      if (connection->remote == nullptr || connection->remote->hash_id == nullptr ||
          connection->remote->hash_id[0] == '\0') {
         return nullptr;
      }
      return connection->remote->hash_id;
   }

   void
   ConnectionList::unindex(Entry &entry) {
      if (entry.key.empty()) {
         return;
      }
      // the index holds a key for one connection only, and the entry's key is that connection's
      index_.erase(entry.key);
      entry.key.clear();
   }

   ConnectionList::Connections::iterator
   ConnectionList::take_out(std::unordered_map<const cl_com_connection_t *, Entry>::iterator found) {
      unindex(found->second);
      const Connections::iterator next = connections_.erase(found->second.position);
      entries_.erase(found);
      count_.store(connections_.size(), std::memory_order_relaxed);
      return next;
   }

   ConnectionList::Lock
   ConnectionList::lock() const {
      return Lock(mutex_);
   }

   ConnectionList::Lock
   ConnectionList::lock(std::defer_lock_t defer) const {
      return Lock(mutex_, defer);
   }

   int
   ConnectionList::append(const Lock &lock, cl_com_connection_t *connection) {
      check_held(lock);
      if (connection == nullptr || entries_.contains(connection)) {
         return CL_RETVAL_PARAMS;
      }
      const char *key = endpoint_key(connection);
      if (key != nullptr && index_.contains(LookupKey(key))) {
         CL_LOG_STR(CL_LOG_ERROR, "connection list index holds the endpoint for another connection:", key);
         return CL_RETVAL_ENDPOINT_NOT_UNIQUE;
      }

      // every step that can throw comes before the next one is done, and the ones done are undone on the way out
      try {
#if defined(ENABLE_DEBUG_CHECKS)
         // the test hook of the callers' failure paths, see the Doxygen of append()
         if (ocs::uti::fault_point_is_armed("comm_connection_list_append")) {
            throw std::bad_alloc();
         }
#endif
         connections_.push_back(connection);
      } catch (const std::bad_alloc &) {
         return CL_RETVAL_MALLOC;
      }
      try {
         Entry entry{std::prev(connections_.end()), 0, key != nullptr ? std::string(key) : std::string()};
         const auto inserted = entries_.emplace(connection, std::move(entry)).first;
         if (key != nullptr) {
            try {
               index_.emplace(inserted->second.key, connection);
            } catch (const std::bad_alloc &) {
               entries_.erase(inserted);
               throw;
            }
         }
         inserted->second.serial = last_serial_.fetch_add(1, std::memory_order_acq_rel) + 1;
      } catch (const std::bad_alloc &) {
         connections_.pop_back();
         return CL_RETVAL_MALLOC;
      }
      count_.store(connections_.size(), std::memory_order_relaxed);
      return CL_RETVAL_OK;
   }

   bool
   ConnectionList::remove(const Lock &lock, const cl_com_connection_t *connection) {
      check_held(lock);
      const auto found = entries_.find(connection);
      if (found == entries_.end()) {
         return false;
      }
      take_out(found);
      return true;
   }

   ConnectionList::Connections::const_iterator
   ConnectionList::erase(const Lock &lock, Connections::const_iterator position) {
      check_held(lock);
      const auto found = position == connections_.cend() ? entries_.end() : entries_.find(*position);
      if (found == entries_.end()) {
         CL_LOG(CL_LOG_ERROR, "connection list erase at an iterator of no connection of the list");
         std::abort();
      }
      return take_out(found);
   }

   bool
   ConnectionList::index(const Lock &lock, cl_com_connection_t *connection) {
      check_held(lock);
      const auto found = entries_.find(connection);
      if (found == entries_.end()) {
         return false;
      }
      Entry &entry = found->second;
      const char *key = endpoint_key(connection);
      if (key == nullptr) {
         return true;
      }
      if (entry.key == key) {
         return true;
      }
      if (index_.contains(LookupKey(key))) {
         CL_LOG_STR(CL_LOG_ERROR, "connection list index holds the endpoint for another connection:", key);
         return false;
      }
      try {
         std::string new_key(key);
         index_.emplace(new_key, connection);
         unindex(entry);
         entry.key = std::move(new_key);
      } catch (const std::bad_alloc &) {
         // the connection keeps its old index entry, if it had one
         return false;
      }
      return true;
   }

   cl_com_connection_t *
   ConnectionList::find(const Lock &lock, const cl_com_endpoint_t *endpoint) const {
      check_held(lock);
      if (endpoint == nullptr) {
         return nullptr;
      }
      // the same test as endpoint_key(): an empty key is no key
      if (endpoint->hash_id != nullptr && endpoint->hash_id[0] != '\0') {
         const auto found = index_.find(LookupKey(endpoint->hash_id));
         return found == index_.end() ? nullptr : found->second;
      }
      // cl_com_compare_endpoints() takes non-const pointers, but only reads the endpoints
      auto *wanted = const_cast<cl_com_endpoint_t *>(endpoint);
      for (cl_com_connection_t *connection : connections_) {
         if (cl_com_compare_endpoints(connection->remote, wanted) == 1) {
            return connection;
         }
      }
      return nullptr;
   }

   bool
   ConnectionList::contains(const Lock &lock, const cl_com_connection_t *connection) const {
      check_held(lock);
      return entries_.contains(connection);
   }

   bool
   ConnectionList::contains(const Lock &lock, const cl_com_connection_t *connection, const Mark mark) const {
      check_held(lock);
      const auto found = entries_.find(connection);
      return found != entries_.end() && found->second.serial <= mark;
   }

   ConnectionList::Mark
   ConnectionList::mark() const noexcept {
      return last_serial_.load(std::memory_order_acquire);
   }

   void
   ConnectionList::rotate(const Lock &lock) {
      check_held(lock);
      if (connections_.size() > 1) {
         connections_.splice(connections_.end(), connections_, connections_.begin());
      }
   }

   const ConnectionList::Connections &
   ConnectionList::connections(const Lock &lock) const {
      check_held(lock);
      return connections_;
   }

   ConnectionList::PollState &
   ConnectionList::poll_state(const Lock &lock) {
      check_held(lock);
      return poll_state_;
   }

   std::size_t
   ConnectionList::size() const noexcept {
      return count_.load(std::memory_order_relaxed);
   }

   std::size_t
   ConnectionList::size(const Lock &lock) const {
      check_held(lock);
      return connections_.size();
   }

   bool
   ConnectionList::empty(const Lock &lock) const {
      check_held(lock);
      return connections_.empty();
   }

} // namespace ocs::comm
