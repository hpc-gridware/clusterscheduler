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
 * @brief The application file descriptors a handle polls, on a std::vector (CS-3262)
 */

#include <algorithm>

#include "comm/cl_commlib.h"
#include "comm/ocs_FdList.h"
#include "uti/sge_rmon_macros.h"

namespace ocs::comm {

   namespace {

      /**
       * @brief Find the entry of a descriptor
       * @param entries the entries
       * @param fd the descriptor
       * @return the entry, or end()
       */
      std::vector<cl_com_fd_data_t>::iterator
      find_fd(std::vector<cl_com_fd_data_t> &entries, const int fd) {
         return std::find_if(entries.begin(), entries.end(),
                             [fd](const cl_com_fd_data_t &entry) { return entry.fd == fd; });
      }

   } // namespace

   /** @brief Register a descriptor, replacing an entry for the same descriptor
    * @param data the descriptor, its callback, mode and user data; the ready flags are reset
    * @return true if an entry for the descriptor was replaced
    * @throw std::bad_alloc if the list cannot grow
    */
   bool
   FdList::register_fd(const cl_com_fd_data_t &data) {
      cl_com_fd_data_t entry = data;
      entry.read_ready = false;
      entry.write_ready = false;
      entry.ready_for_writing = false;

      const std::lock_guard<std::mutex> guard(mutex_);
      // as before, a replaced descriptor moves to the end
      const auto found = find_fd(entries_, data.fd);
      const bool replaced = found != entries_.end();
      if (replaced) {
         entries_.erase(found);
      }
      entries_.push_back(entry);
      return replaced;
   }

   /** @brief Unregister a descriptor
    * @param fd the descriptor
    * @return true if it was registered
    */
   bool
   FdList::unregister_fd(const int fd) {
      const std::lock_guard<std::mutex> guard(mutex_);
      const auto found = find_fd(entries_, fd);
      if (found == entries_.end()) {
         return false;
      }
      entries_.erase(found);
      return true;
   }

   /** @brief Note that the application has something to write on a descriptor
    * @param fd the descriptor
    * @return true if it is registered
    */
   bool
   FdList::set_write_ready(const int fd) {
      const std::lock_guard<std::mutex> guard(mutex_);
      const auto found = find_fd(entries_, fd);
      if (found == entries_.end()) {
         return false;
      }
      found->ready_for_writing = true;
      return true;
   }

   /** @brief The descriptors for the next poll() round
    * @return a copy of every descriptor and its write wish, in registration order
    */
   std::vector<PollFd>
   FdList::poll_fds() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      std::vector<PollFd> fds;
      fds.reserve(entries_.size());
      for (const cl_com_fd_data_t &entry : entries_) {
         fds.push_back({entry.fd, entry.ready_for_writing});
      }
      return fds;
   }

   /** @brief Take over what poll() reported for a descriptor
    * @param fd the descriptor
    * @param set_read whether the read flag is to be set from `readable`
    * @param readable poll() reported it readable
    * @param set_write whether the write flag is to be set from `writable`
    * @param writable poll() reported it writable
    */
   void
   FdList::set_poll_result(const int fd, const bool set_read, const bool readable, const bool set_write,
                           const bool writable) {
      const std::lock_guard<std::mutex> guard(mutex_);
      for (cl_com_fd_data_t &entry : entries_) {
         if (entry.fd == fd) {
            if (set_read) {
               entry.read_ready = readable;
            }
            if (set_write) {
               entry.write_ready = writable;
            }
         }
      }
   }

   /** @brief Call the callback of a broken descriptor and unregister it
    * @param fd the descriptor
    * @param revents the poll() events that reported it broken, passed to the callback
    * @return true if the descriptor was registered
    */
   bool
   FdList::hang_up(const int fd, const int revents) {
      const std::lock_guard<std::mutex> guard(mutex_);
      const auto found = find_fd(entries_, fd);
      if (found == entries_.end()) {
         return false;
      }
      found->callback(found->fd, found->read_ready, found->write_ready, found->user_data, revents);
      entries_.erase(found);
      return true;
   }

   /** @brief Call the callbacks of the ready descriptors
    * @param mode which readiness counts
    * @param written set to true if a callback was called for writing
    * @return true if at least one callback returned #CL_RETVAL_OK
    */
   bool
   FdList::dispatch(const cl_select_method_t mode, bool &written) {
      bool called = false;
      written = false;
      const std::lock_guard<std::mutex> guard(mutex_);
      for (auto it = entries_.begin(); it != entries_.end();) {
         const bool read = it->read_ready && mode != CL_W_SELECT;
         const bool write = it->write_ready && mode != CL_R_SELECT;
         if (mode == CL_W_SELECT && !write && it->ready_for_writing) {
            DPRINTF_LAYER(COMMT_LAYER, "fd seems not to be ready, yet");
         }
         if (read || (write && it->ready_for_writing)) {
            /* reset ready_for_writing flag after writing */
            bool writing = false;
            if (it->ready_for_writing && write) {
               it->ready_for_writing = false;
               writing = true;
            }
            if (it->callback(it->fd, read, write, it->user_data, 0) != CL_RETVAL_OK) {
               it = entries_.erase(it);
               continue;
            }
            written = written || writing;
            called = true;
         }
         ++it;
      }
      return called;
   }

   /** @brief The number of registered descriptors
    * @return the number
    */
   std::size_t
   FdList::size() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return entries_.size();
   }

   void
   ForwardDeleter::operator()(FdList *list) const {
      delete list;
   }
} // namespace ocs::comm
