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
 * @brief Lifecycle, transport dispatch and port accessors of ocs::comm::Connection
 *
 * Moved out of cl_communication.cc (CS-3762).
 */

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "uti/ocs_Alloc.h"
#include "uti/ocs_or_null.h"
#include "uti/sge_rmon_macros.h"

#include "comm/lists/cl_errors.h"
#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_MessageList.h"
#include "comm/ocs_TcpConnection.h"

#include "comm/ocs_CommDebug.h"

/** @brief The serial the next connection gets, see ocs::comm::Connection::serial; starts at 1, 0 means none */
static std::atomic<uint64_t> cl_com_next_connection_serial{1};

/** @brief Allocate an empty connection, with a serial number of its own (CS-3522)
 * @param connection receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::create(Connection **connection) {
   if (connection == nullptr || *connection != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   // value-initialised: every field zero, the strings empty; out of memory terminates (CS-3105), here and below
   *connection = ocs::uti::create<ocs::comm::Connection>();

   /* init connection struct */
   (*connection)->serial = cl_com_next_connection_serial.fetch_add(1, std::memory_order_relaxed);
   (*connection)->check_endpoint_flag = false;
   (*connection)->is_read_selected = false;
   (*connection)->is_write_selected = false;
   (*connection)->check_endpoint_mid = 0;
   (*connection)->crm_state = CL_CRM_CS_UNDEFINED;
   (*connection)->error_func = nullptr;
   (*connection)->tag_name_func = nullptr;
   (*connection)->data_buffer_size = CL_DEFINE_DATA_BUFFER_SIZE;
   (*connection)->auto_close_type = CL_CM_AC_UNDEFINED;
   (*connection)->read_buffer_timeout_time = 0;
   (*connection)->write_buffer_timeout_time = 0;
   (*connection)->data_write_buffer_pos = 0;
   (*connection)->data_write_buffer_processed = 0;
   (*connection)->data_write_buffer_to_send = 0;
   (*connection)->data_read_buffer_pos = 0;
   (*connection)->data_read_buffer_processed = 0;
   (*connection)->handler = nullptr;
   (*connection)->last_send_message_id = 0;
   (*connection)->last_received_message_id = 0;
   (*connection)->shutdown_timeout = 0;
   (*connection)->service_handler_flag = CL_COM_SERVICE_UNDEFINED;
   (*connection)->framework_type = CL_CT_UNDEFINED;
   (*connection)->connection_type = CL_COM_UNDEFINED;
   (*connection)->data_write_flag = CL_COM_DATA_NOT_READY;
   (*connection)->data_read_flag = CL_COM_DATA_NOT_READY;
   (*connection)->fd_ready_for_write = CL_COM_DATA_NOT_READY;
   (*connection)->connection_state = CL_DISCONNECTED;
   (*connection)->connection_sub_state = CL_COM_SUB_STATE_UNDEFINED;
   (*connection)->data_flow_type = CL_CM_CT_UNDEFINED;
   (*connection)->was_accepted = false;
   (*connection)->was_opened = false;
   (*connection)->discard_unread_on_close = false;
   (*connection)->is_carrier = false;
   (*connection)->data_format_type = CL_CM_DF_UNDEFINED;

   gettimeofday(&((*connection)->last_transfer_time), nullptr);
   memset(&((*connection)->connection_connect_time), 0, sizeof(struct timeval));
   memset(&((*connection)->connection_close_time), 0, sizeof(struct timeval));

   // the buffers are not initialised, as before; the GMSH header and the statistics are zeroed
   (*connection)->data_read_buffer = std::make_unique_for_overwrite<cl_byte_t[]>((*connection)->data_buffer_size);
   (*connection)->data_write_buffer = std::make_unique_for_overwrite<cl_byte_t[]>((*connection)->data_buffer_size);
   (*connection)->read_gmsh_header = std::make_unique<ocs::comm::GeneralHeader>();
   (*connection)->statistic = std::make_unique<cl_com_con_statistic_t>();
   gettimeofday(&((*connection)->statistic->last_update), nullptr);

   (*connection)->received_message_list.reset(ocs::uti::create<ocs::comm::MessageList>());
   (*connection)->send_message_list.reset(ocs::uti::create<ocs::comm::MessageList>());

   /* set application callback function pionters */
   cl_com_setup_callback_functions(*connection);

   return CL_RETVAL_OK;
}

