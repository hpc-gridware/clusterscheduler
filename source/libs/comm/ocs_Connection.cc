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
 * @brief Lifecycle, open, listen/accept, transport dispatch, port accessors, name getters and debug client line of
 *        ocs::comm::Connection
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
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_string_format.h"

#include "comm/lists/ocs_Errors.h"
#include "uti/ocs_hex.h"
#include "comm/cl_commlib.h"
#include "comm/ocs_CommLimits.h"
#include "comm/ocs_Message.h"
#include "comm/ocs_Endpoint.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_MessageList.h"
#include "comm/ocs_TcpConnection.h"
#include "comm/ocs_XmlTypes.h"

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

   DPRINTF_LAYER(COMMD_LAYER, "framework_type: %s", framework_type_name());
   DPRINTF_LAYER(COMMD_LAYER, "connection_type: %s", connection_type_name());
   DPRINTF_LAYER(COMMD_LAYER, "service_handler_flag: %s", service_handler_flag_name());
   DPRINTF_LAYER(COMMD_LAYER, "data_write_flag: %s", data_write_flag_name());
   DPRINTF_LAYER(COMMD_LAYER, "data_read_flag: %s", data_read_flag_name());
   DPRINTF_LAYER(COMMD_LAYER, "connection_state: %s", state_name());
   DPRINTF_LAYER(COMMD_LAYER, "data_flow_type: %s", data_flow_type_name());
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
      DPRINTF_LAYER(COMMD_LAYER, "Cannot get fd for connection: %s", ocs::comm::error_text(ret_val));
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

/**
 * @brief Open the connection to a service handler, one step at a time
 *
 * The connection must have been set up with ocs::comm::TcpConnection::setup(), for #CL_CT_TCP and #CL_CT_SSL_TLS
 * alike. The first call, in #CL_DISCONNECTED, takes copies of the endpoints and moves the connection to
 * #CL_OPENING; that and every following call try the connect, until the connection reaches #CL_CONNECTING.
 *
 * @param timeout timeout for connection establishment
 * @param remote_endpoint the service to connect to - host, component name and id; only read in #CL_DISCONNECTED
 * @param local_endpoint who we announce ourselves as; only read in #CL_DISCONNECTED
 * @return #CL_RETVAL_OK when connected, #CL_RETVAL_UNCOMPLETE_WRITE while the connect is in progress or the
 *         connection count of the handle is reached, else a `CL_RETVAL_*` code
 *
 * @see ocs::comm::Connection::destroy(), ocs::comm::TcpConnection::setup()
 */
