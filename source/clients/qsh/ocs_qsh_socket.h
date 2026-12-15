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
 * @brief qrsh - the message qlogin_starter and the shepherd send over the qrsh socket
 */

#include <cstddef>
#include <string>

namespace ocs::qsh {
   /**
    * @brief Upper bound of a message read from the qrsh socket, in bytes, without the terminating null byte
    *
    * The senders build the message in fixed buffers today: qlogin_starter's context
    * `0:<port>:<SGE_ROOT>/utilbin/<arch>:<cwd>:<host>` in 2048 bytes, the exit code and the `1:<error>` text of
    * the shepherd in 1024 bytes. Without those buffers the longest well-formed context is two paths of
    * `PATH_MAX` (4096) plus a host name of `NI_MAXHOST` (1025) plus port and separators, about 9.3 KiB. 64 KiB
    * leaves room for that several times over and still keeps a peer that never sends the null byte from
    * growing qrsh's memory without bound.
    */
   constexpr size_t QRSH_SOCKET_MESSAGE_MAX = 64 * 1024;

   [[nodiscard]] bool
   read_qrsh_socket_message(int msgsock, std::string &message, size_t max_length = QRSH_SOCKET_MESSAGE_MAX);
}
