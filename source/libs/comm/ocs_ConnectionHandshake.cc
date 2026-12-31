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
 * @brief The connect handshake of a connection: GMSH, CM and CRM, service and client side
 *
 * ocs::comm::Connection::complete_request() and the sub-state steps it drives, see `ocs_Connection.h`.
 */

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <sys/time.h>

#include "uti/ocs_ByteBuffer.h"
#include "uti/ocs_or_null.h"
#include "uti/ocs_string_format.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_rmon_macros.h"

#include "comm/lists/ocs_Errors.h"
#include "comm/cl_commlib.h"
#include "comm/cl_data_types.h"
#include "comm/ocs_CommLimits.h"
#include "comm/ocs_CommDebug.h"
#include "comm/ocs_ConnectMessage.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_Endpoint.h"
#include "comm/ocs_HostResolve.h"
#include "comm/ocs_Message.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_MessageList.h"
#include "comm/ocs_TcpConnection.h"
#include "comm/msg_commlib.h"

/** @brief Print into a std::string
 *
 * For texts whose length the caller does not know, such as the refusal a connection keeps in
 * ocs::comm::Connection::crm_state_error; the string is as long as the text.
 *
 * @param format a printf() format
 * @param ... its arguments
 * @return the text, empty if the format cannot be printed
 */
__attribute__((format(printf, 1, 2))) static std::string ocs_format_text(const char *format, ...) {
   va_list args;
   va_start(args, format);
   va_list measure;
   va_copy(measure, args);
   const int length = vsnprintf(nullptr, 0, format, measure);
   va_end(measure);
   std::string text;
   if (length > 0) {
      text.resize(static_cast<std::size_t>(length));
      vsnprintf(text.data(), text.size() + 1, format, args);
   }
   va_end(args);
   return text;
}

/** @brief Service side of complete_request(), sub-state #CL_COM_READ_INIT: arm the read of the client's GMSH
 *
 * Sets the read timeout to now + @p timeout, resets the read buffer positions and the GMSH length, and moves on to
 * #CL_COM_READ_GMSH.
 *
 * @param timeout seconds the client has for its GMSH and CM, measured from now
 * @return #CL_RETVAL_OK when the sub-state is now #CL_COM_READ_GMSH and complete_request() continues with it in the
 *         same call; #CL_RETVAL_PARAMS, with nothing changed, when the connection already has a remote endpoint -
 *         the caller must return it immediately
 */
int
ocs::comm::Connection::service_read_init(long timeout) {
   struct timeval now;
   // the body moved here unchanged from complete_request(), which names the connection so
   ocs::comm::Connection *const connection = this;

   DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_READ_INIT");
   if (connection->remote != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "connection is not free");
      return CL_RETVAL_PARAMS;
   }
   /* set connecting timeout in private structure */
   gettimeofday(&now, nullptr);
   connection->read_buffer_timeout_time = now.tv_sec + timeout;
   connection->read_gmsh_header->dl = 0;
   connection->data_read_buffer_pos = 0;
   connection->data_read_buffer_processed = 0;
   connection->connection_sub_state = CL_COM_READ_GMSH;
   connection->data_write_flag = CL_COM_DATA_NOT_READY;
   return CL_RETVAL_OK;
}

/** @brief Service side of complete_request(), sub-state #CL_COM_READ_GMSH: read the GMSH preceding the client's CM
 *
 * @return #CL_RETVAL_OK when the GMSH is complete, the sub-state is now #CL_COM_READ_CM and complete_request()
 *         continues with it in the same call; any other code (#CL_RETVAL_UNCOMPLETE_READ on partial progress) leaves
 *         the sub-state at #CL_COM_READ_GMSH and the caller must return the code immediately
 */
int
ocs::comm::Connection::service_read_gmsh() {
   int retval = CL_RETVAL_OK;
   unsigned long data_read = 0;
   // the body moved here unchanged from complete_request(), which names the connection so
   ocs::comm::Connection *const connection = this;

   DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_READ_GMSH");

   /* read in GMSH header (General Message Size Header)*/
   data_read = 0;
   retval = connection->read_gmsh(&data_read);

   if (retval != CL_RETVAL_OK) {
      return retval;
   }
   connection->connection_sub_state = CL_COM_READ_CM;
   return CL_RETVAL_OK;
}

/** @brief Service side of complete_request(), sub-state #CL_COM_READ_CM: read the client's CM and check it
 *
 * Reads the rest of the CM and parses it, resets #crm_state to #CL_CRM_CS_UNDEFINED and resolves the destination
 * host and, when the CM has `<rdata>`, the host of the client into #client_dst and #remote. It takes over the data
 * flow, data format and auto close type and the client's port, hands a copy of the CM to the debug clients and
 * checks the connection address against the announced host unless #CL_COMMLIB_TRUST_CLIENT_HOSTNAME is set. A
 * failed host check pushes its application error and sets #crm_state to #CL_CRM_CS_DENIED and #crm_state_error,
 * it does not end the function. A client with component id 0 gets the next free one of the handle that is not
 * yet in @p connection_list.
 *
 * @param connection_list the handle's connections, this one among them
 * @param connection_list_lock the caller's guard of @p connection_list, which holds it
 * @return #CL_RETVAL_OK when the CM was read and checked, whether a check denied the client or not, the sub-state
 *         is now #CL_COM_READ_INIT_CRM and complete_request() continues with it in the same call; any other code
 *         (#CL_RETVAL_STREAM_BUFFER_OVERFLOW, #CL_RETVAL_UNCOMPLETE_READ or another read error, #CL_RETVAL_MALLOC
 *         when the debug copy or an endpoint cannot be allocated, a parse error of the CM, an error setting the
 *         connect port) leaves the sub-state at #CL_COM_READ_CM, with what was done until then kept (data read,
 *         a parsed CM consumed from the read buffer, endpoints set or reset), and the caller must return the code
 *         immediately
 */
