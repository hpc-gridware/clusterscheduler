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
 * @brief Module test of the application file descriptors of a commlib handle (CS-3262)
 *
 * Since step 8h of the commlib redesign the external file descriptor list is an ocs::comm::FdList on a
 * std::vector:
 *   - FDLIST-01 register keeps one entry per descriptor, a replaced one moves to the end; unregister;
 *   - FDLIST-02 the write wish and the poll() results;
 *   - FDLIST-03 dispatch calls the callbacks of the ready descriptors per select mode, resets the write wish and
 *     unregisters a descriptor whose callback fails;
 *   - FDLIST-04 a broken descriptor gets its callback with the poll() events and is unregistered.
 */

#include <cstdio>
#include <vector>

#include <poll.h>

#include "comm/cl_commlib.h"
#include "comm/ocs_FdList.h"

#include "ocs_module_test.h"

namespace {

   /** @brief One call of a callback */
   struct Call {
      int fd;            ///< the descriptor
      bool read;         ///< read flag passed
      bool write;        ///< write flag passed
      void *user_data;   ///< user data passed
      int err_val;       ///< error value passed
   };

   /** @brief The calls of the callbacks, in order */
   std::vector<Call> calls;

   /**
    * @brief Callback that notes the call and succeeds
    * @param fd the descriptor
    * @param read_ready read flag
    * @param write_ready write flag
    * @param user_data user data
    * @param err_val error value
    * @return CL_RETVAL_OK
    */
   int
   note_ok(const int fd, const bool read_ready, const bool write_ready, void *user_data, const int err_val) {
      calls.push_back({fd, read_ready, write_ready, user_data, err_val});
      return CL_RETVAL_OK;
   }

   /**
    * @brief Callback that notes the call and fails
    * @param fd the descriptor
    * @param read_ready read flag
    * @param write_ready write flag
    * @param user_data user data
    * @param err_val error value
    * @return CL_RETVAL_UNKNOWN
    */
   int
   note_fail(const int fd, const bool read_ready, const bool write_ready, void *user_data, const int err_val) {
      calls.push_back({fd, read_ready, write_ready, user_data, err_val});
      return CL_RETVAL_UNKNOWN;
   }

   /**
    * @brief The data of a descriptor to register
    * @param fd the descriptor
    * @param callback its callback
    * @param user_data its user data
    * @return the data
    */
   cl_com_fd_data_t
   fd_data(const int fd, const cl_fd_func_t callback, void *user_data = nullptr) {
      cl_com_fd_data_t data{};
      data.fd = fd;
      data.callback = callback;
      data.select_mode = CL_RW_SELECT;
      data.user_data = user_data;
      data.read_ready = true;   // register resets the flags
      data.write_ready = true;
      data.ready_for_writing = true;
      return data;
   }

   /**
    * @brief FDLIST-01: register and unregister
    * @return nothing
    */
   void
   test_register() {
      ocs::comm::FdList list;
      const bool replaced = list.register_fd(fd_data(10, note_ok)) || list.register_fd(fd_data(11, note_ok)) ||
                            list.register_fd(fd_data(12, note_ok));
      std::vector<ocs::comm::PollFd> fds = list.poll_fds();
      CHECK(1, "three descriptors are registered in order, with their write wish reset",
            !replaced && list.size() == 3 && fds.size() == 3 && fds[0].fd == 10 && fds[2].fd == 12 &&
            !fds[0].ready_for_writing);
      CHECK(2, "registering a descriptor again replaces its entry, which moves to the end",
            list.register_fd(fd_data(10, note_fail)) && list.size() == 3 && list.poll_fds()[2].fd == 10);
      CHECK(3, "a registered descriptor is unregistered", list.unregister_fd(11) && list.size() == 2);
      CHECK(4, "an unknown descriptor is not", !list.unregister_fd(11) && !list.unregister_fd(99) && list.size() == 2);
   }

   /**
    * @brief FDLIST-02: write wish and poll results
    * @return nothing
    */
   void
   test_flags() {
      ocs::comm::FdList list;
      list.register_fd(fd_data(10, note_ok));
      list.register_fd(fd_data(11, note_ok));
      CHECK(11, "the write wish is noted for a registered descriptor only",
            list.set_write_ready(11) && !list.set_write_ready(12) && !list.poll_fds()[0].ready_for_writing &&
            list.poll_fds()[1].ready_for_writing);

      calls.clear();
      bool written = false;
      list.set_poll_result(10, true, true, false, true);
      list.dispatch(CL_RW_SELECT, written);
      CHECK(12, "a poll() result sets only the flags it is meant to set",
            calls.size() == 1 && calls[0].fd == 10 && calls[0].read && !calls[0].write);
      calls.clear();
      list.set_poll_result(10, true, false, true, false);
      CHECK(13, "a later poll() result clears the flags", !list.dispatch(CL_RW_SELECT, written) && calls.empty());
   }