#if CL_DO_COMMUNICATION_DEBUG
/** @brief Write the state of the connection as debug messages, only with CL_DO_COMMUNICATION_DEBUG
 * @return nothing
 */
void
ocs::comm::Connection::dump() const {
   // the name getters take a non-const connection
   auto *connection = const_cast<ocs::comm::Connection *>(this);
   if (service_handler_flag != CL_COM_SERVICE_HANDLER ) {
      cl_com_dump_endpoint(local.get(),    "local:    ");
      cl_com_dump_endpoint(remote.get(),   "remote:   ");
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "this is local service handler:");
      cl_com_dump_endpoint(local.get(), "local:    ");
   }
   DPRINTF_LAYER(COMMD_LAYER, "elements in received_message_list: %d", (int)received_message_list->size());
   DPRINTF_LAYER(COMMD_LAYER, "elements in send_message_list: %d", (int)send_message_list->size());
   if (handler == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "no handler pointer is set");
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "handler pointer is set");
   }

   DPRINTF_LAYER(COMMD_LAYER, "framework_type: %s", cl_com_get_framework_type(connection));
   DPRINTF_LAYER(COMMD_LAYER, "connection_type: %s", ocs::uti::or_null(cl_com_get_connection_type(connection)));
   DPRINTF_LAYER(COMMD_LAYER, "service_handler_flag: %s",
                 ocs::uti::or_null(cl_com_get_service_handler_flag(connection)));
   DPRINTF_LAYER(COMMD_LAYER, "data_write_flag: %s", ocs::uti::or_null(cl_com_get_data_write_flag(connection)));
   DPRINTF_LAYER(COMMD_LAYER, "data_read_flag: %s", ocs::uti::or_null(cl_com_get_data_read_flag(connection)));
   DPRINTF_LAYER(COMMD_LAYER, "connection_state: %s", cl_com_get_connection_state(connection));
   DPRINTF_LAYER(COMMD_LAYER, "data_flow_type: %s", ocs::uti::or_null(cl_com_get_data_flow_type(connection)));
}
#endif

/**
 * @brief Cleanup a connection
 *
 * For #CL_CT_TCP and #CL_CT_SSL_TLS the transport of the connection is released with
 * ocs::comm::TcpConnection::close(), which frees the TLS layer before it closes the socket (CS-1858).
 *
 * The received and the send message list of the connection are emptied, each under its own list lock (held by a
 * scoped guard and released before the list is freed). Both are ocs::comm::MessageList objects, whose lock
 * cannot fail.
 *
 * @param connection the connection, set to nullptr when it was freed
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success
 *
 * @note The caller holds the connection list lock.
 * @see ocs::comm::TcpConnection::setup()
 */
