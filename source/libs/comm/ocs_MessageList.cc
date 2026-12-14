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
 * @brief The messages queued at a connection, on a std::list (CS-3262)
 */

#include <algorithm>
#include <cstdlib>

#include <sys/time.h>

#include "comm/lists/cl_log_list.h"
#include "comm/ocs_MessageList.h"
#include "uti/sge_log.h"

namespace ocs::comm {

   void
   MessageList::check_held(const Lock &lock) const {
      if (!lock.owns_lock() || lock.mutex() != &mutex_) {
         ERROR("commlib: message list used without holding its lock");
         std::abort();
      }
   }

   MessageList::Lock
   MessageList::lock() const {
      return Lock(mutex_);
   }

   void
   MessageList::append(const Lock &lock, cl_com_message_t *message) {
      check_held(lock);
      messages_.push_back(message);
      gettimeofday(&message->message_insert_time, nullptr);
   }

   bool
   MessageList::remove(const Lock &lock, cl_com_message_t *message) {
      check_held(lock);
      const auto found = std::find(messages_.begin(), messages_.end(), message);
      if (found == messages_.end()) {
         return false;
      }
      gettimeofday(&message->message_remove_time, nullptr);
      messages_.erase(found);
      return true;
   }

   cl_com_message_t *
   MessageList::take_first(const Lock &lock) {
      check_held(lock);
      if (messages_.empty()) {
         return nullptr;
      }
      cl_com_message_t *message = messages_.front();
      messages_.pop_front();
      return message;
   }

   cl_com_message_t *
   MessageList::last(const Lock &lock) const {
      check_held(lock);
      return messages_.empty() ? nullptr : messages_.back();
   }

   const MessageList::Messages &
   MessageList::messages(const Lock &lock) const {
      check_held(lock);
      return messages_;
   }

   std::size_t
   MessageList::size() const {
      std::lock_guard<std::mutex> guard(mutex_);
      return messages_.size();
   }

   std::size_t
   MessageList::size(const Lock &lock) const {
      check_held(lock);
      return messages_.size();
   }

   std::size_t
   MessageList::size_holding_close() const {
      std::lock_guard<std::mutex> guard(mutex_);
      return static_cast<std::size_t>(std::ranges::count_if(messages_, [](const cl_com_message_t *message) {
         return message->message_state != CL_MS_PROTOCOL || message->message_ack_flag != 1 ||
                message->message_ack_awaited;
      }));
   }

   void
   ForwardDeleter::operator()(MessageList *list) const {
      delete list;
   }
} // namespace ocs::comm
