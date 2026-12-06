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
 * @brief The plain TCP transport
 *
 * The transport behind #cl_framework_t. Every `cl_com_*` call in
 * `cl_communication.cc` that touches a socket dispatches here, for
 * #CL_CT_TCP and #CL_CT_SSL_TLS alike - TLS adds its encryption on top of
 * these same socket operations.
 */

#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <unistd.h>
#include <fcntl.h>
#include <netdb.h>
#include <cstring>

#include <netinet/tcp.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <netinet/in.h>

#include <sys/poll.h>

#include "comm/cl_tcp_framework.h"
#include "comm/cl_communication.h"
#include "comm/cl_commlib.h"
#include "comm/cl_connection_list.h"
#include "comm/cl_fd_list.h"
#include "comm/lists/cl_raw_list_lock.h"
#include "comm/msg_commlib.h"

#include "uti/sge_stdlib.h"
#include "uti/sge_log.h"
#include "uti/sge_os.h"
#include "uti/sge_unistd.h"

/** @brief What the TCP framework hangs off a connection
 *
 * Reached through #cl_com_connection_type::com_private. The `ssl_connection`
 * member is why this file also serves #CL_CT_SSL_TLS: the newer TLS framework
 * is this one plus an OpenSSL connection on top, rather than a separate
 * transport.
 */
typedef struct cl_com_tcp_private_type {
   int server_port;       ///< Port a service listens on
   int connect_port;      ///< Port a client connects to
   int connect_in_port;   ///< Remote port the client came from, for the reserved port check
   int sockfd;            ///< The socket
   int pre_sockfd;        ///< A socket bound but not yet listening, for #CL_COMMLIB_DELAYED_LISTEN
   struct sockaddr_in client_addr;   ///< Address of the peer
#if defined (OCS_WITH_OPENSSL)
   ocs::uti::OpenSSL::OpenSSLConnection *ssl_connection;   ///< The TLS layer, when the framework is #CL_CT_SSL_TLS
#endif
} cl_com_tcp_private_t;

static cl_com_tcp_private_t *cl_com_tcp_get_private(cl_com_connection_t *connection);

static int cl_com_tcp_free_com_private(cl_com_connection_t *connection);

static int cl_com_tcp_connection_request_handler_setup_finalize(cl_com_connection_t *connection);

/** @brief The socket behind a connection
 * @param connection the connection
 * @param fd receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_tcp_get_fd(cl_com_connection_t *connection, int *fd) {
   cl_com_tcp_private_t *private_com = nullptr;
   if (connection == nullptr || fd == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if ((private_com = cl_com_tcp_get_private(connection)) != nullptr) {
      if (private_com->sockfd < 0) {
         CL_LOG_INT(CL_LOG_INFO, "return pre_sockfd: ", private_com->pre_sockfd);
         *fd = private_com->pre_sockfd;
      } else {
         CL_LOG_INT(CL_LOG_INFO, "return final sockfd: ", private_com->sockfd);
         *fd = private_com->sockfd;
      }
      return CL_RETVAL_OK;
   }
   CL_LOG(CL_LOG_ERROR, "cannot get private connection data object!");
   return CL_RETVAL_UNKNOWN;
}

/** @brief The port a service connection listens on
 * @param connection the connection
 * @param port receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_tcp_get_service_port(cl_com_connection_t *connection, int *port) {
   cl_com_tcp_private_t *private_com = nullptr;
   if (connection == nullptr || port == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if ((private_com = cl_com_tcp_get_private(connection)) != nullptr) {
      *port = private_com->server_port;
      return CL_RETVAL_OK;
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief The remote port a client connected from
 *
 * Below 1024 means the peer was privileged, which is what makes reserved
 * port security checkable.
 *
 * @param connection the connection
 * @param port receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_tcp_get_client_socket_in_port(cl_com_connection_t *connection, int *port) {
   cl_com_tcp_private_t *private_com = nullptr;
   if (connection == nullptr || port == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if ((private_com = cl_com_tcp_get_private(connection)) != nullptr) {
      *port = private_com->connect_in_port;
      return CL_RETVAL_OK;
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief The port a connection connects to
 * @param connection the connection
 * @param port receives it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_tcp_get_connect_port(cl_com_connection_t *connection, int *port) {
   cl_com_tcp_private_t *private_com = nullptr;
   if (connection == nullptr || port == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if ((private_com = cl_com_tcp_get_private(connection)) != nullptr) {
      *port = private_com->connect_port;
      return CL_RETVAL_OK;
   }
   return CL_RETVAL_UNKNOWN;
}

/** @brief Set the port a connection connects to
 * @param connection the connection
 * @param port the port
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_tcp_set_connect_port(cl_com_connection_t *connection, int port) {
   cl_com_tcp_private_t *private_com = nullptr;
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if ((private_com = cl_com_tcp_get_private(connection)) != nullptr) {
      private_com->connect_port = port;
      return CL_RETVAL_OK;
   }
   return CL_RETVAL_UNKNOWN;
}

#if 0
static void cl_dump_tcp_private(cl_com_connection_t* connection) {
   cl_com_tcp_private_t* private_com = nullptr;
   if (connection == nullptr) {
      CL_LOG(CL_LOG_DEBUG, "connection is nullptr");
   } else {
      if ( (private_com=cl_com_tcp_get_private(connection)) != nullptr) {
         CL_LOG_INT(CL_LOG_DEBUG,"server port:",private_com->server_port);
         CL_LOG_INT(CL_LOG_DEBUG,"connect_port:",private_com->connect_port);
         CL_LOG_INT(CL_LOG_DEBUG,"socked fd:",private_com->sockfd);
      }
   }
}
#endif

#if defined(OCS_WITH_OPENSSL)
/**
 * @brief Closes the socket of a connection whose TLS connect failed and reports the error.
 *
 * @param private_com the private data of the connection
 * @param retval the commlib error code to report
 * @param error_text additional error text, may be nullptr
 *
 * @return retval
 */
static int cl_com_tcp_ssl_connect_failed(cl_com_tcp_private_t *private_com, int retval,
                                         const char *error_text) {
   DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
   private_com->ssl_connection->set_fd(-1, &dstr_error);
   shutdown(private_com->sockfd, 2);
   close(private_com->sockfd);
   private_com->sockfd = -1;
   cl_commlib_push_application_error(CL_LOG_ERROR, retval, error_text);
   return retval;
}
#endif

/**
 * @brief Open a tcp/ip connection
 *
 * This function will create a new socket file descriptor and set the
 * SO_REUSEADDR socket option and the O_NONBLOCK file descriptor flag.
 * After that the socket will try to connect the service handler on the
 * given connect_port (set with cl_com_tcp_setup_connection()) on the
 * host specified with comp_host. After a successful connect the
 * TCP_NODELAY socket option is set.
 *
 * @param connection pointer to a connection struct, which already carries the
 *        remote endpoint - host, component name and id used to be three
 *        separate parameters here
 * @param timeout timeout for connect
 *
 * @return CL_COMM_XXXX error value or CL_RETVAL_OK for no errors
 *
 * @see `cl_com_open_connection()`
 */