int
ocs::comm::Connection::service_read_cm(ocs::comm::ConnectionList &connection_list,
                                       const ocs::comm::ConnectionList::Lock &connection_list_lock) {
   int retval = CL_RETVAL_OK;
   std::string unique_host;
   struct in_addr tmp_addr{};
   std::string error_text;
   unsigned long data_read = 0;
   unsigned long data_to_read;
   int connect_port = -1;
   // the body moved here unchanged from complete_request(), which names the connection so
   ocs::comm::Connection *const connection = this;

   ocs::ByteBuffer tmp_connect_message_buffer;   // a copy of the CM for the debug clients
   DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_READ_CM");

   /* calculate (rest) data size to read = data length - stream buff position */

   data_to_read = connection->read_gmsh_header->dl -
                  (connection->data_read_buffer_pos - connection->data_read_buffer_processed);
#if CL_DO_COMMUNICATION_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "data to read= %d", (int)data_to_read);
#endif

   if ((data_to_read + connection->data_read_buffer_pos) >= connection->data_buffer_size) {
      DPRINTF_LAYER(COMMD_LAYER, "stream buffer to small");
      return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
   }

   /* is data already in buffer ? */
   if (data_to_read > 0) {
      data_read = 0;
      // the buffer from the position to continue
      retval = connection->read(&(connection->data_read_buffer[(connection->data_read_buffer_pos)]),
                                data_to_read,
                                &data_read);               /* returns the data bytes read */
      connection->data_read_buffer_pos =
              connection->data_read_buffer_pos + data_read; /* add data read count to buff position */

      if (retval != CL_RETVAL_OK) {
         return retval;
      }
   }

   /*
    * Since xml parsing will destroy specified buffer (putting string termination chars into)
    * we have to make a copy of the buffer if debug clients are connected.
    */
   if (connection->handler != nullptr) {
      switch (connection->handler->debug_client_setup->dc_mode) {
         /* don't add default case for this switch! */
         case CL_DEBUG_CLIENT_ALL:
         case CL_DEBUG_CLIENT_MSG: {
            // the peer chose the size: out of memory closes this connection, it does not end the daemon
            const std::size_t cm_size = connection->read_gmsh_header->dl;
            if (ocs_cl_com_resize_peer_sized(tmp_connect_message_buffer, cm_size) != CL_RETVAL_OK) {
               return CL_RETVAL_MALLOC;
            }
            if (cm_size > 0) {
               memcpy(tmp_connect_message_buffer.data(),
                      &connection->data_read_buffer[connection->data_read_buffer_processed], cm_size);
            }
            break;
         }
         case CL_DEBUG_CLIENT_OFF:
         case CL_DEBUG_CLIENT_APP: {
            break;
         }
      }
   }

   ocs::comm::ConnectMessage cm_message;
   retval = cm_message.parse(&(connection->data_read_buffer[(connection->data_read_buffer_processed)]),
                             connection->read_gmsh_header->dl);
   if (retval != CL_RETVAL_OK) {
      return retval;
   }

   connection->data_read_buffer_processed =
           connection->data_read_buffer_processed + connection->read_gmsh_header->dl;

   /* resolve hostnames */
   connection->crm_state = CL_CRM_CS_UNDEFINED;

   if ((retval = ocs::comm::HostResolve::cached_by_name(cm_message.dst->comp_host.c_str(), &unique_host,
                                                        &tmp_addr, nullptr, nullptr)) != CL_RETVAL_OK) {
      ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_CANT_RESOLVE_DESTINATION_HOST_S,
                               cm_message.dst->comp_host.c_str());
      cl_commlib_push_application_error(CL_LOG_ERROR, retval, error_text.c_str());
      unique_host = "(HOST_NOT_RESOLVABLE)";
   }

   if (connection->crm_state == CL_CRM_CS_UNDEFINED &&
       ocs::comm::HostResolve::compare(cm_message.dst->comp_host.c_str(), unique_host.c_str()) !=
          CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "hostname resolve error (destination):");
      DPRINTF_LAYER(COMMD_LAYER, "remote host name from connect message: %s", cm_message.dst->comp_host.c_str());
      DPRINTF_LAYER(COMMD_LAYER, "local resolving of remote host name  : %s", unique_host.c_str());

      if (!unique_host.empty()) {
         ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_REMOTE_DESTINATION_HOSTNAME_X_NOT_Y_SS,
                                  cm_message.dst->comp_host.c_str(), unique_host.c_str());
      } else {
         error_text = MSG_CL_TCP_FW_EMPTY_DESTINATION_HOST;
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, error_text.c_str());


      /* deny access to connected client */
      connection->crm_state = CL_CRM_CS_DENIED;

      /* overwrite the last error */
      if (!unique_host.empty()) {
         connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE2_SS,
                                                       cm_message.dst->comp_host.c_str(), unique_host.c_str());
      } else {
         connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE2_SS, "", "");
      }
   }
   connection->client_dst.reset(cl_com_create_endpoint(unique_host.c_str(), cm_message.dst->comp_name.c_str(),
                                                       cm_message.dst->comp_id, &tmp_addr));

   if (cm_message.rdata) {
      // CS-3763: a failed lookup leaves the address alone, it must not keep the one of the dst host
      tmp_addr = {};
      if ((retval = ocs::comm::HostResolve::cached_by_name(cm_message.rdata->comp_host.c_str(), &unique_host,
                                                           &tmp_addr, nullptr, nullptr)) != CL_RETVAL_OK) {
         ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_CANT_RESOLVE_RDATA_HOST_S,
                                  cm_message.rdata->comp_host.c_str());
         cl_commlib_push_application_error(CL_LOG_ERROR, retval, error_text.c_str());
         unique_host = "(HOST_NOT_RESOLVABLE)";
      }
      connection->remote.reset(cl_com_create_endpoint(unique_host.c_str(),
                                                      cm_message.rdata->comp_name.c_str(),
                                                      cm_message.rdata->comp_id,
                                                      &tmp_addr));

      if (connection->crm_state == CL_CRM_CS_UNDEFINED &&
          ocs::comm::HostResolve::compare(cm_message.rdata->comp_host.c_str(), unique_host.c_str()) !=
             CL_RETVAL_OK) {
         DPRINTF_LAYER(COMMD_LAYER, "hostname resolve error (rdata):");
         DPRINTF_LAYER(COMMD_LAYER, "remote host name from connect message: %s",
                       cm_message.rdata->comp_host.c_str());
         DPRINTF_LAYER(COMMD_LAYER, "local resolving of remote host name  : %s", unique_host.c_str());

         if (!unique_host.empty()) {
            ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_REMOTE_RDATA_HOSTNAME_X_NOT_Y_SS,
                                     cm_message.rdata->comp_host.c_str(), unique_host.c_str());
         } else {
            error_text = MSG_CL_TCP_FW_EMPTY_RDATA_HOST;
         }
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, error_text.c_str());


         /* deny access to connected client */
         connection->crm_state = CL_CRM_CS_DENIED;

         /* overwrite the last error */
         if (!unique_host.empty()) {
            connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE3_SS,
                                                          cm_message.rdata->comp_host.c_str(),
                                                          unique_host.c_str());
         } else {
            connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE3_SS, "", "");
         }
      }
   }

   connection->data_flow_type = cm_message.ct;
   connection->data_format_type = cm_message.df;
   connection->auto_close_type = cm_message.ac;
   switch (connection->auto_close_type) {
      case CL_CM_AC_ENABLED:
         DPRINTF_LAYER(COMMD_LAYER, "client's auto close mode is enabled");
         break;
      case CL_CM_AC_DISABLED:
         DPRINTF_LAYER(COMMD_LAYER, "client's auto close mode is disabled");
         break;
      default:
         DPRINTF_LAYER(COMMD_LAYER, "unexpeced auto close mode request from client");
   }

   if (connection->data_read_buffer_pos != connection->data_read_buffer_processed) {
      unsigned long unexpected = connection->data_read_buffer_pos - connection->data_read_buffer_processed;
      DPRINTF_LAYER(COMMD_LAYER, "recevied more or less than expected: %d", (int) unexpected);
   }

   if (connection->remote == nullptr) {
      connection->client_dst.reset();
      return CL_RETVAL_MALLOC;
   }

   if (connection->client_dst == nullptr) {
      connection->remote.reset();
      return CL_RETVAL_MALLOC;
   }

   if ((retval = connection->get_connect_port(&connect_port)) != CL_RETVAL_OK) {
      connection->remote.reset();
      return retval;
   }
   if (connect_port != 0) {
      DPRINTF_LAYER(COMMD_LAYER, "unexpected error: connect port should be still 0 here");
   } else if ((retval = connection->set_connect_port((int) cm_message.port)) != CL_RETVAL_OK) {
      connection->remote.reset();
      return retval;
   }

   if (connection->handler != nullptr) {
      switch (connection->handler->debug_client_setup->dc_mode) {
         /* don't add default case for this switch! */
         case CL_DEBUG_CLIENT_ALL:
         case CL_DEBUG_CLIENT_MSG: {
            cl_com_message_t *dummy_message = nullptr;
            cl_com_create_message(&dummy_message);
            if (dummy_message != nullptr) {
               dummy_message->message_df = CL_MIH_DF_CM;
               dummy_message->message_mat = CL_MIH_MAT_NAK;
               gettimeofday(&dummy_message->message_receive_time, nullptr);
               gettimeofday(&dummy_message->message_remove_time, nullptr);
               dummy_message->message_length = tmp_connect_message_buffer.size();
               dummy_message->payload = std::move(tmp_connect_message_buffer);
               connection->add_debug_message(nullptr, dummy_message);
               cl_com_free_message(&dummy_message);
            }
            break;
         }
         case CL_DEBUG_CLIENT_OFF:
         case CL_DEBUG_CLIENT_APP: {
            break;
         }
      }
   }

   /* Check if remote connection matches resolved client host name.
    *
    * trust_client_hostname takes the name the client announced and asks nothing
    * further of it. What is given up is this check and only this check: the
    * name is no longer held against the host the connection address resolves
    * to. Where a client reaches the master through address translation the two
    * can never agree - the address belongs to whatever forwarded the
    * connection, the name to the client behind it.
    *
    * The rdata check further up is a different question and stays as it is. It
    * asks whether the announced name resolves to itself, which says nothing
    * about where the connection came from. */
   if (connection->crm_state == CL_CRM_CS_UNDEFINED &&
       !cl_commlib_get_global_param(CL_COMMLIB_TRUST_CLIENT_HOSTNAME) &&
       // an address that did not resolve is refused, as the nullptr name was before
       (connection->client_host_name.empty() ||
        ocs::comm::HostResolve::compare(connection->remote->comp_host, connection->client_host_name) !=
           CL_RETVAL_OK)) {
      DPRINTF_LAYER(COMMD_LAYER, "hostname address resolving error (IP based)");
      DPRINTF_LAYER(COMMD_LAYER, "hostname from address resolving: %s", connection->client_host_name.c_str());
      DPRINTF_LAYER(COMMD_LAYER, "resolved hostname from client: %s", connection->remote->comp_host.c_str());

      if (!connection->client_host_name.empty()) {
         ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_IP_ADDRESS_RESOLVING_X_NOT_Y_SSS,
                                  connection->client_host_name.c_str(),
                                  connection->get_ip().c_str(),
                                  connection->remote->comp_host.c_str());
      } else {
         ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_CANT_RESOLVE_CLIENT_IP_S,
                                  connection->get_ip().c_str());
      }
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, error_text.c_str());


      /* deny access to connected client */
      connection->crm_state = CL_CRM_CS_DENIED;

      /* overwrite the last error */
      {
         if (!connection->client_host_name.empty()) {
            connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE4_SSS,
                                                          connection->get_ip().c_str(),
                                                          connection->client_host_name.c_str(),
                                                          connection->remote->comp_host.c_str());
         } else {
            connection->crm_state_error = ocs_format_text(MSG_CL_CRM_ERROR_MESSAGE4_SSS,
                                                          connection->get_ip().c_str(), "", "");
         }
      }
   }

   if (connection->remote->comp_id == 0) {
      cl_com_handle_t *handle = connection->handler;

      /* connection list should be locked in higher framework */
      if (handle != nullptr) {
         unsigned long counter = 0;

         /************************************
         * search unique client id           *
         ************************************/
         /* connection list is locked by calling function , so we do not need to lock the connection list */
         connection->remote->comp_id = handle->next_free_client_id;
         connection->remote->hash_id = cl_create_endpoint_string(*connection->remote);
         while (connection_list.find(connection_list_lock, *connection->remote) != nullptr) {

            /* break in case of to many connections */
            if (counter > CL_DEFINE_MAX_MESSAGE_ID) {
               break;
            }

            /* this id is not unique, increment client id */
            if (handle->next_free_client_id >= CL_DEFINE_MAX_MESSAGE_ID) {
               handle->next_free_client_id = 1;
            } else {
               handle->next_free_client_id++;
            }
            connection->remote->comp_id = handle->next_free_client_id;
            connection->remote->hash_id = cl_create_endpoint_string(*connection->remote);
            counter++;
         }
         DPRINTF_LAYER(COMMD_LAYER, "client got auto client id: %d", (int) connection->remote->comp_id);

         /* always increment client id */
         if (handle->next_free_client_id >= CL_DEFINE_MAX_MESSAGE_ID) {
            handle->next_free_client_id = 1;
         } else {
            handle->next_free_client_id = handle->next_free_client_id + 1;
         }
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "handle of connection is not set");
         if (connection->remote->comp_id == 0) {
            connection->remote->comp_id = 1;
         }
      }
   }
   connection->read_buffer_timeout_time = 0;
   connection->statistic->real_bytes_received += connection->data_read_buffer_processed;
   connection->connection_sub_state = CL_COM_READ_INIT_CRM;
   return CL_RETVAL_OK;
}