   /**
    * @brief FDLIST-03: dispatch
    * @return nothing
    */
   void
   test_dispatch() {
      ocs::comm::FdList list;
      int user_data = 0;
      list.register_fd(fd_data(10, note_ok, &user_data));
      list.register_fd(fd_data(11, note_ok));
      list.register_fd(fd_data(12, note_fail));
      list.set_poll_result(10, true, true, true, false);
      list.set_poll_result(11, true, false, true, true);
      list.set_poll_result(12, true, true, true, false);

      calls.clear();
      bool written = false;
      bool called = list.dispatch(CL_W_SELECT, written);
      CHECK(21, "a writable descriptor without a write wish gets no call", !called && calls.empty() && !written);

      list.set_write_ready(11);
      called = list.dispatch(CL_R_SELECT, written);
      CHECK(22, "in read mode only the readable descriptors get a call, with their user data",
            called && !written && calls.size() == 2 && calls[0].fd == 10 && calls[0].read && !calls[0].write &&
            calls[0].user_data == &user_data && calls[1].fd == 12);
      CHECK(23, "a descriptor whose callback fails is unregistered", list.size() == 2 && list.poll_fds()[1].fd == 11);

      calls.clear();
      called = list.dispatch(CL_W_SELECT, written);
      CHECK(24, "in write mode the writable descriptor with a write wish gets a call and the wish is reset",
            called && written && calls.size() == 1 && calls[0].fd == 11 && !calls[0].read && calls[0].write &&
            !list.poll_fds()[1].ready_for_writing);

      // a failing callback with a write wish: nothing counts as written, the wish is reset, the descriptor is gone
      list.register_fd(fd_data(13, note_fail));
      list.set_poll_result(13, true, false, true, true);
      list.set_write_ready(13);
      calls.clear();
      called = list.dispatch(CL_W_SELECT, written);
      CHECK(25, "a failing callback counts neither as called nor as written",
            !called && !written && calls.size() == 1 && calls[0].fd == 13 && list.size() == 2);

      // both directions at once, and a write wish without writability is kept
      list.set_poll_result(10, true, true, true, true);
      list.set_write_ready(10);
      list.set_poll_result(11, true, false, true, false);
      list.set_write_ready(11);
      calls.clear();
      called = list.dispatch(CL_RW_SELECT, written);
      const std::vector<ocs::comm::PollFd> fds = list.poll_fds();
      CHECK(26, "in read-write mode one call gets both flags; a wish without writability is kept",
            called && written && calls.size() == 1 && calls[0].fd == 10 && calls[0].read && calls[0].write &&
            fds.size() == 2 && fds[0].fd == 10 && !fds[0].ready_for_writing && fds[1].fd == 11 &&
            fds[1].ready_for_writing);
   }

   /**
    * @brief FDLIST-04: hang up
    * @return nothing
    */
   void
   test_hang_up() {
      ocs::comm::FdList list;
      list.register_fd(fd_data(10, note_ok));
      list.register_fd(fd_data(11, note_ok));
      calls.clear();
      CHECK(31, "a broken descriptor gets its callback with the poll() events",
            list.hang_up(11, POLLHUP) && calls.size() == 1 && calls[0].fd == 11 && calls[0].err_val == POLLHUP);
      CHECK(32, "and is unregistered", list.size() == 1 && list.poll_fds()[0].fd == 10);
      calls.clear();
      CHECK(33, "an unknown descriptor gets no call", !list.hang_up(11, POLLERR) && calls.empty());
   }

} // namespace

/** @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"FDLIST-01", "registering application descriptors (CS-3262)",
       "ocs::comm::FdList keeps one entry per descriptor in registration order",
       {"register three descriptors", "register one again", "unregister known and unknown descriptors"},
       "one entry per descriptor, a replaced one at the end; only registered descriptors are unregistered",
       {}, {1, 2, 3, 4}, test_register},
      {"FDLIST-02", "write wish and poll results (CS-3262)",
       "set_write_ready() and set_poll_result() set the flags dispatch() acts on",
       {"note a write wish", "set and clear poll results, dispatch"},
       "the flags follow the calls",
       {}, {11, 12, 13}, test_flags},
      {"FDLIST-03", "dispatching application descriptors (CS-3262)",
       "dispatch() calls the callbacks of the ready descriptors per mode and unregisters a failing one",
       {"register three descriptors with poll results", "dispatch in write mode, read mode, write mode",
        "dispatch a failing writer, then both directions at once"},
       "read mode calls the readable ones, write mode the writable ones with a write wish; a failing one is gone",
       {}, {21, 22, 23, 24, 25, 26}, test_dispatch},
      {"FDLIST-04", "broken application descriptors (CS-3262)",
       "hang_up() calls the callback with the poll() events and unregisters the descriptor",
       {"register two descriptors", "hang up one, then an unknown one"},
       "the broken descriptor gets its call and is gone, an unknown one gets nothing",
       {}, {31, 32, 33}, test_hang_up},
   });
}