int
ocs::comm::Connection::destroy(Connection **connection) {
   int retval = CL_RETVAL_OK;
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*connection != nullptr) {
      cl_com_message_t *message = nullptr;

      DPRINTF_LAYER(COMMD_LAYER, "CLOSING CONNECTION");
#if CL_DO_COMMUNICATION_DEBUG
      (*connection)->dump();
#endif

      /* rcv messages list */
      if ((*connection)->received_message_list != nullptr) {
         ocs::comm::MessageList::Lock received_list_lock = (*connection)->received_message_list->lock();
         while ((message = (*connection)->received_message_list->take_first(received_list_lock)) != nullptr) {
            if (message->message_state == CL_MS_READY) {
               DPRINTF_LAYER(COMMD_LAYER, "unread message for this connection in received message list");
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "uncompled received message in received messages list");
               DPRINTF_LAYER(COMMD_LAYER, "message state: %d", message->message_state);
            }
            /* delete elem */
            DPRINTF_LAYER(COMMD_LAYER, "deleting message");
            cl_com_free_message(&message);
         }
         received_list_lock.unlock();
         (*connection)->received_message_list.reset();
      }

      /* snd messages list */
      if ((*connection)->send_message_list != nullptr) {
         ocs::comm::MessageList::Lock send_list_lock = (*connection)->send_message_list->lock();
         while ((message = (*connection)->send_message_list->take_first(send_list_lock)) != nullptr) {
            if (message->message_state == CL_MS_PROTOCOL && message->message_ack_flag == 1 &&
                !message->message_ack_awaited) {
               // delivered and acknowledged, only the application did not check it; no longer holds up a close
               DPRINTF_LAYER(COMMD_LAYER, "acknowledged message not checked by the application: %d",
                             (int) message->message_id);
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "unsent message for this connection in send message list");
               DPRINTF_LAYER(COMMD_LAYER, "message state: %d", message->message_state);
               DPRINTF_LAYER(COMMD_LAYER, "deleting message");
            }
            cl_com_free_message(&message);
         }
         send_list_lock.unlock();
         (*connection)->send_message_list.reset();
      }

      (*connection)->remote.reset();
      (*connection)->local.reset();
      (*connection)->client_dst.reset();

      (*connection)->data_read_buffer.reset();
      (*connection)->data_write_buffer.reset();
      (*connection)->read_gmsh_header.reset();
      (*connection)->data_flow_type = CL_CM_CT_UNDEFINED;

      (*connection)->statistic.reset();

      switch ((*connection)->framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            retval = ocs::comm::TcpConnection::close(**connection);
            break;
         }
         case CL_CT_UNDEFINED: {
            retval = CL_RETVAL_UNDEFINED_FRAMEWORK;
            break;
         }
      }
      (*connection)->handler = nullptr;
      // the transport is gone already for a TCP connection; any other is released with the connection
      ocs::uti::destroy(*connection);
      return retval;
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "connection pointer is nullptr");
   }
   return CL_RETVAL_PARAMS;
}

/** @brief Read the length prefix that precedes every message
 *
 * The GMSH says how many bytes the following message has, so nothing else can
 * be read until this succeeded - which is why every read path starts here.
 *
 * @param only_one_read when set, do a single read call rather than looping;
 *        receives how many bytes came in
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::read_gmsh(unsigned long *only_one_read) {
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return ocs::comm::TcpConnection::read_gmsh(*this, only_one_read);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Read from the connection, dispatching to its framework
 * @param message buffer to read into
 * @param size how many bytes are wanted
 * @param only_one_read when set, do a single read call rather than looping;
 *        receives how many bytes came in
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::read(cl_byte_t *message, unsigned long size, unsigned long *only_one_read) {
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         ocs::comm::TcpConnection *transport = tcp.get();
         if (transport == nullptr) {
            // the argument checks of the transport come first, as before it became a member
            if (message == nullptr) {
               DPRINTF_LAYER(COMMT_LAYER, "no message buffer");
               return CL_RETVAL_PARAMS;
            }
            if (only_one_read == nullptr) {
               DPRINTF_LAYER(COMMT_LAYER, "only_one_read is nullptr");
               return CL_RETVAL_PARAMS;
            }
            return CL_RETVAL_NO_FRAMEWORK_INIT;
         }
         return transport->read(*this, message, size, only_one_read);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Write to the connection, dispatching to its framework
 * @param message the bytes
 * @param size how many
 * @param only_one_write when set, do a single write call rather than looping;
 *        receives how many bytes went out
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::write(cl_byte_t *message, unsigned long size, unsigned long *only_one_write) {
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         ocs::comm::TcpConnection *transport = tcp.get();
         if (transport == nullptr) {
            // the argument checks of the transport come first, as before it became a member
            if (message == nullptr) {
               DPRINTF_LAYER(COMMT_LAYER, "no message to write");
               return CL_RETVAL_PARAMS;
            }
            if (only_one_write == nullptr) {
               DPRINTF_LAYER(COMMT_LAYER, "only_one_write is nullptr");
               return CL_RETVAL_PARAMS;
            }
            return CL_RETVAL_NO_FRAMEWORK_INIT;
         }
         return transport->write(*this, message, size, only_one_write);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Carry an incoming connection through its handshake
 *
 * Drives the #CL_ACCEPTING and #CL_CONNECTING sub states: read the GMSH, read
 * the CM, decide, send the CRM. Returns as soon as it would block, so it is
 * called repeatedly until the connection reaches #CL_CONNECTED.
 *
 * @param timeout when to give up
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 *
 * @note The caller holds the connection list lock.
 */
