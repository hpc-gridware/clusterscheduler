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
 * @brief qrsh - read the message qlogin_starter and the shepherd send over the qrsh socket
 */

#include <cerrno>
#include <cstdint>
#include <unistd.h>

#include "uti/ocs_strerror.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"

#include "basis_types.h"
#include "msg_qsh.h"
#include "ocs_qsh_socket.h"

/**
 * @brief Read one null-terminated message from the qrsh socket and close the socket
 *
 * Reads characters from msgsock until a null byte is received; a read interrupted by a signal (EINTR) is repeated.
 * The socket is closed on every path, also on an error: no caller uses it after the message.
 *
 * Before CS-3555 the message was read into a function-static buffer of 1024 bytes without a bound check, a
 * longer message overran it. It is read into the caller's string now and refused once it grows past max_length.
 *
 * @param msgsock file/socket descriptor to read from; closed when the function returns
 * @param[out] message receives the message without the null byte; its content is replaced
 * @param max_length the longest message accepted, without the null byte (default `QRSH_SOCKET_MESSAGE_MAX`)
 *
 * @return true if a message was read, false if reading failed, the peer closed the connection before the null
 *         byte or the message is longer than max_length (an error was logged)
 */
bool
ocs::qsh::read_qrsh_socket_message(const int msgsock, std::string &message, const size_t max_length) {
   DENTER(TOP_LAYER);

   message.clear();
   bool ret = true;
   while (true) {
      // one byte at a time, as before: the message ends at its null byte
      char c;
      const ssize_t rval = read(msgsock, &c, 1);
      if (rval == -1) {
         // a signal handled without SA_RESTART (qrsh's SIGINT, SIGQUIT, SIGTERM) interrupts the read, not the message
         if (errno == EINTR) {
            continue;
         }
         ERROR(MSG_QSH_ERRORREADINGSTREAMMESSAGE_S, ocs_strerror(errno));
         ret = false;
         break;
      }
      if (rval == 0) {
         ERROR(SFNMAX, MSG_QSH_ERRORENDINGCONNECTION);
         ret = false;
         break;
      }
      if (c == '\0') {
         break;
      }
      // the bound: a peer that never sends the null byte must not grow the string without limit
      if (message.size() >= max_length) {
         ERROR(MSG_QSH_STREAMMESSAGETOOLONG_U, static_cast<uint32_t>(max_length));
         ret = false;
         break;
      }
      message += c;
   }

   close(msgsock);
   DRETURN(ret);
}
