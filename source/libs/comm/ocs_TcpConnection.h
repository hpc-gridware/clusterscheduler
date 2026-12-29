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
 * @brief The per connection state of the TCP transport, for #CL_CT_TCP and #CL_CT_SSL_TLS alike (CS-3748)
 *
 * Owned by #cl_com_connection_t::tcp. Connecting, listening, accepting, reading and writing are members of this
 * class; the poll loop in ocs::comm::ConnectionPoll still works on its data members directly.
 */

#include <memory>

#include <netinet/in.h>

#include "comm/cl_data_types.h"

namespace ocs::comm {

   /**
    * @brief What the TCP transport hangs off a connection: the socket, the ports and the TLS layer
    *
    * The `ssl_connection` member is why this class also serves #CL_CT_SSL_TLS: the TLS framework is this transport
    * plus an OpenSSL connection on top, rather than a separate transport.
    *
    * Made by setup(), released by close() or with the connection. The destructor releases the TLS layer before it
    * shuts the socket down and closes it (CS-1858).
    *
    * The data members are public while the poll loop in ocs::comm::ConnectionPoll still works on them; they become
    * private once it no longer does.
    */
   class TcpConnection {
   public:
      int server_port{0};       ///< Port a service listens on
      int connect_to_port{0};   ///< Port a client connects to, see connect_port()
      int connect_in_port{0};   ///< Remote port the client came from, for the reserved port check
      int sockfd{-1};           ///< The socket
      int pre_sockfd{-1};       ///< A socket bound but not yet listening, for #CL_COMMLIB_DELAYED_LISTEN
      struct sockaddr_in client_addr{};   ///< Address of the peer
#if defined(OCS_WITH_OPENSSL)
      /** @brief The TLS layer, when the framework is #CL_CT_SSL_TLS. Released before the socket is closed (CS-1858) */
      std::unique_ptr<ocs::uti::OpenSSL::OpenSSLConnection> ssl_connection;
#endif

      /** @brief A transport without socket and ports */
      TcpConnection() = default;

      /**
       * @brief Release the TLS layer, then shut the socket down and close it
       *
       * The TLS layer goes first: its SSL_shutdown() writes a TLS close_notify to the socket. Closed before, the
       * descriptor number could already be reused, e.g. for the log file in another thread, and the close_notify
       * would be written into that unrelated file (CS-1858). A socket bound but not listening yet (`pre_sockfd`)
       * is not closed here, as before.
       */
      ~TcpConnection();

      TcpConnection(const TcpConnection &) = delete;              ///< Owns a socket, not copyable
      TcpConnection &operator=(const TcpConnection &) = delete;   ///< Owns a socket, not copyable
      TcpConnection(TcpConnection &&) = delete;                   ///< Owns a socket, not movable
      TcpConnection &operator=(TcpConnection &&) = delete;        ///< Owns a socket, not movable

      /**
       * @brief Create a connection carrying the TCP transport
       *
       * Creates the connection with cl_com_create_connection(), sets its modes and attaches a new transport with
       * the given ports. For #CL_CT_SSL_TLS with a handle the transport gets a TLS layer from the server or the
       * client context of the handle. When the connection is used to provide a service the server_port must be
       * specified, when it is used to connect to a service the connect_port. The transport is released by close()
       * or with the connection, see cl_com_close_connection().
       *
       * @param handle the handle the connection belongs to, may be nullptr: then there is no TLS layer
       * @param connection receives the new connection; must point to nullptr
       * @param server_port port to provide a tcp service
       * @param connect_port port to connect to
       * @param data_flow_type #CL_CM_CT_STREAM or #CL_CM_CT_MESSAGE
       * @param auto_close_mode whether a service may close it to make room
       * @param framework_type #CL_CT_TCP or #CL_CT_SSL_TLS, both handled here
       * @param data_format_type binary or XML payload
       * @param tcp_connect_mode whether to use a reserved local port
       * @param we_are_server true when this will be the listening side
       * @return #CL_RETVAL_OK; #CL_RETVAL_PARAMS for no connection pointer, one that is not empty or a wrong data
       *         flow type; #CL_RETVAL_WRONG_FRAMEWORK for an undefined framework; #CL_RETVAL_MALLOC if the TLS
       *         layer cannot be created; on an error after the connection was created it is closed again
       */
      [[nodiscard]] static int setup(cl_com_handle_t *handle,
                                     cl_com_connection_t **connection,
                                     int server_port,
                                     int connect_port,
                                     cl_xml_connection_type_t data_flow_type,
                                     cl_xml_connection_autoclose_t auto_close_mode,
                                     cl_framework_t framework_type,
                                     cl_xml_data_format_t data_format_type,
                                     cl_tcp_connect_t tcp_connect_mode,
                                     bool we_are_server = false);

