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
 * @brief The application file descriptors a handle polls, on a std::vector (CS-3262)
 *
 * Unlike the list classes in lists/ it lives beside the commlib, because it works on #cl_com_fd_data_t.
 */

#include <cstddef>
#include <mutex>
#include <vector>

#include "comm/cl_data_types.h"

namespace ocs::comm {

   /** @brief A descriptor to poll and whether the application has something to write on it */
   struct PollFd {
      int fd{-1};                     ///< The descriptor
      bool ready_for_writing{false};  ///< The application has something to write
   };

   /**
    * @brief The application file descriptors of a handle
    *
    * Replaces the external file descriptor list on top of the raw list. The descriptors live in a std::vector in the
    * order they were registered, one entry per descriptor. Every member function takes the list's mutex for its
    * whole duration.
    *
    * The callbacks of the descriptors run under that mutex, as they did under the raw list lock, so that a
    * descriptor is not unregistered while its callback runs. A callback must therefore not call back into the
    * list (cl_com_external_fd_register(), cl_com_external_fd_unregister(), cl_com_external_fd_set_write_ready()):
    * the mutex is not recursive, as the raw list mutex was not.
    */
   class FdList {
   public:
      FdList() = default;
      FdList(const FdList &) = delete;
      FdList &operator=(const FdList &) = delete;

      /**
       * @brief Register a descriptor, replacing an entry for the same descriptor
       * @param data the descriptor, its callback, mode and user data; the ready flags are reset
       * @return true if an entry for the descriptor was replaced
       * @throw std::bad_alloc if the list cannot grow
       */
      bool register_fd(const cl_com_fd_data_t &data);

      /**
       * @brief Unregister a descriptor
       * @param fd the descriptor
       * @return true if it was registered
       */
      bool unregister_fd(int fd);

      /**
       * @brief Note that the application has something to write on a descriptor
       * @param fd the descriptor
       * @return true if it is registered
       */
      bool set_write_ready(int fd);

      /**
       * @brief The descriptors for the next poll() round
       * @return a copy of every descriptor and its write wish, in registration order
       */
      [[nodiscard]] std::vector<PollFd> poll_fds() const;

      /**
       * @brief Take over what poll() reported for a descriptor
       * @param fd the descriptor
       * @param set_read whether the read flag is to be set from `readable`
       * @param readable poll() reported it readable
       * @param set_write whether the write flag is to be set from `writable`
       * @param writable poll() reported it writable
       */
      void set_poll_result(int fd, bool set_read, bool readable, bool set_write, bool writable);

      /**
       * @brief Call the callback of a broken descriptor and unregister it
       *
       * The callback runs under the list mutex; it must not call register_fd(), unregister_fd() or
       * set_write_ready() of this list, that deadlocks.
       *
       * @param fd the descriptor
       * @param revents the poll() events that reported it broken, passed to the callback
       * @return true if the descriptor was registered
       */
      bool hang_up(int fd, int revents);

      /**
       * @brief Call the callbacks of the ready descriptors
       *
       * A descriptor counts as ready when it is readable (unless `mode` is #CL_W_SELECT) or when it is writable
       * and the application has something to write (unless `mode` is #CL_R_SELECT). Writing resets the write wish.
       * A descriptor whose callback does not return #CL_RETVAL_OK is unregistered. The callbacks run under the list
       * mutex; they must not call register_fd(), unregister_fd() or set_write_ready() of this list, that
       * deadlocks.
       *
       * @param mode which readiness counts
       * @param written set to true if a callback was called for writing
       * @return true if at least one callback returned #CL_RETVAL_OK
       */
      bool dispatch(cl_select_method_t mode, bool &written);

      /**
       * @brief The number of registered descriptors
       * @return the number
       */
      [[nodiscard]] std::size_t size() const;

   private:
      mutable std::mutex mutex_;               ///< guards entries_
      std::vector<cl_com_fd_data_t> entries_;  ///< the descriptors in registration order
   };

} // namespace ocs::comm