int
ocs::comm::Connection::complete_accept(long timeout) {
   if (connection_state != CL_ACCEPTING) {
      DPRINTF_LAYER(COMMD_LAYER, "unexpected connection state");
      return CL_RETVAL_CONNECTION_STATE_ERROR;
   }

   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         if (tcp == nullptr) {
            // no transport to accept with, reported as before complete_accept() became a member of the transport
            return CL_RETVAL_NO_FRAMEWORK_INIT;
         }
         return tcp->complete_accept(*this);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Carry the connection through the CCM/CCRM exchange
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::complete_shutdown() const {
   if (connection_state != CL_CLOSING) {
      DPRINTF_LAYER(COMMD_LAYER, "unexpected connection state");
      return CL_RETVAL_CONNECTION_STATE_ERROR;
   }

   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         /* tcp framework does not support this state */
         return CL_RETVAL_OK;
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief The port a service connection listens on
 * @param port receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::get_service_port(int *port) const {
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         if (port == nullptr) {
            return CL_RETVAL_PARAMS;
         }
         if (tcp == nullptr) {
            return CL_RETVAL_UNKNOWN;
         }
         *port = tcp->service_port();
         return CL_RETVAL_OK;
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief The remote port a client connected from
 *
 * What makes reserved port security checkable: a port below 1024 means the
 * peer was privileged when it connected.
 *
 * @param port receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::get_client_socket_in_port(int *port) const {
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         if (port == nullptr) {
            return CL_RETVAL_PARAMS;
         }
         if (tcp == nullptr) {
            return CL_RETVAL_UNKNOWN;
         }
         *port = tcp->client_in_port();
         return CL_RETVAL_OK;
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief The socket behind the connection
 * @param fd receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::get_fd(int *fd) const {
   int ret_val = CL_RETVAL_PARAMS;
   if (fd == nullptr) {
      return ret_val;
   }
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         if (tcp != nullptr) {
            *fd = tcp->fd();
            ret_val = CL_RETVAL_OK;
         } else {
            DPRINTF_LAYER(COMMT_LAYER, "cannot get private connection data object!");
            ret_val = CL_RETVAL_UNKNOWN;
         }
         break;
      }
      case CL_CT_UNDEFINED: {
         ret_val = CL_RETVAL_NO_FRAMEWORK_INIT;
         break;
      }
   }

   if (ret_val == CL_RETVAL_OK && (*fd < 0)) {
      DPRINTF_LAYER(COMMD_LAYER, "got no valid port: %d", *fd);
      ret_val = CL_RETVAL_NO_PORT_ERROR;
   }
   if (ret_val != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "Cannot get fd for connection: %s", cl_get_error_text(ret_val));
   }
   return ret_val;
}

/**
 * @brief Return the IP address of the connection as string.
 *
 * Returns a string containing the formatted IP (v4) address
 * for a given client connection.
 * The function retrieves the IP address via getpeername() from the
 * connection's file handle and formats it as string via inet_ntop().
 * If the file handle is not valid, "not connected" is returned.
 *
 * @return the formatted IP address, e.g. "192.168.1.42", or "not connected"
 */
std::string
ocs::comm::Connection::get_ip() const {
   int fd = -1;
   if (get_fd(&fd) == CL_RETVAL_OK) {
      struct sockaddr_in peer_addr;
      socklen_t len = sizeof(peer_addr);
      if (getpeername(fd, (struct sockaddr *)&peer_addr, &len) == 0) {
         char ip_buf[INET_ADDRSTRLEN];
         inet_ntop(AF_INET, &peer_addr.sin_addr, ip_buf, sizeof(ip_buf));
         return ip_buf;
      }
   }

   return "not connected";
}

/** @brief The port the connection connects to
 * @param port receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::get_connect_port(int *port) const {
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         if (port == nullptr) {
            return CL_RETVAL_PARAMS;
         }
         if (tcp == nullptr) {
            return CL_RETVAL_UNKNOWN;
         }
         *port = tcp->connect_port();
         return CL_RETVAL_OK;
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief Set the port the connection connects to
 * @param port the port
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Connection::set_connect_port(int port) {
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         if (tcp == nullptr) {
            return CL_RETVAL_UNKNOWN;
         }
         tcp->set_connect_port(port);
         return CL_RETVAL_OK;
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNKNOWN;
}
