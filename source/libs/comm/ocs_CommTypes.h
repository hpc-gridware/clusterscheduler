#pragma once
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
 * @brief The commlib's enumerations: settings, connection and message states, SSL modes
 *
 * They are kept apart from `cl_data_types.h` so that code which needs a state or a mode does not also pull in the
 * handle and connection structs.
 *
 * ## The protocol, in nine acronyms
 *
 * Half the enumerators below name a message of the commlib's own wire
 * protocol, and the names are opaque until the acronyms are known. Each is
 * an ocs::comm value class whose documentation shows its XML: the GMSH and the
 * MIH in `ocs_MessageHeader.h`, the CM and the CRM in `ocs_ConnectMessage.h`,
 * the AM in `ocs_AckMessage.h`, the CCM and the CCRM in `ocs_CloseMessage.h`,
 * the SIM and the SIRM in `ocs_StatusMessage.h`:
 *
 * | | |
 * |---|---|
 * | **GMSH** | a length prefix - `<gmsh><dl>N</dl></gmsh>` - giving the byte length of the XML struct that follows. Every message is preceded by one, which is why reading always starts with #CL_COM_READ_GMSH |
 * | **MIH**  | Message Information Header: message id, length, data format, acknowledge type, tag, response id |
 * | **CM**   | Connect Message - a client announcing itself |
 * | **CRM**  | Connect Response Message - the service accepting or denying it |
 * | **AM**   | Acknowledge Message |
 * | **CCM**  | Connection Close Message |
 * | **CCRM** | Connection Close Response Message |
 * | **SIM**  | Status Information Message - what `qping` sends |
 * | **SIRM** | Status Information Response Message |
 *
 * ## Two state machines, not one
 *
 * A connection has a #cl_connection_state_t and, inside it, a
 * #cl_connection_sub_state_type. The sub state is only meaningful together
 * with the state it belongs to - the same reason its enumerators are grouped
 * by parent state below. A message has a state of its own,
 * #cl_message_state_t, which tracks how far one message has got through the
 * GMSH/MIH/payload sequence.
 */

/** @brief What a line in the debug client stream describes */
typedef enum cl_com_debug_message_tag_type {
   CL_DMT_MESSAGE = 1,   ///< Commlib message traffic; the default
   CL_DMT_APP_MESSAGE,   ///< A message the application logged
   CL_DMT_MAX_TYPE       ///< Not a tag: the count. @warning Must stay last
} cl_com_debug_message_tag_t;

/** @brief Which local port a TCP connect uses */
typedef enum cl_tcp_connect_def {
   CL_TCP_DEFAULT = 1,     ///< Any ephemeral port
   /** A port below 1024, which only root can bind - the peer can therefore trust that the caller was privileged */
   CL_TCP_RESERVED_PORT
} cl_tcp_connect_t;

/** @brief The commlib's global on/off switches */
typedef enum cl_global_settings_params_def {
   CL_COMMLIB_DELAYED_LISTEN = 1,  ///< Do not accept connections until the application says it is ready

   /** Accept the host name a client announces as its identity, without checking it
       against the host the connection address resolves to */
   CL_COMMLIB_TRUST_CLIENT_HOSTNAME
} cl_global_settings_params_t;

/** @brief Which transport a handle and its connections use
 *
 * The framework is what decides which `cl_*_framework.cc` implements the
 * reading, writing and connecting for a connection.
 */
typedef enum cl_framework_def {
   CL_CT_UNDEFINED = 0,   ///< Unset
   CL_CT_TCP,             ///< Plain TCP, ocs::comm::TcpConnection
   CL_CT_SSL_TLS          ///< The newer SSL/TLS framework
} cl_framework_t;


/** @brief What a file descriptor is being watched for */
typedef enum cl_select_method_def {
   CL_RW_SELECT,   ///< Readable or writable
   CL_R_SELECT,    ///< Readable only
   CL_W_SELECT     ///< Writable only
} cl_select_method_t;

/** @brief What a service does when it has as many connections as it allows
 *
 * See #cl_com_handle_t::max_open_connections. The problem this solves is that a
 * qmaster which simply stops accepting looks dead to every new client, so the
 * first option makes room instead by dropping clients that said they may be
 * closed.
 */
typedef enum cl_max_count_def {
   CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_CLIENTS = 5,   ///< Close connections whose peer allowed autoclose, making room
   CL_ON_MAX_COUNT_DISABLE_ACCEPT,                ///< Stop accepting until a connection goes away
   CL_ON_MAX_COUNT_OFF                            ///< Do nothing, keep accepting
} cl_max_count_t;


/** @brief Whether host names are compared short or fully qualified */
typedef enum cl_host_resolve_method_def {
   CL_SHORT = 1,   ///< Compare up to the first dot
   CL_LONG = 2     ///< Compare the fully qualified name
} cl_host_resolve_method_t;

