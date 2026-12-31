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
 * @brief The per connection state of the TCP transport: creation, release, accessors, connect, listen, accept
 *        and I/O (CS-3748)
 */

#include <cerrno>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/msg_commlib.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_TcpConnection.h"

#include "uti/ocs_or_null.h"
#include "uti/ocs_strerror.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_os.h"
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
                        Connection **connection,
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
      if ((ret_val = ocs::comm::Connection::create(connection)) != CL_RETVAL_OK) {
         return ret_val;
      }

      /* check for correct framework specification */
      switch (framework_type) {
         case CL_CT_TCP:
         case CL_CT_SSL_TLS:
            break;
         case CL_CT_UNDEFINED: {
            DPRINTF_LAYER(COMMT_LAYER, "unexpected framework: %s", (*connection)->framework_type_name());
            ocs::comm::Connection::destroy(connection);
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
      tcp->connect_to_port = connect_port;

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
            ocs::comm::Connection::destroy(connection);
            return CL_RETVAL_MALLOC;
         }
      }
#endif

      return CL_RETVAL_OK;
   }

   int
   TcpConnection::close(Connection &connection) {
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
   TcpConnection::write(Connection &connection, cl_byte_t *message, ssize_t size,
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
   TcpConnection::read(Connection &connection, cl_byte_t *message, ssize_t size,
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
   TcpConnection::read_gmsh(Connection &connection, unsigned long *only_one_read) {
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
            DPRINTF_LAYER(COMMT_LAYER, "uncomplete read: %s", ocs::comm::error_text(retval));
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

#if defined(OCS_WITH_OPENSSL)
   int
   TcpConnection::ssl_connect_failed(int retval, const char *error_text) {
      std::string error;
      ssl_connection->set_fd(-1, error);
      ::shutdown(sockfd, 2);
      ::close(sockfd);
      sockfd = -1;
      cl_commlib_push_application_error(CL_LOG_ERROR, retval, error_text);
      return retval;
   }
#endif

   int
   TcpConnection::open(Connection &connection, int timeout) {
      int tmp_error = CL_RETVAL_OK;

      if (connection.remote == nullptr || connection.local == nullptr) {
         return CL_RETVAL_PARAMS;
      }

      if (connect_to_port <= 0) {
         DPRINTF_LAYER(COMMT_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_NO_PORT_ERROR));
         return CL_RETVAL_NO_PORT_ERROR;
      }

      if (connection.connection_state != CL_OPENING) {
         DPRINTF_LAYER(COMMT_LAYER, "state is not CL_OPENING - return connect error");
         return CL_RETVAL_CONNECT_ERROR;
      }

      if (connection.connection_sub_state == CL_COM_OPEN_INIT) {
         int ret;
         int on = 1;
         std::string unique_host;
         struct timeval now;
         int res_port = IPPORT_RESERVED - 1;

         DPRINTF_LAYER(COMMT_LAYER, "connection_sub_state is CL_COM_OPEN_INIT");
         sockfd = -1;

         switch (connection.tcp_connect_mode) {
            case CL_TCP_DEFAULT: {
               /* create socket */
               if ((sockfd = ::socket(AF_INET, SOCK_STREAM, 0)) < 0) {
                  DPRINTF_LAYER(COMMT_LAYER, "could not create socket");
                  sockfd = -1;
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CREATE_SOCKET, MSG_CL_TCP_FW_SOCKET_ERROR);
                  return CL_RETVAL_CREATE_SOCKET;
               }
               break;
            }

            case CL_TCP_RESERVED_PORT: {
               /* create reserved port socket */
               if ((sockfd = ::rresvport(&res_port)) < 0) {
                  DPRINTF_LAYER(COMMT_LAYER, "could not create reserved port socket");
                  sockfd = -1;
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CREATE_SOCKET,
                                                    MSG_CL_TCP_FW_RESERVED_SOCKET_ERROR);
                  return CL_RETVAL_CREATE_RESERVED_PORT_SOCKET;
               }
               break;
            }
         }

         if (sockfd < 3) {
            DPRINTF_LAYER(COMMT_LAYER, "The file descriptor is < 3. Will dup fd to be >= 3! fd value: %d",
                          sockfd);
            ret = sge_dup_fd_above_stderr(&sockfd);
            if (ret != 0) {
               DPRINTF_LAYER(COMMT_LAYER, "can't dup socket fd to be >=3, errno = %d", ret);
               ::shutdown(sockfd, 2);
               ::close(sockfd);
               sockfd = -1;
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_DUP_SOCKET_FD_ERROR,
                                                 MSG_CL_COMMLIB_CANNOT_DUP_SOCKET_FD);
               return CL_RETVAL_DUP_SOCKET_FD_ERROR;
            }
            DPRINTF_LAYER(COMMT_LAYER, "fd value after dup: %d", sockfd);
         }

         /* set local address reuse socket option */
         if (::setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, (char *) &on, sizeof(on)) != 0) {
            DPRINTF_LAYER(COMMT_LAYER, "could not set SO_REUSEADDR");
            ::shutdown(sockfd, 2);
            ::close(sockfd);
            sockfd = -1;
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SETSOCKOPT_ERROR, MSG_CL_TCP_FW_SETSOCKOPT_ERROR);
            return CL_RETVAL_SETSOCKOPT_ERROR;
         }

         /* this is a non blocking socket */
         if (::fcntl(sockfd, F_SETFL, O_NONBLOCK) != 0) {
            DPRINTF_LAYER(COMMT_LAYER, "could not set O_NONBLOCK");
            ::shutdown(sockfd, 2);
            ::close(sockfd);
            sockfd = -1;
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_FCNTL_ERROR, MSG_CL_TCP_FW_FCNTL_ERROR);
            return CL_RETVAL_FCNTL_ERROR;
         }

         /* set address  */
         memset((char *) &(client_addr), 0, sizeof(struct sockaddr_in));
         client_addr.sin_port = htons(connect_to_port);
         client_addr.sin_family = AF_INET;
         if ((tmp_error = HostResolve::cached_by_name(connection.remote->comp_host.c_str(), &unique_host,
                                                      &(client_addr.sin_addr), nullptr, nullptr)) != CL_RETVAL_OK) {
            ::shutdown(sockfd, 2);
            ::close(sockfd);
            DPRINTF_LAYER(COMMT_LAYER, "could not get hostname");
            sockfd = -1;

            // connection and its remote endpoint were checked at the start of the function (CS-3577)
            std::string error_text;
            ocs::uti::sprintf_assign(error_text, MSG_CL_TCP_FW_CANT_RESOLVE_HOST_S,
                                     connection.remote->comp_host.c_str());
            cl_commlib_push_application_error(CL_LOG_ERROR, tmp_error, error_text.c_str());
            return tmp_error;
         }

         /* connect */
         gettimeofday(&now, nullptr);
         connection.write_buffer_timeout_time = now.tv_sec + timeout;
         connection.connection_sub_state = CL_COM_OPEN_CONNECT;
      }

      if (connection.connection_sub_state == CL_COM_OPEN_CONNECT) {
         int my_error;
         int i;

         DPRINTF_LAYER(COMMT_LAYER, "connection_sub_state is CL_COM_OPEN_CONNECT");

         errno = 0;
         i = ::connect(sockfd, (struct sockaddr *) &(client_addr), sizeof(struct sockaddr_in));
         my_error = errno;
         if (i == 0 || my_error == EISCONN) {
            /* we are connected */
            connection.write_buffer_timeout_time = 0;
            connection.connection_sub_state = CL_COM_OPEN_CONNECTED;
         } else {
            switch (my_error) {
               case ECONNREFUSED: {
                  /* can't open connection */
                  DPRINTF_LAYER(COMMT_LAYER, "connection refused to port %d", connect_to_port);
                  ::shutdown(sockfd, 2);
                  ::close(sockfd);
                  sockfd = -1;
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR, ocs_strerror(my_error));
                  return CL_RETVAL_CONNECT_ERROR;
               }
               case EADDRNOTAVAIL: {
                  /* can't open connection */
                  DPRINTF_LAYER(COMMT_LAYER, "address not available for port %d", connect_to_port);
                  ::shutdown(sockfd, 2);
                  ::close(sockfd);
                  sockfd = -1;
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR, ocs_strerror(my_error));
                  return CL_RETVAL_CONNECT_ERROR;
               }
               case EINPROGRESS:
               case EALREADY: {
                  connection.connection_sub_state = CL_COM_OPEN_CONNECT_IN_PROGRESS;
                  return CL_RETVAL_UNCOMPLETE_WRITE;
               }
               default: {
                  /* we have a connect error */
                  DPRINTF_LAYER(COMMT_LAYER, "connect error errno: %d", my_error);
                  ::shutdown(sockfd, 2);
                  ::close(sockfd);
                  sockfd = -1;
                  cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR, ocs_strerror(my_error));
                  return CL_RETVAL_CONNECT_ERROR;
               }
            }
         }
      }

      if (connection.connection_sub_state == CL_COM_OPEN_CONNECT_IN_PROGRESS) {

         struct timeval now;
         int socket_error = 0;
         socklen_t socklen = sizeof(socket_error);

         DPRINTF_LAYER(COMMT_LAYER, "connection_sub_state is CL_COM_OPEN_CONNECT_IN_PROGRESS");

#if defined(SOLARIS) && !defined(SOLARIS64)
         ::getsockopt(sockfd, SOL_SOCKET, SO_ERROR, (void*)&socket_error, &socklen);
#else
         ::getsockopt(sockfd, SOL_SOCKET, SO_ERROR, &socket_error, &socklen);
#endif
         if (socket_error == 0 || socket_error == EISCONN) {
            DPRINTF_LAYER(COMMT_LAYER, "connected");
            connection.write_buffer_timeout_time = 0;
            connection.connection_sub_state = CL_COM_OPEN_CONNECTED;
            /* we are connected */
         } else {
            if (socket_error != EINPROGRESS && socket_error != EALREADY) {
               DPRINTF_LAYER(COMMT_LAYER, "socket error errno: %d", socket_error);
               ::shutdown(sockfd, 2);
               ::close(sockfd);
               sockfd = -1;
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR, ocs_strerror(socket_error));
               return CL_RETVAL_CONNECT_ERROR;
            }

            gettimeofday(&now, nullptr);
            if (connection.write_buffer_timeout_time <= now.tv_sec ||
                cl_com_get_ignore_timeouts_flag()) {

               /* we had an timeout */
               DPRINTF_LAYER(COMMT_LAYER, "connect timeout error");
               connection.write_buffer_timeout_time = 0;
               ::shutdown(sockfd, 2);
               ::close(sockfd);
               sockfd = -1;
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_TIMEOUT,
                                                 MSG_CL_TCP_FW_CONNECT_TIMEOUT);
               return CL_RETVAL_CONNECT_TIMEOUT;
            }

            return CL_RETVAL_UNCOMPLETE_WRITE;
         }
      }

      if (connection.connection_sub_state == CL_COM_OPEN_CONNECTED) {
         int on = 1;

         DPRINTF_LAYER(COMMT_LAYER, "connection_sub_state is CL_COM_OPEN_CONNECTED");

         // set TCP_NODELAY socket option
#if defined(SOLARIS) && !defined(SOLARIS64)
         if (::setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, (const char *) &on, sizeof(int)) != 0)