int
ocs::comm::Connection::open(int timeout, cl_com_endpoint_t *remote_endpoint, cl_com_endpoint_t *local_endpoint) {
   int retval = CL_RETVAL_UNKNOWN;

   if (connection_state != CL_DISCONNECTED &&
       connection_state != CL_OPENING) {
      DPRINTF_LAYER(COMMD_LAYER, "unexpected connection state");
      return CL_RETVAL_CONNECTION_STATE_ERROR;
   }

#if CL_DO_COMMUNICATION_DEBUG
   DPRINTF_LAYER(COMMD_LAYER, "connection state: %s", state_name());
   DPRINTF_LAYER(COMMD_LAYER, "connection sub state: %s", sub_state_name());
#endif

   /* starting this function the first time */
   if (connection_state == CL_DISCONNECTED) {
      if (remote_endpoint == nullptr ||
          local_endpoint == nullptr) {
         DPRINTF_LAYER(COMMD_LAYER, "endpoint pointer parameter not initialized");
         return CL_RETVAL_PARAMS;
      }

      /* check endpoint structure pointer to be free */
      if (local != nullptr ||
          remote != nullptr) {
         DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_PARAMS));
         return CL_RETVAL_PARAMS;
      }

      /* copy the endpoint structures */
      remote.reset(cl_com_dup_endpoint(remote_endpoint));
      local.reset(cl_com_dup_endpoint(local_endpoint));

      /* check comp ids */
      if (remote->comp_id == 0) {
         remote.reset();
         local.reset();
         DPRINTF_LAYER(COMMD_LAYER, "remote endpoint id can not be 0");
         return CL_RETVAL_PARAMS;
      }

      /* init connection */
      data_write_flag = CL_COM_DATA_NOT_READY;
      data_read_flag = CL_COM_DATA_NOT_READY;
      service_handler_flag = CL_COM_CONNECTION;

      connection_state = CL_OPENING;
      connection_sub_state = CL_COM_OPEN_INIT;
      was_opened = true;
   }

   /* try to connect (open connection) */
   if (connection_state == CL_OPENING) {
      int connect_port = 0;
      int tcp_port = 0;
      cl_xml_connection_autoclose_t autoclose = CL_CM_AC_UNDEFINED;

      /* set connection autoclose mode
         set connection connect port   */
      if ((retval = get_connect_port(&connect_port)) != CL_RETVAL_OK) {
         return retval;
      }

      if (connect_port <= 0) {
         /* The connection has no port set, try to find out correct port */
         if (cl_com_get_known_endpoint_port(remote.get(), &tcp_port) == CL_RETVAL_OK) {
            if ((retval = set_connect_port(tcp_port)) != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "could not set connect port");
               return retval;
            }
            DPRINTF_LAYER(COMMD_LAYER, "using port: %d", (int) tcp_port);
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "endpoint port not found");
         }


         if (cl_com_get_known_endpoint_autoclose_mode(remote.get(), &autoclose) == CL_RETVAL_OK) {
            if (autoclose == CL_CM_AC_ENABLED) {
               auto_close_type = autoclose;
            }
            switch (auto_close_type) {
               case CL_CM_AC_ENABLED:
                  DPRINTF_LAYER(COMMD_LAYER, "autoclose is enabled");
                  break;
               case CL_CM_AC_DISABLED:
                  DPRINTF_LAYER(COMMD_LAYER, "autoclose is disabled");
                  break;
               default:
                  DPRINTF_LAYER(COMMD_LAYER, "unexpected autoclose value");
            }
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "endpoint autoclose mode not found");
         }
      }

      /* check if connection count is reached */
      if (handler != nullptr) {
         if (handler->max_connection_count_reached) {
            DPRINTF_LAYER(COMMD_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_MAX_CON_COUNT_REACHED));
            return CL_RETVAL_UNCOMPLETE_WRITE;  /* wait till connection count is ok */
         }
      }

      switch (framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            connection_type = CL_COM_SEND_RECEIVE;

            if (tcp == nullptr) {
               // no transport to connect with: missing endpoints are reported first, as before open() became a
               // member of the transport
               if (remote == nullptr || local == nullptr) {
                  retval = CL_RETVAL_PARAMS;
               } else {
                  retval = CL_RETVAL_NO_FRAMEWORK_INIT;
               }
            } else {
               retval = tcp->open(*this, timeout);
            }
            if (retval == CL_RETVAL_OK) {
               /* OK set follow state */
               connection_state = CL_CONNECTING;
               connection_sub_state = CL_COM_SEND_INIT;
               data_write_flag = CL_COM_DATA_READY;
            } else if (retval != CL_RETVAL_UNCOMPLETE_WRITE) {
               DPRINTF_LAYER(COMMD_LAYER, "connect error");
               connection_type = CL_COM_UNDEFINED;
            }
            return retval;
         }
         case CL_CT_UNDEFINED: {
            DPRINTF_LAYER(COMMD_LAYER, "undefined framework type");
            retval = CL_RETVAL_UNDEFINED_FRAMEWORK;
            break;
         }
      }
   }
   return retval;
}