int cl_com_tcp_open_connection(cl_com_connection_t *connection, int timeout) {
   cl_com_tcp_private_t *private_com = nullptr;

   int tmp_error = CL_RETVAL_OK;

   if (connection == nullptr || connection->remote == nullptr || connection->local == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   private_com = cl_com_tcp_get_private(connection);
   if (private_com == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   if (private_com->connect_port <= 0) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_NO_PORT_ERROR));
      return CL_RETVAL_NO_PORT_ERROR;
   }

   if (connection->connection_state != CL_OPENING) {
      CL_LOG(CL_LOG_ERROR, "state is not CL_OPENING - return connect error");
      return CL_RETVAL_CONNECT_ERROR;
   }

   if (connection->connection_sub_state == CL_COM_OPEN_INIT) {
      int ret;
      int on = 1;
      char *unique_host = nullptr;
      struct timeval now;
      int res_port = IPPORT_RESERVED - 1;

      CL_LOG(CL_LOG_DEBUG, "connection_sub_state is CL_COM_OPEN_INIT");
      private_com->sockfd = -1;

      switch (connection->tcp_connect_mode) {
         case CL_TCP_DEFAULT: {
            /* create socket */
            if ((private_com->sockfd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
               CL_LOG(CL_LOG_ERROR, "could not create socket");
               private_com->sockfd = -1;
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CREATE_SOCKET, MSG_CL_TCP_FW_SOCKET_ERROR);
               return CL_RETVAL_CREATE_SOCKET;
            }
            break;
         }

         case CL_TCP_RESERVED_PORT: {
            /* create reserved port socket */
            if ((private_com->sockfd = rresvport(&res_port)) < 0) {
               CL_LOG(CL_LOG_ERROR, "could not create reserved port socket");
               private_com->sockfd = -1;
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CREATE_SOCKET,
                                                 MSG_CL_TCP_FW_RESERVED_SOCKET_ERROR);
               return CL_RETVAL_CREATE_RESERVED_PORT_SOCKET;
            }
            break;
         }
      }

      if (private_com->sockfd < 3) {
         CL_LOG_INT(CL_LOG_WARNING, "The file descriptor is < 3. Will dup fd to be >= 3! fd value: ", private_com->sockfd);
         ret = sge_dup_fd_above_stderr(&(private_com->sockfd));
         if (ret != 0) {
            CL_LOG_INT(CL_LOG_ERROR, "can't dup socket fd to be >=3, errno = %d", ret);
            shutdown(private_com->sockfd, 2);
            close(private_com->sockfd);
            private_com->sockfd = -1;
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_DUP_SOCKET_FD_ERROR,
                                              MSG_CL_COMMLIB_CANNOT_DUP_SOCKET_FD);
            return CL_RETVAL_DUP_SOCKET_FD_ERROR;
         }
         CL_LOG_INT(CL_LOG_INFO, "fd value after dup: ", private_com->sockfd);
      }

      /* set local address reuse socket option */
      if (setsockopt(private_com->sockfd, SOL_SOCKET, SO_REUSEADDR, (char *) &on, sizeof(on)) != 0) {
         CL_LOG(CL_LOG_ERROR, "could not set SO_REUSEADDR");
         private_com->sockfd = -1;
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SETSOCKOPT_ERROR, MSG_CL_TCP_FW_SETSOCKOPT_ERROR);
         return CL_RETVAL_SETSOCKOPT_ERROR;
      }

      /* this is a non blocking socket */
      if (fcntl(private_com->sockfd, F_SETFL, O_NONBLOCK) != 0) {
         CL_LOG(CL_LOG_ERROR, "could not set O_NONBLOCK");
         private_com->sockfd = -1;
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_FCNTL_ERROR, MSG_CL_TCP_FW_FCNTL_ERROR);
         return CL_RETVAL_FCNTL_ERROR;
      }

      /* set address  */
      memset((char *) &(private_com->client_addr), 0, sizeof(struct sockaddr_in));
      private_com->client_addr.sin_port = htons(private_com->connect_port);
      private_com->client_addr.sin_family = AF_INET;
      if ((tmp_error = cl_com_cached_gethostbyname(connection->remote->comp_host, &unique_host,
                                                   &(private_com->client_addr.sin_addr), nullptr, nullptr)) != CL_RETVAL_OK) {
         char tmp_buffer[256];

         shutdown(private_com->sockfd, 2);
         close(private_com->sockfd);
         sge_free(&unique_host);
         CL_LOG(CL_LOG_ERROR, "could not get hostname");
         private_com->sockfd = -1;

         if (connection != nullptr && connection->remote != nullptr && connection->remote->comp_host != nullptr) {
            snprintf(tmp_buffer, 256, MSG_CL_TCP_FW_CANT_RESOLVE_HOST_S, connection->remote->comp_host);
         } else {
            snprintf(tmp_buffer, 256, "%s", cl_get_error_text(tmp_error));
         }
         cl_commlib_push_application_error(CL_LOG_ERROR, tmp_error, tmp_buffer);
         return tmp_error;
      }
      sge_free(&unique_host);

      /* connect */
      gettimeofday(&now, nullptr);
      connection->write_buffer_timeout_time = now.tv_sec + timeout;
      connection->connection_sub_state = CL_COM_OPEN_CONNECT;
   }

   if (connection->connection_sub_state == CL_COM_OPEN_CONNECT) {
      int my_error;
      int i;

      CL_LOG(CL_LOG_DEBUG, "connection_sub_state is CL_COM_OPEN_CONNECT");

      errno = 0;
      i = connect(private_com->sockfd, (struct sockaddr *) &(private_com->client_addr), sizeof(struct sockaddr_in));
      my_error = errno;
      if (i == 0 || my_error == EISCONN) {
         /* we are connected */
         connection->write_buffer_timeout_time = 0;
         connection->connection_sub_state = CL_COM_OPEN_CONNECTED;
      } else {
         switch (my_error) {
            case ECONNREFUSED: {
               /* can't open connection */
               CL_LOG_INT(CL_LOG_ERROR, "connection refused to port ", private_com->connect_port);
               shutdown(private_com->sockfd, 2);
               close(private_com->sockfd);
               private_com->sockfd = -1;
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR, strerror(my_error));
               return CL_RETVAL_CONNECT_ERROR;
            }
            case EADDRNOTAVAIL: {
               /* can't open connection */
               CL_LOG_INT(CL_LOG_ERROR, "address not available for port ", private_com->connect_port);
               shutdown(private_com->sockfd, 2);
               close(private_com->sockfd);
               private_com->sockfd = -1;
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR, strerror(my_error));
               return CL_RETVAL_CONNECT_ERROR;
            }
            case EINPROGRESS:
            case EALREADY: {
               connection->connection_sub_state = CL_COM_OPEN_CONNECT_IN_PROGRESS;
               return CL_RETVAL_UNCOMPLETE_WRITE;
            }
            default: {
               /* we have a connect error */
               CL_LOG_INT(CL_LOG_ERROR, "connect error errno:", my_error);
               shutdown(private_com->sockfd, 2);
               close(private_com->sockfd);
               private_com->sockfd = -1;
               cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR, strerror(my_error));
               return CL_RETVAL_CONNECT_ERROR;
            }
         }
      }
   }

   if (connection->connection_sub_state == CL_COM_OPEN_CONNECT_IN_PROGRESS) {

      struct timeval now;
      int socket_error = 0;
      socklen_t socklen = sizeof(socket_error);

      CL_LOG(CL_LOG_DEBUG, "connection_sub_state is CL_COM_OPEN_CONNECT_IN_PROGRESS");

#if defined(SOLARIS) && !defined(SOLARIS64)
      getsockopt(private_com->sockfd, SOL_SOCKET, SO_ERROR, (void*)&socket_error, &socklen);
#else
      getsockopt(private_com->sockfd, SOL_SOCKET, SO_ERROR, &socket_error, &socklen);
#endif
      if (socket_error == 0 || socket_error == EISCONN) {
         CL_LOG(CL_LOG_INFO, "connected");
         connection->write_buffer_timeout_time = 0;
         connection->connection_sub_state = CL_COM_OPEN_CONNECTED;
         /* we are connected */
      } else {
         if (socket_error != EINPROGRESS && socket_error != EALREADY) {
            CL_LOG_INT(CL_LOG_ERROR, "socket error errno:", socket_error);
            shutdown(private_com->sockfd, 2);
            close(private_com->sockfd);
            private_com->sockfd = -1;
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_ERROR, strerror(socket_error));
            return CL_RETVAL_CONNECT_ERROR;
         }

         gettimeofday(&now, nullptr);
         if (connection->write_buffer_timeout_time <= now.tv_sec ||
             cl_com_get_ignore_timeouts_flag()) {

            /* we had an timeout */
            CL_LOG(CL_LOG_ERROR, "connect timeout error");
            connection->write_buffer_timeout_time = 0;
            shutdown(private_com->sockfd, 2);
            close(private_com->sockfd);
            private_com->sockfd = -1;
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_CONNECT_TIMEOUT, MSG_CL_TCP_FW_CONNECT_TIMEOUT);
            return CL_RETVAL_CONNECT_TIMEOUT;
         }

         return CL_RETVAL_UNCOMPLETE_WRITE;
      }
   }

   if (connection->connection_sub_state == CL_COM_OPEN_CONNECTED) {
      int on = 1;

      CL_LOG(CL_LOG_DEBUG, "connection_sub_state is CL_COM_OPEN_CONNECTED");

      // set TCP_NODELAY socket option
#if defined(SOLARIS) && !defined(SOLARIS64)
      if (setsockopt(private_com->sockfd, IPPROTO_TCP, TCP_NODELAY, (const char *) &on, sizeof(int)) != 0)
#else
      if (setsockopt(private_com->sockfd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(int)) != 0)
#endif
      {
         CL_LOG(CL_LOG_ERROR, "could not set TCP_NODELAY");
      }

#if defined(OCS_WITH_OPENSSL)
      if (private_com->ssl_connection != nullptr) {
         bool ssl_ok = true;
         DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);

         // register the client socket with the OpenSSL object
         if (ssl_ok) {
            if (!private_com->ssl_connection->set_fd(private_com->sockfd, &dstr_error)) {
               CL_LOG_STR(CL_LOG_ERROR, "could not set ssl fd", sge_dstring_get_string(&dstr_error));
               ssl_ok = false;
            }
         }

         /* Set hostname for SNI */
         if (ssl_ok) {
            if (!private_com->ssl_connection->set_server_name_for_sni(connection->remote->comp_host, &dstr_error)) {
               CL_LOG_STR(CL_LOG_ERROR, "could not set ssl server name for sni", sge_dstring_get_string(&dstr_error));
               ssl_ok = false;
            }
         }

         // if there was an error, report it and return error
         if (!ssl_ok) {
            return cl_com_tcp_ssl_connect_failed(private_com, CL_RETVAL_SSL_CONNECT_ERROR,
                                                 sge_dstring_get_string(&dstr_error));
         }

         // the TLS handshake runs step by step from the poll loop, like the TCP connect above
         struct timeval now;
         gettimeofday(&now, nullptr);
         connection->write_buffer_timeout_time = now.tv_sec + timeout;
         connection->connection_sub_state = CL_COM_OPEN_SSL_CONNECT;
      } else {
         return CL_RETVAL_OK;
      }
#else
      return CL_RETVAL_OK;
#endif
   }

#if defined(OCS_WITH_OPENSSL)
   if (connection->connection_sub_state == CL_COM_OPEN_SSL_CONNECT) {
      CL_LOG(CL_LOG_DEBUG, "connection_sub_state is CL_COM_OPEN_SSL_CONNECT");

      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      auto result = private_com->ssl_connection->handshake(&dstr_error);
      switch (result) {
         case ocs::uti::OpenSSL::HandshakeResult::DONE:
            CL_LOG(CL_LOG_INFO, "ssl connect done");
            connection->write_buffer_timeout_time = 0;
            return CL_RETVAL_OK;
         case ocs::uti::OpenSSL::HandshakeResult::WANT_READ:
         case ocs::uti::OpenSSL::HandshakeResult::WANT_WRITE: {
            struct timeval now;
            gettimeofday(&now, nullptr);
            if (connection->write_buffer_timeout_time <= now.tv_sec ||
                cl_com_get_ignore_timeouts_flag()) {
               CL_LOG(CL_LOG_ERROR, "ssl connect timeout");
               connection->write_buffer_timeout_time = 0;
               int retval = CL_RETVAL_SSL_CONNECT_HANDSHAKE_TIMEOUT;
               return cl_com_tcp_ssl_connect_failed(private_com, retval, nullptr);
            }
            // the poll loop waits for a writable socket only when data_write_flag is set
            if (result == ocs::uti::OpenSSL::HandshakeResult::WANT_WRITE) {
               connection->data_write_flag = CL_COM_DATA_READY;
            } else {
               connection->data_write_flag = CL_COM_DATA_NOT_READY;
            }
            return CL_RETVAL_UNCOMPLETE_WRITE;
         }
         case ocs::uti::OpenSSL::HandshakeResult::FAILED:
            CL_LOG_STR(CL_LOG_ERROR, "could not ssl connect", sge_dstring_get_string(&dstr_error));
            return cl_com_tcp_ssl_connect_failed(private_com, CL_RETVAL_SSL_CONNECT_ERROR,
                                                 sge_dstring_get_string(&dstr_error));
      }
   }
#endif

   return CL_RETVAL_UNKNOWN;
}



/**
 * @brief Setup a connection type
 *
 * This function is used to setup the connection type. It will malloc
 * a cl_com_tcp_private_t structure and set the pointer
 * connection->com_private to this structure.
 * When the connection structure is used to provide a service the server_port
 * must be specified. If the connection is used to be a client to a service
 * the connect_port must be specified.
 * The memory obtained by the malloc() call for the cl_com_tcp_private_t structure
 * is released by a call to cl_com_tcp_close_connection()
 *
 * @param handle the handle the connection belongs to
 * @param connection empty connection structure
 * @param server_port port to provide a tcp service
 * @param connect_port port to connect to
 * @param data_flow_type CL_COM_STREAM or CL_COM_MESSAGE
 * @param auto_close_mode whether a service may close it to make room
 * @param framework_type #CL_CT_TCP or #CL_CT_SSL_TLS, both handled here
 * @param data_format_type binary or XML payload
 * @param tcp_connect_mode whether to use a reserved local port
 * @param we_are_server true when this will be the listening side
 *
 * @return CL_COMM_XXXX error value or CL_RETVAL_OK for no errors
 *
 * @see #cl_com_close_connection
 */
