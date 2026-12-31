/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief A commlib message: create, set up for sending and free it
 */

#include <algorithm>
#include <climits>
#include <cstddef>
#include <new>
#include <utility>

#include "uti/ocs_Alloc.h"
#include "uti/ocs_ByteBuffer.h"
#include "uti/ocs_FaultPoint.h"
#include "uti/sge_rmon_macros.h"

#include "comm/lists/ocs_Errors.h"
#include "comm/cl_data_types.h"
#include "comm/ocs_CommLimits.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_Message.h"

/** @brief Release a message and its payload
 *
 * The payload goes with the message unless it was moved out before.
 *
 * @param message the message, made with cl_com_create_message(); set to nullptr
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if there is no message
 */
int cl_com_free_message(cl_com_message_t **message) {   /* CR check */
   DENTER(COMMD_LAYER);
   if (message == nullptr || *message == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   if ((*message)->message_sirm != nullptr) {
      // released with the message
      DPRINTF_LAYER(COMMD_LAYER, "freeing sirm in message struct");
   }
   ocs::uti::destroy(*message);
   DRETURN(CL_RETVAL_OK);
}

/** @brief Give a buffer a size that a peer chose, reporting out of memory instead of terminating
 *
 * Used where commlib allocates a size a peer announced: the payload of a received message (up to
 * ocs::comm::MAX_MESSAGE_LENGTH) and the copy of a connect message for the debug clients (CS-3262). A broken or
 * malicious peer must not end the daemon, so the `std::bad_alloc` of the allocation is caught here and becomes
 * #CL_RETVAL_MALLOC; the caller closes the connection. Every other allocation of commlib terminates the process on
 * out of memory - also the dump of a received payload for an attached `qping -dump` client
 * (ocs::comm::Connection::add_debug_message()), whose size follows the payload. The buffer is unchanged on an error.
 *
 * Debug builds have a test hook: while the fault point `comm_peer_sized_alloc` is armed, the allocation fails.
 *
 * @param buffer the buffer to resize
 * @param size the size the peer announced, in bytes
 * @return #CL_RETVAL_OK, or #CL_RETVAL_MALLOC if the memory cannot be had
 */
int
ocs_cl_com_resize_peer_sized(ocs::ByteBuffer &buffer, const std::size_t size) {
   try {
#if defined(ENABLE_DEBUG_CHECKS)
      if (ocs::uti::fault_point_is_armed("comm_peer_sized_alloc")) {
         throw std::bad_alloc();
      }
#endif
      buffer.resize(size);
   } catch (const std::bad_alloc &) {
      DPRINTF_LAYER(COMMD_LAYER, "cannot allocate the size announced by the peer, closing the connection: %d",
                    static_cast<int>(std::min<std::size_t>(size, INT_MAX)));
      return CL_RETVAL_MALLOC;
   }
   return CL_RETVAL_OK;
}

/** @brief Build a message and queue it on a connection
 * @param message receives the message; must point at nullptr
 * @param connection the connection
 * @param payload the payload, not empty; moved into the message on success, left untouched on an error
 * @param ack_type whether and when the peer acknowledges
 * @param response_id the message id this one answers, or 0
 * @param tag the application's own tag
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_com_setup_message(cl_com_message_t **message, ocs::comm::Connection *connection, ocs::ByteBuffer &&payload,
                     const cl_xml_ack_type_t ack_type, const unsigned long response_id, const unsigned long tag) {

   int return_value = CL_RETVAL_OK;

   if (message == nullptr || *message != nullptr || connection == nullptr || payload.empty()) {
      return CL_RETVAL_PARAMS;
   }

   return_value = cl_com_create_message(message);
   if (return_value != CL_RETVAL_OK) {
      return return_value;
   }
   (*message)->message_state = CL_MS_INIT_SND;
   (*message)->message_df = CL_MIH_DF_BIN;
   (*message)->message_mat = ack_type;
   (*message)->message_length = payload.size();
   (*message)->payload = std::move(payload);
   if (connection->last_send_message_id == 0) {
      /* the first send message will set last_send_message_id to 1 */
      /* last_send_message_id is initialized with 0 */
      connection->last_send_message_id = 1;
   }
   (*message)->message_id = connection->last_send_message_id;
   (*message)->message_tag = tag;
   (*message)->message_response_id = response_id;
   if (connection->last_send_message_id >= CL_DEFINE_MAX_MESSAGE_ID) {
      connection->last_send_message_id = 1;
   } else {
      connection->last_send_message_id = connection->last_send_message_id + 1;
   }
   switch (connection->connection_state) {
      case CL_CONNECTED:
      case CL_CLOSING:
         connection->data_write_flag = CL_COM_DATA_READY;
         break;
      case CL_DISCONNECTED:
      case CL_OPENING:
      case CL_ACCEPTING:
      case CL_CONNECTING:
         break;
   }
   return return_value;
}

/** @brief Allocate an empty message, without a payload
 *
 * Out of memory terminates the process (CS-3105).
 *
 * @param message receives it; must point at nullptr. Free it with cl_com_free_message()
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if @p message is nullptr or points at a message
 */
int cl_com_create_message(cl_com_message_t **message) {
   if (message == nullptr || *message != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   // value-initialised: every field zero, the payload empty
   *message = ocs::uti::create<cl_com_message_t>();

   (*message)->message_state = CL_MS_UNDEFINED;
   (*message)->message_df = CL_MIH_DF_UNDEFINED;
   (*message)->message_mat = CL_MIH_MAT_UNDEFINED;
   return CL_RETVAL_OK;
}
