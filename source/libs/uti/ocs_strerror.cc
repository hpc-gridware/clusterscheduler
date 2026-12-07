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
 * @brief Thread-safe text of an error number, the replacement for strerror() (CS-3405)
 */

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "uti/ocs_strerror.h"

namespace {

   /** @brief Size of one buffer of ocs_strerror(), longer than every text of the platforms */
   constexpr size_t STRERROR_BUFFER_SIZE = 256;

   /**
    * @brief Result of the GNU strerror_r(), which returns the text
    *
    * @param text   what strerror_r() returned: a static string or the caller's buffer
    * @param buffer the caller's buffer, unused
    * @param size   size of @p buffer, unused
    * @param errnum the error number, unused
    * @return @p text
    */
   [[maybe_unused]] const char *
   strerror_r_result(const char *text, [[maybe_unused]] char *buffer, [[maybe_unused]] const size_t size,
                     [[maybe_unused]] const int errnum) {
      return text;
   }

   /**
    * @brief Result of the XSI strerror_r(), which fills the buffer and returns an error code
    *
    * FreeBSD and macOS fill the buffer with "Unknown error: <errnum>" and return EINVAL for a number without a
    * text, and the buffer holds the truncated text on ERANGE. Only a buffer left empty gets a text of our own.
    *
    * @param rc     what strerror_r() returned: 0, an error number, or -1 with errno set (glibc before 2.13)
    * @param buffer the caller's buffer, filled by strerror_r()
    * @param size   size of @p buffer, at least 1
    * @param errnum the error number that was described
    * @return @p buffer
    */
   [[maybe_unused]] const char *
   strerror_r_result(const int rc, char *buffer, const size_t size, const int errnum) {
      if (rc != 0 && buffer[0] == '\0') {
         snprintf(buffer, size, "Unknown error %d", errnum);
      }
      return buffer;
   }

}

const char *
ocs_strerror_r(const int errnum, char *buffer, const size_t size) {
   if (buffer == nullptr || size == 0) {
      return "";
   }
   const int saved_errno = errno;
   buffer[0] = '\0';
   // the overload of strerror_r_result() is chosen by the return type of the strerror_r() of the platform
   const char *text = strerror_r_result(strerror_r(errnum, buffer, size), buffer, size, errnum);
   errno = saved_errno;
   return text;
}

const char *
ocs_strerror(const int errnum) {
   thread_local char buffers[OCS_STRERROR_SLOTS][STRERROR_BUFFER_SIZE];
   thread_local size_t next = 0;

   char *buffer = buffers[next];
   next = (next + 1) % OCS_STRERROR_SLOTS;
   return ocs_strerror_r(errnum, buffer, STRERROR_BUFFER_SIZE);
}