int cl_com_tcp_setup_connection(cl_com_handle_t *handle,
                                cl_com_connection_t **connection,
                                int server_port,
                                int connect_port,
                                cl_xml_connection_type_t data_flow_type,
                                cl_xml_connection_autoclose_t auto_close_mode,
                                cl_framework_t framework_type,
                                cl_xml_data_format_t data_format_type, cl_tcp_connect_t tcp_connect_mode,
                                bool we_are_server) {
   cl_com_tcp_private_t *com_private = nullptr;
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
         CL_LOG_STR(CL_LOG_ERROR, "unexpected framework:", cl_com_get_framework_type(*connection));
         cl_com_close_connection(connection);
         return CL_RETVAL_WRONG_FRAMEWORK;
      }
   }

   /* create private data structure */
   com_private = (cl_com_tcp_private_t *) sge_malloc(sizeof(cl_com_tcp_private_t));
   if (com_private == nullptr) {
      cl_com_close_connection(connection);
      return CL_RETVAL_MALLOC;
   }

   /* set com_private to com_private pointer */
   (*connection)->com_private = com_private;

   /* set modes */
   (*connection)->auto_close_type = auto_close_mode;
   (*connection)->data_flow_type = data_flow_type;
   (*connection)->connection_type = CL_COM_SEND_RECEIVE;
   (*connection)->framework_type = framework_type;
   (*connection)->data_format_type = data_format_type;
   (*connection)->tcp_connect_mode = tcp_connect_mode;

   /* setup tcp private struct */
   com_private->sockfd = -1;
   com_private->pre_sockfd = -1;
   com_private->connect_in_port = 0;
   com_private->server_port = server_port;
   com_private->connect_port = connect_port;

#if defined(OCS_WITH_OPENSSL)
   ocs::uti::OpenSSL::OpenSSLContext *ssl_context = nullptr;
   if (framework_type == CL_CT_SSL_TLS && handle != nullptr) {
      if (we_are_server) {
         ssl_context = handle->ssl_server_context;
      } else {
         ssl_context = handle->ssl_client_context;
      }
   }
   if (ssl_context != nullptr) {
      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      CL_LOG_STR(CL_LOG_INFO, "creating SSL connection with certificate:", ssl_context->get_cert_file());
      com_private->ssl_connection = ocs::uti::OpenSSL::OpenSSLConnection::create(ssl_context, &dstr_error);
      if (com_private->ssl_connection == nullptr) {
         CL_LOG_STR(CL_LOG_ERROR, "error creating SSL connection:", sge_dstring_get_string(&dstr_error));
         cl_com_close_connection(connection);
         return CL_RETVAL_MALLOC;
      }
   } else {
      com_private->ssl_connection = nullptr;
   }
#endif

   return CL_RETVAL_OK;
}


/**
 * @brief Free private struct of a tcp connection
 *
 * This function will free the com_private struct pointer of a tcp connection
 * struct
 *
 * @param connection pointer to tcp/ip connection
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success
 */
static int cl_com_tcp_free_com_private(cl_com_connection_t *connection) {

   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (connection->com_private == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

#if defined(OCS_WITH_OPENSSL)
   cl_com_tcp_private_t *com_private = cl_com_tcp_get_private(connection);
   if (com_private->ssl_connection != nullptr) {
      delete com_private->ssl_connection;
      com_private->ssl_connection = nullptr;
   }
#endif

   /* free struct cl_com_tcp_private_t */
   sge_free(&(connection->com_private));
   connection->com_private = nullptr;
   return CL_RETVAL_OK;
}


/**
 * @brief Close and shutdown a tcp connection
 *
 * This function will shutdown and close the connection (if open) and free
 * the connection->com_private pointer for a tcp connection.
 *
 * @param connection connection pointer
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success
 *
 * @see #cl_com_close_connection
 */
int cl_com_tcp_close_connection(cl_com_connection_t **connection) {
   const cl_com_tcp_private_t *private_com = nullptr;

   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   private_com = cl_com_tcp_get_private(*connection);

   if (private_com == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   // Save the socket fd before freeing com_private (which frees the memory private_com points to).
   int sockfd = private_com->sockfd;

   // Free the SSL object BEFORE closing the socket fd.
   // The destructor calls SSL_shutdown which writes a TLS close_notify to the socket. With TLS 1.3
   // that write produces an Application Data record (type=0x17). If we close(sockfd) first, the OS
   // can immediately reuse that fd number (e.g. for the log file in another thread), and then the
   // destructor's SSL_shutdown mistakenly writes the close_notify into that unrelated file (CS-1858).
   const int retval = cl_com_tcp_free_com_private(*connection);

   // Now close the TCP socket (after SSL_shutdown has completed and ssl_connection is freed).
   if (sockfd >= 0) {
      CL_LOG(CL_LOG_INFO, "closing connection");
      shutdown(sockfd, 2);
      close(sockfd);
   }

   return retval;
}

#if defined(OCS_WITH_OPENSSL)
// check if a SSL_write call needs to be repeated due to SSL_ERROR_WANT_READ or SSL_ERROR_WANT_WRITE
/** @brief Does the last write have to be repeated?
 *
 * Only meaningful when the TCP framework is carrying a TLS connection: an
 * `SSL_write()` may have to be reissued with the identical buffer.
 *
 * @param connection the connection
 * @return true when the write must be repeated unchanged
 */
bool cl_com_tcp_write_repeat_required(cl_com_connection_t *connection) {
   bool ret = false;

   cl_com_tcp_private_t *private_com = cl_com_tcp_get_private(connection);
   if (private_com != nullptr &&
       private_com->ssl_connection != nullptr &&
       private_com->ssl_connection->repeat_write_required()) {
      ret = true;
   }

   return ret;
}
#endif

/** @brief Write to a connection over TCP
 * @param connection the connection
 * @param message the bytes
 * @param size how many
 * @param only_one_write when set, do a single write rather than looping;
 *        receives how many bytes went out
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_tcp_write(cl_com_connection_t *connection, cl_byte_t *message, ssize_t size,
                     unsigned long *only_one_write) {
   cl_com_tcp_private_t *private_com = nullptr;
   ssize_t data_written = 0;
   int my_errno;

   if (message == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no message to write");
      return CL_RETVAL_PARAMS;
   }

   if (only_one_write == nullptr) {
      CL_LOG(CL_LOG_ERROR, "only_one_write is nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection object");
      return CL_RETVAL_PARAMS;
   }

   private_com = cl_com_tcp_get_private(connection);
   if (private_com == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   if (size == 0) {
      CL_LOG(CL_LOG_ERROR, "data size is zero");
      return CL_RETVAL_PARAMS;
   }

   if (private_com->sockfd < 0) {
      CL_LOG(CL_LOG_ERROR, "no file descriptor");
      return CL_RETVAL_PARAMS;
   }

   if (size > CL_DEFINE_MAX_MESSAGE_LENGTH) {
      CL_LOG_INT(CL_LOG_ERROR, "data to write is > max message length =", CL_DEFINE_MAX_MESSAGE_LENGTH);
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MAX_READ_SIZE, nullptr);
      return CL_RETVAL_MAX_READ_SIZE;
   }

   // We use either the SSL_write() call from OpenSSL,
   // or we do a write() directly on the socket.
#if defined(OCS_WITH_OPENSSL)
   if (private_com->ssl_connection != nullptr) {
      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      data_written = private_com->ssl_connection->write((char *)message, size, &dstr_error);
      if (data_written < 0) {
         CL_LOG_STR(CL_LOG_ERROR, "ssl write error:", sge_dstring_get_string(&dstr_error));
         return CL_RETVAL_SEND_ERROR;
      }
   } else
#endif
   {
      errno = 0;
      data_written = write(private_com->sockfd, message, size);
      my_errno = errno;
      if (data_written < 0) {
         if (my_errno != EWOULDBLOCK && my_errno != EAGAIN && my_errno != EINTR) {
            if (my_errno == EPIPE) {
               CL_LOG_INT(CL_LOG_ERROR, "pipe error errno:", my_errno);
               return CL_RETVAL_PIPE_ERROR;
            }
            CL_LOG_INT(CL_LOG_ERROR, "send error errno:", my_errno);
            return CL_RETVAL_SEND_ERROR;
         } else {
            CL_LOG_INT(CL_LOG_INFO, "send error errno:", my_errno);
            data_written = 0;
         }
      }
   }

   *only_one_write = data_written;
   if (data_written != size) {
      struct timeval now;

      gettimeofday(&now, nullptr);
      if (now.tv_sec >= connection->write_buffer_timeout_time) {
         CL_LOG(CL_LOG_ERROR, "send timeout error");
         return CL_RETVAL_SEND_TIMEOUT;
      }
      return CL_RETVAL_UNCOMPLETE_WRITE;
   }
   return CL_RETVAL_OK;
}

/** @brief Read from a connection over TCP
 * @param connection the connection
 * @param message buffer to read into
 * @param size how many bytes are wanted
 * @param only_one_read when set, do a single read rather than looping;
 *        receives how many bytes came in
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_com_tcp_read(cl_com_connection_t *connection, cl_byte_t *message, ssize_t size, unsigned long *only_one_read) {
   cl_com_tcp_private_t *private_com = nullptr;
   ssize_t data_read = 0;
   int my_errno;

   if (message == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no message buffer");
      return CL_RETVAL_PARAMS;
   }

   if (only_one_read == nullptr) {
      CL_LOG(CL_LOG_ERROR, "only_one_read is nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection object");
      return CL_RETVAL_PARAMS;
   }

   private_com = cl_com_tcp_get_private(connection);
   if (private_com == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   if (private_com->sockfd < 0) {
      CL_LOG(CL_LOG_ERROR, "no file descriptor");
      return CL_RETVAL_PARAMS;
   }


   if (size == 0) {
      CL_LOG(CL_LOG_ERROR, "no data size");
      return CL_RETVAL_PARAMS;
   }

   if (size > CL_DEFINE_MAX_MESSAGE_LENGTH) {
      CL_LOG_INT(CL_LOG_ERROR, "data to read is > max message length =", CL_DEFINE_MAX_MESSAGE_LENGTH);
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MAX_READ_SIZE, nullptr);
      return CL_RETVAL_MAX_READ_SIZE;
   }

#if defined(OCS_WITH_OPENSSL)
   if (private_com->ssl_connection != nullptr) {
      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      data_read = private_com->ssl_connection->read((char *)message, size, &dstr_error);
      if (data_read < 0) {
         CL_LOG_STR(CL_LOG_ERROR, "ssl read error:", sge_dstring_get_string(&dstr_error));
         return CL_RETVAL_READ_ERROR;
      }
      // Data read > 0 means OK: We read some data.
      // Data read == 0 is also OK: It means that the socked became ready for read to handle
      // SSL protocol data. There was no application data.
   } else
#endif
   {
      errno = 0;
      data_read = read(private_com->sockfd, message, size);
      my_errno = errno;
      if (data_read <= 0) {
         if (my_errno != EWOULDBLOCK && my_errno != EAGAIN && my_errno != EINTR && my_errno != 0) {
            if (my_errno == EPIPE) {
               CL_LOG_INT(CL_LOG_ERROR, "pipe error (only_one_read != nullptr) errno:", my_errno);
               return CL_RETVAL_PIPE_ERROR;
            }
            CL_LOG_INT(CL_LOG_ERROR, "receive error (only_one_read != nullptr) errno:", my_errno);
            return CL_RETVAL_READ_ERROR;
         } else {
            if (data_read == 0) {
               /* this should only happen if the connection is down */
               CL_LOG(CL_LOG_WARNING, "client connection disconnected");
               return CL_RETVAL_READ_ERROR;
            }
            CL_LOG_INT(CL_LOG_INFO, "receive error errno:", my_errno);
            data_read = 0;
         }
      }
   }

   *only_one_read = data_read;
   if (data_read != size) {
      struct timeval now;
      gettimeofday(&now, nullptr);
      /* a read_buffer_timeout_time of 0 means no timeout, the connection is idle */
      if (connection->read_buffer_timeout_time != 0 &&
          now.tv_sec >= connection->read_buffer_timeout_time) {
         return CL_RETVAL_READ_TIMEOUT;
      }
      return CL_RETVAL_UNCOMPLETE_READ;
   }
   return CL_RETVAL_OK;
}