      /**
       * @brief Release the transport of a connection: TLS layer first, then the socket, see ~TcpConnection()
       * @param connection the connection; its transport is nullptr afterwards
       * @return #CL_RETVAL_OK, or #CL_RETVAL_NO_FRAMEWORK_INIT if the connection has no transport
       */
      static int close(cl_com_connection_t &connection);

      /**
       * @brief The socket of the transport: the listening or connected one, else the one bound but not listening
       *        yet
       * @return the descriptor, negative if there is none
       */
      [[nodiscard]] int fd() const;

      /**
       * @brief The port a service connection listens on
       * @return the port
       */
      [[nodiscard]] int service_port() const noexcept {
         return server_port;
      }

      /**
       * @brief The port a client connection connects to
       * @return the port, 0 or less when none is set yet
       */
      [[nodiscard]] int connect_port() const noexcept {
         return connect_to_port;
      }

      /**
       * @brief Set the port a client connection connects to, e.g. the one found for a known endpoint
       * @param port the port
       */
      void set_connect_port(int port) noexcept {
         connect_to_port = port;
      }

      /**
       * @brief The remote port a client connected from
       *
       * Below 1024 means the peer was privileged, which is what makes reserved port security checkable.
       *
       * @return the port
       */
      [[nodiscard]] int client_in_port() const noexcept {
         return connect_in_port;
      }

      /**
       * @brief Checks whether the connection is encrypted with TLS
       * @return true if the transport has a TLS layer, i.e. it does a TLS handshake before the commlib protocol
       *         starts; always false without OpenSSL
       */
      [[nodiscard]] bool uses_tls() const;

#if defined(OCS_WITH_OPENSSL)
      /**
       * @brief Does the last write have to be repeated?
       *
       * Only meaningful when the transport carries a TLS connection: an `SSL_write()` may have to be reissued with
       * the identical buffer after `SSL_ERROR_WANT_READ` or `SSL_ERROR_WANT_WRITE`.
       *
       * @return true when the write must be repeated unchanged
       */
      [[nodiscard]] bool write_repeat_required() const;
#endif

      /**
       * @brief Write to the connection over TCP, through the TLS layer if there is one
       *
       * One write() or `SSL_write()` call. A write interrupted or refused with EWOULDBLOCK/EAGAIN counts as zero
       * bytes written.
       *
       * @param connection the connection owning this transport; its write timeout is checked
       * @param message the bytes
       * @param size how many
       * @param only_one_write receives how many bytes went out
       * @return #CL_RETVAL_OK when all bytes went out; #CL_RETVAL_UNCOMPLETE_WRITE when not all did, or
       *         #CL_RETVAL_SEND_TIMEOUT once the write timeout of the connection is reached;
       *         #CL_RETVAL_PARAMS for a missing buffer or counter, a size of zero or no socket;
       *         #CL_RETVAL_MAX_READ_SIZE for more than ocs::comm::MAX_MESSAGE_LENGTH bytes;
       *         #CL_RETVAL_PIPE_ERROR for EPIPE; #CL_RETVAL_SEND_ERROR for another write or TLS error
       */
      [[nodiscard]] int write(cl_com_connection_t &connection, cl_byte_t *message, ssize_t size,
                              unsigned long *only_one_write);

      /**
       * @brief Read from the connection over TCP, through the TLS layer if there is one
       *
       * One read() or `SSL_read()` call. A read interrupted or refused with EWOULDBLOCK/EAGAIN, or failing with
       * errno 0, counts as zero bytes read; a plain read() returning 0 means the peer disconnected.
       *
       * @param connection the connection owning this transport; its read timeout is checked
       * @param message buffer to read into
       * @param size how many bytes are wanted
       * @param only_one_read receives how many bytes came in
       * @return #CL_RETVAL_OK when all bytes came in; #CL_RETVAL_UNCOMPLETE_READ when not all did, or
       *         #CL_RETVAL_READ_TIMEOUT once a read timeout of the connection is set and reached;
       *         #CL_RETVAL_PARAMS for a missing buffer or counter, no socket or a size of zero;
       *         #CL_RETVAL_MAX_READ_SIZE for more than ocs::comm::MAX_MESSAGE_LENGTH bytes;
       *         #CL_RETVAL_PIPE_ERROR for EPIPE; #CL_RETVAL_READ_ERROR for another read or TLS error or a peer
       *         that disconnected
       */
      [[nodiscard]] int read(cl_com_connection_t &connection, cl_byte_t *message, ssize_t size,
                             unsigned long *only_one_read);

