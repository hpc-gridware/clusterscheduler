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
#include <string>

#include <netinet/tcp.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <netinet/in.h>

#include <sys/poll.h>

#include "comm/cl_tcp_framework.h"
#include "comm/cl_communication.h"
#include "comm/cl_commlib.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_FdList.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_TcpConnection.h"
#include "comm/msg_commlib.h"

#include "uti/ocs_Alloc.h"
#include "uti/sge_log.h"
#include "uti/sge_os.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_strerror.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_or_null.h"
#include "uti/ocs_string_format.h"

static int cl_com_tcp_connection_request_handler_setup_finalize(cl_com_connection_t *connection);

/** @brief Make the prepared socket of a service handler listen and take it as the server socket
 *
 * @param connection the service handler connection, its pre_sockfd is bound already
 * @return #CL_RETVAL_OK, #CL_RETVAL_PARAMS for a missing connection, framework data or socket,
 *         #CL_RETVAL_LISTEN_ERROR when listen() fails; the socket is closed then
 */
static int cl_com_tcp_connection_request_handler_setup_finalize(cl_com_connection_t *connection) {
   ocs::comm::TcpConnection *private_com = nullptr;
   int sockfd = 0;

   if (connection == nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "no connection");
      return CL_RETVAL_PARAMS;
   }
   private_com = connection->tcp.get();
   if (private_com == nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "framework not initalized");
      return CL_RETVAL_PARAMS;
   }

   sockfd = private_com->pre_sockfd;

   if (sockfd < 0) {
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
   if (listen(sockfd, cl_listen_backlog) != 0) {
      shutdown(sockfd, 2);
      close(sockfd);
      /* Give the number up here, not only on the success path below. The caller
       * runs this out of the poll preparation and reaches it again whenever
       * sockfd is still -1 and pre_sockfd is not, so a descriptor left behind in
       * pre_sockfd is closed once per loop from now on - and after the first one
       * the number belongs to whoever opened next. */
      private_com->pre_sockfd = -1;
      DPRINTF_LAYER(COMMT_LAYER, "listen error");
      return CL_RETVAL_LISTEN_ERROR;
   }
   DPRINTF_LAYER(COMMT_LAYER, "listening with backlog= %d", cl_listen_backlog);

   /* set server socked file descriptor and mark connection as service handler */
   private_com->sockfd = sockfd;

   DPRINTF_LAYER(COMMT_LAYER, "===============================");
   DPRINTF_LAYER(COMMT_LAYER, "TCP server setup done:");
   DPRINTF_LAYER(COMMT_LAYER, "server fd: %d", private_com->sockfd);
   DPRINTF_LAYER(COMMT_LAYER, "host: %s", connection->local->comp_host.c_str());
   DPRINTF_LAYER(COMMT_LAYER, "component: %s", connection->local->comp_name.c_str());
   DPRINTF_LAYER(COMMT_LAYER, "id: %d", (int) (connection->local->comp_id));
   DPRINTF_LAYER(COMMT_LAYER, "===============================");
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
   ocs::comm::TcpConnection *private_com = nullptr;
   int on = 1;
   int ret;

   DPRINTF_LAYER(COMMT_LAYER, "setting up TCP request handler ...");

   if (connection == nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "no connection");
      return CL_RETVAL_PARAMS;
   }

   private_com = connection->tcp.get();
   if (private_com == nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "framework not initalized");
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

#if defined(OCS_WITH_OPENSSL)
   // The service connection only listens, it never has a TLS session of its own: each accepted
   // connection gets one in cl_com_tcp_connection_request_handler(). The SSL object created with
   // the connection would hold a reference to the client context until the handle is shut down.
   private_com->ssl_connection.reset();