/** @brief Read the length prefix over TCP
 * @param connection the connection
 * @param only_one_read when set, do a single read rather than looping;
 *        receives how many bytes came in
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_com_tcp_read_GMSH(cl_com_connection_t *connection, unsigned long *only_one_read) {
   int retval = CL_RETVAL_OK;
   unsigned long data_read = 0;
   unsigned long processed_data = 0;

   if (connection == nullptr || only_one_read == nullptr) {
      CL_LOG(CL_LOG_ERROR, "parameters not initalized");
      return CL_RETVAL_PARAMS;
   }

   /* first read size of gmsh header without data */
   if (connection->data_read_buffer_pos < CL_GMSH_MESSAGE_SIZE) {
      data_read = 0;
      retval = cl_com_tcp_read(connection,
                               &(connection->data_read_buffer[connection->data_read_buffer_pos]),
                               CL_GMSH_MESSAGE_SIZE - connection->data_read_buffer_pos,
                               &data_read);
      connection->data_read_buffer_pos = connection->data_read_buffer_pos + data_read;
      *only_one_read = data_read;

      if (retval != CL_RETVAL_OK) {
         CL_LOG_STR(CL_LOG_INFO, "uncomplete read:", cl_get_error_text(retval));
         return retval;
      }
   }

   /* now read complete header */
   while (connection->data_read_buffer[connection->data_read_buffer_pos - 1] != '>' ||
          connection->data_read_buffer[connection->data_read_buffer_pos - 2] != 'h') {

      /* check buffer overflow */
      if (connection->data_read_buffer_pos >= connection->data_buffer_size) {
         CL_LOG(CL_LOG_WARNING, "buffer overflow");
         return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
      }

      data_read = 0;
      retval = cl_com_tcp_read(connection,
                               &(connection->data_read_buffer[connection->data_read_buffer_pos]),
                               1,
                               &data_read);

      connection->data_read_buffer_pos = connection->data_read_buffer_pos + data_read;
      *only_one_read = data_read;

      if (retval != CL_RETVAL_OK) {
         CL_LOG(CL_LOG_WARNING, "uncomplete read(2):");
         return retval;
      }
   }

   if (connection->data_read_buffer_pos >= connection->data_buffer_size) {
      CL_LOG(CL_LOG_WARNING, "buffer overflow (2)");
      return CL_RETVAL_STREAM_BUFFER_OVERFLOW;
   }

   connection->data_read_buffer[connection->data_read_buffer_pos] = 0;
   /* header should be now complete */
   if (strcmp((char *) &(connection->data_read_buffer[connection->data_read_buffer_pos - 7]), "</gmsh>") != 0) {
      CL_LOG(CL_LOG_WARNING, "can't find gmsh end tag");
      return CL_RETVAL_GMSH_ERROR;
   }

   /* parse header */
   retval = cl_xml_parse_GMSH(connection->data_read_buffer, connection->data_read_buffer_pos,
                              connection->read_gmsh_header, &processed_data);
   connection->data_read_buffer_processed = connection->data_read_buffer_processed + processed_data;
   if (connection->read_gmsh_header->dl == 0) {
      CL_LOG(CL_LOG_ERROR, "gmsh header has dl=0 entry");
      return CL_RETVAL_GMSH_ERROR;
   }
   if (connection->read_gmsh_header->dl > CL_DEFINE_MAX_MESSAGE_LENGTH) {
      CL_LOG(CL_LOG_ERROR, "gmsh header dl entry is larger than CL_DEFINE_MAX_MESSAGE_LENGTH");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR, nullptr);
      return CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR;
   }
   return retval;
}

static int cl_com_tcp_connection_request_handler_setup_finalize(cl_com_connection_t *connection) {
   cl_com_tcp_private_t *private_com = nullptr;
   int sockfd = 0;

   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection");
      return CL_RETVAL_PARAMS;
   }
   private_com = cl_com_tcp_get_private(connection);
   if (private_com == nullptr) {
      CL_LOG(CL_LOG_ERROR, "framework not initalized");
      return CL_RETVAL_PARAMS;
   }

   sockfd = private_com->pre_sockfd;

   if (sockfd < 0) {
      CL_LOG(CL_LOG_ERROR, "pre_sockfd not valid");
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
   if (listen(sockfd, cl_listen_backlog) != 0) {
      shutdown(sockfd, 2);
      close(sockfd);
      /* Give the number up here, not only on the success path below. The caller
       * runs this out of the poll preparation and reaches it again whenever
       * sockfd is still -1 and pre_sockfd is not, so a descriptor left behind in
       * pre_sockfd is closed once per loop from now on - and after the first one
       * the number belongs to whoever opened next. */
      private_com->pre_sockfd = -1;
      CL_LOG(CL_LOG_ERROR, "listen error");
      return CL_RETVAL_LISTEN_ERROR;
   }
   CL_LOG_INT(CL_LOG_INFO, "listening with backlog=", cl_listen_backlog);

   /* set server socked file descriptor and mark connection as service handler */
   private_com->sockfd = sockfd;

   CL_LOG(CL_LOG_INFO, "===============================");
   CL_LOG(CL_LOG_INFO, "TCP server setup done:");
   CL_LOG_INT(CL_LOG_INFO, "server fd:", private_com->sockfd);
   CL_LOG_STR(CL_LOG_INFO, "host:     ", connection->local->comp_host);
   CL_LOG_STR(CL_LOG_INFO, "component:", connection->local->comp_name);
   CL_LOG_INT(CL_LOG_INFO, "id:       ", (int) (connection->local->comp_id));
   CL_LOG(CL_LOG_INFO, "===============================");
   return CL_RETVAL_OK;
}


/**
 * @brief Bind tcp/ip socket
 *
 * This function creates a new stream socket and sets SO_REUSEADDR socket
 * option. After that the socket is bind to the server_port. A final listen
 * enables connection requests on that socket.
 *
 * @param connection pointer to connection
 * @param only_prepare_service bind but do not listen yet, which is how
 *        #CL_COMMLIB_DELAYED_LISTEN defers accepting
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success
 *
 * @see #cl_com_tcp_connection_request_handler, #cl_com_tcp_connection_request_handler_cleanup
 */
int cl_com_tcp_connection_request_handler_setup(cl_com_connection_t *connection, bool only_prepare_service) {
   int sockfd = 0;
   struct sockaddr_in serv_addr;
   cl_com_tcp_private_t *private_com = nullptr;
   int on = 1;
   int ret;

   CL_LOG(CL_LOG_INFO, "setting up TCP request handler ...");

   if (connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection");
      return CL_RETVAL_PARAMS;
   }

   private_com = cl_com_tcp_get_private(connection);
   if (private_com == nullptr) {
      CL_LOG(CL_LOG_ERROR, "framework not initalized");
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

#if defined(OCS_WITH_OPENSSL)
   // The service connection only listens, it never has a TLS session of its own: each accepted
   // connection gets one in cl_com_tcp_connection_request_handler(). The SSL object created with
   // the connection would hold a reference to the client context until the handle is shut down.
   if (private_com->ssl_connection != nullptr) {
      delete private_com->ssl_connection;
      private_com->ssl_connection = nullptr;
   }
#endif

   if (private_com->server_port < 0) {
      CL_LOG(CL_LOG_ERROR, cl_get_error_text(CL_RETVAL_NO_PORT_ERROR));
      return CL_RETVAL_NO_PORT_ERROR;
   }

   /* create socket */
   if ((sockfd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
      CL_LOG(CL_LOG_ERROR, "could not create socket");
      return CL_RETVAL_CREATE_SOCKET;
   }

   if (sockfd < 3) {
      CL_LOG_INT(CL_LOG_WARNING, "The file descriptor is < 3. Will dup fd to be >= 3! fd value: ", sockfd);
      ret = sge_dup_fd_above_stderr(&sockfd);
      if (ret != 0) {
         CL_LOG_INT(CL_LOG_ERROR, "can't dup socket fd to be >=3, errno = %d", ret);
         shutdown(sockfd, 2);
         close(sockfd);
         sockfd = -1;
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_DUP_SOCKET_FD_ERROR,
                                           MSG_CL_COMMLIB_CANNOT_DUP_SOCKET_FD);
         return CL_RETVAL_DUP_SOCKET_FD_ERROR;
      }
      CL_LOG_INT(CL_LOG_INFO, "fd value after dup: ", sockfd);
   }

   if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, (char *) &on, sizeof(on)) != 0) {
      CL_LOG(CL_LOG_ERROR, "could not set SO_REUSEADDR");
      return CL_RETVAL_SETSOCKOPT_ERROR;
   }

   /* bind an address to socket */
   /* TODO FEATURE: we can also try to use a specified port range */
   memset((char *) &serv_addr, 0, sizeof(serv_addr));
   serv_addr.sin_port = htons(private_com->server_port);
   serv_addr.sin_family = AF_INET;
   serv_addr.sin_addr.s_addr = htonl(INADDR_ANY);

   if (bind(sockfd, (struct sockaddr *) &serv_addr, sizeof(serv_addr)) < 0) {
      shutdown(sockfd, 2);
      close(sockfd);
      CL_LOG_INT(CL_LOG_ERROR, "could not bind server socket port:", private_com->server_port);
      return CL_RETVAL_BIND_SOCKET;
   }

   if (private_com->server_port == 0) {
      socklen_t length;
      length = sizeof(serv_addr);
      /* find out assigned port number and pass it to caller */
      if (getsockname(sockfd, (struct sockaddr *) &serv_addr, &length) == -1) {
         shutdown(sockfd, 2);
         close(sockfd);
         CL_LOG_INT(CL_LOG_ERROR, "could not bind random server socket port:", private_com->server_port);
         return CL_RETVAL_BIND_SOCKET;
      }
      private_com->server_port = ntohs(serv_addr.sin_port);
      CL_LOG_INT(CL_LOG_INFO, "random server port is:", private_com->server_port);
   }

   /* if only_prepare_service is enabled we don't want to set the port into
      listen mode now, we have to do it later */
   private_com->pre_sockfd = sockfd;
   if (only_prepare_service) {
      CL_LOG_INT(CL_LOG_INFO, "service socket prepared for listen, using sockfd=", sockfd);
      return CL_RETVAL_OK;
   }

   return cl_com_tcp_connection_request_handler_setup_finalize(connection);
}


