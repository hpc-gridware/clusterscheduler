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
 * @brief A commlib message: create, set up for sending and free it
 *
 * The message type itself, #cl_com_message_t, is in `cl_data_types.h`.
 */

#include <cstddef>

#include "comm/cl_data_types.h"
#include "comm/ocs_XmlTypes.h"
#include "uti/ocs_ByteBuffer.h"

namespace ocs::comm {
   struct Connection;   ///< One connection of a handle, see `ocs_Connection.h`
}

/// Resize a buffer to a size a peer announced; out of memory gives #CL_RETVAL_MALLOC instead of terminating
[[nodiscard]] int
ocs_cl_com_resize_peer_sized(ocs::ByteBuffer &buffer, std::size_t size);

int
cl_com_setup_message(cl_com_message_t **message, ocs::comm::Connection *connection, ocs::ByteBuffer &&payload,
                     cl_xml_ack_type_t ack_type, unsigned long response_id,
                     unsigned long tag);   /* *message must be zero */
int cl_com_create_message(cl_com_message_t **message);

int cl_com_free_message(cl_com_message_t **message);
