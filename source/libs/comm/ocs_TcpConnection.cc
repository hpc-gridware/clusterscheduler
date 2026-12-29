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
 * @brief The per connection state of the TCP transport: creation, release and accessors (CS-3748)
 */

#include <string>

#include <sys/socket.h>
#include <unistd.h>

#include "comm/cl_communication.h"
#include "comm/ocs_TcpConnection.h"

#include "uti/ocs_or_null.h"
#include "uti/sge_rmon_macros.h"

namespace ocs::comm {

   TcpConnection::~TcpConnection() {
#if defined(OCS_WITH_OPENSSL)
      // Free the SSL object BEFORE closing the socket fd.
      // The destructor calls SSL_shutdown which writes a TLS close_notify to the socket. With TLS 1.3
      // that write produces an Application Data record (type=0x17). If we close(sockfd) first, the OS
      // can immediately reuse that fd number (e.g. for the log file in another thread), and then the
      // destructor's SSL_shutdown mistakenly writes the close_notify into that unrelated file (CS-1858).
      // A member would only be destroyed after this body has closed the socket, so it is released here.
      ssl_connection.reset();
#endif

      // Now close the TCP socket (after SSL_shutdown has completed and ssl_connection is freed).
      if (sockfd >= 0) {
         DPRINTF_LAYER(COMMT_LAYER, "closing connection");
         shutdown(sockfd, 2);
         ::close(sockfd);
      }
   }

   int
   TcpConnection::setup([[maybe_unused]] cl_com_handle_t *handle,
                        cl_com_connection_t **connection,
                        int server_port,
                        int connect_port,
                        cl_xml_connection_type_t data_flow_type,
                        cl_xml_connection_autoclose_t auto_close_mode,
                        cl_framework_t framework_type,
                        cl_xml_data_format_t data_format_type,
                        cl_tcp_connect_t tcp_connect_mode,
                        [[maybe_unused]] bool we_are_server) {
      int ret_val;
      if (connection == nullptr || *connection != nullptr) {
         return CL_RETVAL_PARAMS;
      }

      if (data_flow_type != CL_CM_CT_STREAM && data_flow_type != CL_CM_CT_MESSAGE) {
         return CL_RETVAL_PARAMS;
      }

      /* create new connection */
      if ((ret_val = cl_com_create_connection(connection)) != CL_RETVAL_OK) {
         return ret_val;
      }

      /* check for correct framework specification */
      switch (framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS:
            break;
         case CL_CT_UNDEFINED: {
            DPRINTF_LAYER(COMMT_LAYER, "unexpected framework: %s", cl_com_get_framework_type(*connection));
            cl_com_close_connection(connection);
            return CL_RETVAL_WRONG_FRAMEWORK;
         }
      }

      // the transport, released with the connection or by close(); out of memory terminates (CS-3105)
      (*connection)->tcp.reset(new TcpConnection);
      TcpConnection *tcp = (*connection)->tcp.get();

      /* set modes */
      (*connection)->auto_close_type = auto_close_mode;
      (*connection)->data_flow_type = data_flow_type;
      (*connection)->connection_type = CL_COM_SEND_RECEIVE;
      (*connection)->framework_type = framework_type;
      (*connection)->data_format_type = data_format_type;
      (*connection)->tcp_connect_mode = tcp_connect_mode;

      /* setup the transport */
      tcp->server_port = server_port;
      tcp->connect_port = connect_port;

#if defined(OCS_WITH_OPENSSL)
      ocs::uti::OpenSSL::OpenSSLContext *ssl_context = nullptr;
      if (framework_type == CL_CT_SSL_TLS && handle != nullptr) {
         if (we_are_server) {
            ssl_context = handle->ssl_server_context.get();
         } else {
            ssl_context = handle->ssl_client_context.get();
         }
      }
      if (ssl_context != nullptr) {
         std::string error;
         DPRINTF_LAYER(COMMT_LAYER, "creating SSL connection with certificate: %s",
                       ocs::uti::or_null(ssl_context->get_cert_file()));
         tcp->ssl_connection.reset(ocs::uti::OpenSSL::OpenSSLConnection::create(ssl_context, error));
         if (tcp->ssl_connection == nullptr) {
            DPRINTF_LAYER(COMMT_LAYER, "error creating SSL connection: %s", error.c_str());
            cl_com_close_connection(connection);
            return CL_RETVAL_MALLOC;
         }
      }
#endif

      return CL_RETVAL_OK;
   }

   int
   TcpConnection::close(cl_com_connection_t &connection) {
      if (connection.tcp == nullptr) {
         return CL_RETVAL_NO_FRAMEWORK_INIT;
      }

      // the destructor frees the TLS layer before it closes the socket (CS-1858)
      connection.tcp.reset();
      return CL_RETVAL_OK;
   }

   int
   TcpConnection::fd() const {
      if (sockfd < 0) {
         DPRINTF_LAYER(COMMT_LAYER, "return pre_sockfd: %d", pre_sockfd);
         return pre_sockfd;
      }
      DPRINTF_LAYER(COMMT_LAYER, "return final sockfd: %d", sockfd);
      return sockfd;
   }

   void
   ForwardDeleter::operator()(TcpConnection *connection) const {
      delete connection;
   }

} // namespace ocs::comm