/**
 * @brief Make this connection the service handler: listen as @p local_endpoint
 *
 * All service specific setup is done here; a wrapper for ocs::comm::TcpConnection::listen() of the selected
 * framework. Afterwards accept() takes the connection requests, stop_listen() shuts the service down. With
 * #CL_COMMLIB_DELAYED_LISTEN the socket is only prepared.
 *
 * @param local_endpoint the endpoint to listen as
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if the connection already has an endpoint, else a
 *         `CL_RETVAL_*` code; on an error the connection is left as it was
 *
 * @see stop_listen(), accept()
 */
int
ocs::comm::Connection::listen(cl_com_endpoint_t *local_endpoint) {
   if (local != nullptr ||
       remote != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "no free connection");
      return CL_RETVAL_PARAMS;
   }
   /* create local endpoint */
   local.reset(cl_com_dup_endpoint(local_endpoint));
   if (local == nullptr) {
      return CL_RETVAL_MALLOC;
   }
   /* set service handler flag */
   service_handler_flag = CL_COM_SERVICE_HANDLER;

   int retval = CL_RETVAL_UNKNOWN;
   const bool only_prepare_service = cl_commlib_get_global_param(CL_COMMLIB_DELAYED_LISTEN);
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         if (tcp == nullptr) {
            // no transport to listen with, reported as before listen() became a member of the transport
            DPRINTF_LAYER(COMMT_LAYER, "setting up TCP request handler ...");
            DPRINTF_LAYER(COMMT_LAYER, "framework not initalized");
            retval = CL_RETVAL_NO_FRAMEWORK_INIT;
         } else {
            retval = tcp->listen(*this, only_prepare_service);
         }
         break;
      }
      case CL_CT_UNDEFINED: {
         retval = CL_RETVAL_UNDEFINED_FRAMEWORK;
         break;
      }
   }
   if (retval != CL_RETVAL_OK) {
      /* free endpoint */
      local.reset();
      /* reset service handler flag */
      service_handler_flag = CL_COM_SERVICE_UNDEFINED;
   }
   return retval;
}

/**
 * @brief Take a new incoming connection from the service handler
 *
 * A wrapper for ocs::comm::TcpConnection::accept() of the selected framework. When connection requests are
 * queueing, a new connection is created and @p new_connection set to it; its state is #CL_ACCEPTING for TLS
 * (the TLS handshake comes first) or #CL_CONNECTING, and it gets a copy of the local endpoint of the service.
 * The new connection must be handled (and destroyed) by the caller.
 *
 * @param new_connection must point to nullptr; receives the new connection, stays nullptr when none is queueing
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_NOT_SERVICE_HANDLER if this is not the service handler, else a
 *         `CL_RETVAL_*` code
 *
 * @see stop_listen(), listen()
 */
int
ocs::comm::Connection::accept(Connection **new_connection) {
   int retval = CL_RETVAL_OK;

   if (service_handler_flag != CL_COM_SERVICE_HANDLER) {
      DPRINTF_LAYER(COMMD_LAYER, "connection service handler flag not set");
      return CL_RETVAL_NOT_SERVICE_HANDLER;
   }
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         retval = ocs::comm::TcpConnection::accept(*this, new_connection);
         break;
      }
      case CL_CT_UNDEFINED: {
         retval = CL_RETVAL_UNDEFINED_FRAMEWORK;
         break;
      }
   }
   data_read_flag = CL_COM_DATA_NOT_READY;
   if (*new_connection != nullptr && retval == CL_RETVAL_OK) {
      /* setup new ocs::comm::Connection */
      switch (framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS: {
            if ((*new_connection)->tcp != nullptr && (*new_connection)->tcp->uses_tls()) {
               // the TLS handshake comes first, see ocs::comm::TcpConnection::complete_accept()
               (*new_connection)->connection_state = CL_ACCEPTING;
               (*new_connection)->connection_sub_state = CL_COM_ACCEPT_INIT;
            } else {
               (*new_connection)->connection_state = CL_CONNECTING;
               (*new_connection)->connection_sub_state = CL_COM_READ_INIT;
            }
            break;
         }
         case CL_CT_UNDEFINED: {
            break;
         }
      }
      (*new_connection)->service_handler_flag = CL_COM_CONNECTION;
      (*new_connection)->was_accepted = true;
      (*new_connection)->local.reset(cl_com_dup_endpoint(local.get()));

      if ((*new_connection)->local == nullptr) {
         ocs::comm::Connection::destroy(new_connection);
         retval = CL_RETVAL_MALLOC;
      }
   }

   return retval;
}

