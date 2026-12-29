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
 * @brief The `poll()` loop over the connections of a handle (CS-3748)
 *
 * Waits with `poll()` on the sockets of the connections of a handle, on its service connection and on the external
 * file descriptors of the handle, and sets the ready flags. Connecting, listening, accepting, reading and writing
 * are members of ocs::comm::TcpConnection.
 */

#include <memory>
#include <vector>

#include <poll.h>
#include <sys/time.h>

#include "comm/cl_data_types.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_FdList.h"

namespace ocs::comm {

   /**
    * @brief The `poll()` arrays of a handle and the loop that fills, polls and evaluates them
    *
    * Two parallel arrays: `poll_array_[i]` is the descriptor and `poll_con_[i]` the connection it belongs to, nullptr
    * for the external descriptors of the handle, so the result of `poll()` maps straight back without a search. They
    * are kept allocated between calls of wait() and reallocated only when the needed size changes, which is what
    * `poll_fd_count_` remembers; the contents are not kept. Each read and write thread of a handle owns one; in
    * #CL_NO_THREAD mode cl_com_trigger() makes one per round.
    */
   class ConnectionPoll {
   public:
      /** @brief No arrays yet, the first wait() allocates them */
      ConnectionPoll() = default;

      /** @brief Release the arrays */
      ~ConnectionPoll();

      ConnectionPoll(const ConnectionPoll &) = delete;              ///< Owns the arrays, not copyable
      ConnectionPoll &operator=(const ConnectionPoll &) = delete;   ///< Owns the arrays, not copyable

      /**
       * @brief Check for incoming data, and for sockets ready to write
       *
       * Decides whether the service connection of the handle is watched - not with #CL_COMMLIB_DELAYED_LISTEN, and
       * for reading not while the handle goes down or has reached its connection limit - and resets its
       * `data_read_flag` when it is not. A @p timeout_val_usec of a second or more is carried over into the
       * seconds. Then waits on the connections of the handle, see wait_on().
       *
       * This sets the connection `data_read_flag` if there is any data to read from a connection.
       *
       * @param handle the handle whose connections are checked
       * @param timeout_val_sec how long to wait, seconds
       * @param timeout_val_usec how long to wait, microseconds
       * @param select_mode whether to watch for reading, writing or both
       * @return #CL_RETVAL_PARAMS without handle; #CL_RETVAL_UNDEFINED_FRAMEWORK without connection list or for a
       *         handle of an undefined framework; else what wait_on() returns
       *
       * @warning The caller must not hold the lock of the connection list of the handle.
       */
      [[nodiscard]] int wait(cl_com_handle_t *handle, int timeout_val_sec, int timeout_val_usec,
                             cl_select_method_t select_mode);

   private:
      /** @brief What one wait() collects into the arrays and needs again after `poll()` */
      struct Round {
         bool do_read_select{false};    ///< Watch for reading
         bool do_write_select{false};   ///< Watch for writing
         unsigned long ufds_index{0};   ///< How many entries of the arrays are in use
         int max_fd{-1};                ///< The highest descriptor collected, -1 for none
         int nr_of_descriptors{0};      ///< How many descriptors are watched for reading
      };

      std::unique_ptr<struct pollfd[]> poll_array_;          ///< The descriptors handed to `poll()`
      std::unique_ptr<cl_com_connection_t *[]> poll_con_;    ///< The connection each entry belongs to
      unsigned long poll_fd_count_{0};                       ///< How many entries are allocated in both arrays