/**
 * @brief Shutdown service
 *
 * This function will shutdown a service connection, created with the
 * cl_com_tcp_connection_request_handler_setup() function. Free the connection
 * with cl_tcp_close_connection() has to be done by caller.
 *
 * @param connection Connection to shutdown
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success
 *
 * @see #cl_com_tcp_connection_request_handler, #cl_com_tcp_connection_request_handler_setup
 */
int cl_com_tcp_connection_request_handler_cleanup(cl_com_connection_t *connection) {

   cl_com_tcp_private_t *private_com = nullptr;

   CL_LOG(CL_LOG_INFO, "cleanup of request handler ...");
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   private_com = cl_com_tcp_get_private(connection);
   if (private_com == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   // the listening socket has no TLS session, see cl_com_tcp_connection_request_handler_setup()
   shutdown(private_com->sockfd, 2);
   close(private_com->sockfd);
   private_com->sockfd = -1;

   return CL_RETVAL_OK;
}

/* caller must free new_connection pointer */

/**
 * @brief Check for connection requests
 *
 * This function will do a select call for the service connection file de-
 * scriptor. If the select returns with no error the connection is accepted
 * (via accept()) and a new connection structure ( cl_com_connection_t )
 * is malloced. The new connection will get all default settings from the
 * service connection struct.
 * This function has to fill all struct information for the new connection
 * ( cl_com_connection_t type)
 *
 * @param connection pointer to service connection
 * @param new_connection receives the accepted connection; must point at nullptr
 *
 * @return CL_RETVAL_XXXX error or CL_RETVAL_OK on success an address to a new connection in new_connection parameter
 *
 * @see #cl_com_tcp_connection_request_handler_setup, #cl_com_tcp_connection_request_handler_cleanup
 */
int cl_com_tcp_connection_request_handler(cl_com_connection_t *connection, cl_com_connection_t **new_connection) {
   cl_com_connection_t *tmp_connection = nullptr;
   struct sockaddr_in cli_addr;
   int new_sfd = 0;
   int sso;
   socklen_t fromlen = 0;
   int retval;
   cl_com_tcp_private_t *private_com = nullptr;

   if (connection == nullptr || new_connection == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection or no accept connection");
      return CL_RETVAL_PARAMS;
   }

   if (*new_connection != nullptr) {
      CL_LOG(CL_LOG_ERROR, "accept connection is not free");
      return CL_RETVAL_PARAMS;
   }

   private_com = cl_com_tcp_get_private(connection);
   if (private_com == nullptr) {
      CL_LOG(CL_LOG_ERROR, "framework is not initalized");
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   if (connection->service_handler_flag != CL_COM_SERVICE_HANDLER) {
      CL_LOG(CL_LOG_ERROR, "connection is no service handler");
      return CL_RETVAL_NOT_SERVICE_HANDLER;
   }

   /* got new connect */
   fromlen = sizeof(cli_addr);
   memset((char *) &cli_addr, 0, sizeof(cli_addr));
   new_sfd = accept(private_com->sockfd, (struct sockaddr *) &cli_addr, &fromlen);
   if (new_sfd > -1) {
      char *resolved_host_name = nullptr;
      cl_com_tcp_private_t *tmp_private = nullptr;

      if (new_sfd < 3) {
         CL_LOG_INT(CL_LOG_WARNING, "The file descriptor is < 3. Will dup fd to be >= 3! fd value: ", new_sfd);
         retval = sge_dup_fd_above_stderr(&new_sfd);
         if (retval != 0) {
            CL_LOG_INT(CL_LOG_ERROR, "can't dup socket fd to be >=3, errno = %d", retval);
            shutdown(new_sfd, 2);
            close(new_sfd);
            new_sfd = -1;
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_DUP_SOCKET_FD_ERROR,
                                              MSG_CL_COMMLIB_CANNOT_DUP_SOCKET_FD);
            return CL_RETVAL_DUP_SOCKET_FD_ERROR;
         }
         CL_LOG_INT(CL_LOG_INFO, "fd value after dup: ", new_sfd);
      }

      cl_com_cached_gethostbyaddr(&(cli_addr.sin_addr), &resolved_host_name, nullptr, nullptr);
      if (resolved_host_name != nullptr) {
         CL_LOG_STR(CL_LOG_INFO, "new connection from host", resolved_host_name);
      } else {
         CL_LOG(CL_LOG_WARNING, "could not resolve incoming hostname");
      }

      /* here we can investigate more information about the client */
      /* ntohs(cli_addr.sin_port) ... */

      tmp_connection = nullptr;
      /* setup a tcp connection where autoclose is still undefined */
      if ((retval = cl_com_tcp_setup_connection(connection->handler,
                                                &tmp_connection,
                                                private_com->server_port,
                                                private_com->connect_port,
                                                connection->data_flow_type,
                                                CL_CM_AC_UNDEFINED,
                                                connection->framework_type,
                                                connection->data_format_type, connection->tcp_connect_mode, true)) != CL_RETVAL_OK) {
         cl_com_tcp_close_connection(&tmp_connection);
         if (resolved_host_name != nullptr) {
            sge_free(&resolved_host_name);
         }
         shutdown(new_sfd, 2);
         close(new_sfd);
         return retval;
      }

      /*
       * set resolved hostname of client (nullptr is valid because checks are done when
       * connection state is set to connection->connection_state = CL_CONNECTING; and
       * new connection is added to connection list)
       */
      tmp_connection->client_host_name = resolved_host_name;

      /* setup cl_com_tcp_private_t */
      tmp_private = cl_com_tcp_get_private(tmp_connection);
      if (tmp_private != nullptr) {
         tmp_private->sockfd = new_sfd;   /* fd from accept() call */
         tmp_private->connect_in_port = ntohs(cli_addr.sin_port);
      }

      // Set the socket to non-blocking before the TLS handshake: the handshake runs step by step
      // from the poll loop, see cl_com_tcp_connection_complete_accept(). On a blocking socket
      // SSL_accept() would wait in read() until the client sends its handshake.
      fcntl(new_sfd, F_SETFL, O_NONBLOCK);
      sso = 1;
#if defined(SOLARIS) && !defined(SOLARIS64)
      if (setsockopt(new_sfd, IPPROTO_TCP, TCP_NODELAY, (const char *) &sso, sizeof(int)) == -1)
#else
      if (setsockopt(new_sfd, IPPROTO_TCP, TCP_NODELAY, &sso, sizeof(int)) == -1)
#endif
      {
         CL_LOG(CL_LOG_ERROR, "could not set TCP_NODELAY");
      }

#if defined(OCS_WITH_OPENSSL)
      if (tmp_private->ssl_connection != nullptr) {
         bool ssl_ok = true;
         DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);

         // register the client socket with the OpenSSL object, the TLS handshake follows in
         // the CL_ACCEPTING state, see cl_com_tcp_connection_complete_accept()
         if (ssl_ok) {
            if (!tmp_private->ssl_connection->set_fd(new_sfd, &dstr_error)) {
               CL_LOG_STR(CL_LOG_ERROR, "could not set ssl fd", sge_dstring_get_string(&dstr_error));
               ssl_ok = false;
            }
         }

         // in case of errors: cleanup and return
         //
         // cl_com_close_connection() is the complete teardown: it frees the SSL object *before*
         // closing the socket (see CS-1858), releases client_host_name - which already owns
         // resolved_host_name at this point - and frees the connection itself. So neither an extra
         // close(new_sfd) nor a separate sge_free() belongs here; either would be a double free of
         // a descriptor or of memory.
         if (!ssl_ok) {
            cl_com_close_connection(&tmp_connection);
            return CL_RETVAL_SSL_ACCEPT_ERROR;
         }
      }
#endif

      // everything ok
      *new_connection = tmp_connection;
   }

   return CL_RETVAL_OK;
}

/**
 * @brief Checks whether a connection is encrypted with TLS.
 *
 * @param connection the connection to check
 *
 * @return true if the connection has an SSL object, i.e. it does a TLS handshake before the
 *         commlib protocol starts, false otherwise
 */
bool cl_com_tcp_uses_tls(cl_com_connection_t *connection) {
#if defined(OCS_WITH_OPENSSL)
   cl_com_tcp_private_t *private_com = cl_com_tcp_get_private(connection);
   return private_com != nullptr && private_com->ssl_connection != nullptr;
#else
   return false;
#endif
}

/**
 * @brief Continues the TLS handshake of an accepted connection.
 *
 * An accepted TLS connection stays in the CL_ACCEPTING state until its TLS handshake is
 * complete. The poll loop calls this function whenever the socket is ready. It performs one
 * handshake step and does not wait for the client, so a client which does not proceed with
 * the handshake does not block the daemon.
 *
 * When the handshake needs to send data and the socket is not writable, the function sets
 * data_write_flag, so that the poll loop also waits for the socket to become writable.
 *
 * The caller arms read_buffer_timeout_time when it adds the accepted connection to its
 * connection list. The function fails when the handshake has not completed by then.
 *
 * @param connection the accepted connection in the CL_ACCEPTING state
 *
 * @return CL_RETVAL_OK when the handshake is complete,
 *         CL_RETVAL_UNCOMPLETE_READ or CL_RETVAL_UNCOMPLETE_WRITE when the handshake has to
 *         be continued once the socket is ready,
 *         CL_RETVAL_SSL_ACCEPT_HANDSHAKE_TIMEOUT or CL_RETVAL_SSL_ACCEPT_ERROR on error
 */