#endif

   if (private_com->server_port < 0) {
      DPRINTF_LAYER(COMMT_LAYER, "%s", cl_get_error_text(CL_RETVAL_NO_PORT_ERROR));
      return CL_RETVAL_NO_PORT_ERROR;
   }

   /* create socket */
   if ((sockfd = socket(AF_INET, SOCK_STREAM, 0)) < 0) {
      DPRINTF_LAYER(COMMT_LAYER, "could not create socket");
      return CL_RETVAL_CREATE_SOCKET;
   }

   if (sockfd < 3) {
      DPRINTF_LAYER(COMMT_LAYER, "The file descriptor is < 3. Will dup fd to be >= 3! fd value: %d", sockfd);
      ret = sge_dup_fd_above_stderr(&sockfd);
      if (ret != 0) {
         DPRINTF_LAYER(COMMT_LAYER, "can't dup socket fd to be >=3, errno = %d", ret);
         shutdown(sockfd, 2);
         close(sockfd);
         sockfd = -1;
         cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_DUP_SOCKET_FD_ERROR,
                                           MSG_CL_COMMLIB_CANNOT_DUP_SOCKET_FD);
         return CL_RETVAL_DUP_SOCKET_FD_ERROR;
      }
      DPRINTF_LAYER(COMMT_LAYER, "fd value after dup: %d", sockfd);
   }

   if (setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, (char *) &on, sizeof(on)) != 0) {
      DPRINTF_LAYER(COMMT_LAYER, "could not set SO_REUSEADDR");
      shutdown(sockfd, 2);
      close(sockfd);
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
      DPRINTF_LAYER(COMMT_LAYER, "could not bind server socket port: %d", private_com->server_port);
      return CL_RETVAL_BIND_SOCKET;
   }

   if (private_com->server_port == 0) {
      socklen_t length;
      length = sizeof(serv_addr);
      /* find out assigned port number and pass it to caller */
      if (getsockname(sockfd, (struct sockaddr *) &serv_addr, &length) == -1) {
         shutdown(sockfd, 2);
         close(sockfd);
         DPRINTF_LAYER(COMMT_LAYER, "could not bind random server socket port: %d", private_com->server_port);
         return CL_RETVAL_BIND_SOCKET;
      }
      private_com->server_port = ntohs(serv_addr.sin_port);
      DPRINTF_LAYER(COMMT_LAYER, "random server port is: %d", private_com->server_port);
   }

   /* if only_prepare_service is enabled we don't want to set the port into
      listen mode now, we have to do it later */
   private_com->pre_sockfd = sockfd;
   if (only_prepare_service) {
      DPRINTF_LAYER(COMMT_LAYER, "service socket prepared for listen, using sockfd= %d", sockfd);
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

   ocs::comm::TcpConnection *private_com = nullptr;

   DPRINTF_LAYER(COMMT_LAYER, "cleanup of request handler ...");
   if (connection == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   private_com = connection->tcp.get();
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
   ocs::comm::TcpConnection *private_com = nullptr;

   if (connection == nullptr || new_connection == nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "no connection or no accept connection");
      return CL_RETVAL_PARAMS;
   }

   if (*new_connection != nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "accept connection is not free");
      return CL_RETVAL_PARAMS;
   }

   private_com = connection->tcp.get();
   if (private_com == nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "framework is not initalized");
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   if (connection->service_handler_flag != CL_COM_SERVICE_HANDLER) {
      DPRINTF_LAYER(COMMT_LAYER, "connection is no service handler");
      return CL_RETVAL_NOT_SERVICE_HANDLER;
   }

   /* got new connect */
   fromlen = sizeof(cli_addr);
   memset((char *) &cli_addr, 0, sizeof(cli_addr));
   new_sfd = accept(private_com->sockfd, (struct sockaddr *) &cli_addr, &fromlen);
   if (new_sfd > -1) {
      std::string resolved_host_name;
      ocs::comm::TcpConnection *tmp_private = nullptr;

      if (new_sfd < 3) {
         DPRINTF_LAYER(COMMT_LAYER, "The file descriptor is < 3. Will dup fd to be >= 3! fd value: %d", new_sfd);
         retval = sge_dup_fd_above_stderr(&new_sfd);
         if (retval != 0) {
            DPRINTF_LAYER(COMMT_LAYER, "can't dup socket fd to be >=3, errno = %d", retval);
            shutdown(new_sfd, 2);
            close(new_sfd);
            new_sfd = -1;
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_DUP_SOCKET_FD_ERROR,
                                              MSG_CL_COMMLIB_CANNOT_DUP_SOCKET_FD);
            return CL_RETVAL_DUP_SOCKET_FD_ERROR;
         }
         DPRINTF_LAYER(COMMT_LAYER, "fd value after dup: %d", new_sfd);
      }

      cl_com_cached_gethostbyaddr(&(cli_addr.sin_addr), &resolved_host_name, nullptr, nullptr);
      if (!resolved_host_name.empty()) {
         DPRINTF_LAYER(COMMT_LAYER, "new connection from host %s", resolved_host_name.c_str());
      } else {
         DPRINTF_LAYER(COMMT_LAYER, "could not resolve incoming hostname");
      }

      /* here we can investigate more information about the client */
      /* ntohs(cli_addr.sin_port) ... */

      tmp_connection = nullptr;
      /* setup a tcp connection where autoclose is still undefined */
      if ((retval = ocs::comm::TcpConnection::setup(connection->handler,
                                                    &tmp_connection,
                                                    private_com->server_port,
                                                    private_com->connect_port(),
                                                    connection->data_flow_type,
                                                    CL_CM_AC_UNDEFINED,
                                                    connection->framework_type,
                                                    connection->data_format_type,
                                                    connection->tcp_connect_mode,
                                                    true)) != CL_RETVAL_OK) {
         // setup() closed a connection it had created already, so tmp_connection is nullptr here as a rule
         if (tmp_connection != nullptr) {
            ocs::comm::TcpConnection::close(*tmp_connection);
         }
         shutdown(new_sfd, 2);
         close(new_sfd);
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
         DPRINTF_LAYER(COMMT_LAYER, "could not set TCP_NODELAY");
      }

