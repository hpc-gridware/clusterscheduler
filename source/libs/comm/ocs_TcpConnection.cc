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
 * @brief The per connection state of the TCP transport: creation, release, accessors and I/O (CS-3748)
 */

#include <cerrno>
#include <cstring>
#include <string>

#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/ocs_MessageHeader.h"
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

   bool
   TcpConnection::uses_tls() const {
#if defined(OCS_WITH_OPENSSL)
      return ssl_connection != nullptr;
#else
      return false;
#endif
   }

#if defined(OCS_WITH_OPENSSL)
   bool
   TcpConnection::write_repeat_required() const {
      bool ret = false;

      // check if a SSL_write call needs to be repeated due to SSL_ERROR_WANT_READ or SSL_ERROR_WANT_WRITE
      if (ssl_connection != nullptr && ssl_connection->repeat_write_required()) {
         ret = true;
      }

      return ret;
   }
#endif

   int
   TcpConnection::write(cl_com_connection_t &connection, cl_byte_t *message, ssize_t size,
                        unsigned long *only_one_write) {
      ssize_t data_written = 0;
      int my_errno;

      if (message == nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "no message to write");
         return CL_RETVAL_PARAMS;
      }

      if (only_one_write == nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "only_one_write is nullptr");
         return CL_RETVAL_PARAMS;
      }

      if (size == 0) {
         DPRINTF_LAYER(COMMT_LAYER, "data size is zero");
         return CL_RETVAL_PARAMS;
      }

      if (sockfd < 0) {
         DPRINTF_LAYER(COMMT_LAYER, "no file descriptor");
         return CL_RETVAL_PARAMS;
      }

      if (size > static_cast<ssize_t>(MAX_MESSAGE_LENGTH)) {
         DPRINTF_LAYER(COMMT_LAYER, "data to write is > max message length = %lu", MAX_MESSAGE_LENGTH);
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MAX_READ_SIZE, nullptr);
         return CL_RETVAL_MAX_READ_SIZE;
      }

      // We use either the SSL_write() call from OpenSSL,
      // or we do a write() directly on the socket.
#if defined(OCS_WITH_OPENSSL)
      if (ssl_connection != nullptr) {
         std::string error;
         data_written = ssl_connection->write((char *)message, size, error);
         if (data_written < 0) {
            DPRINTF_LAYER(COMMT_LAYER, "ssl write error: %s", error.c_str());
            return CL_RETVAL_SEND_ERROR;
         }
      } else
#endif
      {
         errno = 0;
         data_written = ::write(sockfd, message, size);
         my_errno = errno;
         if (data_written < 0) {
            if (my_errno != EWOULDBLOCK && my_errno != EAGAIN && my_errno != EINTR) {
               if (my_errno == EPIPE) {
                  DPRINTF_LAYER(COMMT_LAYER, "pipe error errno: %d", my_errno);
                  return CL_RETVAL_PIPE_ERROR;
               }
               DPRINTF_LAYER(COMMT_LAYER, "send error errno: %d", my_errno);
               return CL_RETVAL_SEND_ERROR;
            } else {
               DPRINTF_LAYER(COMMT_LAYER, "send error errno: %d", my_errno);
               data_written = 0;
            }
         }
      }

      *only_one_write = data_written;
      if (data_written != size) {
         struct timeval now;

         gettimeofday(&now, nullptr);
         if (now.tv_sec >= connection.write_buffer_timeout_time) {
            DPRINTF_LAYER(COMMT_LAYER, "send timeout error");
            return CL_RETVAL_SEND_TIMEOUT;
         }
         return CL_RETVAL_UNCOMPLETE_WRITE;
      }
      return CL_RETVAL_OK;
   }

   int
   TcpConnection::read(cl_com_connection_t &connection, cl_byte_t *message, ssize_t size,
                       unsigned long *only_one_read) {
      ssize_t data_read = 0;
      int my_errno;

      if (message == nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "no message buffer");
         return CL_RETVAL_PARAMS;
      }

      if (only_one_read == nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "only_one_read is nullptr");
         return CL_RETVAL_PARAMS;
      }

      if (sockfd < 0) {
         DPRINTF_LAYER(COMMT_LAYER, "no file descriptor");
         return CL_RETVAL_PARAMS;
      }

      if (size == 0) {
         DPRINTF_LAYER(COMMT_LAYER, "no data size");
         return CL_RETVAL_PARAMS;
      }

      if (size > static_cast<ssize_t>(MAX_MESSAGE_LENGTH)) {
         DPRINTF_LAYER(COMMT_LAYER, "data to read is > max message length = %lu", MAX_MESSAGE_LENGTH);
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MAX_READ_SIZE, nullptr);
         return CL_RETVAL_MAX_READ_SIZE;
      }

#if defined(OCS_WITH_OPENSSL)
      if (ssl_connection != nullptr) {
         std::string error;
         data_read = ssl_connection->read((char *)message, size, error);
         if (data_read < 0) {
            DPRINTF_LAYER(COMMT_LAYER, "ssl read error: %s", error.c_str());
            return CL_RETVAL_READ_ERROR;
         }
         // Data read > 0 means OK: We read some data.
         // Data read == 0 is also OK: It means that the socked became ready for read to handle
         // SSL protocol data. There was no application data.
      } else