      /**
       * @brief Wait with `poll()` until connections or external file descriptors are ready
       *
       * Collects the file descriptors of the connections, of the service connection and of the external
       * descriptors of the handle, waits, and sets the ready flags (`data_read_flag`, `fd_ready_for_write`).
       * Connections with a socket error are set to CL_CLOSING.
       *
       * Locks the connection list itself, the caller must not hold its lock. The list is not locked during
       * `poll()`: the connections polled stay in `poll_con_` across the unlock, and they are marked with
       * `is_read_selected` or `is_write_selected` until the list is locked again, so that
       * cl_connection_list_destroy_connections_to_close() does not free them meanwhile.
       *
       * @param handle the handle the connections belong to
       * @param connection_list the connections to watch
       * @param service_connection the listening socket, or nullptr
       * @param timeout_val_sec how long to wait, seconds; not used for CL_W_SELECT, which waits 5 ms
       * @param timeout_val_usec how long to wait, microseconds; not used for CL_W_SELECT
       * @param select_mode whether to watch for reading, writing or both
       * @return CL_RETVAL_OK if something is ready, CL_RETVAL_SELECT_TIMEOUT, CL_RETVAL_SELECT_INTERRUPT or
       *         CL_RETVAL_SELECT_ERROR from `poll()`, CL_RETVAL_NO_SELECT_DESCRIPTORS if there is nothing to wait
       *         for, else another `CL_RETVAL_*` error code
       */
      [[nodiscard]] int wait_on(cl_com_handle_t *handle,
                                ConnectionList &connection_list,
                                cl_com_connection_t *service_connection,
                                int timeout_val_sec,
                                int timeout_val_usec,
                                cl_select_method_t select_mode);

      /**
       * @brief Release the arrays
       * @return nothing
       */
      void free_arrays();

      /**
       * @brief (Re)allocate the arrays for this many entries, the contents are not kept
       *
       * Out of memory terminates the process (CS-3105), so this cannot fail.
       *
       * @param nr_of_malloced_connections how many entries are needed
       * @return nothing
       */
      void malloc_arrays(unsigned long nr_of_malloced_connections);

      /**
       * @brief Make the arrays fit the connections of the handle plus @p fd_offset entries
       *
       * Reallocates when the maximum connection count of the handle has changed, and again, which should not
       * happen, when the list holds more connections than that.
       *
       * @param handle the handle, for its maximum connection count
       * @param connection_list its connections
       * @param connection_list_lock the held lock of @p connection_list
       * @param fd_offset the entries beyond the connections: two plus one per external descriptor
       * @return nothing
       */
      void fit_arrays(const cl_com_handle_t *handle, const ConnectionList &connection_list,
                      const ConnectionList::Lock &connection_list_lock, int fd_offset);

      /**
       * @brief Clear the array entry at an index, which is always the one following the last entry in use
       * @param index the entry
       * @return nothing
       */
      void clear_entry(unsigned long index);

      /**
       * @brief Put the listening socket of the service connection into the arrays, for reading
       *
       * A service prepared with #CL_COMMLIB_DELAYED_LISTEN is made to listen first, with
       * TcpConnection::finish_listen().
       *
       * @param round the round
       * @param service_connection the service connection
       * @return #CL_RETVAL_OK; #CL_RETVAL_NO_FRAMEWORK_INIT for a service without transport;
       *         #CL_RETVAL_NOT_SERVICE_HANDLER for a connection that is no service handler; what finish_listen()
       *         returns when it fails
       */
      [[nodiscard]] int select_service(Round &round, cl_com_connection_t *service_connection);

      /**
       * @brief Fill the current entry with a connection socket, for reading
       *
       * Marks the connection `is_read_selected` and resets its `data_read_flag`.
       *
       * @param round the round; its current entry is the one at `ufds_index`
       * @param connection the connection
       * @param sockfd its socket
       * @return nothing
       */
      void select_for_read(Round &round, cl_com_connection_t *connection, int sockfd);

      /**
       * @brief Add watching for writing to the current entry of a connection socket
       *
       * Marks the connection `is_write_selected` and resets its `fd_ready_for_write`.
       *
       * @param round the round; its current entry is the one at `ufds_index`
       * @param connection the connection
       * @param sockfd its socket
       * @return nothing
       */
      void select_for_write(Round &round, cl_com_connection_t *connection, int sockfd);