/**
 * @brief Shut the service down
 *
 * A wrapper for ocs::comm::TcpConnection::stop_listen().
 *
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_NOT_SERVICE_HANDLER if this is not the service handler, else a
 *         `CL_RETVAL_*` code
 *
 * @see accept(), listen()
 */
int
ocs::comm::Connection::stop_listen() {
   if (service_handler_flag != CL_COM_SERVICE_HANDLER) {
      return CL_RETVAL_NOT_SERVICE_HANDLER;
   }
   switch (framework_type) {
      case CL_CT_TCP:
      case CL_CT_SSL_TLS: {
         return ocs::comm::TcpConnection::stop_listen(*this);
      }
      case CL_CT_UNDEFINED: {
         break;
      }
   }
   return CL_RETVAL_UNDEFINED_FRAMEWORK;
}

/** @brief Name of this connection's transport
 * @return a static string
 */
const char *
ocs::comm::Connection::framework_type_name() const {
   switch (framework_type) {
      case CL_CT_TCP:
         return "CL_CT_TCP";
      case CL_CT_SSL_TLS:
         return "CL_CT_SSL_TLS";
      case CL_CT_UNDEFINED:
         return "CL_CT_UNDEFINED";
   }
   return "unexpected framework type";
}

/** @brief Name of this connection's direction
 * @return a static string
 */
const char *
ocs::comm::Connection::connection_type_name() const {
   switch (connection_type) {
      case CL_COM_RECEIVE: {
         return "CL_COM_RECEIVE";
      }
      case CL_COM_SEND: {
         return "CL_COM_SEND";
      }
      case CL_COM_SEND_RECEIVE: {
         return "CL_COM_SEND_RECEIVE";
      }
      case CL_COM_UNDEFINED: {
         return "CL_COM_UNDEFINED";
      }
   }
   DPRINTF_LAYER(COMMD_LAYER, "undefined connection type");
   return "unknown";
}

/** @brief Whether this connection is the listening socket, as a name
 * @return a static string
 */
const char *
ocs::comm::Connection::service_handler_flag_name() const {
   switch (service_handler_flag) {
      case CL_COM_SERVICE_HANDLER: {
         return "CL_COM_SERVICE_HANDLER";
      }
      case CL_COM_CONNECTION: {
         return "CL_COM_CONNECTION";
      }
      case CL_COM_SERVICE_UNDEFINED: {
         return "CL_COM_SERVICE_UNDEFINED";
      }
      default: {
         DPRINTF_LAYER(COMMD_LAYER, "undefined service handler flag type");
         return "unknown";
      }
   }
}

/** @brief Whether this connection has data to write, as a name
 * @return a static string
 */
const char *
ocs::comm::Connection::data_write_flag_name() const {
   switch (data_write_flag) {
      case CL_COM_DATA_READY: {
         return "CL_COM_DATA_READY";
      }
      case CL_COM_DATA_NOT_READY: {
         return "CL_COM_DATA_NOT_READY";
      }
      default: {
         DPRINTF_LAYER(COMMD_LAYER, "undefined data write flag type");
         return "unknown";
      }
   }
}

/** @brief Whether this connection has data to read, as a name
 * @return a static string
 */