#endif
      {
         errno = 0;
         data_read = ::read(sockfd, message, size);
         my_errno = errno;
         if (data_read <= 0) {
            if (my_errno != EWOULDBLOCK && my_errno != EAGAIN && my_errno != EINTR && my_errno != 0) {
               if (my_errno == EPIPE) {
                  DPRINTF_LAYER(COMMT_LAYER, "pipe error (only_one_read != nullptr) errno: %d", my_errno);
                  return CL_RETVAL_PIPE_ERROR;
               }
               DPRINTF_LAYER(COMMT_LAYER, "receive error (only_one_read != nullptr) errno: %d", my_errno);
               return CL_RETVAL_READ_ERROR;
            } else {
               if (data_read == 0) {
                  /* this should only happen if the connection is down */
                  DPRINTF_LAYER(COMMT_LAYER, "client connection disconnected");
                  return CL_RETVAL_READ_ERROR;
               }
               DPRINTF_LAYER(COMMT_LAYER, "receive error errno: %d", my_errno);
               data_read = 0;
            }
         }
      }

      *only_one_read = data_read;
      if (data_read != size) {
         struct timeval now;
         gettimeofday(&now, nullptr);
         /* a read_buffer_timeout_time of 0 means no timeout, the connection is idle */
         if (connection.read_buffer_timeout_time != 0 &&
             now.tv_sec >= connection.read_buffer_timeout_time) {
            return CL_RETVAL_READ_TIMEOUT;
         }
         return CL_RETVAL_UNCOMPLETE_READ;
      }
      return CL_RETVAL_OK;
   }

   int
   TcpConnection::read_gmsh(cl_com_connection_t &connection, unsigned long *only_one_read) {
      int retval = CL_RETVAL_OK;
      unsigned long data_read = 0;
      unsigned long processed_data = 0;

      if (only_one_read == nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "parameters not initalized");
         return CL_RETVAL_PARAMS;
      }

      /* first read size of gmsh header without data */
      if (connection.data_read_buffer_pos < GeneralHeader::MIN_SIZE) {
         data_read = 0;
         if (connection.tcp == nullptr) {
            // no transport to read with, as read() reported it before it became a member
            retval = CL_RETVAL_NO_FRAMEWORK_INIT;
         } else {
            retval = connection.tcp->read(connection,
                                          &(connection.data_read_buffer[connection.data_read_buffer_pos]),
                                          GeneralHeader::MIN_SIZE - connection.data_read_buffer_pos,
                                          &data_read);
         }
         connection.data_read_buffer_pos = connection.data_read_buffer_pos + data_read;
         *only_one_read = data_read;

         if (retval != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMT_LAYER, "uncomplete read: %s", cl_get_error_text(retval));
            return retval;
         }
      }

      /* now read complete header */
      while (connection.data_read_buffer[connection.data_read_buffer_pos - 1] != '>' ||
             connection.data_read_buffer[connection.data_read_buffer_pos - 2] != 'h') {

         /* check buffer overflow */
         if (connection.data_read_buffer_pos >= connection.data_buffer_size) {
            DPRINTF_LAYER(COMMT_LAYER, "buffer overflow");
            return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
         }

         data_read = 0;
         if (connection.tcp == nullptr) {
            // no transport to read with, as read() reported it before it became a member
            retval = CL_RETVAL_NO_FRAMEWORK_INIT;
         } else {
            retval = connection.tcp->read(connection,
                                          &(connection.data_read_buffer[connection.data_read_buffer_pos]),
                                          1,
                                          &data_read);
         }

         connection.data_read_buffer_pos = connection.data_read_buffer_pos + data_read;
         *only_one_read = data_read;

         if (retval != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMT_LAYER, "uncomplete read(2):");
            return retval;
         }
      }

      if (connection.data_read_buffer_pos >= connection.data_buffer_size) {
         DPRINTF_LAYER(COMMT_LAYER, "buffer overflow (2)");
         return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
      }

      connection.data_read_buffer[connection.data_read_buffer_pos] = 0;
      /* header should be now complete */
      if (strcmp((char *) &(connection.data_read_buffer[connection.data_read_buffer_pos - 7]), "</gmsh>") != 0) {
         DPRINTF_LAYER(COMMT_LAYER, "can't find gmsh end tag");
         return CL_RETVAL_GMSH_ERROR;
      }

      /* parse header */
      retval = connection.read_gmsh_header->parse(connection.data_read_buffer.get(), connection.data_read_buffer_pos,
                                                  processed_data);
      connection.data_read_buffer_processed = connection.data_read_buffer_processed + processed_data;
      if (connection.read_gmsh_header->dl == 0) {
         DPRINTF_LAYER(COMMT_LAYER, "gmsh header has dl=0 entry");
         return CL_RETVAL_GMSH_ERROR;
      }
      if (connection.read_gmsh_header->dl > MAX_MESSAGE_LENGTH) {
         DPRINTF_LAYER(COMMT_LAYER, "gmsh header dl entry is larger than ocs::comm::MAX_MESSAGE_LENGTH");
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR, nullptr);
         return CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR;
      }
      return retval;
   }

   void
   ForwardDeleter::operator()(TcpConnection *connection) const {
      delete connection;
   }

} // namespace ocs::comm