      /**
       * @brief Read the GMSH, the length prefix of a message, over TCP and parse it
       *
       * Static because a GMSH already complete in the read buffer is parsed without the transport: a connection
       * without one only fails with #CL_RETVAL_NO_FRAMEWORK_INIT once bytes have to be read.
       *
       * @param connection the connection; reads into its data read buffer and parses into its read_gmsh_header
       * @param only_one_read receives how many bytes the last read brought in
       * @return #CL_RETVAL_OK when the GMSH is complete and parsed, or the result of its parsing;
       *         #CL_RETVAL_PARAMS for a missing counter; #CL_RETVAL_NO_FRAMEWORK_INIT for a connection without
       *         transport that has to read; what read() returns when it fails;
       *         #CL_RETVAL_STREAM_BUFFER_OVERFLOW when the header does not fit the buffer;
       *         #CL_RETVAL_GMSH_ERROR for no end tag or a data length of zero;
       *         #CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR for a data length above ocs::comm::MAX_MESSAGE_LENGTH
       */
      [[nodiscard]] static int read_gmsh(cl_com_connection_t &connection, unsigned long *only_one_read);

      /**
       * @brief Open a tcp/ip connection
       *
       * Called repeatedly from the poll loop, each call advances the connection sub state. The first call creates
       * a new socket, from a reserved local port for #CL_TCP_RESERVED_PORT, and sets the SO_REUSEADDR socket option
       * and the O_NONBLOCK file descriptor flag. After that the socket tries to connect the service handler on the
       * connect_port() (set with setup()) on the host of the remote endpoint of the connection. After a successful
       * connect the TCP_NODELAY socket option is set; with a TLS layer the TLS handshake follows, step by step as
       * well.
       *
       * @param connection the connection owning this transport, which already carries the remote endpoint - host,
       *        component name and id used to be three separate parameters here
       * @param timeout timeout for the connect and for the TLS handshake, in seconds
       * @return #CL_RETVAL_OK when connected; #CL_RETVAL_UNCOMPLETE_WRITE while the connect or the handshake is
       *         still in progress; #CL_RETVAL_PARAMS for a connection without remote or local endpoint;
       *         #CL_RETVAL_NO_PORT_ERROR without connect port; #CL_RETVAL_CONNECT_ERROR for a connection not in
       *         state #CL_OPENING or a failed connect; #CL_RETVAL_CONNECT_TIMEOUT when the connect timed out;
       *         another CL_RETVAL_* code when the socket cannot be created or set up or the host not resolved;
       *         #CL_RETVAL_SSL_CONNECT_ERROR or #CL_RETVAL_SSL_CONNECT_HANDSHAKE_TIMEOUT when the TLS handshake
       *         fails; #CL_RETVAL_UNKNOWN for an unexpected sub state. An error after the socket was created
       *         closes it
       *
       * @see `cl_com_open_connection()`
       */
      [[nodiscard]] int open(cl_com_connection_t &connection, int timeout);

      /**
       * @brief Bind a tcp/ip socket for a service and make it listen
       *
       * Creates a new stream socket and sets the SO_REUSEADDR socket option. After that the socket is bound to
       * the service_port() on all addresses; for port 0 the port the system assigned becomes the service_port().
       * A final finish_listen() enables connection requests on that socket, unless the service is only
       * prepared.
       *
       * @param connection the service handler connection owning this transport
       * @param only_prepare_service bind but do not listen yet, which is how #CL_COMMLIB_DELAYED_LISTEN defers
       *        accepting; the poll loop calls finish_listen() later
       * @return #CL_RETVAL_OK; #CL_RETVAL_NO_PORT_ERROR for a negative service port; #CL_RETVAL_CREATE_SOCKET,
       *         #CL_RETVAL_DUP_SOCKET_FD_ERROR, #CL_RETVAL_SETSOCKOPT_ERROR or #CL_RETVAL_BIND_SOCKET when the
       *         socket cannot be created or set up, it is closed then; what finish_listen() returns
       *
       * @see accept(), stop_listen()
       */
      [[nodiscard]] int listen(cl_com_connection_t &connection, bool only_prepare_service);

