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
 */

#include <algorithm>
#include <string>
#include <utility>

#include "comm/cl_communication.h"
#include "comm/ocs_ApplicationErrorList.h"

namespace ocs::comm {

   /** @brief Queue an error
    *
    * Recently reported errors older than `CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT` seconds are forgotten first. An error
    * with the code and text of a remembered one is queued marked as already logged; any other error is queued and
    * remembered.
    *
    * @param type the level
    * @param error the `CL_RETVAL_*` code
    * @param info additional text
    * @param now the current time; it becomes the error's `cl_log_time` and ages the recently reported errors
    * @return true if the error was reported within the duplicate window and is queued as already logged
    * @throw std::bad_alloc if the lists cannot grow
    */
   bool
   ApplicationErrorList::push(const cl_log_t type, const int error, const std::string_view info,
                              const struct timeval &now) {
      const std::lock_guard<std::mutex> guard(mutex_);

      std::erase_if(reported_, [&now](const cl_application_error_list_elem_t &reported) {
         return reported.cl_log_time.tv_sec + CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT <= now.tv_sec;
      });
      const bool duplicate = std::any_of(reported_.begin(), reported_.end(),
                                         [error, info](const cl_application_error_list_elem_t &reported) {
                                            return reported.cl_error == error && reported.cl_info == info;
                                         });

      cl_application_error_list_elem_t entry{};
      entry.cl_error = error;
      entry.cl_info = std::string(info);
      entry.cl_log_time = now;
      entry.cl_already_logged = duplicate;
      entry.cl_err_type = type;
      if (!duplicate) {
         reported_.push_back(entry);
      }
      errors_.push_back(std::move(entry));
      return duplicate;
   }

   /** @brief Take every queued error out of the list
    * @return the errors in the order they were queued; the list is empty afterwards
    */
   std::vector<cl_application_error_list_elem_t>
   ApplicationErrorList::take_all() {
      const std::lock_guard<std::mutex> guard(mutex_);
      std::vector<cl_application_error_list_elem_t> taken;
      taken.swap(errors_);
      return taken;
   }

   /** @brief The number of queued errors
    * @return the number
    */
   std::size_t
   ApplicationErrorList::size() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return errors_.size();
   }

   /** @brief The number of errors remembered as recently reported
    * @return the number
    */
   std::size_t
   ApplicationErrorList::recently_reported() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return reported_.size();
   }

} // namespace ocs::comm