#else
         if (::setsockopt(sockfd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(int)) != 0)
#endif
         {
            DPRINTF_LAYER(COMMT_LAYER, "could not set TCP_NODELAY");
         }

#if defined(OCS_WITH_OPENSSL)
         if (ssl_connection != nullptr) {
            bool ssl_ok = true;
            std::string error;

            // register the client socket with the OpenSSL object
            if (ssl_ok) {
               if (!ssl_connection->set_fd(sockfd, error)) {
                  DPRINTF_LAYER(COMMT_LAYER, "could not set ssl fd %s", error.c_str());
                  ssl_ok = false;
               }
            }

            /* Set hostname for SNI */
            if (ssl_ok) {
               if (!ssl_connection->set_server_name_for_sni(connection.remote->comp_host.c_str(), error)) {
                  DPRINTF_LAYER(COMMT_LAYER, "could not set ssl server name for sni %s", error.c_str());
                  ssl_ok = false;
               }
            }

            // if there was an error, report it and return error
            if (!ssl_ok) {
               return ssl_connect_failed(CL_RETVAL_SSL_CONNECT_ERROR, error.c_str());
            }

            // the TLS handshake runs step by step from the poll loop, like the TCP connect above
            struct timeval now;
            gettimeofday(&now, nullptr);
            connection.write_buffer_timeout_time = now.tv_sec + timeout;
            connection.connection_sub_state = CL_COM_OPEN_SSL_CONNECT;
         } else {
            return CL_RETVAL_OK;
         }
