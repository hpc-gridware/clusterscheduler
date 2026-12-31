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
 * @brief The queues between the application and the connections of a handle, on a std::deque (CS-3262)
 */

#include <algorithm>
#include <cstdlib>
#include <utility>

#include "comm/ocs_AppMessageQueue.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_Endpoint.h"
#include "comm/ocs_XmlTypes.h"
#include "uti/ocs_ByteBuffer.h"
#include "uti/sge_log.h"

namespace ocs::comm {

   SendQueueEntry::SendQueueEntry(cl_com_endpoint_t *destination, const cl_xml_ack_type_t ack_type,
                                  ocs::ByteBuffer &&payload, const unsigned long response_mid,
                                  const unsigned long tag) noexcept
      : destination(destination), ack_type(ack_type), payload(std::move(payload)), response_mid(response_mid),
        tag(tag) {
   }

   SendQueueEntry::~SendQueueEntry() {
      if (destination != nullptr) {
         cl_com_free_endpoint(&destination);
      }
   }

   SendQueueEntry::SendQueueEntry(SendQueueEntry &&other) noexcept
      : destination(std::exchange(other.destination, nullptr)), ack_type(other.ack_type),
        payload(std::move(other.payload)), response_mid(other.response_mid), tag(other.tag) {
   }

   void
   SendMessageQueue::check_held(const Lock &lock) const {
      if (!lock.owns_lock() || lock.mutex() != &mutex_) {
         ERROR("commlib: send message queue used without holding its lock");
         std::abort();
      }
   }

   SendMessageQueue::Lock
   SendMessageQueue::lock() const {
      return Lock(mutex_);
   }

   void
   SendMessageQueue::push(const Lock &lock, SendQueueEntry &&entry) {
      check_held(lock);
      entries_.push_back(std::move(entry));
   }

   SendQueueEntry
   SendMessageQueue::pop(const Lock &lock) {
      check_held(lock);
      SendQueueEntry entry = std::move(entries_.front());
      entries_.pop_front();
      return entry;
   }

   bool
   SendMessageQueue::empty(const Lock &lock) const {
      check_held(lock);
      return entries_.empty();
   }

   std::size_t
   SendMessageQueue::size(const Lock &lock) const {
      check_held(lock);
      return entries_.size();
   }

   void
   ReceivedMessageQueue::check_held(const Lock &lock) const {
      if (!lock.owns_lock() || lock.mutex() != &mutex_) {
         ERROR("commlib: received message queue used without holding its lock");
         std::abort();
      }
   }

   ReceivedMessageQueue::Lock
   ReceivedMessageQueue::lock() const {
      return Lock(mutex_);
   }

   void
   ReceivedMessageQueue::push(const Lock &lock, Connection *connection) {
      check_held(lock);
      entries_.push_back(connection);
   }

   bool
   ReceivedMessageQueue::remove_first(const Lock &lock, const Connection *connection) {
      check_held(lock);
      const auto found = std::find(entries_.begin(), entries_.end(), connection);
      if (found == entries_.end()) {
         return false;
      }
      entries_.erase(found);
      return true;
   }

   std::size_t
   ReceivedMessageQueue::replace(const Lock &lock, const Connection *from, Connection *to) {
      check_held(lock);
      std::size_t changed = 0;
      for (Connection *&entry : entries_) {
         if (entry == from) {
            entry = to;
            changed++;
         }
      }
      return changed;
   }

   const std::deque<Connection *> &
   ReceivedMessageQueue::entries(const Lock &lock) const {
      check_held(lock);
      return entries_;
   }

   std::vector<Connection *>
   ReceivedMessageQueue::snapshot(const Lock &lock) const {
      check_held(lock);
      return {entries_.begin(), entries_.end()};
   }

   std::size_t
   ReceivedMessageQueue::size(const Lock &lock) const {
      check_held(lock);
      return entries_.size();
   }

   void
   ForwardDeleter::operator()(SendMessageQueue *queue) const {
      delete queue;
   }

   void
   ForwardDeleter::operator()(ReceivedMessageQueue *queue) const {
      delete queue;
   }
} // namespace ocs::comm