/** @brief Service side of complete_request(), sub-state #CL_COM_READ_INIT_CRM: decide the CRM and format it
 *
 * Starts from the #crm_state the CM checks left and decides, in this
 * order: the endpoint the client addressed must be ours, the application's admission function, the uniqueness of
 * the client endpoint in @p connection_list (indexing it when unique), a debug client (stream, reserved port, local
 * host), and the reserved port of a #CL_TCP_RESERVED_PORT service. Every refusal pushes its application error and
 * sets #crm_state and #crm_state_error. Then the GMSH and the CRM are formatted into the write buffer, the write
 * timeout is set to now + @p timeout and the sub-state moves on to #CL_COM_READ_SEND_CRM.
 *
 * @param connection_list the handle's connections, this one among them
 * @param connection_list_lock the caller's guard of @p connection_list, which holds it
 * @param timeout seconds the CRM may take to go out, measured from the end of this function
 * @return #CL_RETVAL_OK when the CRM is staged, the sub-state is now #CL_COM_READ_SEND_CRM and complete_request()
 *         continues with the write half in the same call if it was polled for writing; any other code (the parameter
 *         list or the CRM cannot be formatted) leaves the sub-state at #CL_COM_READ_INIT_CRM, with the decision
 *         already taken (#crm_state set, a unique endpoint indexed, the debug mode of the handle switched for a
 *         debug client), and the caller must return the code immediately
 */