#else
         return CL_RETVAL_OK;
#endif
      }

#if defined(OCS_WITH_OPENSSL)
      if (connection.connection_sub_state == CL_COM_OPEN_SSL_CONNECT) {
         DPRINTF_LAYER(COMMT_LAYER, "connection_sub_state is CL_COM_OPEN_SSL_CONNECT");

         std::string error;
         auto result = ssl_connection->handshake(error);
         switch (result) {
            case ocs::uti::OpenSSL::HandshakeResult::DONE:
               DPRINTF_LAYER(COMMT_LAYER, "ssl connect done");
               connection.write_buffer_timeout_time = 0;
               return CL_RETVAL_OK;
            case ocs::uti::OpenSSL::HandshakeResult::WANT_READ:
            case ocs::uti::OpenSSL::HandshakeResult::WANT_WRITE: {
               struct timeval now;
               gettimeofday(&now, nullptr);
               if (connection.write_buffer_timeout_time <= now.tv_sec ||
                   cl_com_get_ignore_timeouts_flag()) {
                  DPRINTF_LAYER(COMMT_LAYER, "ssl connect timeout");
                  connection.write_buffer_timeout_time = 0;
                  int retval = CL_RETVAL_SSL_CONNECT_HANDSHAKE_TIMEOUT;
                  return ssl_connect_failed(retval, nullptr);
               }
               // the poll loop waits for a writable socket only when data_write_flag is set
               if (result == ocs::uti::OpenSSL::HandshakeResult::WANT_WRITE) {
                  connection.data_write_flag = CL_COM_DATA_READY;
               } else {
                  connection.data_write_flag = CL_COM_DATA_NOT_READY;
               }
               return CL_RETVAL_UNCOMPLETE_WRITE;
            }
            case ocs::uti::OpenSSL::HandshakeResult::FAILED:
               DPRINTF_LAYER(COMMT_LAYER, "could not ssl connect %s", error.c_str());
               return ssl_connect_failed(CL_RETVAL_SSL_CONNECT_ERROR, error.c_str());
         }
      }
