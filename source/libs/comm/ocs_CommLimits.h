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
 * @brief Default timeouts and limits of the commlib
 *
 * Kept apart from the commlib types so that code outside the commlib - e.g. `uti/sge_hostname.h` for
 * #CL_MAXHOSTNAMELEN - can use them without the rest of the commlib.
 */

#include <sys/param.h>   // MAXHOSTNAMELEN

/** @name Default timeouts, in seconds
 *
 * These are the values a fresh handle starts with; an application can change
 * most of them per handle afterwards.
 * @{
 */
#define CL_DEFINE_READ_TIMEOUT                       30     ///< Give up on a read that makes no progress
#define CL_DEFINE_WRITE_TIMEOUT                      30     ///< Give up on a write that makes no progress
#define CL_DEFINE_ACK_TIMEOUT                        60     ///< Give up waiting for an acknowledgement
/// Discard a received message the application never took - an hour, because taking it is the application's business
#define CL_DEFINE_MESSAGE_TIMEOUT                    3600
/// Give up on a client that connected but never sent its CM
#define CL_DEFINE_GET_CLIENT_CONNECTION_DATA_TIMEOUT 60
#define CL_DEFINE_DELETE_MESSAGES_TIMEOUT_AFTER_CCRM 60     ///< How long a closing connection waits for the handshake
/// Time to write a queued CCM when timeouts are ignored, e.g. after SIGTERM
#define CL_DEFINE_CCM_WRITE_IGNORED_TIMEOUTS         2
#define CL_DEFINE_SYNCHRON_RECEIVE_TIMEOUT           60     ///< How long a synchronous receive waits
#define CL_DEFINE_CLIENT_CONNECTION_LIFETIME         600    ///< Cut a client off after this much silence
/// Within this window a repeated application error is marked as a duplicate instead of logged again
#define CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT            30
/** @} */


/** @brief Size of a connection's read and write buffer */
#define CL_DEFINE_DATA_BUFFER_SIZE                   1024 * 4

/** @brief Highest message id before the counter wraps
 *
 * @warning Only 65535, because application code still stores client ids in a
 *          `u_short`. The 32 bit value 4294967295UL cannot be used until that
 *          is fixed - a busy qmaster wraps a 16 bit counter quickly.
 */
#define CL_DEFINE_MAX_MESSAGE_ID                     65535
/** @brief Message id the application gets for a message kept from a closed connection (CS-3627)
 *
 * Above every real message id: an answer to such a message has no connection to go to, cl_commlib_send_message()
 * drops it instead of sending it over a new connection of the same endpoint, where the old id could match another
 * request. */
#define CL_DEFINE_PARKED_MESSAGE_ID                  (CL_DEFINE_MAX_MESSAGE_ID + 1)

/** @brief Longest host name the commlib handles
 *
 * The system's `MAXHOSTNAMELEN` when that is larger than 256, otherwise 256 -
 * some systems define it as 64, which is too short for a fully qualified name.
 */
#if defined(MAXHOSTNAMELEN) && MAXHOSTNAMELEN > 256
#define CL_MAXHOSTNAMELEN MAXHOSTNAMELEN
#else
#define CL_MAXHOSTNAMELEN 256
#endif