int
ocs::comm::Connection::service_decide_crm(ocs::comm::ConnectionList &connection_list,
                                          const ocs::comm::ConnectionList::Lock &connection_list_lock, long timeout) {
   struct timeval now;
   std::string error_text;
   // the body moved here unchanged from complete_request(), which names the connection so
   ocs::comm::Connection *const connection = this;

   // the condition the CRM is sent with; kept apart from crm_state, which may already be set on entry
   cl_xml_connection_status_t connection_status = CL_CRM_CS_CONNECTED;
   const char *connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_OK;

   DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_READ_INIT_CRM");

   if (connection->crm_state == CL_CRM_CS_DENIED) {
      if (connection->crm_state_error.empty()) {
         connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_HOSTNAME_RESOLVING_ERROR;
      } else {
         connection_status_text = connection->crm_state_error.c_str();
      }
      connection_status = CL_CRM_CS_DENIED;
      DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::uti::or_null(connection_status_text));
   }

   if (connection->crm_state == CL_CRM_CS_UNDEFINED) {
      connection->crm_state = CL_CRM_CS_CONNECTED;  /* if is ok, this is ok */

      if (connection->local->comp_name != connection->client_dst->comp_name ||
          connection->local->comp_id != connection->client_dst->comp_id) {

         ocs::uti::sprintf_assign(error_text,
                                  MSG_CL_TCP_FW_ENDPOINT_X_DOESNT_MATCH_Y_SSUSSU,
                                  connection->local->comp_host.c_str(),
                                  connection->local->comp_name.c_str(),
                                  static_cast<uint32_t>(connection->local->comp_id),
                                  connection->client_dst->comp_host.c_str(),
                                  connection->client_dst->comp_name.c_str(),
                                  static_cast<uint32_t>(connection->client_dst->comp_id));

         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ACCESS_DENIED, error_text.c_str());

         connection->crm_state = CL_CRM_CS_DENIED;
         connection_status = CL_CRM_CS_DENIED;

         /* overwrite the last error */
         connection->crm_state_error = error_text;
         connection_status_text = connection->crm_state_error.c_str();
      }
   }

   /* the application may refuse the endpoint for now, e.g. qmaster while it is still starting up (CS-3522);
    * checked before the endpoint is indexed, so a refused client leaves nothing behind. The condition is
    * "service not ready", so the client can tell this transient refusal from a denial and retry. */
   if (connection->crm_state == CL_CRM_CS_CONNECTED) {
      if (cl_app_admission_func_t admission_func = cl_com_get_admission_func(); admission_func != nullptr) {
         std::string refusal_text;
         if (!admission_func(connection->remote->comp_host.c_str(), connection->remote->comp_name.c_str(),
                             connection->remote->comp_id, &refusal_text)) {
            DPRINTF_LAYER(COMMD_LAYER, "application refuses endpoint for now: %s", refusal_text.c_str());
            connection->crm_state = CL_CRM_CS_NOT_READY;
            connection_status = CL_CRM_CS_NOT_READY;
            connection->crm_state_error = std::move(refusal_text);
            connection_status_text = connection->crm_state_error.c_str();
         }
      }
   }

   if (connection->crm_state == CL_CRM_CS_CONNECTED) {
      cl_com_handle_t *handler = connection->handler;
      if (handler != nullptr) {
         /************************************
         * check duplicate endpoint entries  *
         ************************************/
         /* connection list is locked by calling function , so we do not need to lock the connection list */
         if (ocs::comm::Connection *tmp_con = connection_list.find(connection_list_lock, *connection->remote);
             tmp_con != nullptr) {
            /* endpoint is not unique, check already connected endpoint */
            tmp_con->check_endpoint_flag = true;
            /*
             * delete the hash_id of the connection, otherwise the
             * current one would not have a hash key anymore
             */
            if (connection->remote != nullptr) {
               connection->remote->hash_id.clear();
            }
            ocs::uti::sprintf_assign(error_text,
                                     MSG_CL_TCP_FW_ENDPOINT_X_ALREADY_CONNECTED_SSU,
                                     connection->remote->comp_host.c_str(),
                                     connection->remote->comp_name.c_str(),
                                     static_cast<uint32_t>(connection->remote->comp_id));

            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ENDPOINT_NOT_UNIQUE, error_text.c_str());

            connection->crm_state = CL_CRM_CS_ENDPOINT_NOT_UNIQUE; /* CL_CRM_CS_DENIED; */
            connection_status = CL_CRM_CS_ENDPOINT_NOT_UNIQUE;

            /* overwrite the last error */
            connection->crm_state_error = error_text;
            connection_status_text = connection->crm_state_error.c_str();
            DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::uti::or_null(connection_status_text));
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "new client is unique, add it to the index");

            /*
             * Incoming (accepted) connections are indexed when the client endpoint name is
             * resolved. Here the client is unique and its endpoint has a key. The lookup above
             * ran under the same list lock, so the index cannot meet another connection's entry;
             * if it did, it logs, leaves that entry and refuses this client (CS-3347).
             */
            if (!connection_list.index(connection_list_lock, connection)) {
               connection->crm_state = CL_CRM_CS_ENDPOINT_NOT_UNIQUE;
               connection_status = CL_CRM_CS_ENDPOINT_NOT_UNIQUE;
               connection_status_text = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_ENDPOINT_NOT_UNIQUE_ERROR;
            }
         }
      } else {
         DPRINTF_LAYER(COMMD_LAYER, "connection list has no handler");
      }
   }

   if (connection->crm_state == CL_CRM_CS_CONNECTED) {
      /*************************************
      * check new debug client             *
      *************************************/
      if (connection->data_flow_type == CL_CM_CT_STREAM) {
         DPRINTF_LAYER(COMMD_LAYER, "new STREAM connection");
         if (connection->remote->comp_name == CL_COM_DEBUG_CLIENT_NAME) {
            int in_port = 0;
            int ret = 0;
            bool client_ok = true;
            if ((ret = connection->get_client_socket_in_port(&in_port)) != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "could not get client in socket connect port: %s",
                             ocs::comm::error_text(ret));
            }
            DPRINTF_LAYER(COMMD_LAYER, "new debug client connection from port %d", in_port);

            /* check debug client reserved port */
            if (in_port <= 0 || in_port >= IPPORT_RESERVED) {
               DPRINTF_LAYER(COMMD_LAYER, "new debug client connection is not from a reserved port");
               client_ok = false;
               ocs::uti::sprintf_assign(error_text,
                                        MSG_CL_TCP_FW_ENDPOINT_X_NOT_FROM_RESERVED_PORT_SSU,
                                        connection->remote->comp_host.c_str(),
                                        connection->remote->comp_name.c_str(),
                                        static_cast<uint32_t>(connection->remote->comp_id));

               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_RESERVED_PORT_CONNECTION,
                                                 error_text.c_str());

               connection->crm_state = CL_CRM_CS_DENIED;
               connection_status = CL_CRM_CS_DENIED;

               /* overwrite the last error */
               connection->crm_state_error = error_text;
               connection_status_text = connection->crm_state_error.c_str();
               DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::uti::or_null(connection_status_text));

            }

            /* check debug client host name */
            if (ocs::comm::HostResolve::compare(connection->remote->comp_host.c_str(),
                                                connection->local->comp_host.c_str()) != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "new debug client connection is not from local host");
               client_ok = false;

               ocs::uti::sprintf_assign(error_text,
                                        MSG_CL_TCP_FW_ENDPOINT_X_NOT_FROM_LOCAL_HOST_SSUS,
                                        connection->remote->comp_host.c_str(),
                                        connection->remote->comp_name.c_str(),
                                        static_cast<uint32_t>(connection->remote->comp_id),
                                        connection->local->comp_host.c_str());

               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_LOCAL_HOST_CONNECTION,
                                                 error_text.c_str());

               connection->crm_state = CL_CRM_CS_DENIED;
               connection_status = CL_CRM_CS_DENIED;

               /* overwrite the last error */
               connection->crm_state_error = error_text;
               connection_status_text = connection->crm_state_error.c_str();
               DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::uti::or_null(connection_status_text));
            }

            if (client_ok) {
               cl_com_handle_t *handler = nullptr;

               /* enable debug message creation in handler */
               /* this is switched off automatically in cl_commlib_handle_debug_clients() */
               handler = connection->handler;
               if (handler != nullptr) {
                  DPRINTF_LAYER(COMMD_LAYER, "enable debug client message creation");
                  handler->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_ALL;
               }
            }
         }
      }
   }

   if (connection->crm_state == CL_CRM_CS_CONNECTED) {
      cl_com_handle_t *handle = connection->handler;
      /*
       *  check for reserved port security when service is using it
       *
       */
      if (handle != nullptr) {
         if (handle->tcp_connect_mode == CL_TCP_RESERVED_PORT) {
            int in_port = 0;
            int ret = 0;
            if ((ret = connection->get_client_socket_in_port(&in_port)) != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "could not get client in socket connect port: %s",
                             ocs::comm::error_text(ret));
            }
            if (in_port <= 0 || in_port >= IPPORT_RESERVED) {
               DPRINTF_LAYER(COMMD_LAYER, "new debug client connection is not from a reserved port");
               DPRINTF_LAYER(COMMD_LAYER, "client port = %d", in_port);

               ocs::uti::sprintf_assign(error_text,
                                        MSG_CL_TCP_FW_STANDARD_ENDPOINT_X_NOT_FROM_RESERVED_PORT_SSU,
                                        connection->remote->comp_host.c_str(),
                                        connection->remote->comp_name.c_str(),
                                        static_cast<uint32_t>(connection->remote->comp_id));
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_NO_RESERVED_PORT_CONNECTION,
                                                 error_text.c_str());
               connection->crm_state = CL_CRM_CS_DENIED;
               connection_status = CL_CRM_CS_DENIED;
               /* overwrite the last error */
               connection->crm_state_error = error_text;
               connection_status_text = connection->crm_state_error.c_str();
               DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::uti::or_null(connection_status_text));
            }
         }
      }
   }

   std::string params;
   const int params_retval = cl_com_get_parameter_list_string(&params);
   if (params_retval != CL_RETVAL_OK) {
      return params_retval;
   }

   // the GMSH and the CRM, written by the same code the wire format tests call (CS-3741)
   ocs::comm::ConnectResponse crm_message;
   crm_message.cs_condition = connection_status;
   crm_message.cs_text = connection_status_text;
   crm_message.rdata = *connection->remote;
   crm_message.params = std::move(params);
   ocs::comm::FormatResult crm_sizes;
   const int format_retval = crm_message.format(connection->data_write_buffer.get(),
                                                connection->data_buffer_size, crm_sizes);
   if (format_retval != CL_RETVAL_OK) {
      return format_retval;
   }
   connection->data_write_buffer_pos = 0;
   connection->data_write_buffer_processed = 0;
   connection->data_write_buffer_to_send = crm_sizes.gmsh_size + crm_sizes.message_size;
   gettimeofday(&now, nullptr);
   connection->write_buffer_timeout_time = now.tv_sec + timeout;
   connection->data_write_flag = CL_COM_DATA_READY;
   connection->connection_sub_state = CL_COM_READ_SEND_CRM;
   return CL_RETVAL_OK;
}