const char *
ocs::comm::Connection::data_read_flag_name() const {
   switch (data_read_flag) {
      case CL_COM_DATA_READY: {
         return "CL_COM_DATA_READY";
      }
      case CL_COM_DATA_NOT_READY: {
         return "CL_COM_DATA_NOT_READY";
      }
      default: {
         DPRINTF_LAYER(COMMD_LAYER, "undefined data read flag type");
         return "unknown";
      }
   }
}

/** @brief Name of this connection's state
 * @return a static string
 */
const char *
ocs::comm::Connection::state_name() const {
   switch (connection_state) {
      case CL_DISCONNECTED: {
         return "CL_DISCONNECTED";
      }
      case CL_CLOSING: {
         return "CL_CLOSING";
      }
      case CL_OPENING: {
         return "CL_OPENING";
      }
      case CL_ACCEPTING: {
         return "CL_ACCEPTING";
      }
      case CL_CONNECTED: {
         return "CL_CONNECTED";
      }
      case CL_CONNECTING: {
         return "CL_CONNECTING";
      }
   }
   DPRINTF_LAYER(COMMD_LAYER, "undefined marked to close flag type");
   return "unknown";
}

/** @brief Name of this connection's sub state
 * @return a static string
 */
const char *
ocs::comm::Connection::sub_state_name() const {
   switch (connection_state) {
      case CL_DISCONNECTED: {
         switch (connection_sub_state) {
            case CL_COM_SUB_STATE_UNDEFINED:
               return "CL_COM_SUB_STATE_UNDEFINED";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }
      }
      case CL_CLOSING: {
         switch (connection_sub_state) {
            case CL_COM_DO_SHUTDOWN:
               return "CL_COM_DO_SHUTDOWN";
            case CL_COM_SHUTDOWN_DONE:
               return "CL_COM_SHUTDOWN_DONE";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }
      }
      case CL_OPENING: {
         switch (connection_sub_state) {
            case CL_COM_OPEN_INIT:
               return "CL_COM_OPEN_INIT";
            case CL_COM_OPEN_CONNECT:
               return "CL_COM_OPEN_CONNECT";
            case CL_COM_OPEN_CONNECTED:
               return "CL_COM_OPEN_CONNECTED";
            case CL_COM_OPEN_CONNECT_IN_PROGRESS:
               return "CL_COM_OPEN_CONNECT_IN_PROGRESS";
            case CL_COM_OPEN_SSL_CONNECT_INIT:
               return "CL_COM_OPEN_SSL_CONNECT_INIT";
            case CL_COM_OPEN_SSL_CONNECT:
               return "CL_COM_OPEN_SSL_CONNECT";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }
      }
      case CL_CONNECTED: {
         switch (connection_sub_state) {
            case CL_COM_WORK:
               return "CL_COM_WORK";
            case CL_COM_RECEIVED_CCM:
               return "CL_COM_RECEIVED_CCM";
            case CL_COM_SENDING_CCM:
               return "CL_COM_SENDING_CCM";
            case CL_COM_WAIT_FOR_CCRM:
               return "CL_COM_WAIT_FOR_CCRM";
            case CL_COM_SENDING_CCRM:
               return "CL_COM_SENDING_CCRM";
            case CL_COM_DONE:
               return "CL_COM_DONE";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }

      }
      case CL_CONNECTING: {
         switch (connection_sub_state) {
            case CL_COM_READ_INIT:
               return "CL_COM_READ_INIT";
            case CL_COM_READ_GMSH:
               return "CL_COM_READ_GMSH";
            case CL_COM_READ_CM:
               return "CL_COM_READ_CM";
            case CL_COM_READ_INIT_CRM:
               return "CL_COM_READ_INIT_CRM";
            case CL_COM_READ_SEND_CRM:
               return "CL_COM_READ_SEND_CRM";
            case CL_COM_SEND_INIT:
               return "CL_COM_SEND_INIT";
            case CL_COM_SEND_CM:
               return "CL_COM_SEND_CM";
            case CL_COM_SEND_READ_GMSH:
               return "CL_COM_SEND_READ_GMSH";
            case CL_COM_SEND_READ_CRM:
               return "CL_COM_SEND_READ_CRM";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }
      }
      case CL_ACCEPTING: {
         switch (connection_sub_state) {
            case CL_COM_ACCEPT_INIT:
               return "CL_COM_ACCEPT_INIT";
            case CL_COM_ACCEPT:
               return "CL_COM_ACCEPT";
            default:
               return "UNEXPECTED CONNECTION SUB STATE";
         }
      }
   }
   DPRINTF_LAYER(COMMD_LAYER, "undefined marked to close flag type");
   return "UNEXPECTED CONNECTION SUB STATE";
}