int cl_com_tcp_connection_complete_accept(cl_com_connection_t *connection) {
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl_com_tcp_private_t *private_com = cl_com_tcp_get_private(connection);
   if (private_com == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

#if defined(OCS_WITH_OPENSSL)
   if (private_com->ssl_connection != nullptr) {
      connection->connection_sub_state = CL_COM_ACCEPT;

      DSTRING_STATIC(dstr_error, MAX_STRING_SIZE);
      auto result = private_com->ssl_connection->handshake(&dstr_error);
      switch (result) {
         case ocs::uti::OpenSSL::HandshakeResult::DONE:
            CL_LOG(CL_LOG_INFO, "ssl accept done");
            connection->data_write_flag = CL_COM_DATA_NOT_READY;
            break;
         case ocs::uti::OpenSSL::HandshakeResult::WANT_READ:
         case ocs::uti::OpenSSL::HandshakeResult::WANT_WRITE: {
            struct timeval now;
            gettimeofday(&now, nullptr);
            if (connection->read_buffer_timeout_time != 0 &&
                now.tv_sec >= connection->read_buffer_timeout_time) {
               CL_LOG(CL_LOG_ERROR, "ssl accept timeout");
               return CL_RETVAL_SSL_ACCEPT_HANDSHAKE_TIMEOUT;
            }
            if (result == ocs::uti::OpenSSL::HandshakeResult::WANT_WRITE) {
               connection->data_write_flag = CL_COM_DATA_READY;
               return CL_RETVAL_UNCOMPLETE_WRITE;
            }
            connection->data_write_flag = CL_COM_DATA_NOT_READY;
            return CL_RETVAL_UNCOMPLETE_READ;
         }
         case ocs::uti::OpenSSL::HandshakeResult::FAILED:
            CL_LOG_STR(CL_LOG_ERROR, "ssl accept error:", sge_dstring_get_string(&dstr_error));
            return CL_RETVAL_SSL_ACCEPT_ERROR;
      }
   }
#endif

   return CL_RETVAL_OK;
}

/*
  fill connection struct with client information
  ==============================================

  connection = connection to fill in client information for new connect
  sockfd = new connection socket file descriptor (from accept call)
*/

/**
 * @brief Get cl_com_tcp_private_t struct of a connection
 *
 * This function returns the com_private pointer of the connection and does
 * a type cast.
 *
 * @param connection tcp connection to get private struct
 *
 * @return pointer to private tcp data of tcp connection
 */
static cl_com_tcp_private_t *cl_com_tcp_get_private(cl_com_connection_t *connection) {  /* CR check */
   if (connection != nullptr) {
      return (cl_com_tcp_private_t *)connection->com_private;
   }
   return nullptr;
}

/**
 * @brief Wait with `poll()` until connections or external file descriptors are ready
 *
 * Collects the file descriptors of the connections, of the service connection and of the external descriptors of
 * the handle, waits, and sets the ready flags (`data_read_flag`, `fd_ready_for_write`). Connections with a socket
 * error are set to CL_CLOSING.
 *
 * Locks the connection list itself, the caller must not hold its lock. The list is not locked during `poll()`.
 * When the connection list cannot be locked again after `poll()`, no flag is changed and the lock error is
 * returned; when the list of external descriptors cannot be locked, they are skipped for this round.
 *
 * @param poll_handle the `poll()` arrays, reused between calls
 * @param handle the handle the connections belong to
 * @param connection_list the connections to watch
 * @param service_connection the listening socket, or nullptr
 * @param timeout_val_sec how long to wait, seconds; not used for CL_W_SELECT, which waits 5 ms
 * @param timeout_val_usec how long to wait, microseconds; not used for CL_W_SELECT
 * @param select_mode whether to watch for reading, writing or both
 *
 * @return CL_RETVAL_OK if something is ready, CL_RETVAL_SELECT_TIMEOUT, CL_RETVAL_SELECT_INTERRUPT or
 *         CL_RETVAL_SELECT_ERROR from `poll()`, CL_RETVAL_NO_SELECT_DESCRIPTORS if there is nothing to wait for,
 *         else another `CL_RETVAL_*` error code
 *
 * @see `cl_com_open_connection_request_handler()`
 */
int cl_com_tcp_open_connection_request_handler(cl_com_poll_t *poll_handle, cl_com_handle_t *handle,
                                               cl_raw_list_t *connection_list, cl_com_connection_t *service_connection,
                                               int timeout_val_sec, int timeout_val_usec,
                                               cl_select_method_t select_mode) {
   int select_back;
   cl_connection_list_elem_t *con_elem = nullptr;
   cl_com_connection_t *connection = nullptr;
   cl_com_tcp_private_t *con_private = nullptr;

   int max_fd = -1;
   int server_fd = -1;
   int retval = CL_RETVAL_UNKNOWN;
   int do_read_select = 0;
   int do_write_select = 0;
   int my_errno = 0;
   int nr_of_descriptors = 0;
   cl_connection_list_data_t *ldata = nullptr;
   int socket_error = 0;
   int get_sock_opt_error = 0;
   socklen_t socklen = sizeof(socket_error);

   struct pollfd *ufds = nullptr;
   cl_com_connection_t **ufds_con = nullptr;
   unsigned long ufds_index = 0;
   unsigned long fd_index = 0;
   int fd_offset = 2;
   struct timeval timeout;

   if (poll_handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, "poll_handle == nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (handle == nullptr) {
      CL_LOG(CL_LOG_ERROR, "handle == nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (connection_list == nullptr) {
      CL_LOG(CL_LOG_ERROR, "no connection list");
      return CL_RETVAL_PARAMS;
   }

   if (select_mode == CL_RW_SELECT || select_mode == CL_R_SELECT) {
      do_read_select = 1;
   }
   if (select_mode == CL_RW_SELECT || select_mode == CL_W_SELECT) {
      do_write_select = 1;
   }

   /* TODO (SH & CR): There seems to be something missing because the need of the low timout. */
   /* TODO Handle no yet write-ready file descriptors, that write thread does not going to sleep */
   /* TODO Remove trigger_write_thread from read thread */
   if (select_mode == CL_W_SELECT) {
      timeout.tv_sec = 0;
      timeout.tv_usec = 5 * 1000; /* 5 ms */
   } else {
      timeout.tv_sec = timeout_val_sec;
      timeout.tv_usec = timeout_val_usec;
   }

   /* lock list */
   cl::RawListLock connection_list_lock(connection_list);
   if (!connection_list_lock.ok()) {
      CL_LOG(CL_LOG_ERROR, "could not lock connection list");
      return CL_RETVAL_LOCK_ERROR;
   }

   if (connection_list->list_data == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   } else {
      ldata = (cl_connection_list_data_t *) connection_list->list_data;
   }

   /* first check if we have a poll_array of the correct size*/
   fd_offset = fd_offset + cl_raw_list_get_elem_count(handle->file_descriptor_list);
   if (poll_handle->poll_fd_count != handle->max_open_connections + fd_offset) {
      /* max_open_connections might have changed */
      int poll_return = cl_com_malloc_poll_array(poll_handle, handle->max_open_connections + fd_offset);
      if (poll_return != CL_RETVAL_OK) {
         return poll_return;
      }
   }

   /* check poll_array size */
   if (poll_handle->poll_fd_count < cl_raw_list_get_elem_count(connection_list) + fd_offset) {
      /* This should not happen, but we want to be on the save side */
      int poll_return = cl_com_malloc_poll_array(poll_handle, cl_raw_list_get_elem_count(connection_list) + fd_offset);
      CL_LOG(CL_LOG_WARNING, "max_open_connection count < current connection size - this must NOT happen!");
      if (poll_return != CL_RETVAL_OK) {
         return poll_return;
      }
   }

   /* init poll_array data */
   ufds = poll_handle->poll_array;
   ufds_con = poll_handle->poll_con;

   /* cleanup first arrays */
   ufds_con[ufds_index] = nullptr;
   memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));

   if (service_connection != nullptr && do_read_select != 0) {
      cl_com_tcp_private_t *private_com = nullptr;
      int tmp_retval = CL_RETVAL_OK;

      /* this is to come out of select when for new connections */
      if (cl_com_tcp_get_private(service_connection) == nullptr) {
         CL_LOG(CL_LOG_ERROR, "service framework is not initalized");
         return CL_RETVAL_NO_FRAMEWORK_INIT;
      }
      if (service_connection->service_handler_flag != CL_COM_SERVICE_HANDLER) {
         CL_LOG(CL_LOG_ERROR, "service connection is no service handler");
         return CL_RETVAL_NOT_SERVICE_HANDLER;
      }
      service_connection->is_read_selected = false;
      private_com = cl_com_tcp_get_private(service_connection);
      /* check if service is already in listen mode. This might happen
         when only_prepare_service was set to true at 
         cl_com_tcp_connection_request_handler_setup() */
      if (private_com->sockfd == -1 && private_com->pre_sockfd != -1) {
         /* finalize server socket setup */
         tmp_retval = cl_com_tcp_connection_request_handler_setup_finalize(service_connection);
         if (tmp_retval != CL_RETVAL_OK) {
            return tmp_retval;
         } else {
            private_com->pre_sockfd = -1;
         }
      }
      server_fd = private_com->sockfd;
      max_fd = std::max(max_fd, server_fd);

      ufds_con[ufds_index] = service_connection;
      ufds[ufds_index].fd = server_fd;
      ufds[ufds_index].events = POLLIN | POLLPRI;
      ufds_index++;
      ufds_con[ufds_index] = nullptr;
      memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
      service_connection->is_read_selected = true;
      nr_of_descriptors++;
      service_connection->data_read_flag = CL_COM_DATA_NOT_READY;
   }

   /* reset connection data_read flags */
   con_elem = cl_connection_list_get_first_elem(connection_list);
   while (con_elem) {
      connection = con_elem->connection;

      if ((con_private = cl_com_tcp_get_private(connection)) == nullptr) {
         connection_list_lock.unlock();
         CL_LOG(CL_LOG_ERROR, "no private data pointer");
         return CL_RETVAL_NO_FRAMEWORK_INIT;
      }
      if (do_read_select != 0) {
         connection->is_read_selected = false;
      }
      if (do_write_select != 0) {
         connection->is_write_selected = false;
      }

      if (con_private->sockfd >= 0) {
         switch (connection->framework_type) {
            case CL_CT_TCP:
            case CL_CT_SSL_TLS: {
               switch (connection->connection_state) {
                  case CL_CLOSING:
                     if (connection->connection_sub_state != CL_COM_SHUTDOWN_DONE) {
                        if (do_read_select != 0) {
                           ufds[ufds_index].fd = con_private->sockfd;
                           ufds[ufds_index].events = POLLIN | POLLPRI;
                           ufds_con[ufds_index] = connection;
                           connection->is_read_selected = true;
                           max_fd = std::max(max_fd, con_private->sockfd);
                           nr_of_descriptors++;
                           connection->data_read_flag = CL_COM_DATA_NOT_READY;
                        }
                        if (connection->data_write_flag == CL_COM_DATA_READY && do_write_select != 0) {
                           /* this is to come out of select when data is ready to write */
                           ufds[ufds_index].fd = con_private->sockfd;
                           ufds[ufds_index].events |= POLLOUT;
                           ufds_con[ufds_index] = connection;
                           connection->is_write_selected = true;
                           max_fd = std::max(max_fd, con_private->sockfd);
                           connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                        }

                        if (ufds[ufds_index].events) {
                           ufds_index++;
                           ufds_con[ufds_index] = nullptr;
                           memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
                        }
                     }
                     break;
                  case CL_CONNECTED:
                     if (connection->connection_sub_state != CL_COM_DONE) {
                        if (do_read_select != 0) {
                           ufds[ufds_index].fd = con_private->sockfd;
                           ufds[ufds_index].events = POLLIN | POLLPRI;
                           ufds_con[ufds_index] = connection;
                           connection->is_read_selected = true;
                           max_fd = std::max(max_fd, con_private->sockfd);
                           nr_of_descriptors++;
                           connection->data_read_flag = CL_COM_DATA_NOT_READY;
                        }
                        if (connection->data_write_flag == CL_COM_DATA_READY && do_write_select != 0) {
                           /* this is to come out of select when data is ready to write */
                           ufds[ufds_index].fd = con_private->sockfd;
                           ufds[ufds_index].events |= POLLOUT;
                           ufds_con[ufds_index] = connection;
                           connection->is_write_selected = true;
                           max_fd = std::max(max_fd, con_private->sockfd);
                           connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                        }

                        if (ufds[ufds_index].events) {
                           ufds_index++;
                           ufds_con[ufds_index] = nullptr;
                           memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
                        }
                     }
                     break;
                  case CL_ACCEPTING:
                     // TLS handshake, see cl_com_tcp_connection_complete_accept(): wait for data
                     // from the client, and for a writable socket only when the handshake has
                     // data to send - the same as for the commlib protocol in CL_CONNECTING
                  case CL_CONNECTING:
                     if (do_read_select != 0) {
                        ufds[ufds_index].fd = con_private->sockfd;
                        ufds[ufds_index].events = POLLIN | POLLPRI;
                        ufds_con[ufds_index] = connection;
                        connection->is_read_selected = true;
                        max_fd = std::max(max_fd, con_private->sockfd);
                        nr_of_descriptors++;
                        connection->data_read_flag = CL_COM_DATA_NOT_READY;
                     }
                     if (connection->data_write_flag == CL_COM_DATA_READY && do_write_select != 0) {
                        /* this is to come out of select when data is ready to write */
                        ufds[ufds_index].fd = con_private->sockfd;
                        ufds[ufds_index].events |= POLLOUT;
                        ufds_con[ufds_index] = connection;
                        connection->is_write_selected = true;
                        max_fd = std::max(max_fd, con_private->sockfd);
                        connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                     }

                     if (ufds[ufds_index].events) {
                        ufds_index++;
                        ufds_con[ufds_index] = nullptr;
                        memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
                     }
                     break;
                  case CL_OPENING:
                     CL_LOG_STR(CL_LOG_DEBUG, "connection_sub_state:", cl_com_get_connection_sub_state(connection));
                     switch (connection->connection_sub_state) {
                        case CL_COM_OPEN_INIT:
                        case CL_COM_OPEN_CONNECT: {
                           if (do_read_select != 0) {
                              connection->data_read_flag = CL_COM_DATA_READY;
                           }
                           break;
                        }
                        case CL_COM_OPEN_CONNECTED:
                        case CL_COM_OPEN_CONNECT_IN_PROGRESS: {
                           if (do_read_select != 0) {
                              ufds[ufds_index].fd = con_private->sockfd;
                              ufds[ufds_index].events = POLLIN | POLLPRI;
                              ufds_con[ufds_index] = connection;
                              connection->is_read_selected = true;
                              max_fd = std::max(max_fd, con_private->sockfd);
                              nr_of_descriptors++;
                              connection->data_read_flag = CL_COM_DATA_NOT_READY;
                           }
                           if (do_write_select != 0) {
                              ufds[ufds_index].fd = con_private->sockfd;
                              ufds[ufds_index].events |= POLLOUT;
                              ufds_con[ufds_index] = connection;
                              connection->is_write_selected = true;
                              max_fd = std::max(max_fd, con_private->sockfd);
                              connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                              connection->data_write_flag = CL_COM_DATA_READY;
                           }
                           if (ufds[ufds_index].events) {
                              ufds_index++;
                              ufds_con[ufds_index] = nullptr;
                              memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
                           }
                           break;
                        }
                        case CL_COM_OPEN_SSL_CONNECT: {
                           // TLS handshake, see cl_com_tcp_open_connection(): wait for data from
                           // the server, and for a writable socket only when the handshake has
                           // data to send
                           if (do_read_select != 0) {
                              ufds[ufds_index].fd = con_private->sockfd;
                              ufds[ufds_index].events = POLLIN | POLLPRI;
                              ufds_con[ufds_index] = connection;
                              connection->is_read_selected = true;
                              max_fd = MAX(max_fd, con_private->sockfd);
                              nr_of_descriptors++;
                              connection->data_read_flag = CL_COM_DATA_NOT_READY;
                           }
                           if (connection->data_write_flag == CL_COM_DATA_READY &&
                               do_write_select != 0) {
                              ufds[ufds_index].fd = con_private->sockfd;
                              ufds[ufds_index].events |= POLLOUT;
                              ufds_con[ufds_index] = connection;
                              connection->is_write_selected = true;
                              max_fd = MAX(max_fd, con_private->sockfd);
                              connection->fd_ready_for_write = CL_COM_DATA_NOT_READY;
                           }
                           if (ufds[ufds_index].events) {
                              ufds_index++;
                              ufds_con[ufds_index] = nullptr;
                              memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
                           }
                           break;
                        }
                        default:
                           break;
                     }
                     break;
                  case CL_DISCONNECTED:
                     break;
               }
               break;
            }
            case CL_CT_UNDEFINED: {
               CL_LOG_STR(CL_LOG_WARNING, "ignoring unexpected connection type:",
                          cl_com_get_framework_type(connection));
            }
         }
      }
      con_elem = cl_connection_list_get_next_elem(con_elem);
   }

   /* add the external file descriptors to the FD_SETS */
   if (handle->file_descriptor_list != nullptr) {
      cl_fd_list_elem_t *elem = nullptr;
      cl::RawListLock fd_list_lock(handle->file_descriptor_list);
      if (!fd_list_lock.ok()) {
         // the external descriptors are left out of this poll() round
         CL_LOG_STR(CL_LOG_ERROR, "cannot lock file descriptor list:", cl_get_error_text(fd_list_lock.error()));
      }
      elem = fd_list_lock.ok() ? cl_fd_list_get_first_elem(handle->file_descriptor_list) : nullptr;
      /* TODO(SH): Use memsetting like in the sceanrio above */
      while (elem) {
         if (do_read_select == 1 || do_write_select == 1) {
            ufds[ufds_index].fd = elem->data->fd;
            if (do_read_select == 1) {
               ufds[ufds_index].events |= POLLIN | POLLPRI;
            }
            if (do_write_select == 1) {
               if (elem->data->ready_for_writing) {
                  ufds[ufds_index].events |= POLLOUT;
               }
            }
            max_fd = std::max(max_fd, elem->data->fd);
            ufds_index++;
            ufds_con[ufds_index] = nullptr;
            memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
            nr_of_descriptors++;
         }

         elem = cl_fd_list_get_next_elem(elem);
      }
   }

   /* we don't have any file descriptor for select(), find out why: */
   if (max_fd == -1) {
      CL_LOG_INT(CL_LOG_INFO, "max fd =", max_fd);
/* TODO: remove CL_W_SELECT and CL_R_SELECT handling and use one handling for 
         CL_W_SELECT, CL_R_SELECT and CL_RW_SELECT ? */
      if (select_mode == CL_W_SELECT) {
         /* return immediate for only write select ( only called by write thread) */
         connection_list_lock.unlock();
         CL_LOG(CL_LOG_INFO, "returning, because of no select descriptors (CL_W_SELECT)");
         return CL_RETVAL_NO_SELECT_DESCRIPTORS;
      } else {

         /* (only when not multithreaded): 
          *    don't return immediately when the last call to this function was also
          *    with no possible descriptors! ( which may be caused by a not connectable service )
          *    This must be done to prevent the application to poll endless ( with 100% CPU usage)
          *
          *    we have no file descriptors, but we do a select with standard timeout
          *    because we don't want to overload the cpu by endless trigger() calls 
          *    from application when there is no connection client 
          *    (no descriptors part 1)
          *
          *    we have a handler of the connection list, try to find out if 
          *    this is the first call without guilty file descriptors 
          */
         if (ldata->select_not_called_count < 3) {
            CL_LOG_INT(CL_LOG_INFO, "no usable file descriptor for select() call nr.:", ldata->select_not_called_count);
            ldata->select_not_called_count += 1;
            connection_list_lock.unlock();
            return CL_RETVAL_NO_SELECT_DESCRIPTORS;
         } else {
            CL_LOG(CL_LOG_WARNING, "no usable file descriptors (repeated!) - select() will be used for wait");
            ldata->select_not_called_count = 0;
            CL_LOG(CL_LOG_INFO, "no select descriptors");
            connection_list_lock.unlock();
            sge_sleep(timeout.tv_sec, timeout.tv_usec);
            return CL_RETVAL_NO_SELECT_DESCRIPTORS;
         }
      }
   }


   /* TODO: Fix this problem (multithread mode):
    *       find a way to wake up select when a new connection was added by another thread
    *       (perhaps with dummy read file descriptor)
    */
   if (nr_of_descriptors != ldata->last_nr_of_descriptors &&
       nr_of_descriptors == 1 && service_connection != nullptr && do_read_select != 0) {
      /* This is to return as fast as possible if this connection has a service and
          a client was disconnected */

      /* a connection is done, and no more connections (beside service connection itself) is alive,
         return to application as fast as possible, don't wait for a new connect */
      ldata->last_nr_of_descriptors = nr_of_descriptors;
      connection_list_lock.unlock();
      CL_LOG(CL_LOG_INFO, "last connection closed");
      retval = CL_RETVAL_NO_SELECT_DESCRIPTORS;
   } else {

      ldata->last_nr_of_descriptors = nr_of_descriptors;

      connection_list_lock.unlock();

      errno = 0;
      select_back = poll(ufds, ufds_index, timeout.tv_sec * 1000 + timeout.tv_usec / 1000);
      my_errno = errno;

      switch (select_back) {
         case -1: {
            /*
             * poll() and select() set errno to EINTR if interrupted
             */
            if (my_errno == EINTR) {
               CL_LOG(CL_LOG_WARNING, "select interrupted (errno=EINTR)");
               retval = CL_RETVAL_SELECT_INTERRUPT;
               break;
            }

            CL_LOG_STR(CL_LOG_ERROR, "select error", strerror(my_errno));
            retval = CL_RETVAL_SELECT_ERROR;

            /*
             * 1) select() set errno to EBADF for not valid file descriptors
             * 2) poll() and select() set errno to EINVAL for file descriptors that are
             *    > OPEN_MAX or FD_SETSIZE
             * => In both cases we check the filedescriptors with get_sock_opt()
             */
            if (my_errno == EBADF || my_errno == EINVAL) {
               if (my_errno == EBADF) {
                  CL_LOG(CL_LOG_WARNING, "errno=EBADF, checking file descriptors");
               } else {
                  CL_LOG(CL_LOG_WARNING, "errno=EINVAL, checking file descriptors");
               }
               /* now check all file descriptors and close those which errors */
               if (connection_list_lock.lock() != CL_RETVAL_OK) {
                  // the connections are not checked in this round
                  CL_LOG(CL_LOG_ERROR, "could not lock connection list");
               }
               con_elem =
                  connection_list_lock.owns_lock() ? cl_connection_list_get_first_elem(connection_list) : nullptr;
               while (con_elem) {
                  connection = con_elem->connection;
                  con_private = cl_com_tcp_get_private(connection);
                  socket_error = 0;
#if defined(SOLARIS) && !defined(SOLARIS64)
                  get_sock_opt_error = getsockopt(con_private->sockfd,SOL_SOCKET, SO_ERROR, (void*)&socket_error, &socklen);
#else
                  get_sock_opt_error = getsockopt(con_private->sockfd, SOL_SOCKET, SO_ERROR, &socket_error, &socklen);
#endif
                  if (socket_error != 0 || get_sock_opt_error != 0) {
                     /* getsockopt() itself can fail. socket_error is then left untouched at 0 and
                      * strerror(0) reads "Success", so the message claims success while a connection
                      * is being closed because of an error, and the real reason is lost. In that case
                      * errno belongs to getsockopt(); nothing has overwritten it yet, because only
                      * assignments stand between the call and this point. */
                     const int reported_error = (get_sock_opt_error != 0) ? errno : socket_error;
                     connection->connection_state = CL_CLOSING;
                     connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                     CL_LOG_STR(CL_LOG_ERROR, "select() or poll() - socket error is: ", strerror(reported_error));
                     cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR, strerror(reported_error));

                     if (connection->remote != nullptr &&
                         connection->remote->comp_host != nullptr &&
                         connection->remote->comp_name != nullptr) {
                        char tmp_string[1024];
                        snprintf(tmp_string, 1024, MSG_CL_COMMLIB_CLOSING_SSL,
                                 connection->remote->comp_host,
                                 connection->remote->comp_name,
                                 connection->remote->comp_id);
                        CL_LOG_STR(CL_LOG_ERROR, "select error:", tmp_string);
                        cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR, tmp_string);
                     }
                  }
                  con_elem = cl_connection_list_get_next_elem(con_elem);
               } /* while */
               connection_list_lock.unlock();
               /* look for a broken external file descriptor call its callback function and remove it afterwards */
               if (handle->file_descriptor_list != nullptr) {
                  cl_fd_list_elem_t *elem = nullptr;
                  cl::RawListLock fd_list_lock(handle->file_descriptor_list);
                  if (!fd_list_lock.ok()) {
                     // the broken external descriptors stay registered until the next round
                     CL_LOG_STR(CL_LOG_ERROR, "cannot lock file descriptor list:",
                                cl_get_error_text(fd_list_lock.error()));
                  }
                  for (fd_index = 0; fd_list_lock.ok() && fd_index < ufds_index; fd_index++) {
                     if (ufds_con[fd_index] != nullptr) {
                        continue;
                     }
                     if (ufds[fd_index].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                        elem = cl_fd_list_get_first_elem(handle->file_descriptor_list);
                        while (elem) {
                           if (elem->data->fd == ufds[fd_index].fd) {
                              elem->data->callback(elem->data->fd,
                                                   elem->data->read_ready,
                                                   elem->data->write_ready,
                                                   elem->data->user_data,
                                                   ufds[fd_index].revents);
                              cl_fd_list_unregister_fd(handle->file_descriptor_list, elem, 0);
                              break;
                           }
                           elem = cl_fd_list_get_next_elem(elem);
                        }
                     }
                  }
               }
               break;
            }
            CL_LOG_INT(CL_LOG_WARNING, "unexpected errno value: ", (int) my_errno);
            break;
         }
         case 0:
            CL_LOG(CL_LOG_INFO, "----->>>>>>>>>>> poll() timeout <<<<<<<<<<<<<<<<<---");
            retval = CL_RETVAL_SELECT_TIMEOUT;
            break;
         default:
         {
            if (connection_list_lock.lock() != CL_RETVAL_OK) {
               // without the lock no flag of a connection may be changed
               CL_LOG(CL_LOG_ERROR, "could not lock connection list");
               return connection_list_lock.error();
            }
            /* now set the read flags for connections where data is available */
            for (fd_index = 0; fd_index < ufds_index; fd_index++) {
               connection = ufds_con[fd_index];
               if (connection != nullptr) {
                  if (do_read_select != 0) {
                     if (ufds[fd_index].revents & (POLLIN | POLLPRI)) {
                        connection->data_read_flag = CL_COM_DATA_READY;
                     }
                     connection->is_read_selected = false;
                  }
                  if (do_write_select != 0) {
                     if (ufds[fd_index].revents & POLLOUT) {
                        connection->fd_ready_for_write = CL_COM_DATA_READY;
                     }
                     connection->is_write_selected = false;
                  }

                  /* Do we have poll errors ? */
                  if ((ufds[fd_index].revents & (POLLERR | POLLHUP | POLLNVAL)) && connection != service_connection) {
                     if (ufds[fd_index].revents & POLLNVAL) {
                        CL_LOG_INT(CL_LOG_WARNING, "poll() revents POLLNVAL is set - checking file descriptor: ",
                                   (int) ufds[fd_index].fd);
                     }
                     if (ufds[fd_index].revents & POLLERR) {
                        CL_LOG_INT(CL_LOG_WARNING, "poll() revents POLLERR is set - checking file descriptor: ",
                                   (int) ufds[fd_index].fd);
                     }
                     if (ufds[fd_index].revents & POLLHUP) {
                        CL_LOG_INT(CL_LOG_WARNING, "poll() revents POLLHUP is set - checking file descriptor: ",
                                   (int) ufds[fd_index].fd);
                     }
                     /* check the connection */
                     con_private = cl_com_tcp_get_private(connection);
                     socket_error = 0;
#if defined(SOLARIS) && !defined(SOLARIS64)
                     get_sock_opt_error = getsockopt(con_private->sockfd,SOL_SOCKET, SO_ERROR, (void*)&socket_error, &socklen);
#else
                     get_sock_opt_error = getsockopt(con_private->sockfd, SOL_SOCKET, SO_ERROR, &socket_error,
                                                     &socklen);
#endif
                     if (socket_error != 0 || get_sock_opt_error != 0) {
                        /* getsockopt() itself can fail. socket_error is then left untouched at 0 and
                         * strerror(0) reads "Success", so the message claims success while a connection
                         * is being closed because of an error, and the real reason is lost. In that case
                         * errno belongs to getsockopt(); nothing has overwritten it yet, because only
                         * assignments stand between the call and this point. */
                        const int reported_error = (get_sock_opt_error != 0) ? errno : socket_error;
                        connection->connection_state = CL_CLOSING;
                        connection->connection_sub_state = CL_COM_DO_SHUTDOWN;
                        CL_LOG_STR(CL_LOG_ERROR, "socket error: ", strerror(reported_error));
                        cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR, strerror(reported_error));
                        if (connection->remote != nullptr &&
                            connection->remote->comp_host != nullptr &&
                            connection->remote->comp_name != nullptr) {
                           char tmp_string[1024];
                           snprintf(tmp_string, 1024, MSG_CL_COMMLIB_CLOSING_SSL,
                                    connection->remote->comp_host,
                                    connection->remote->comp_name,
                                    connection->remote->comp_id);
                           CL_LOG_STR(CL_LOG_ERROR, "poll() revents error:", tmp_string);
                           cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR, tmp_string);
                        }
                     }
                  }
               }
               /* look for external file descriptors and set its ready flags */
               if (handle->file_descriptor_list != nullptr) {
                  cl_fd_list_elem_t *elem = nullptr;
                  cl::RawListLock fd_list_lock(handle->file_descriptor_list);
                  if (!fd_list_lock.ok()) {
                     // the ready flags of the external descriptors keep their old values
                     CL_LOG_STR(CL_LOG_ERROR, "cannot lock file descriptor list:",
                                cl_get_error_text(fd_list_lock.error()));
                  }
                  elem = fd_list_lock.ok() ? cl_fd_list_get_first_elem(handle->file_descriptor_list) : nullptr;
                  while (elem) {
                     if (elem->data->fd == ufds[fd_index].fd) {
                        if (do_read_select == 1) {
                           if (ufds[fd_index].revents & (POLLIN | POLLPRI)) {
                              elem->data->read_ready = true;
                           } else {
                              elem->data->read_ready = false;
                           }
                        }
                        if (do_write_select == 1) {
                           if (ufds[fd_index].revents & POLLOUT) {
                              elem->data->write_ready = true;
                           } else {
                              elem->data->write_ready = false;
                           }
                        }
                     }
                     elem = cl_fd_list_get_next_elem(elem);
                  }
               }
            }
            connection_list_lock.unlock();
            return CL_RETVAL_OK; /* OK - done */
         } /* default */
      } /* switch */
   }
   /* 
    * reset all is_XXXXX_selected flags for the connection
    */
   if (connection_list_lock.lock() != CL_RETVAL_OK) {
      // without the lock no flag of a connection may be changed
      CL_LOG(CL_LOG_ERROR, "could not lock connection list");
      return connection_list_lock.error();
   }
   for (fd_index = 0; fd_index < ufds_index; fd_index++) {
      connection = ufds_con[fd_index];
      if (connection != nullptr) {
         if (do_read_select != 0) {
            connection->is_read_selected = false;
         }
         if (do_write_select != 0) {
            connection->is_write_selected = false;
         }
      }
   }
   connection_list_lock.unlock();

   return retval;
}