      /**
       * @brief Move on to the next entry when the current one watches anything, and clear the next one
       * @param round the round
       * @return nothing
       */
      void next_entry(Round &round);

      /**
       * @brief Put the sockets of the connections into the arrays, depending on the state of each connection
       *
       * Resets `is_read_selected`/`is_write_selected` of the connections for the selected directions first. A
       * connection in #CL_OPENING that has not started to connect is marked ready to read without a socket.
       *
       * @param round the round
       * @param connection_list the connections
       * @param connection_list_lock the held lock of @p connection_list; released when a connection has no
       *        transport
       * @return #CL_RETVAL_OK, or #CL_RETVAL_NO_FRAMEWORK_INIT for a connection without transport
       */
      [[nodiscard]] int collect_connections(Round &round, ConnectionList &connection_list,
                                            ConnectionList::Lock &connection_list_lock);

      /**
       * @brief Put the external file descriptors of the handle into the arrays
       * @param round the round
       * @param external_fds the snapshot of the descriptors the arrays were sized for
       * @return nothing
       */
      void collect_external(Round &round, const std::vector<PollFd> &external_fds);

      /**
       * @brief Find out why there is no descriptor to poll, and wait instead when it happens repeatedly
       *
       * #CL_W_SELECT returns at once. Otherwise the first three calls in a row return at once as well, the fourth
       * sleeps for the timeout, so that an application without a connectable service does not poll with 100% CPU
       * usage.
       *
       * @param select_mode the mode of the round
       * @param poll_state the poll bookkeeping of the list, used under @p connection_list_lock
       * @param connection_list_lock the held lock of the connection list; released before returning
       * @param timeout how long to sleep
       * @return #CL_RETVAL_NO_SELECT_DESCRIPTORS
       */
      [[nodiscard]] static int no_descriptors(cl_select_method_t select_mode, ConnectionList::PollState &poll_state,
                                              ConnectionList::Lock &connection_list_lock,
                                              const struct timeval &timeout);

      /**
       * @brief Handle a failed `poll()`
       *
       * For EBADF and EINVAL every connection socket is checked with `getsockopt()` and a broken connection is set
       * to #CL_CLOSING; a broken external descriptor gets its hang up callback.
       *
       * @param round the round
       * @param handle the handle, for its external descriptors
       * @param connection_list the connections
       * @param connection_list_lock the lock of @p connection_list, not held; taken and released again for the
       *        check
       * @param my_errno the errno `poll()` set, saved right after the call
       * @return #CL_RETVAL_SELECT_INTERRUPT for EINTR, else #CL_RETVAL_SELECT_ERROR
       */
      [[nodiscard]] int poll_failed(const Round &round, cl_com_handle_t *handle, ConnectionList &connection_list,
                                    ConnectionList::Lock &connection_list_lock, int my_errno);

      /**
       * @brief Set the ready flags of the connections and external descriptors from the result of `poll()`
       *
       * Ends the `is_read_selected`/`is_write_selected` marks of the polled connections. A connection other than
       * the service connection with POLLERR, POLLHUP or POLLNVAL is checked with `getsockopt()` and set to
       * #CL_CLOSING when its socket is broken.
       *
       * @param round the round
       * @param handle the handle, for its external descriptors
       * @param connection_list_lock the lock of the connection list, not held; taken and released again
       * @param service_connection the service connection, or nullptr
       * @return nothing
       */
      void set_ready_flags(const Round &round, cl_com_handle_t *handle, ConnectionList::Lock &connection_list_lock,
                           const cl_com_connection_t *service_connection);

      /**
       * @brief End the `is_read_selected`/`is_write_selected` marks of the polled connections
       * @param round the round
       * @param connection_list_lock the lock of the connection list, not held; taken and released again
       * @return nothing
       */
      void reset_selected(const Round &round, ConnectionList::Lock &connection_list_lock);
   };

} // namespace ocs::comm