#endif

      return CL_RETVAL_UNKNOWN;
   }

   int
   TcpConnection::finish_listen(Connection &connection) {
      int service_fd = pre_sockfd;

      if (service_fd < 0) {
         DPRINTF_LAYER(COMMT_LAYER, "pre_sockfd not valid");
         return CL_RETVAL_PARAMS;
      }

      /* Make socket listening for incoming connects.
       *
       * CS-2375: the backlog was hardcoded to 5, far too small for a daemon that
       * can receive a burst of connections (e.g. an execd hit by a massively
       * parallel tight-integration job: each qrsh -inherit task opens a task-
       * delivery connection, plus shepherd and IJS-relay connections, all to the
       * master-host execd at once). When the accept queue overflows, excess
       * connects are dropped/reset, the client's connect fails fast and its
       * in-flight synchronous task send returns CL_RETVAL_CONNECTION_NOT_FOUND
       * ("failed sending task to execd ...: can't find connection"). Use the
       * kernel maximum (SOMAXCONN); the kernel silently caps it to its own limit. */
      int cl_listen_backlog = SOMAXCONN;
      if (::listen(service_fd, cl_listen_backlog) != 0) {
         ::shutdown(service_fd, 2);
         ::close(service_fd);
         /* Give the number up here, not only on the success path below. The caller
          * runs this out of the poll preparation and reaches it again whenever
          * sockfd is still -1 and pre_sockfd is not, so a descriptor left behind in
          * pre_sockfd is closed once per loop from now on - and after the first one
          * the number belongs to whoever opened next. */
         pre_sockfd = -1;
         DPRINTF_LAYER(COMMT_LAYER, "listen error");
         return CL_RETVAL_LISTEN_ERROR;
      }
      DPRINTF_LAYER(COMMT_LAYER, "listening with backlog= %d", cl_listen_backlog);

      /* set server socked file descriptor and mark connection as service handler */
      sockfd = service_fd;

      DPRINTF_LAYER(COMMT_LAYER, "===============================");
      DPRINTF_LAYER(COMMT_LAYER, "TCP server setup done:");
      DPRINTF_LAYER(COMMT_LAYER, "server fd: %d", sockfd);
      DPRINTF_LAYER(COMMT_LAYER, "host: %s", connection.local->comp_host.c_str());
      DPRINTF_LAYER(COMMT_LAYER, "component: %s", connection.local->comp_name.c_str());
      DPRINTF_LAYER(COMMT_LAYER, "id: %d", (int) (connection.local->comp_id));
      DPRINTF_LAYER(COMMT_LAYER, "===============================");
      return CL_RETVAL_OK;
   }

   int
   TcpConnection::listen(Connection &connection, bool only_prepare_service) {
      int service_fd = 0;
      struct sockaddr_in serv_addr;
      int on = 1;
      int ret;

      DPRINTF_LAYER(COMMT_LAYER, "setting up TCP request handler ...");

#if defined(OCS_WITH_OPENSSL)
      // The service connection only listens, it never has a TLS session of its own: each accepted
      // connection gets one in accept(). The SSL object created with the connection would hold a
      // reference to the client context until the handle is shut down.
      ssl_connection.reset();
#endif

      if (server_port < 0) {
         DPRINTF_LAYER(COMMT_LAYER, "%s", ocs::comm::error_text(CL_RETVAL_NO_PORT_ERROR));
         return CL_RETVAL_NO_PORT_ERROR;
      }

      /* create socket */
      if ((service_fd = ::socket(AF_INET, SOCK_STREAM, 0)) < 0) {
         DPRINTF_LAYER(COMMT_LAYER, "could not create socket");
         return CL_RETVAL_CREATE_SOCKET;
      }

      if (service_fd < 3) {
         DPRINTF_LAYER(COMMT_LAYER, "The file descriptor is < 3. Will dup fd to be >= 3! fd value: %d", service_fd);
         ret = sge_dup_fd_above_stderr(&service_fd);
         if (ret != 0) {
            DPRINTF_LAYER(COMMT_LAYER, "can't dup socket fd to be >=3, errno = %d", ret);
            ::shutdown(service_fd, 2);
            ::close(service_fd);
            service_fd = -1;
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_DUP_SOCKET_FD_ERROR,
                                              MSG_CL_COMMLIB_CANNOT_DUP_SOCKET_FD);
            return CL_RETVAL_DUP_SOCKET_FD_ERROR;
         }
         DPRINTF_LAYER(COMMT_LAYER, "fd value after dup: %d", service_fd);
      }

      if (::setsockopt(service_fd, SOL_SOCKET, SO_REUSEADDR, (char *) &on, sizeof(on)) != 0) {
         DPRINTF_LAYER(COMMT_LAYER, "could not set SO_REUSEADDR");
         ::shutdown(service_fd, 2);
         ::close(service_fd);
         return CL_RETVAL_SETSOCKOPT_ERROR;
      }

      /* bind an address to socket */
      /* TODO FEATURE: we can also try to use a specified port range */
      memset((char *) &serv_addr, 0, sizeof(serv_addr));
      serv_addr.sin_port = htons(server_port);
      serv_addr.sin_family = AF_INET;
      serv_addr.sin_addr.s_addr = htonl(INADDR_ANY);

      if (::bind(service_fd, (struct sockaddr *) &serv_addr, sizeof(serv_addr)) < 0) {
         ::shutdown(service_fd, 2);
         ::close(service_fd);
         DPRINTF_LAYER(COMMT_LAYER, "could not bind server socket port: %d", server_port);
         return CL_RETVAL_BIND_SOCKET;
      }

      if (server_port == 0) {
         socklen_t length;
         length = sizeof(serv_addr);
         /* find out assigned port number and pass it to caller */
         if (::getsockname(service_fd, (struct sockaddr *) &serv_addr, &length) == -1) {
            ::shutdown(service_fd, 2);
            ::close(service_fd);
            DPRINTF_LAYER(COMMT_LAYER, "could not bind random server socket port: %d", server_port);
            return CL_RETVAL_BIND_SOCKET;
         }
         server_port = ntohs(serv_addr.sin_port);
         DPRINTF_LAYER(COMMT_LAYER, "random server port is: %d", server_port);
      }

      /* if only_prepare_service is enabled we don't want to set the port into
         listen mode now, we have to do it later */
      pre_sockfd = service_fd;
      if (only_prepare_service) {
         DPRINTF_LAYER(COMMT_LAYER, "service socket prepared for listen, using sockfd= %d", service_fd);
         return CL_RETVAL_OK;
      }

      return finish_listen(connection);
   }

   int
   TcpConnection::stop_listen(Connection &connection) {
      DPRINTF_LAYER(COMMT_LAYER, "cleanup of request handler ...");

      TcpConnection *tcp = connection.tcp.get();
      if (tcp == nullptr) {
         return CL_RETVAL_NO_FRAMEWORK_INIT;
      }

      // the listening socket has no TLS session, see listen()
      ::shutdown(tcp->sockfd, 2);
      ::close(tcp->sockfd);
      tcp->sockfd = -1;

      return CL_RETVAL_OK;
   }

   int
   TcpConnection::accept(Connection &service, Connection **new_connection) {
      Connection *tmp_connection = nullptr;
      struct sockaddr_in cli_addr;
      int new_sfd = 0;
      int sso;
      socklen_t fromlen = 0;
      int retval;

      if (new_connection == nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "no connection or no accept connection");
         return CL_RETVAL_PARAMS;
      }

      if (*new_connection != nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "accept connection is not free");
         return CL_RETVAL_PARAMS;
      }

      TcpConnection *tcp = service.tcp.get();
      if (tcp == nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "framework is not initalized");
         return CL_RETVAL_NO_FRAMEWORK_INIT;
      }

      if (service.service_handler_flag != CL_COM_SERVICE_HANDLER) {
         DPRINTF_LAYER(COMMT_LAYER, "connection is no service handler");
         return CL_RETVAL_NOT_SERVICE_HANDLER;
      }

      /* got new connect */
      fromlen = sizeof(cli_addr);
      memset((char *) &cli_addr, 0, sizeof(cli_addr));
      new_sfd = ::accept(tcp->sockfd, (struct sockaddr *) &cli_addr, &fromlen);
      if (new_sfd > -1) {
         std::string resolved_host_name;
         TcpConnection *tmp_private = nullptr;

         if (new_sfd < 3) {
            DPRINTF_LAYER(COMMT_LAYER, "The file descriptor is < 3. Will dup fd to be >= 3! fd value: %d", new_sfd);
            retval = sge_dup_fd_above_stderr(&new_sfd);
            if (retval != 0) {
               DPRINTF_LAYER(COMMT_LAYER, "can't dup socket fd to be >=3, errno = %d", retval);
               ::shutdown(new_sfd, 2);
               ::close(new_sfd);
               new_sfd = -1;
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_DUP_SOCKET_FD_ERROR,
                                                 MSG_CL_COMMLIB_CANNOT_DUP_SOCKET_FD);
               return CL_RETVAL_DUP_SOCKET_FD_ERROR;
            }
            DPRINTF_LAYER(COMMT_LAYER, "fd value after dup: %d", new_sfd);
         }

         HostResolve::cached_by_addr(&(cli_addr.sin_addr), &resolved_host_name, nullptr, nullptr);
         if (!resolved_host_name.empty()) {
            DPRINTF_LAYER(COMMT_LAYER, "new connection from host %s", resolved_host_name.c_str());
         } else {
            DPRINTF_LAYER(COMMT_LAYER, "could not resolve incoming hostname");
         }

         /* here we can investigate more information about the client */
         /* ntohs(cli_addr.sin_port) ... */

         tmp_connection = nullptr;
         /* setup a tcp connection where autoclose is still undefined */
         if ((retval = setup(service.handler,
                             &tmp_connection,
                             tcp->server_port,
                             tcp->connect_port(),
                             service.data_flow_type,
                             CL_CM_AC_UNDEFINED,
                             service.framework_type,
                             service.data_format_type,
                             service.tcp_connect_mode,
                             true)) != CL_RETVAL_OK) {
            // setup() closes a connection it had created already, so tmp_connection is nullptr here as a rule;
            // should one be left, it is freed as a whole, its transport has no socket yet
            if (tmp_connection != nullptr) {
               ocs::comm::Connection::destroy(&tmp_connection);
            }
            ::shutdown(new_sfd, 2);
            ::close(new_sfd);
            return retval;
         }

         /*
          * set resolved hostname of client (none is valid because checks are done when
          * connection state is set to connection->connection_state = CL_CONNECTING; and
          * new connection is added to connection list)
          */
         if (!resolved_host_name.empty()) {
            tmp_connection->client_host_name = std::move(resolved_host_name);
         }

         /* setup the transport */
         tmp_private = tmp_connection->tcp.get();
         if (tmp_private != nullptr) {
            tmp_private->sockfd = new_sfd;   /* fd from accept() call */
            tmp_private->connect_in_port = ntohs(cli_addr.sin_port);
         }

         // Set the socket to non-blocking before the TLS handshake: the handshake runs step by step
         // from the poll loop, see complete_accept(). On a blocking socket SSL_accept() would wait in
         // read() until the client sends its handshake.
         ::fcntl(new_sfd, F_SETFL, O_NONBLOCK);
         sso = 1;
