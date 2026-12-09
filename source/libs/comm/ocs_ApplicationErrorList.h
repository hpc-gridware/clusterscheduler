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
 * @brief The errors the commlib queues for the application, on a std::vector (CS-3262)
 *
 * Unlike the other list classes it lives beside the commlib, not in lists/, because it needs
 * `CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT` from cl_communication.h.
 */

#include <cstddef>
#include <mutex>
#include <string_view>
#include <vector>

#include <sys/time.h>

#include "comm/lists/cl_list_types.h"

namespace ocs::comm {

   /**
    * @brief The errors the commlib queues for the application, and the recently reported ones
    *
    * Replaces the application error list on top of the raw list and its "already logged" list. The commlib cannot
    * write to the application's log, so it queues errors here and hands them to the application's error function
    * in the application's context. An error whose code and text were queued within the last
    * `CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT` seconds is queued as well, but marked `cl_already_logged`, which is what
    * keeps a connection failing once a second from filling the log. Every member function takes the list's mutex
    * for its whole duration; no element is handed out across calls.
    */
   class ApplicationErrorList {
   public:
      /**
       * @brief Queue an error
       * @param type the level
       * @param error the `CL_RETVAL_*` code
       * @param info additional text
       * @param now the current time; it becomes the error's `cl_log_time` and ages the recently reported errors
       * @return true if the error was reported within the duplicate window and is queued as already logged
       */
      bool push(cl_log_t type, int error, std::string_view info, const struct timeval &now);

      /**
       * @brief Take every queued error out of the list
       * @return the errors in the order they were queued; the list is empty afterwards
       */
      [[nodiscard]] std::vector<cl_application_error_list_elem_t> take_all();

      /**
       * @brief The number of queued errors
       * @return the number
       */
      [[nodiscard]] std::size_t size() const;

      /**
       * @brief The number of errors remembered as recently reported
       * @return the number
       */
      [[nodiscard]] std::size_t recently_reported() const;

   private:
      mutable std::mutex mutex_;                                ///< guards both vectors
      std::vector<cl_application_error_list_elem_t> errors_;    ///< the queued errors in the order they came
      std::vector<cl_application_error_list_elem_t> reported_;  ///< errors reported within the duplicate window
   };

} // namespace ocs::comm