/** @brief Service side of complete_request(), sub-state #CL_COM_READ_SEND_CRM: send the staged CRM
 *
 * Writes the rest of the write buffer. Once all of it is out, it hands a copy of the CRM to the debug clients and
 * leaves the connection #CL_CONNECTED / #CL_COM_WORK when #crm_state is #CL_CRM_CS_CONNECTED, else #CL_CLOSING /
 * #CL_COM_DO_SHUTDOWN.
 *
 * @return #CL_RETVAL_OK when the CRM is out and the connection left #CL_CONNECTING; complete_request() then finds no
 *         further sub-state of its own and returns #CL_RETVAL_OK. Any other code (#CL_RETVAL_UNCOMPLETE_WRITE on
 *         partial progress) leaves the sub-state at #CL_COM_READ_SEND_CRM with the buffer position advanced by what
 *         was written, and the caller must return the code immediately
 */
int
ocs::comm::Connection::service_send_crm() {
   int retval = CL_RETVAL_OK;
   unsigned long data_written = 0;
   // the body moved here unchanged from complete_request(), which names the connection so
   ocs::comm::Connection *const connection = this;

   DPRINTF_LAYER(COMMD_LAYER, "state is CL_COM_READ_SEND_CRM");

   data_written = 0;
   // the buffer from the position to continue
   retval = connection->write(&(connection->data_write_buffer[(connection->data_write_buffer_pos)]),
                              connection->data_write_buffer_to_send,
                              &data_written);               /* returns the data bytes read */
   connection->data_write_buffer_pos =
           connection->data_write_buffer_pos + data_written;  /* add data read count to buff position */
   connection->data_write_buffer_to_send = connection->data_write_buffer_to_send - data_written;

   if (retval != CL_RETVAL_OK) {
      return retval;
   }

   if (connection->handler != nullptr) {
      switch (connection->handler->debug_client_setup->dc_mode) {
         /* don't add default case for this switch! */
         case CL_DEBUG_CLIENT_ALL:
         case CL_DEBUG_CLIENT_MSG: {
            cl_com_message_t *dummy_message = nullptr;
            cl_com_create_message(&dummy_message);
            if (dummy_message != nullptr) {
               dummy_message->message_df = CL_MIH_DF_CRM;
               dummy_message->message_mat = CL_MIH_MAT_NAK;
               gettimeofday(&dummy_message->message_insert_time, nullptr);
               gettimeofday(&dummy_message->message_send_time, nullptr);

               for (unsigned long crm_pos = 0; crm_pos < connection->data_write_buffer_pos - 3; crm_pos++) {
                  if (connection->data_write_buffer[crm_pos] == '<' &&
                      connection->data_write_buffer[crm_pos + 1] == 'c' &&
                      connection->data_write_buffer[crm_pos + 2] == 'r' &&
                      connection->data_write_buffer[crm_pos + 3] == 'm') {
                     // a copy: the message owns its payload, the write buffer stays the connection's
                     dummy_message->message_length = connection->data_write_buffer_pos - crm_pos;
                     dummy_message->payload = ocs::ByteBuffer::copy_of(&connection->data_write_buffer[crm_pos],
                                                                       dummy_message->message_length);
                     break;
                  }
               }
               connection->add_debug_message(nullptr, dummy_message);
               cl_com_free_message(&dummy_message);
            }
            break;
         }
         case CL_DEBUG_CLIENT_OFF:
         case CL_DEBUG_CLIENT_APP: {
            break;
         }
      }
   }

   if (connection->send_message_list->size() == 0) {
      connection->data_write_flag = CL_COM_DATA_NOT_READY;
   } else {
      connection->data_write_flag = CL_COM_DATA_READY;
   }
   connection->write_buffer_timeout_time = 0;

   if (connection->crm_state == CL_CRM_CS_CONNECTED) {
      connection->connection_state = CL_CONNECTED;  /* That was it! */
      connection->connection_sub_state = CL_COM_WORK;
      gettimeofday(&(connection->connection_connect_time), nullptr);
#if CL_DO_COMMUNICATION_DEBUG
      connection->dump();
#endif
   } else {
      connection->connection_state = CL_CLOSING;  /* That was it! */
      connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
      DPRINTF_LAYER(COMMD_LAYER, "access to client denied");
#if CL_DO_COMMUNICATION_DEBUG
      connection->dump();
#endif
   }
   connection->statistic->real_bytes_sent =
           connection->statistic->real_bytes_sent + connection->data_write_buffer_pos;
   return CL_RETVAL_OK;
}