#if defined(SOLARIS) && !defined(SOLARIS64)
         if (::setsockopt(new_sfd, IPPROTO_TCP, TCP_NODELAY, (const char *) &sso, sizeof(int)) == -1)
#else
         if (::setsockopt(new_sfd, IPPROTO_TCP, TCP_NODELAY, &sso, sizeof(int)) == -1)
#endif
         {
            DPRINTF_LAYER(COMMT_LAYER, "could not set TCP_NODELAY");
         }

#if defined(OCS_WITH_OPENSSL)
         if (tmp_private->ssl_connection != nullptr) {
            bool ssl_ok = true;
            std::string error;

            // register the client socket with the OpenSSL object, the TLS handshake follows in
            // the CL_ACCEPTING state, see complete_accept()
            if (ssl_ok) {
               if (!tmp_private->ssl_connection->set_fd(new_sfd, error)) {
                  DPRINTF_LAYER(COMMT_LAYER, "could not set ssl fd %s", error.c_str());
                  ssl_ok = false;
               }
            }

            // in case of errors: cleanup and return
            //
            // Connection::destroy() is the complete teardown: it frees the SSL object *before*
            // closing the socket (see CS-1858) and frees the connection itself, client_host_name with it.
            // So no extra close(new_sfd) belongs here; it would be a double close of the descriptor.
            if (!ssl_ok) {
               ocs::comm::Connection::destroy(&tmp_connection);
               return CL_RETVAL_SSL_ACCEPT_ERROR;
            }
         }