/** @brief Whether the commlib runs threads of its own
 *
 * This is the single biggest decision an application makes about the
 * commlib, because it decides who drives the I/O.
 */
typedef enum cl_thread_mode_def {
   /** No commlib threads; the application must call `cl_commlib_trigger()` from its main loop or nothing moves */
   CL_NO_THREAD,
   CL_RW_THREAD    ///< The commlib runs its own read, write, trigger and service threads
} cl_thread_mode_t;


typedef unsigned char cl_byte_t;   ///< One byte of message payload

/** @brief Which directions a connection carries, see #ocs::comm::Connection::connection_type */
typedef enum cl_connection_type {
   CL_COM_RECEIVE = 1,    ///< Incoming messages only
   CL_COM_SEND,           ///< Outgoing messages only
   CL_COM_SEND_RECEIVE,   ///< Both
   CL_COM_UNDEFINED       ///< Unset
} cl_connection_t;

/** @brief Whether there is data to move, see #ocs::comm::Connection::data_read_flag */
typedef enum cl_data_ready_flag_type {
   CL_COM_DATA_READY = 1,   ///< There is data waiting
   CL_COM_DATA_NOT_READY    ///< There is not
} cl_data_ready_flag_t;

/** @brief Whether a connection is the listening socket or a real peer
 *
 * A service handle holds one #CL_COM_SERVICE_HANDLER connection - the
 * listening socket, which carries no messages - plus one #CL_COM_CONNECTION
 * per accepted client.
 */
typedef enum cl_service_handler_type {
   CL_COM_SERVICE_HANDLER = 1,   ///< The listening socket
   CL_COM_CONNECTION,            ///< A connection to a peer
   CL_COM_SERVICE_UNDEFINED      ///< Unset
} cl_service_handler_t;

/** @brief The state of a connection
 *
 * Each of these has its own set of sub states, see
 * #cl_connection_sub_state_type. #CL_OPENING is the outgoing path and
 * #CL_ACCEPTING the incoming one; both end in #CL_CONNECTING, which is where
 * the CM/CRM handshake happens, and then #CL_CONNECTED.
 */
typedef enum cl_connection_state_type {
   CL_DISCONNECTED = 1,   ///< No socket
   CL_OPENING,            ///< Opening outwards: `connect()`, and the SSL handshake if any
   CL_ACCEPTING,          ///< Accepting inwards, from the listening socket
   CL_CONNECTING,         ///< Socket is up, the CM/CRM handshake is running
   CL_CONNECTED,          ///< Usable for messages
   CL_CLOSING             ///< Shutting down
} cl_connection_state_t;

/** @brief Where inside its #cl_connection_state_t a connection has got to
 *
 * A sub state is only meaningful together with its parent state, which is why
 * the values are grouped below. The two handshakes are worth reading as
 * sequences:
 *
 * - **accepting a client** (`CL_ACCEPTING` then `CL_CONNECTING`): accept the
 *   socket, read the GMSH length prefix, read the CM the client sent, decide
 *   whether to admit it, send the CRM back.
 * - **opening outwards** (`CL_OPENING` then `CL_CONNECTING`): connect, do the
 *   SSL handshake if the framework needs one, send our CM, then read the
 *   GMSH and the CRM that answer it.
 *
 * Closing is symmetric in the same way: whoever wants to close sends a CCM
 * and waits for the CCRM, and the other side answers it.
 */