/** @brief Client side of complete_request(), sub-state #CL_COM_SEND_INIT: format the GMSH and the CM to send
 *
 * Sets the write timeout to now + @p timeout, formats the GMSH and the CM announcing our service port, the remote
 * endpoint as destination and the local endpoint as rdata into the write buffer, and moves on to #CL_COM_SEND_CM.
 *
 * @param timeout seconds the CM may take to go out, measured from now
 * @return #CL_RETVAL_OK when the CM is staged, the sub-state is now #CL_COM_SEND_CM and complete_request() continues
 *         with it in the same call; any other code (the service port cannot be read, nothing changed; the CM cannot
 *         be formatted, the write timeout already set) leaves the sub-state at #CL_COM_SEND_INIT and the caller must
 *         return the code immediately
 */
int
ocs::comm::Connection::client_send_init(long timeout) {
   struct timeval now;
   int retval = CL_RETVAL_OK;
   // the body moved here unchanged from complete_request(), which names the connection so
   ocs::comm::Connection *const connection = this;

   unsigned long local_service_port_number = 0;
   int service_port = 0;

   DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_SEND_INIT");

   if ((retval = connection->get_service_port(&service_port)) != CL_RETVAL_OK) {
      return retval;
   }

   local_service_port_number = service_port;

   /* set connecting timeout in private structure */
   gettimeofday(&now, nullptr);
   connection->write_buffer_timeout_time = now.tv_sec + timeout;

   // the GMSH and the CM, written by the same code the wire format tests call (CS-3741)
   ocs::comm::ConnectMessage cm_message;
   cm_message.df = connection->data_format_type;
   cm_message.ct = connection->data_flow_type;
   cm_message.ac = connection->auto_close_type;
   cm_message.port = local_service_port_number;
   cm_message.dst = *connection->remote;
   cm_message.rdata = *connection->local;
   ocs::comm::FormatResult cm_sizes;
   retval = cm_message.format(connection->data_write_buffer.get(), connection->data_buffer_size, cm_sizes);
   if (retval != CL_RETVAL_OK) {
      return retval;
   }

   connection->data_write_buffer_pos = 0;
   connection->data_write_buffer_processed = 0;
   connection->data_write_buffer_to_send = cm_sizes.message_size + cm_sizes.gmsh_size;
   connection->data_write_flag = CL_COM_DATA_READY;
   connection->connection_sub_state = CL_COM_SEND_CM;
   return CL_RETVAL_OK;
}

/** @brief Client side of complete_request(), sub-state #CL_COM_SEND_CM: send the staged CM
 *
 * Writes the rest of the write buffer. Once all of it is out, it sets the read timeout to now + @p timeout, resets
 * the read buffer positions and the GMSH length, clears the write timeout and moves on to #CL_COM_SEND_READ_GMSH.
 *
 * @param timeout seconds the service has for its GMSH and CRM, measured from the end of the write
 * @return #CL_RETVAL_OK when the CM is out and the sub-state is now #CL_COM_SEND_READ_GMSH; complete_request()
 *         continues with it in the same call if the connection was also polled for reading. Any other code
 *         (#CL_RETVAL_UNCOMPLETE_WRITE on partial progress) leaves the sub-state at #CL_COM_SEND_CM with the buffer
 *         position advanced by what was written, and the caller must return the code immediately
 */
int
ocs::comm::Connection::client_send_cm(long timeout) {
   struct timeval now;
   int retval = CL_RETVAL_OK;
   unsigned long data_written = 0;
   // the body moved here unchanged from complete_request(), which names the connection so
   ocs::comm::Connection *const connection = this;

   DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_SEND_CM");

   data_written = 0;
   // the buffer from the position to continue
   retval = connection->write(&(connection->data_write_buffer[(connection->data_write_buffer_pos)]),
                              connection->data_write_buffer_to_send,
                              &data_written);               /* returns the data bytes read */
   connection->data_write_buffer_pos =
           connection->data_write_buffer_pos + data_written;  /* add data read count to buff position */
   connection->data_write_buffer_to_send = connection->data_write_buffer_to_send - data_written;

   if (retval != CL_RETVAL_OK) {
      return retval;
   }
   connection->statistic->real_bytes_sent =
           connection->statistic->real_bytes_sent + connection->data_write_buffer_pos;
   gettimeofday(&now, nullptr);
   connection->read_buffer_timeout_time = now.tv_sec + timeout;
   connection->data_read_buffer_pos = 0;
   connection->data_read_buffer_processed = 0;
   connection->read_gmsh_header->dl = 0;
   connection->data_write_flag = CL_COM_DATA_NOT_READY;
   connection->connection_sub_state = CL_COM_SEND_READ_GMSH;
   connection->write_buffer_timeout_time = 0;
   return CL_RETVAL_OK;
}

/** @brief Client side of complete_request(), sub-state #CL_COM_SEND_READ_GMSH: read the GMSH preceding the CRM
 *
 * @return #CL_RETVAL_OK when the GMSH is complete, the sub-state is now #CL_COM_SEND_READ_CRM and complete_request()
 *         continues with it in the same call; any other code (#CL_RETVAL_UNCOMPLETE_READ on partial progress) leaves
 *         the sub-state at #CL_COM_SEND_READ_GMSH and the caller must return the code immediately
 */
int
ocs::comm::Connection::client_read_gmsh() {
   int retval = CL_RETVAL_OK;
   unsigned long data_read = 0;
   // the body moved here unchanged from complete_request(), which names the connection so
   ocs::comm::Connection *const connection = this;

   DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_SEND_READ_GMSH");

   /* read in GMSH header (General Message Size Header)*/
   retval = connection->read_gmsh(&data_read);

   if (retval != CL_RETVAL_OK) {
      return retval;
   }
   connection->connection_sub_state = CL_COM_SEND_READ_CRM;
   return CL_RETVAL_OK;
}

/** @brief Client side of complete_request(), sub-state #CL_COM_SEND_READ_CRM: read and evaluate the CRM
 *
 * Reads the rest of the CRM and parses it. A CRM that admits the connection leaves it #CL_CONNECTED / #CL_COM_WORK,
 * any other #CL_CLOSING / #CL_COM_DO_SHUTDOWN with the application error of the refusal pushed (a
 * #CL_CRM_CS_NOT_READY refusal is also recorded at the handle by the serial of this connection). A CRM without
 * `<rdata>` (CS-3461) or naming another host than the local one (CS-3470) closes an admitted connection as well.
 * Only an admitted connection takes over the component id and the parameters of the CRM (CS-3462) and hands the
 * component id on to the handle and its service handle when they have none yet.
 *
 * This is the last sub-state complete_request() checks, so it returns #CL_RETVAL_OK early once the outcome is
 * settled: the caller then returns #CL_RETVAL_OK as well, exactly as the inline block did.
 *
 * @return #CL_RETVAL_OK when the CRM was read and evaluated, whether it admitted the connection or not, the caller
 *         returns #CL_RETVAL_OK; any other code (#CL_RETVAL_UNCOMPLETE_READ on partial progress,
 *         #CL_RETVAL_STREAM_BUFFER_OVERFLOW, a parse error of the CRM) leaves the sub-state at #CL_COM_SEND_READ_CRM
 *         and the caller must return the code immediately
 */