#if defined(OCS_WITH_OPENSSL)
      if (tmp_private->ssl_connection != nullptr) {
         bool ssl_ok = true;
         std::string error;

         // register the client socket with the OpenSSL object, the TLS handshake follows in
         // the CL_ACCEPTING state, see cl_com_tcp_connection_complete_accept()
         if (ssl_ok) {
            if (!tmp_private->ssl_connection->set_fd(new_sfd, error)) {
               DPRINTF_LAYER(COMMT_LAYER, "could not set ssl fd %s", error.c_str());
               ssl_ok = false;
            }
         }

         // in case of errors: cleanup and return
         //
         // cl_com_close_connection() is the complete teardown: it frees the SSL object *before*
         // closing the socket (see CS-1858) and frees the connection itself, client_host_name with it.
         // So no extra close(new_sfd) belongs here; it would be a double close of the descriptor.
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

   ocs::comm::TcpConnection *private_com = connection->tcp.get();
   if (private_com == nullptr) {
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

#if defined(OCS_WITH_OPENSSL)
   if (private_com->ssl_connection != nullptr) {
      connection->connection_sub_state = CL_COM_ACCEPT;

      std::string error;
      auto result = private_com->ssl_connection->handshake(error);
      switch (result) {
         case ocs::uti::OpenSSL::HandshakeResult::DONE:
            DPRINTF_LAYER(COMMT_LAYER, "ssl accept done");
            connection->data_write_flag = CL_COM_DATA_NOT_READY;
            break;
         case ocs::uti::OpenSSL::HandshakeResult::WANT_READ:
         case ocs::uti::OpenSSL::HandshakeResult::WANT_WRITE: {
            struct timeval now;
            gettimeofday(&now, nullptr);
            if (connection->read_buffer_timeout_time != 0 &&
                now.tv_sec >= connection->read_buffer_timeout_time) {
               DPRINTF_LAYER(COMMT_LAYER, "ssl accept timeout");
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
            DPRINTF_LAYER(COMMT_LAYER, "ssl accept error: %s", error.c_str());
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
 * @brief Wait with `poll()` until connections or external file descriptors are ready
 *
 * Collects the file descriptors of the connections, of the service connection and of the external descriptors of
 * the handle, waits, and sets the ready flags (`data_read_flag`, `fd_ready_for_write`). Connections with a socket
 * error are set to CL_CLOSING.
 *
 * Locks the connection list itself, the caller must not hold its lock. The list is not locked during `poll()`:
 * the connections polled stay in `poll_con` of @p poll_handle across the unlock, and they are marked with
 * `is_read_selected` or `is_write_selected` until the list is locked again, so that
 * cl_connection_list_destroy_connections_to_close() does not free them meanwhile. When the list of external
 * descriptors cannot be locked, they are skipped for this round.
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
                                               ocs::comm::ConnectionList &connection_list,
                                               cl_com_connection_t *service_connection,
                                               int timeout_val_sec, int timeout_val_usec,
                                               cl_select_method_t select_mode) {
   int select_back;
   cl_com_connection_t *connection = nullptr;
   ocs::comm::TcpConnection *con_private = nullptr;

   int max_fd = -1;
   int server_fd = -1;
   int retval = CL_RETVAL_UNKNOWN;
   int do_read_select = 0;
   int do_write_select = 0;
   int my_errno = 0;
   int nr_of_descriptors = 0;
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
      DPRINTF_LAYER(COMMT_LAYER, "poll_handle == nullptr");
      return CL_RETVAL_PARAMS;
   }

   if (handle == nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "handle == nullptr");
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
   ocs::comm::ConnectionList::Lock connection_list_lock = connection_list.lock();
   // used only while the list is locked
   ocs::comm::ConnectionList::PollState &poll_state = connection_list.poll_state(connection_list_lock);

   /* first check if we have a poll_array of the correct size*/
   // one snapshot of the external descriptors sizes the poll array and fills it, so a descriptor registered
   // meanwhile cannot overflow the array
   const std::vector<ocs::comm::PollFd> external_fds =
           handle->file_descriptor_list != nullptr ? handle->file_descriptor_list->poll_fds()
                                                   : std::vector<ocs::comm::PollFd>();
   fd_offset = fd_offset + static_cast<int>(external_fds.size());
   if (poll_handle->poll_fd_count != handle->max_open_connections + fd_offset) {
      /* max_open_connections might have changed */
      int poll_return = cl_com_malloc_poll_array(poll_handle, handle->max_open_connections + fd_offset);
      if (poll_return != CL_RETVAL_OK) {
         return poll_return;
      }
   }

   /* check poll_array size */
   if (poll_handle->poll_fd_count < connection_list.size(connection_list_lock) + fd_offset) {
      /* This should not happen, but we want to be on the save side */
      int poll_return = cl_com_malloc_poll_array(poll_handle, connection_list.size(connection_list_lock) + fd_offset);
      DPRINTF_LAYER(COMMT_LAYER, "max_open_connection count < current connection size - this must NOT happen!");
      if (poll_return != CL_RETVAL_OK) {
         return poll_return;
      }
   }

   /* init poll_array data */
   ufds = poll_handle->poll_array.get();
   ufds_con = poll_handle->poll_con.get();

   /* cleanup first arrays */
   ufds_con[ufds_index] = nullptr;
   memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));

   if (service_connection != nullptr && do_read_select != 0) {
      ocs::comm::TcpConnection *private_com = nullptr;
      int tmp_retval = CL_RETVAL_OK;

      /* this is to come out of select when for new connections */
      if (service_connection->tcp == nullptr) {
         DPRINTF_LAYER(COMMT_LAYER, "service framework is not initalized");
         return CL_RETVAL_NO_FRAMEWORK_INIT;
      }
      if (service_connection->service_handler_flag != CL_COM_SERVICE_HANDLER) {
         DPRINTF_LAYER(COMMT_LAYER, "service connection is no service handler");
         return CL_RETVAL_NOT_SERVICE_HANDLER;
      }
      service_connection->is_read_selected = false;
      private_com = service_connection->tcp.get();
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
   for (cl_com_connection_t *const listed : connection_list.connections(connection_list_lock)) {
      connection = listed;

      if ((con_private = connection->tcp.get()) == nullptr) {
         connection_list_lock.unlock();
         DPRINTF_LAYER(COMMT_LAYER, "no private data pointer");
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
                     DPRINTF_LAYER(COMMT_LAYER, "connection_sub_state: %s",
                                   cl_com_get_connection_sub_state(connection));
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
                           // TLS handshake, see ocs::comm::TcpConnection::open(): wait for data from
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
               DPRINTF_LAYER(COMMT_LAYER, "ignoring unexpected connection type: %s",
                             cl_com_get_framework_type(connection));
            }
         }
      }
   }

   /* add the external file descriptors to the FD_SETS */
   {
      /* TODO(SH): Use memsetting like in the sceanrio above */
      for (const ocs::comm::PollFd &poll_fd : external_fds) {
         if (do_read_select == 1 || do_write_select == 1) {
            ufds[ufds_index].fd = poll_fd.fd;
            if (do_read_select == 1) {
               ufds[ufds_index].events |= POLLIN | POLLPRI;
            }
            if (do_write_select == 1) {
               if (poll_fd.ready_for_writing) {
                  ufds[ufds_index].events |= POLLOUT;
               }
            }
            max_fd = std::max(max_fd, poll_fd.fd);
            ufds_index++;
            ufds_con[ufds_index] = nullptr;
            memset(&(ufds[ufds_index]), 0, sizeof(struct pollfd));
            nr_of_descriptors++;
         }
      }
   }

   /* we don't have any file descriptor for select(), find out why: */
   if (max_fd == -1) {
      DPRINTF_LAYER(COMMT_LAYER, "max fd = %d", max_fd);
/* TODO: remove CL_W_SELECT and CL_R_SELECT handling and use one handling for 
         CL_W_SELECT, CL_R_SELECT and CL_RW_SELECT ? */
      if (select_mode == CL_W_SELECT) {
         /* return immediate for only write select ( only called by write thread) */
         connection_list_lock.unlock();
         DPRINTF_LAYER(COMMT_LAYER, "returning, because of no select descriptors (CL_W_SELECT)");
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
         if (poll_state.select_not_called_count < 3) {
            DPRINTF_LAYER(COMMT_LAYER, "no usable file descriptor for select() call nr.: %d",
                          poll_state.select_not_called_count);
            poll_state.select_not_called_count += 1;
            connection_list_lock.unlock();
            return CL_RETVAL_NO_SELECT_DESCRIPTORS;
         } else {
            DPRINTF_LAYER(COMMT_LAYER, "no usable file descriptors (repeated!) - select() will be used for wait");
            poll_state.select_not_called_count = 0;
            DPRINTF_LAYER(COMMT_LAYER, "no select descriptors");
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
   if (nr_of_descriptors != poll_state.last_nr_of_descriptors &&
       nr_of_descriptors == 1 && service_connection != nullptr && do_read_select != 0) {
      /* This is to return as fast as possible if this connection has a service and
          a client was disconnected */

      /* a connection is done, and no more connections (beside service connection itself) is alive,
         return to application as fast as possible, don't wait for a new connect */
      poll_state.last_nr_of_descriptors = nr_of_descriptors;
      connection_list_lock.unlock();
      DPRINTF_LAYER(COMMT_LAYER, "last connection closed");
      retval = CL_RETVAL_NO_SELECT_DESCRIPTORS;
   } else {

      poll_state.last_nr_of_descriptors = nr_of_descriptors;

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
               DPRINTF_LAYER(COMMT_LAYER, "select interrupted (errno=EINTR)");
               retval = CL_RETVAL_SELECT_INTERRUPT;
               break;
            }

            DPRINTF_LAYER(COMMT_LAYER, "select error %s", ocs_strerror(my_errno));
            retval = CL_RETVAL_SELECT_ERROR;

            /*
             * 1) select() set errno to EBADF for not valid file descriptors
             * 2) poll() and select() set errno to EINVAL for file descriptors that are
             *    > OPEN_MAX or FD_SETSIZE
             * => In both cases we check the filedescriptors with get_sock_opt()
             */
            if (my_errno == EBADF || my_errno == EINVAL) {
               if (my_errno == EBADF) {
                  DPRINTF_LAYER(COMMT_LAYER, "errno=EBADF, checking file descriptors");
               } else {
                  DPRINTF_LAYER(COMMT_LAYER, "errno=EINVAL, checking file descriptors");
               }
               /* now check all file descriptors and close those which errors */
               connection_list_lock.lock();
               for (cl_com_connection_t *const listed : connection_list.connections(connection_list_lock)) {
                  connection = listed;
                  con_private = connection->tcp.get();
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
                     DPRINTF_LAYER(COMMT_LAYER, "select() or poll() - socket error is: %s",
                                   ocs_strerror(reported_error));
                     cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR,
                                                       ocs_strerror(reported_error));

                     if (connection->remote != nullptr) {
                        std::string error_text;
                        ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_CLOSING_SSL,
                                                 connection->remote->comp_host.c_str(),
                                                 connection->remote->comp_name.c_str(),
                                                 connection->remote->comp_id);
                        DPRINTF_LAYER(COMMT_LAYER, "select error: %s", error_text.c_str());
                        cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR, error_text.c_str());
                     }
                  }
               }
               connection_list_lock.unlock();
               /* look for a broken external file descriptor call its callback function and remove it afterwards */
               if (handle->file_descriptor_list != nullptr) {
                  for (fd_index = 0; fd_index < ufds_index; fd_index++) {
                     if (ufds_con[fd_index] != nullptr) {
                        continue;
                     }
                     if (ufds[fd_index].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                        handle->file_descriptor_list->hang_up(ufds[fd_index].fd, ufds[fd_index].revents);
                     }
                  }
               }
               break;
            }
            DPRINTF_LAYER(COMMT_LAYER, "unexpected errno value: %d", (int) my_errno);
            break;
         }
         case 0:
            DPRINTF_LAYER(COMMT_LAYER, "----->>>>>>>>>>> poll() timeout <<<<<<<<<<<<<<<<<---");
            retval = CL_RETVAL_SELECT_TIMEOUT;
            break;
         default:
         {
            connection_list_lock.lock();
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
                        DPRINTF_LAYER(COMMT_LAYER, "poll() revents POLLNVAL is set - checking file descriptor: %d",
                                      (int) ufds[fd_index].fd);
                     }
                     if (ufds[fd_index].revents & POLLERR) {
                        DPRINTF_LAYER(COMMT_LAYER, "poll() revents POLLERR is set - checking file descriptor: %d",
                                      (int) ufds[fd_index].fd);
                     }
                     if (ufds[fd_index].revents & POLLHUP) {
                        DPRINTF_LAYER(COMMT_LAYER, "poll() revents POLLHUP is set - checking file descriptor: %d",
                                      (int) ufds[fd_index].fd);
                     }
                     /* check the connection */
                     con_private = connection->tcp.get();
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
                        DPRINTF_LAYER(COMMT_LAYER, "socket error: %s", ocs_strerror(reported_error));
                        cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR,
                                                          ocs_strerror(reported_error));
                        if (connection->remote != nullptr) {
                           std::string error_text;
                           ocs::uti::sprintf_assign(error_text, MSG_CL_COMMLIB_CLOSING_SSL,
                                                    connection->remote->comp_host.c_str(),
                                                    connection->remote->comp_name.c_str(),
                                                    connection->remote->comp_id);
                           DPRINTF_LAYER(COMMT_LAYER, "poll() revents error: %s", error_text.c_str());
                           cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_SELECT_ERROR, error_text.c_str());
                        }
                     }
                  }
               }
               /* look for external file descriptors and set its ready flags */
               if (handle->file_descriptor_list != nullptr) {
                  handle->file_descriptor_list->set_poll_result(
                          ufds[fd_index].fd, do_read_select == 1, (ufds[fd_index].revents & (POLLIN | POLLPRI)) != 0,
                          do_write_select == 1, (ufds[fd_index].revents & POLLOUT) != 0);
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
   connection_list_lock.lock();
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