      /**
       * @brief Make the prepared socket of a service handler listen and take it as the server socket
       *
       * Reached from listen(), or from the poll loop for a service prepared with #CL_COMMLIB_DELAYED_LISTEN.
       *
       * @param connection the service handler connection owning this transport; pre_sockfd is bound already
       * @return #CL_RETVAL_OK; #CL_RETVAL_PARAMS for no bound socket; #CL_RETVAL_LISTEN_ERROR when listen()
       *         fails, the socket is closed and pre_sockfd given up then
       */
      [[nodiscard]] int finish_listen(cl_com_connection_t &connection);

      /**
       * @brief Shut a service down
       *
       * Shuts down and closes the listening socket of a service connection set up with listen(). Freeing the
       * connection with cl_com_close_connection() is up to the caller. Static like close(): a connection without
       * transport is reported, not dereferenced.
       *
       * @param connection the service connection to shut down
       * @return #CL_RETVAL_OK, or #CL_RETVAL_NO_FRAMEWORK_INIT if the connection has no transport
       *
       * @see accept(), listen()
       */
      static int stop_listen(cl_com_connection_t &connection);

      /**
       * @brief Accept a connection request on a service connection
       *
       * Accepts a queued connection request with accept(). If there is one, a new connection is created with
       * setup(), taking all default settings from the service connection, and gets the accepted socket, the
       * resolved host name and the remote port of the client. The socket is made non-blocking and gets the
       * TCP_NODELAY socket option; with a TLS layer the socket is registered with it, the handshake follows in
       * complete_accept(). Static because the result is a new connection, as with setup().
       *
       * @param service the service handler connection
       * @param new_connection receives the accepted connection, which the caller must free; must point at
       *        nullptr; stays nullptr when no request was queued
       * @return #CL_RETVAL_OK, also when no request was queued; #CL_RETVAL_PARAMS for no new_connection pointer
       *         or one that is not empty; #CL_RETVAL_NO_FRAMEWORK_INIT if the service has no transport;
       *         #CL_RETVAL_NOT_SERVICE_HANDLER for a connection that is no service handler;
       *         #CL_RETVAL_DUP_SOCKET_FD_ERROR, what setup() returns or #CL_RETVAL_SSL_ACCEPT_ERROR when the
       *         accepted socket cannot be taken over, it is closed then
       *
       * @see listen(), stop_listen()
       */
      [[nodiscard]] static int accept(cl_com_connection_t &service, cl_com_connection_t **new_connection);

      /**
       * @brief Continue the TLS handshake of an accepted connection
       *
       * An accepted TLS connection stays in the #CL_ACCEPTING state until its TLS handshake is complete. The poll
       * loop calls this function whenever the socket is ready. It performs one handshake step and does not wait
       * for the client, so a client which does not proceed with the handshake does not block the daemon.
       *
       * When the handshake needs to send data and the socket is not writable, the function sets data_write_flag,
       * so that the poll loop also waits for the socket to become writable.
       *
       * The caller arms read_buffer_timeout_time when it adds the accepted connection to its connection list.
       * The function fails when the handshake has not completed by then.
       *
       * @param connection the accepted connection owning this transport, in the #CL_ACCEPTING state
       * @return #CL_RETVAL_OK when the handshake is complete or there is no TLS layer;
       *         #CL_RETVAL_UNCOMPLETE_READ or #CL_RETVAL_UNCOMPLETE_WRITE when the handshake has to be continued
       *         once the socket is ready; #CL_RETVAL_SSL_ACCEPT_HANDSHAKE_TIMEOUT or #CL_RETVAL_SSL_ACCEPT_ERROR
       *         on error
       */
      [[nodiscard]] int complete_accept(cl_com_connection_t &connection);

   private:
#if defined(OCS_WITH_OPENSSL)
      /**
       * @brief Closes the socket of a connection whose TLS connect failed and reports the error
       *
       * @param retval the commlib error code to report
       * @param error_text additional error text, may be nullptr
       * @return retval
       */
      int ssl_connect_failed(int retval, const char *error_text);
#endif
   };

} // namespace ocs::comm