/** @brief Whether this connection is stream or message oriented, as a name
 * @return a static string
 */
const char *
ocs::comm::Connection::data_flow_type_name() const {
   switch (data_flow_type) {
      case CL_CM_CT_STREAM: {
         return "CL_COM_STREAM";
      }
      case CL_CM_CT_MESSAGE: {
         return "CL_COM_MESSAGE";
      }
      default: {
         DPRINTF_LAYER(COMMD_LAYER, "undefined data flow flag type");
         return "unknown";
      }
   }
}

/** @def CL_DEBUG_MESSAGE_FORMAT_STRING
 * @brief Line format of a message in the debug client stream
 *
 * Sixteen tab separated fields. `qping -dump` parses this, so the field order
 * is part of that tool's interface and cannot be rearranged freely.
 *
 * @note Defined inside a function body, so the block has to sit at file scope
 *       - doxygen lists it as a file macro and takes no comment beside it.
 */

/** @brief Queue one line about this connection for the attached debug clients
 * @param message the text, may be nullptr when `ms` carries it
 * @param ms the message being reported, may be nullptr
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if @p ms is nullptr, else a `CL_RETVAL_*` code
 * @note The caller holds the connection list lock.
 */
int
ocs::comm::Connection::add_debug_message(const char *message, cl_com_message_t *ms) const {
#define CL_DEBUG_MESSAGE_FORMAT_STRING "%lu\t%.6f\t%s\t%s\t%s\t%s\t%s\t%s\t%lu\t%lu\t%lu\t%s\t%s\t%s\t%s\t%lu\n"

   cl_com_handle_t *handle = nullptr;
   int ret_val = CL_RETVAL_OK;
   struct timeval now;
   std::string xml_msg_buffer;
   cl_com_debug_message_tag_t debug_message_tag = CL_DMT_MESSAGE;

   std::string sender;
   std::string receiver;
   std::string message_time;
   std::string commlib_time;
   std::string message_tag_number;

   const char *message_tag = nullptr;
   const char *xml_data = "n.a.";
   const char *snd_host = "?";
   const char *snd_comp = "?";
   unsigned long snd_id = 0;
   const char *rcv_host = "?";
   const char *rcv_comp = "?";
   unsigned long rcv_id = 0;
   bool outgoing = false;
   const char *direction = "<-";
   unsigned long nr_of_connections = 0;

   double time_now = 0.0;
   double msg_time = 0.0;
   double com_time = 0.0;
   const char *info = nullptr;

   if (ms == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   handle = handler;
   if (handle == nullptr) {
      return CL_RETVAL_HANDLE_NOT_FOUND;
   }

   /* don't add default case for this switch! */
   switch (handle->debug_client_setup->dc_mode) {
      case CL_DEBUG_CLIENT_OFF:
      case CL_DEBUG_CLIENT_APP:
         return CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED;
      case CL_DEBUG_CLIENT_MSG:
      case CL_DEBUG_CLIENT_ALL:
         break;
   }

   if (handle->connection_list != nullptr) {
      nr_of_connections = handle->connection_list->size();
   }

   if (message == nullptr) {
      info = "n.a.";
   } else {
      info = (char *) message;
   }

   gettimeofday(&now, nullptr);
   time_now = now.tv_sec + (now.tv_usec / 1000000.0);
   if (ms->message_send_time.tv_sec != 0) {
      outgoing = true;
      /* set message_time to message creation time */
      msg_time = ms->message_insert_time.tv_sec + (ms->message_insert_time.tv_usec / 1000000.0);
      ocs::uti::sprintf_assign(message_time, "%.6f", msg_time);

      /* set commlib_time to commlib linger time */
      msg_time = ms->message_send_time.tv_sec + (ms->message_send_time.tv_usec / 1000000.0);
      com_time = msg_time - (ms->message_insert_time.tv_sec + (ms->message_insert_time.tv_usec / 1000000.0));
      ocs::uti::sprintf_assign(commlib_time, "%.6f", com_time);

   } else {
      msg_time = ms->message_receive_time.tv_sec + (ms->message_receive_time.tv_usec / 1000000.0);
      ocs::uti::sprintf_assign(message_time, "%.6f", msg_time);

      if (ms->message_remove_time.tv_sec != 0) {
         com_time = (ms->message_remove_time.tv_sec + (ms->message_remove_time.tv_usec / 1000000.0)) - msg_time;
         ocs::uti::sprintf_assign(commlib_time, "%.6f", com_time);
      } else {
         commlib_time = "-.-";
      }
   }
   if (outgoing) {
      direction = "->";
   }
   if (local != nullptr) {
      snd_host = local->comp_host.c_str();
      snd_comp = local->comp_name.c_str();
      snd_id = local->comp_id;
   }
   if (remote != nullptr) {
      rcv_host = remote->comp_host.c_str();
      rcv_comp = remote->comp_name.c_str();
      rcv_id = remote->comp_id;
   }


   ocs::uti::sprintf_assign(sender, "%s/%s/%lu", snd_host, snd_comp, snd_id);
   ocs::uti::sprintf_assign(receiver, "%s/%s/%lu", rcv_host, rcv_comp, rcv_id);


   if (tag_name_func != nullptr && ms->message_tag != 0) {
      message_tag = tag_name_func(ms->message_tag);
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "no message tag function set");
   }

   if (handle->debug_client_setup->dc_dump_flag) {
      switch (ms->message_df) {
         case CL_MIH_DF_UNDEFINED:
            break;

         case CL_MIH_DF_BIN: {
            // a payload without a buffer keeps "n.a."
            const auto *bytes = reinterpret_cast<const unsigned char *>(ms->payload.data());
            if (bytes != nullptr) {
               xml_msg_buffer = ocs::uti::to_hex(bytes, ms->payload.size());
               xml_data = xml_msg_buffer.c_str();
            }
         }
            break;
         default: {
            // the text ends at the first NUL byte of the payload, as it is printed with %s
            if (!ms->payload.empty()) {
               xml_msg_buffer.assign(ms->payload.data(), ms->payload.size());
            }
            xml_data = xml_msg_buffer.c_str();
         }
      }
   }

   if (message_tag == nullptr) {
      ocs::uti::sprintf_assign(message_tag_number, "%lu", ms->message_tag);
      message_tag = message_tag_number.c_str();
   }

   // the line is as long as its fields, nothing is cut
   std::string dm_line;
   ocs::uti::sprintf_assign(dm_line, CL_DEBUG_MESSAGE_FORMAT_STRING,
                            (unsigned long) debug_message_tag,
                            time_now,
                            sender.c_str(),
                            direction,
                            receiver.c_str(),
                            ocs::comm::mih_data_format_name(ms->message_df),
                            ocs::comm::ack_type_name(ms->message_mat),
                            message_tag,
                            ms->message_id,
                            ms->message_response_id,
                            ms->message_length,
                            message_time.c_str(),
                            xml_data,
                            info,
                            commlib_time.c_str(),
                            nr_of_connections);

   handle->debug_client_setup->dc_debug_list.append(dm_line);

   return ret_val;
}
