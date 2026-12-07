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

#include <algorithm>
#include <cstring>

#include "comm/lists/cl_errors.h"
#include "comm/lists/cl_log_list.h"
#include "comm/lists/ocs_ThreadList.h"

namespace ocs::comm {

   ThreadList::~ThreadList() {
      if (!entries_.empty()) {
         CL_LOG_INT(CL_LOG_ERROR, "thread list is not empty, threads left:", static_cast<int>(entries_.size()));
         for (std::unique_ptr<cl_thread_settings_t> &entry : entries_) {
            // NOLINTNEXTLINE(bugprone-unused-return-value): a thread still in the list may run, keep its settings
            entry.release();
         }
      }
   }

   ThreadList::Entries::iterator
   ThreadList::find_locked(const cl_thread_settings_t *thread) {
      return std::find_if(entries_.begin(), entries_.end(),
                          [thread](const std::unique_ptr<cl_thread_settings_t> &entry) {
                             return entry.get() == thread;
                          });
   }

   int
   ThreadList::finish_thread(std::unique_ptr<cl_thread_settings_t> thread, const bool join) {
      int ret_val = CL_RETVAL_OK;
      if (join) {
         ret_val = cl_thread_shutdown(thread.get());
         const int join_ret = cl_thread_join(thread.get());
         if (ret_val == CL_RETVAL_OK) {
            ret_val = join_ret;
         }
      }
      const int cleanup_ret = cl_thread_cleanup(thread.get());
      return ret_val == CL_RETVAL_OK ? cleanup_ret : ret_val;
   }

   int
   ThreadList::create_thread(cl_thread_settings_t **new_thread, LogList *log_list, const char *name, const int id,
                             void *(*start_routine)(void *), const cl_thread_cleanup_func_t cleanup_func,
                             void *user_data, const cl_thread_type_t thread_type) {
      // log_list can be nullptr
      if (start_routine == nullptr || name == nullptr || new_thread == nullptr) {
         return CL_RETVAL_PARAMS;
      }
      *new_thread = nullptr;

      auto thread = std::make_unique<cl_thread_settings_t>();
      const int ret_val =
              cl_thread_setup(thread.get(), log_list, name, id, start_routine, cleanup_func, user_data, thread_type);
      if (ret_val != CL_RETVAL_OK) {
         cl_thread_shutdown(thread.get());
         cl_thread_join(thread.get());
         cl_thread_cleanup(thread.get());
         return ret_val;
      }

      *new_thread = thread.get();
      std::lock_guard<std::mutex> lock(mutex_);
      entries_.push_back(std::move(thread));
      return CL_RETVAL_OK;
   }

   int
   ThreadList::delete_thread(cl_thread_settings_t *thread) {
      if (thread == nullptr) {
         return CL_RETVAL_PARAMS;
      }
      std::unique_ptr<cl_thread_settings_t> removed = remove(thread);
      if (removed == nullptr) {
         return CL_RETVAL_THREAD_NOT_FOUND;
      }
      return finish_thread(std::move(removed), true);
   }

   int
   ThreadList::delete_thread_without_join(cl_thread_settings_t *thread) {
      if (thread == nullptr) {
         return CL_RETVAL_PARAMS;
      }
      std::unique_ptr<cl_thread_settings_t> removed = remove(thread);
      if (removed == nullptr) {
         return CL_RETVAL_THREAD_NOT_FOUND;
      }
      return finish_thread(std::move(removed), false);
   }

   int
   ThreadList::delete_thread_by_id(const int id) {
      std::unique_ptr<cl_thread_settings_t> removed;
      {
         std::lock_guard<std::mutex> lock(mutex_);
         const auto found = std::find_if(entries_.begin(), entries_.end(),
                                         [id](const std::unique_ptr<cl_thread_settings_t> &entry) {
                                            return entry->thread_id == id;
                                         });
         if (found == entries_.end()) {
            return CL_RETVAL_PARAMS;
         }
         removed = std::move(*found);
         entries_.erase(found);
      }
      return finish_thread(std::move(removed), true);
   }

   std::unique_ptr<cl_thread_settings_t>
   ThreadList::remove(const cl_thread_settings_t *thread) {
      std::lock_guard<std::mutex> lock(mutex_);
      const auto found = find_locked(thread);
      if (found == entries_.end()) {
         return nullptr;
      }
      std::unique_ptr<cl_thread_settings_t> removed = std::move(*found);
      entries_.erase(found);
      return removed;
   }

   cl_thread_settings_t *
   ThreadList::find_by_id(const int id) const {
      std::lock_guard<std::mutex> lock(mutex_);
      for (const std::unique_ptr<cl_thread_settings_t> &entry : entries_) {
         if (entry->thread_id == id) {
            return entry.get();
         }
      }
      return nullptr;
   }

   cl_thread_settings_t *
   ThreadList::find_by_name(const char *name) const {
      if (name == nullptr) {
         return nullptr;
      }
      std::lock_guard<std::mutex> lock(mutex_);
      for (const std::unique_ptr<cl_thread_settings_t> &entry : entries_) {
         if (entry->thread_name != nullptr && strcmp(entry->thread_name, name) == 0) {
            return entry.get();
         }
      }
      return nullptr;
   }

   cl_thread_settings_t *
   ThreadList::find_by_self(const pthread_t *thread) const {
      if (thread == nullptr) {
         return nullptr;
      }
      std::lock_guard<std::mutex> lock(mutex_);
      for (const std::unique_ptr<cl_thread_settings_t> &entry : entries_) {
         const pthread_t *const candidate = entry->thread_pointer;
         if (candidate != nullptr && pthread_equal(*candidate, *thread) != 0) {
            return entry.get();
         }
      }
      return nullptr;
   }

   cl_thread_settings_t *
   ThreadList::first() const {
      std::lock_guard<std::mutex> lock(mutex_);
      return entries_.empty() ? nullptr : entries_.front().get();
   }

   std::vector<cl_thread_settings_t *>
   ThreadList::threads() const {
      std::lock_guard<std::mutex> lock(mutex_);
      std::vector<cl_thread_settings_t *> result;
      result.reserve(entries_.size());
      for (const std::unique_ptr<cl_thread_settings_t> &entry : entries_) {
         result.push_back(entry.get());
      }
      return result;
   }

   void
   ThreadList::for_each(const std::function<void(const cl_thread_settings_t &)> &fn) const {
      std::lock_guard<std::mutex> lock(mutex_);
      for (const std::unique_ptr<cl_thread_settings_t> &entry : entries_) {
         fn(*entry);
      }
   }

   std::size_t
   ThreadList::size() const {
      std::lock_guard<std::mutex> lock(mutex_);
      return entries_.size();
   }

} // namespace ocs::comm