#endif

         // everything ok
         *new_connection = tmp_connection;
      }

      return CL_RETVAL_OK;
   }

   int
   TcpConnection::complete_accept([[maybe_unused]] Connection &connection) {
#if defined(OCS_WITH_OPENSSL)
      if (ssl_connection != nullptr) {
         connection.connection_sub_state = CL_COM_ACCEPT;

         std::string error;
         auto result = ssl_connection->handshake(error);
         switch (result) {
            case ocs::uti::OpenSSL::HandshakeResult::DONE:
               DPRINTF_LAYER(COMMT_LAYER, "ssl accept done");
               connection.data_write_flag = CL_COM_DATA_NOT_READY;
               break;
            case ocs::uti::OpenSSL::HandshakeResult::WANT_READ:
            case ocs::uti::OpenSSL::HandshakeResult::WANT_WRITE: {
               struct timeval now;
               gettimeofday(&now, nullptr);
               if (connection.read_buffer_timeout_time != 0 &&
                   now.tv_sec >= connection.read_buffer_timeout_time) {
                  DPRINTF_LAYER(COMMT_LAYER, "ssl accept timeout");
                  return CL_RETVAL_SSL_ACCEPT_HANDSHAKE_TIMEOUT;
               }
               if (result == ocs::uti::OpenSSL::HandshakeResult::WANT_WRITE) {
                  connection.data_write_flag = CL_COM_DATA_READY;
                  return CL_RETVAL_UNCOMPLETE_WRITE;
               }
               connection.data_write_flag = CL_COM_DATA_NOT_READY;
               return CL_RETVAL_UNCOMPLETE_READ;
            }
            case ocs::uti::OpenSSL::HandshakeResult::FAILED:
               DPRINTF_LAYER(COMMT_LAYER, "ssl accept error: %s", error.c_str());
               return CL_RETVAL_SSL_ACCEPT_ERROR;
         }
      }
#endif

      return CL_RETVAL_OK;
   }

   void
   ForwardDeleter::operator()(TcpConnection *connection) const {
      delete connection;
   }

} // namespace ocs::comm