typedef enum cl_connection_sub_state_type {
   /** @name When #CL_DISCONNECTED
    * @{ */
   CL_COM_SUB_STATE_UNDEFINED = 1,    ///< Nothing in progress
   /** @} */

   /** @name When #CL_OPENING - connecting outwards
    * @{ */
   CL_COM_OPEN_INIT,                  ///< About to create the socket
   CL_COM_OPEN_CONNECT,               ///< About to call `connect()`
   CL_COM_OPEN_CONNECT_IN_PROGRESS,   ///< `connect()` returned `EINPROGRESS`; waiting for the socket to become writable
   CL_COM_OPEN_CONNECTED,             ///< The socket is up
   CL_COM_OPEN_SSL_CONNECT_INIT,      ///< About to start the SSL handshake
   CL_COM_OPEN_SSL_CONNECT,           ///< SSL handshake running
   /** @} */

   /** @name When #CL_ACCEPTING - taking an incoming connection
    * @{ */
   CL_COM_ACCEPT_INIT,                ///< About to accept
   CL_COM_ACCEPT,                     ///< Accepting, including the SSL handshake if any
   /** @} */

   /** @name When #CL_CONNECTING - the CM/CRM handshake
    *
    * The `READ_*` values are the service's side, the `SEND_*` values the
    * client's.
    * @{ */
   CL_COM_READ_INIT,                  ///< Service: about to read the client's connect message
   CL_COM_READ_GMSH,                  ///< Service: reading the GMSH length prefix
   CL_COM_READ_CM,                    ///< Service: reading the CM itself
   CL_COM_READ_INIT_CRM,              ///< Service: building the CRM, having decided whether to admit the client
   CL_COM_READ_SEND_CRM,              ///< Service: sending the CRM
   CL_COM_SEND_INIT,                  ///< Client: about to send its connect message
   CL_COM_SEND_CM,                    ///< Client: sending the CM
   CL_COM_SEND_READ_GMSH,             ///< Client: reading the GMSH prefix of the answer
   CL_COM_SEND_READ_CRM,              ///< Client: reading the CRM, which says whether it was admitted
   /** @} */

   /** @name When #CL_CONNECTED
    * @{ */
   CL_COM_WORK,                       ///< Carrying messages; the normal state
   CL_COM_RECEIVED_CCM,               ///< The peer asked to close
   CL_COM_SENDING_CCM,                ///< We asked to close
   CL_COM_WAIT_FOR_CCRM,              ///< Waiting for the peer to confirm our close
   CL_COM_SENDING_CCRM,               ///< Confirming the peer's close
   CL_COM_DONE,                       ///< Both sides agreed; nothing more will be carried
   /** @} */

   /** @name When #CL_CLOSING
    * @{ */
   CL_COM_DO_SHUTDOWN,                ///< Tearing the socket down
   CL_COM_SHUTDOWN_DONE               ///< Torn down
   /** @} */

} cl_connection_sub_state_type;


/** @brief How far one message has got
 *
 * Sending and receiving are the same three steps in the same order: the GMSH
 * length prefix, the MIH describing the message, then the payload. A message
 * can be half sent when a socket blocks, which is what these states exist to
 * remember.
 */
typedef enum cl_message_state_type {
   CL_MS_UNDEFINED = 1,   ///< Unset
   CL_MS_INIT_SND,        ///< About to send
   CL_MS_SND_GMSH,        ///< Sending the GMSH length prefix
   CL_MS_SND_MIH,         ///< Sending the message information header
   CL_MS_SND,             ///< Sending the payload
   CL_MS_INIT_RCV,        ///< About to receive
   CL_MS_RCV_GMSH,        ///< Reading the GMSH length prefix
   CL_MS_RCV_MIH,         ///< Reading the message information header
   CL_MS_RCV,             ///< Reading the payload
   CL_MS_READY,           ///< Complete; waiting for the application to take it
   /** A protocol message the commlib handles itself, not one for the application.
       @warning Must stay the highest value */
   CL_MS_PROTOCOL
} cl_message_state_t;


/** @brief Which SSL method is handed to `SSL_CTX_new()` */
typedef enum cl_ssl_method_type {
   CL_SSL_v23 = 1,   ///< The negotiating method, accepting whatever the peer offers
   CL_SSL_TLS = 2    ///< TLS
} cl_ssl_method_t;

/** @brief What a #cl_ssl_verify_func_t is being asked to check */
typedef enum cl_ssl_verify_mode_type {
   CL_SSL_PEER_NAME = 1,   ///< The host name in the peer's certificate
   CL_SSL_USER_NAME = 2    ///< The user name in it
} cl_ssl_verify_mode_t;

/** @brief Whether certificates come from files or from memory
 *
 * Reading them from memory is what lets a process hold a certificate it never
 * wrote to disk.
 */
typedef enum cl_ssl_cert_mode_type {
   CL_SSL_PEM_FILE = 1,   ///< The `ssl_*_pem_file` members name files
   CL_SSL_PEM_BYTE = 2    ///< They hold the PEM data itself
} cl_ssl_cert_mode_t;

/** @brief Application hook deciding whether a peer's certificate is acceptable
 *
 * The commlib can check that a certificate is valid; only the application
 * knows whether *this* peer may connect.
 *
 * @param mode         what `value` is - a host name or a user name
 * @param service_mode true when we are the service being connected to
 * @param value        the name out of the peer's certificate
 *
 * @return true to admit the peer
 */
typedef bool (*cl_ssl_verify_func_t)(cl_ssl_verify_mode_t mode, bool service_mode, const char *value);

/** @brief How much a `qping -dump` debug client is sent */
typedef enum cl_debug_client_def {
   CL_DEBUG_CLIENT_OFF = 0,   ///< No debug client attached
   CL_DEBUG_CLIENT_ALL,       ///< Both message traffic and application messages
   CL_DEBUG_CLIENT_MSG,       ///< Message traffic only
   CL_DEBUG_CLIENT_APP        ///< Application messages only
} cl_debug_client_t;