int
ocs::comm::Connection::client_read_crm() {
   int retval = CL_RETVAL_OK;
   unsigned long data_read = 0;
   unsigned long data_to_read;
   std::string error_text;
   // the body moved here unchanged from complete_request(), which names the connection so
   ocs::comm::Connection *const connection = this;

   cl_com_handle_t *handler = nullptr;

   DPRINTF_LAYER(COMMD_LAYER, "connection state: CL_COM_SEND_READ_CRM");
   DPRINTF_LAYER(COMMD_LAYER, "GMSH dl: %d", (int) connection->read_gmsh_header->dl);

   /* calculate (rest) data size to read = data length - stream buff position */
   data_to_read = connection->read_gmsh_header->dl -
                  (connection->data_read_buffer_pos - connection->data_read_buffer_processed);
   DPRINTF_LAYER(COMMD_LAYER, "data to read= %d", (int) data_to_read);

   if ((data_to_read + connection->data_read_buffer_pos) >= connection->data_buffer_size) {
      DPRINTF_LAYER(COMMD_LAYER, "stream buffer to small");
      return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
   }

   /* is data already in buffer ? */
   if (data_to_read > 0) {
      data_read = 0;
      // the buffer from the position to continue
      retval = connection->read(&(connection->data_read_buffer[(connection->data_read_buffer_pos)]),
                                data_to_read,
                                &data_read);               /* returns the data bytes read */
      connection->data_read_buffer_pos =
              connection->data_read_buffer_pos + data_read;  /* add data read count to buff position */

      if (retval != CL_RETVAL_OK) {
         return retval;
      }
   }
   ocs::comm::ConnectResponse crm_message;
   retval = crm_message.parse(&(connection->data_read_buffer[(connection->data_read_buffer_processed)]),
                              connection->read_gmsh_header->dl);
   if (retval != CL_RETVAL_OK) {
      return retval;
   }

   if (connection->send_message_list->size() == 0) {
      connection->data_write_flag = CL_COM_DATA_NOT_READY;
   } else {
      connection->data_write_flag = CL_COM_DATA_READY;
   }
   connection->read_buffer_timeout_time = 0;

   if (crm_message.cs_condition == CL_CRM_CS_CONNECTED) {
      connection->connection_state = CL_CONNECTED;  /* That was it */
      connection->connection_sub_state = CL_COM_WORK;
      gettimeofday(&(connection->connection_connect_time), nullptr);
#if CL_DO_COMMUNICATION_DEBUG
      connection->dump();
#endif
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "Connect Error: %d", crm_message.cs_condition);
      const char *const cs_text = crm_message.cs_text ? crm_message.cs_text->c_str() : nullptr;
      DPRINTF_LAYER(COMMD_LAYER, "error: %s", ocs::uti::or_null(cs_text));
      connection->connection_state = CL_CLOSING;  /* That was it */
      connection->connection_sub_state = CL_COM_DO_SHUTDOWN;

      switch (crm_message.cs_condition) {
         case CL_CRM_CS_DENIED:
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ACCESS_DENIED, cs_text);
            break;
         case CL_CRM_CS_ENDPOINT_NOT_UNIQUE:
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_ENDPOINT_NOT_UNIQUE, cs_text);
            break;
         case CL_CRM_CS_NOT_READY:
            /* transient, the application retries and reports it once it gives up (CS-3522). Recorded at
             * the handle by the serial of this connection, before the connection and the messages queued on
             * it are removed, so a sender whose message was queued on exactly this connection finds it, see
             * cl_com_connection_refused_not_ready() */
            if (cl_com_handle_t *refused_handle = connection->handler; refused_handle != nullptr) {
               refused_handle->refused_not_ready.record(connection->serial, cs_text != nullptr ? cs_text : "");
            }
            cl_commlib_push_application_error(CL_LOG_INFO, CL_RETVAL_SERVICE_NOT_READY, cs_text);
            break;
         default:
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_UNKNOWN, cs_text);
            break;
      }
   }

   /* A CRM without <rdata> names no service: there is nothing to compare the host with and no component id to
    * take over, so the connection is refused (CS-3461). A denial was reported above already. */
   if (!crm_message.rdata) {
      DPRINTF_LAYER(COMMD_LAYER, "connect response message carries no rdata, closing the connection");
      if (connection->connection_state == CL_CONNECTED) {
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR,
                                           "connect response message without rdata");
      }
      connection->connection_state = CL_CLOSING;
      connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
      connection->statistic->real_bytes_received =
              connection->statistic->real_bytes_received + connection->data_read_buffer_pos;
      return CL_RETVAL_OK;
   }

   DPRINTF_LAYER(COMMD_LAYER, "remote resolved component host name (local host) : %s",
                 crm_message.rdata->comp_host.c_str());
   DPRINTF_LAYER(COMMD_LAYER, "local resolved component host name (local host) : %s",
                 connection->local->comp_host.c_str());

   connection->statistic->real_bytes_received =
           connection->statistic->real_bytes_received + connection->data_read_buffer_pos;

   if (ocs::comm::HostResolve::compare(crm_message.rdata->comp_host.c_str(),
                                       connection->local->comp_host.c_str()) != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "host names are not resolved equal");
      // reported like the other refusals of a CRM; a CRM that denied the connection was reported above (CS-3470)
      if (connection->connection_state == CL_CONNECTED) {
         ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_REMOTE_RESOLVED_LOCAL_HOSTNAME_X_NOT_Y_SS,
                                  crm_message.rdata->comp_host.c_str(), connection->local->comp_host.c_str());
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_LOCAL_HOSTNAME_ERROR, error_text.c_str());
      }
      connection->connection_state = CL_CLOSING;  /* That was it */
      connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
   }

   /* Only a CRM that admits the connection hands over a component id and parameters; a refused connection, by
    * the service or by the host check above, leaves both as they were (CS-3462). */
   if (connection->connection_state != CL_CONNECTED) {
      return CL_RETVAL_OK;
   }

   if (connection->local->comp_id == 0) {
      connection->local->comp_id = crm_message.rdata->comp_id;
      DPRINTF_LAYER(COMMD_LAYER, "requested local component id from server is %d",
                    (int) connection->local->comp_id);
   }

   // here we fetch the parameter from crm_message, unescaped by ConnectResponse::parse() (CS-3743),
   // parse it into tokens and
   // set the parameter list values
   if (crm_message.params && !crm_message.params->empty()) {
      for (const std::string_view token : ocs::uti::Tokens(*crm_message.params, ":")) {
         ocs::uti::Tokenizer sub_tokens{token, "="};
         const std::optional<std::string> name = sub_tokens.next_string();
         const std::optional<std::string> value = sub_tokens.next_string();
         const char *const name_str = name ? name->c_str() : nullptr;
         const char *const value_str = value ? value->c_str() : nullptr;
         DPRINTF_LAYER(COMMD_LAYER, "setting parameter, got from CRM: %s", ocs::uti::or_null(name_str));
         DPRINTF_LAYER(COMMD_LAYER, "setting value, got from CRM: %s", ocs::uti::or_null(value_str));
         cl_com_set_parameter_list_value(name_str, value_str);
      }
   }

   // The gdi_timeout parameter is deliberately not applied with cl_com_set_synchron_receive_timeout():
   // GDI applies it for each wait, also when it arrives during one, see ocs_gdi_receive_answer() (CS-3614);
   // applying it here would overwrite explicit settings, e.g. the timeout of 1 in sge_shepherd_ijs.cc.
   // Testsuite test issue_2372 tests "gdi_timeout" this way.

   DPRINTF_LAYER(COMMD_LAYER, "our local comp_id is: %d", (int) connection->local->comp_id);

   handler = connection->handler;
   if (handler != nullptr) {
      if (handler->local->comp_id == 0) {
         handler->local->comp_id = connection->local->comp_id;
         DPRINTF_LAYER(COMMD_LAYER, "setting handler comp_id to reported client id: %d",
                       (int) handler->local->comp_id);
         if (handler->service_provider) {
            DPRINTF_LAYER(COMMD_LAYER, "setting service handle comp_id to reported client id: %d",
                          (int) connection->local->comp_id);
            handler->service_handler->local->comp_id = connection->local->comp_id;
         }
      }
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "connection has no handler");
   }
   return CL_RETVAL_OK;
}

