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
 * @brief Every commlib handle of the process, on a std::vector (CS-3262)
 */

#include <algorithm>
#include <cstdlib>

#include "comm/lists/cl_log_list.h"
#include "comm/ocs_HandleList.h"
#include "uti/sge_log.h"

namespace ocs::comm {

   void
   HandleList::check_held(const Lock &lock) const {
      if (!lock.owns_lock() || lock.mutex() != &mutex_) {
         ERROR("commlib: handle list used without holding its lock");
         std::abort();
      }
   }

   HandleList::Lock
   HandleList::lock() const {
      return Lock(mutex_);
   }

   void
   HandleList::reserve_one_more(const Lock &lock) {
      check_held(lock);
      handles_.reserve(handles_.size() + 1);
   }

   void
   HandleList::append(const Lock &lock, cl_com_handle_t *handle) {
      check_held(lock);
      handles_.push_back(handle);
   }

   bool
   HandleList::remove(const Lock &lock, const cl_com_handle_t *handle) {
      check_held(lock);
      const auto found = std::find(handles_.begin(), handles_.end(), handle);
      if (found == handles_.end()) {
         return false;
      }
      handles_.erase(found);
      return true;
   }

   const std::vector<cl_com_handle_t *> &
   HandleList::handles(const Lock &lock) const {
      check_held(lock);
      return handles_;
   }

   cl_com_handle_t *
   HandleList::first() const {
      std::lock_guard<std::mutex> guard(mutex_);
      return handles_.empty() ? nullptr : handles_.front();
   }

   std::size_t
   HandleList::size() const {
      std::lock_guard<std::mutex> guard(mutex_);
      return handles_.size();
   }

} // namespace ocs::comm