/** @brief Carry an accepted connection through its connect handshake
 *
 * Follows ocs::comm::Connection::complete_accept(): reads the GMSH and the CM of the client, resolves and checks the
 * client's endpoint, enters a unique endpoint into the index of the connection list and sends the CRM.
 * With a timeout of 0 the function returns after one read try, and the caller calls it again. The caller holds
 * the lock of the connection list.
 *
 * On the client side it sends the CM and reads the CRM. Only a CRM that admits the connection and names the local
 * host hands over the component id and the parameters (CS-3462); a refusing CRM, one without `<rdata>` (CS-3461)
 * or a host mismatch leaves the connection #CL_CLOSING and still returns #CL_RETVAL_OK. Each of them pushes an
 * application error: the denial of the service, #CL_RETVAL_CONNECT_ERROR for a missing `<rdata>`, and
 * #CL_RETVAL_LOCAL_HOSTNAME_ERROR with both host names for a mismatch (CS-3470).
 *
 * The sub-states are checked in order and one call runs through as many of them as it can: a read sub-state that
 * completes falls through into the next one, and the read half into the write half when the connection was polled
 * for both. Every sub-state is a private method: the service side ones #CL_COM_READ_INIT, #CL_COM_READ_GMSH,
 * #CL_COM_READ_CM, #CL_COM_READ_INIT_CRM and #CL_COM_READ_SEND_CRM, the client side ones #CL_COM_SEND_INIT,
 * #CL_COM_SEND_CM, #CL_COM_SEND_READ_GMSH and #CL_COM_SEND_READ_CRM. #CL_RETVAL_OK from one of them means "continue
 * with the next check", any other code is returned at once, exactly as the inline block did. #CL_COM_SEND_READ_CRM is
 * the last check, so its early #CL_RETVAL_OK ends the call with #CL_RETVAL_OK as before.
 *
 * @param connection_list the handle's connections, this one among them
 * @param connection_list_lock the caller's guard of @p connection_list, which holds it
 * @param timeout when to give up
 * @param select_mode what the connection was polled for
 * @return #CL_RETVAL_OK when the connection is connected, or on the client side when a CRM refused it (see above),
 *         #CL_RETVAL_UNCOMPLETE_READ while waiting for client data,
 *         #CL_RETVAL_UNCOMPLETE_WRITE when not all data could be sent, #CL_RETVAL_MALLOC if the copy of the connect
 *         message for the debug clients cannot be allocated (the caller closes the connection), else a `CL_RETVAL_*`
 *         code
 */
int
ocs::comm::Connection::complete_request(ocs::comm::ConnectionList &connection_list,
                                        const ocs::comm::ConnectionList::Lock &connection_list_lock, long timeout,
                                        cl_select_method_t select_mode) {
   // the sub-state methods name the connection so as well
   ocs::comm::Connection *const connection = this;
   int retval = CL_RETVAL_OK;
   int do_read_select = 0;
   int do_write_select = 0;

   if (connection->connection_state != CL_CONNECTING) {
      DPRINTF_LAYER(COMMD_LAYER, "connection state is not connecting");
      return CL_RETVAL_ALLREADY_CONNECTED;
   }

   // A previous SSL_write might have reported SSL_ERROR_WANT_WRITE or SSL_ERROR_WANT_READ.
   // In this case we have to repeate the SSL_write call, even if the socket is ready to read.
#if defined(OCS_WITH_OPENSSL)
   if (connection->tcp != nullptr && connection->tcp->write_repeat_required()) {
      // need to repeat an earlier write operation
      select_mode = CL_W_SELECT;
   }
#endif

   switch (select_mode) {
      case CL_RW_SELECT:
         do_read_select = 1;
         do_write_select = 1;
         break;
      case CL_R_SELECT:
         do_read_select = 1;
         break;
      case CL_W_SELECT:
         do_write_select = 1;
         break;
   }

   if (do_read_select) {
      if (connection->connection_sub_state == CL_COM_READ_INIT) {
         if ((retval = service_read_init(timeout)) != CL_RETVAL_OK) {
            return retval;
         }
      }

      if (connection->connection_sub_state == CL_COM_READ_GMSH) {
         if ((retval = service_read_gmsh()) != CL_RETVAL_OK) {
            return retval;
         }
      }

      if (connection->connection_sub_state == CL_COM_READ_CM) {
         if ((retval = service_read_cm(connection_list, connection_list_lock)) != CL_RETVAL_OK) {
            return retval;
         }
      }

      if (connection->connection_sub_state == CL_COM_READ_INIT_CRM) {
         if ((retval = service_decide_crm(connection_list, connection_list_lock, timeout)) != CL_RETVAL_OK) {
            return retval;
         }
      }
   }

   if (do_write_select) {
      if (connection->connection_sub_state == CL_COM_READ_SEND_CRM) {
         if ((retval = service_send_crm()) != CL_RETVAL_OK) {
            return retval;
         }
      }


      if (connection->connection_sub_state == CL_COM_SEND_INIT) {
         if ((retval = client_send_init(timeout)) != CL_RETVAL_OK) {
            return retval;
         }
      }

      if (connection->connection_sub_state == CL_COM_SEND_CM) {
         if ((retval = client_send_cm(timeout)) != CL_RETVAL_OK) {
            return retval;
         }
      }
   }

   if (do_read_select) {
      if (connection->connection_sub_state == CL_COM_SEND_READ_GMSH) {
         if ((retval = client_read_gmsh()) != CL_RETVAL_OK) {
            return retval;
         }
      }

      if (connection->connection_sub_state == CL_COM_SEND_READ_CRM) {
         if ((retval = client_read_crm()) != CL_RETVAL_OK) {
            return retval;
         }
      }
   }
   return CL_RETVAL_OK;
}
