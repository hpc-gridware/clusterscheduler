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
 * @brief The commlib's types: handles, connections, messages and their states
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
#include <arpa/inet.h>
#include <poll.h>
#include <sys/param.h>
#include <sys/time.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cinttypes>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include "comm/lists/ocs_Errors.h"
#include "comm/ocs_ApplicationTypes.h"
#include "comm/lists/ocs_Thread.h"
#include "comm/lists/ocs_StringList.h"
#include "comm/ocs_Endpoint.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_StatusMessage.h"
#include "comm/ocs_XmlTypes.h"
#include "uti/ocs_Alloc.h"
#include "uti/ocs_ByteBuffer.h"
#include "uti/ocs_OpenSSL.h"

namespace ocs::comm {
   class FdList;                 ///< The application file descriptors of a handle, see `ocs_FdList.h`
   class SendMessageQueue;       ///< The send queue of a handle, see `ocs_AppMessageQueue.h`
   class ReceivedMessageQueue;   ///< The received queue of a handle, see `ocs_AppMessageQueue.h`
   class MessageList;            ///< The messages of one direction of a connection, see `ocs_MessageList.h`
   class ConnectionList;         ///< The connections of a handle, see `ocs_ConnectionList.h`
   class TcpConnection;          ///< The TCP transport of a connection, see `ocs_TcpConnection.h`
   struct Connection;            ///< One connection of a handle, see `ocs_Connection.h`

   /** @brief Deleter of the owning pointers to the classes above
    *
    * Each operator is defined in the source file of its class, where the class is complete, so that code which sees
    * only the forward declarations here can create and destroy handles and connections (CS-3262). */
   struct ForwardDeleter {
      /**
       * @brief Delete a file descriptor list
       * @param list the list
       * @return nothing
       */
      void operator()(FdList *list) const;
      /**
       * @brief Delete a send queue
       * @param queue the queue
       * @return nothing
       */
      void operator()(SendMessageQueue *queue) const;
      /**
       * @brief Delete a received queue
       * @param queue the queue
       * @return nothing
       */
      void operator()(ReceivedMessageQueue *queue) const;
      /**
       * @brief Delete a message list
       * @param list the list
       * @return nothing
       */
      void operator()(MessageList *list) const;
      /**
       * @brief Delete a connection list
       * @param list the list
       * @return nothing
       */
      void operator()(ConnectionList *list) const;
      /**
       * @brief Delete the TCP transport of a connection
       * @param connection the transport
       * @return nothing
       */
      void operator()(TcpConnection *connection) const;
   };

   using FdListPtr = std::unique_ptr<FdList, ForwardDeleter>;                             ///< Owns a list
   using SendMessageQueuePtr = std::unique_ptr<SendMessageQueue, ForwardDeleter>;         ///< Owns a queue
   using ReceivedMessageQueuePtr = std::unique_ptr<ReceivedMessageQueue, ForwardDeleter>; ///< Owns a queue
   using MessageListPtr = std::unique_ptr<MessageList, ForwardDeleter>;                   ///< Owns a list
   using ConnectionListPtr = std::unique_ptr<ConnectionList, ForwardDeleter>;             ///< Owns a list
   using TcpConnectionPtr = std::unique_ptr<TcpConnection, ForwardDeleter>;               ///< Owns a transport

   /** @brief The connections of a handle the service refused with "service not ready" (CS-3522)
    *
    * Each connection carries a serial number unique within the process, see ocs::comm::Connection::serial. When the
    * connect response of a connection says "service not ready", its serial is recorded here, before the connection
    * is removed together with the messages queued on it. A sender that learnt the serial of the connection its
    * message was queued on can therefore still ask afterwards whether exactly that connection was refused.
    *
    * A refused connection never transmitted a message: the service decides at the connect response only, and a
    * message is written only once the connection is connected. So a recorded serial proves that every message
    * queued on that connection is lost unsent and may be sent again. A refusal of another connection, also one of
    * another thread using the same handle, proves nothing about the message and is not found by its serial.
    *
    * The record is bounded: it keeps the latest #KEPT refusals. A serial that fell out of it reads as not refused,
    * which is the safe direction - the message is not sent again.
    *
    * @note MT-NOTE: all members are MT safe
    */
   class RefusedConnections {
   public:
      static constexpr size_t KEPT = 64;   ///< How many refusals are remembered

      /**
       * @brief Record that the connection with this serial was refused
       * @param serial the serial of the connection, 0 is ignored
       * @param reason the reason the service gave
       * @return nothing
       */
      void record(const uint64_t serial, std::string reason) {
         if (serial == 0) {
            return;
         }
         const std::lock_guard lock(mutex);
         Refusal &slot = refusals[next % KEPT];
         slot.serial = serial;
         slot.reason = std::move(reason);
         ++next;
      }

      /**
       * @brief Was the connection with this serial refused?
       * @param serial the serial of the connection, 0 (unknown) is never refused
       * @param[out] reason receives the reason the service gave when it was, may be nullptr
       * @return true when the refusal of exactly this connection is recorded
       */
      bool was_refused(const uint64_t serial, std::string *reason) const {
         if (serial == 0) {
            return false;
         }
         const std::lock_guard lock(mutex);
         for (const Refusal &refusal : refusals) {
            if (refusal.serial == serial) {
               if (reason != nullptr) {
                  *reason = refusal.reason;
               }
               return true;
            }
         }
         return false;
      }

   private:
      /** @brief One recorded refusal */
      struct Refusal {
         uint64_t serial{0};   ///< Serial of the refused connection, 0 for an unused slot
         std::string reason;   ///< The reason the service gave
      };
      mutable std::mutex mutex;              ///< Guards #refusals and #next
      std::array<Refusal, KEPT> refusals{};  ///< Ring of the latest refusals
      uint64_t next{0};                      ///< How many refusals were recorded, the next slot modulo #KEPT
   };
}

/** @brief What a line in the debug client stream describes */
typedef enum cl_com_debug_message_tag_type {
   CL_DMT_MESSAGE = 1,   ///< Commlib message traffic; the default
   CL_DMT_APP_MESSAGE,   ///< A message the application logged
   CL_DMT_MAX_TYPE       ///< Not a tag: the count. @warning Must stay last
} cl_com_debug_message_tag_t;

/** @brief Which local port a TCP connect uses */
typedef enum cl_tcp_connect_def {
   CL_TCP_DEFAULT = 1,     ///< Any ephemeral port
   CL_TCP_RESERVED_PORT    ///< A port below 1024, which only root can bind - the peer can therefore trust that the caller was privileged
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
   CL_NO_THREAD,   ///< No commlib threads; the application must call `cl_commlib_trigger()` from its main loop or nothing moves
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
   CL_MS_PROTOCOL         ///< A protocol message the commlib handles itself, not one for the application. @warning Must stay the highest value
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


/** @brief What an attached `qping -dump` client is being fed
 *
 * Created with `cl_com_create_debug_client_setup()`. A handle owns its setup through
 * cl_com_handle_t::debug_client_setup; a stand-alone one is released with `cl_com_free_debug_client_setup()`.
 */
struct cl_debug_client_setup_t {
   /// How much to send; written by the commlib threads when a debug client comes or goes, read by application
   /// threads without a lock (CS-3791)
   std::atomic<cl_debug_client_t> dc_mode{CL_DEBUG_CLIENT_OFF};
   bool dc_dump_flag{false};       ///< Include the message payload, not just the headers
   int dc_app_log_level{0};        ///< Application log level to forward
   ocs::comm::StringList dc_debug_list;   ///< Queue of lines waiting to go to the debug client
};


/** @brief What a handle reports about itself
 *
 * This is what `qping -info` prints. The counters are per interval, reset at
 * `last_update`, not totals.
 *
 * @note `bytes_*` and `real_bytes_*` are not the same measurement:
 *       the plain ones count message payload, the `real_` ones count what
 *       actually went over the socket, protocol headers included.
 */
struct cl_com_handle_statistic_t {
   struct timeval last_update;             ///< When the counters below were last reset
   unsigned long new_connections;          ///< Connections opened since then
   unsigned long access_denied;            ///< Connections refused since then
   unsigned long nr_of_connections;        ///< Connections open right now - a level, not a counter
   unsigned long bytes_sent;               ///< Payload bytes sent since then
   unsigned long bytes_received;           ///< Payload bytes received since then
   unsigned long real_bytes_sent;          ///< Bytes on the wire, headers included
   unsigned long real_bytes_received;      ///< Bytes off the wire, headers included
   unsigned long unsend_message_count;     ///< Messages queued to send
   unsigned long unread_message_count;     ///< Messages received and waiting for the application to take them
   unsigned long application_status;       ///< Whatever the application's #cl_app_status_func_t returned
   std::string application_info;           ///< The text that came with it, empty for none
};

/** @brief One participant in the cluster's communication
 *
 * A handle is what an application creates to take part: the qmaster has one
 * that provides a service, every client has one that does not. It owns the
 * connections, the message queues, the threads if there are any, and every
 * timeout that governs them.
 *
 * `connect_port` and `service_port` are the giveaway for which kind it is -
 * exactly one of them is non-zero.
 */
struct cl_com_handle_t {
#if defined(OCS_WITH_OPENSSL)
   /** @brief SSL context for incoming connections, where we are the server; released through
    *         OpenSSLContext::mark_context_for_deletion() */
   ocs::uti::OpenSSL::ContextPtr ssl_server_context;
   /** @brief SSL context for outgoing connections, where we are the client; released like the server context */
   ocs::uti::OpenSSL::ContextPtr ssl_client_context;
#endif

   /** @brief What a `qping -dump` client attached to this handle gets; made by cl_com_create_debug_client_setup() */
   std::unique_ptr<cl_debug_client_setup_t> debug_client_setup;

   cl_framework_t framework;                  ///< Transport this handle and its connections use
   cl_tcp_connect_t tcp_connect_mode;         ///< Whether outgoing connects use a reserved port
   cl_xml_connection_type_t data_flow_type;   ///< Stream or message oriented
   bool service_provider;                     ///< This handle listens for clients

   int connect_port;   ///< Port we connect to. @warning Exactly one of this and #service_port is non-zero
   int service_port;   ///< Port we listen on. @warning Exactly one of this and #connect_port is non-zero

   std::unique_ptr<cl_com_endpoint_t> local;               ///< Who we are: component name, id and host
   std::unique_ptr<cl_com_handle_statistic_t> statistic;   ///< What `qping -info` reports

   /** @name Only used in #CL_RW_THREAD mode
    * @{ */
   /// Signalled by the read thread when a message is ready for the application
   ocs::comm::ThreadCondition::Ptr app_condition;
   ocs::comm::ThreadCondition::Ptr read_condition;    ///< Wakes the read thread
   ocs::comm::ThreadCondition::Ptr write_condition;   ///< Wakes the write thread
   ocs::comm::Thread *service_thread;    ///< Accepts connections and does the periodic housekeeping
   ocs::comm::Thread *read_thread;       ///< Reads from connections
   ocs::comm::Thread *write_thread;      ///< Writes to connections
   /** @} */

   pthread_mutex_t messages_ready_mutex;    ///< Guards #messages_ready_for_read
   unsigned long messages_ready_for_read;   ///< How many received messages are waiting, so the application need not walk the lists to find out

   pthread_mutex_t connection_list_mutex;   ///< Serializes opening a connection, so no peer gets two
   ocs::comm::ConnectionListPtr connection_list;               ///< Every connection of this handle
   ocs::comm::FdListPtr file_descriptor_list;                  ///< Application descriptors, see #cl_com_fd_data_t
   unsigned long next_free_client_id;       ///< Id handed to the next accepted client

   /** @brief Messages handed over by `cl_commlib_send_message()`, not yet on a connection */
   ocs::comm::SendMessageQueuePtr send_message_queue;
   /** @brief Messages ready for `cl_commlib_receive_message()`
    * @warning Entries reference connections and must be cleaned up when one is destroyed - the service thread does
    *          this periodically */
   ocs::comm::ReceivedMessageQueuePtr received_message_queue;
   /** @brief Carriers of the messages that connections had ready for the application when they were closed (CS-3627)
    *
    * A carrier is a #ocs::comm::Connection without socket: the peer, the message ids and the received message list
    * of the closed connection, which holds only ready messages; the entries of #received_message_queue name the
    * carrier instead of the closed connection, at their old places. Guarded by #messages_ready_mutex.
    * cl_connection_list_destroy_connections_to_close() frees a carrier once the application took its messages or
    * the message timeout discarded them, ocs_comm_discard_parked_connections() frees all of them at handle shutdown.
    */
   std::vector<ocs::comm::Connection *> parked_connections;
   /** @brief The size of #parked_connections, written under #messages_ready_mutex, read without it as a hint */
   std::atomic<std::size_t> parked_connection_count{0};

   /** @name Limits
    * @{ */
   unsigned long max_open_connections;   ///< How many connections this handle accepts at once
   cl_max_count_t max_con_close_mode;    ///< What to do when that number is reached
   cl_xml_connection_autoclose_t auto_close_mode;   ///< Whether connections this handle opens may be closed by the service to make room
   int max_write_threads;   ///< Upper bound on write threads
   int max_read_threads;    ///< Upper bound on read threads
   /** @} */

   /** @name Timeouts, all in seconds unless the name says otherwise
    * @{ */
   int select_sec_timeout;         ///< How long one `poll()` waits
   int select_usec_timeout;        ///< Microseconds added to that
   int connection_timeout;         ///< Drop a connected client that sends nothing for this long
   int close_connection_timeout;   ///< How long a closing connection waits for the close handshake (CS-3627)
   int read_timeout;               ///< Give up on a read that makes no progress
   int write_timeout;              ///< Give up on a write that makes no progress
   int open_connection_timeout;    ///< Give up on a connect
   int acknowledge_timeout;        ///< Give up waiting for an acknowledgement
   int message_timeout;            ///< Discard a received message the application never took
   /** @} */
   int synchron_receive_timeout;   ///< How long a synchronous receive waits
   int last_heard_from_timeout;    ///< @warning Do not use; kept for compatibility only

   /** @name Service state
    * @{ */
   /** @brief Set when this handle is shutting down: 1 keeps the received messages, 2 returns unsolicited response
    *         messages to the application
    *
    * Written by cl_commlib_shutdown_handle() with release, read by the I/O threads and the send and receive paths
    * of other application threads with acquire, none of which holds a common lock with the writer (CS-3471). */
   std::atomic<int> do_shutdown{0};
   bool max_connection_count_reached;          ///< #max_open_connections is exhausted
   bool max_connection_count_found_connection_to_close;   ///< A closable connection was found while the limit was reached
   /** @brief The connection `cl_commlib_receive_message()` delivered the latest message from
    *
    * Written and read under the connection list lock (CS-3439). The max connection count check spares this
    * connection when it picks the oldest one to close. Only compared, never dereferenced: once the connection is
    * freed the value is stale, and a new connection at the same address is spared once in its place, which affects
    * the choice of the connection to close only, not memory safety. */
   ocs::comm::Connection *last_receive_message_connection;
   long shutdown_timeout;                      ///< How long the shutdown may take
   /** When timeouts are ignored, still wait for the CCRM of the connections opened by this handle,
    * see cl_com_set_wait_for_ccrm_ignored_timeouts() */
   bool wait_for_ccrm_ignored_timeouts;
   ocs::comm::Connection *service_handler;       ///< The listening connection, when #service_provider is set
   struct timeval start_time;                  ///< When the handle was created
   struct timeval last_statistic_update_time;  ///< Service thread: when the statistics were last recalculated
   struct timeval last_message_queue_cleanup_time;   ///< Service thread: when the received queue was last swept
   struct timeval last_trigger_work_time;      ///< CL_NO_THREAD: when the once-a-second work ran
   /** @} */

   /** @brief The connections this handle opened that the service refused with "service not ready" (CS-3522)
    *
    * Kept per handle, so that a sender asks only the handle its message was sent through; within the handle a
    * refusal is found by the serial of the refused connection, so that threads sharing the handle do not take
    * each other's refusals for their own, see cl_com_connection_refused_not_ready(). */
   ocs::comm::RefusedConnections refused_not_ready;
};

/** @brief The part of a resolver result the commlib uses
 *
 * The commlib reads the official name, the aliases and the addresses of a
 * `struct hostent`; this holds exactly that, by value. The addresses are IPv4
 * addresses in network byte order, as `h_addr_list` holds them. A result made
 * from a successful lookup has at least one address.
 */
struct cl_com_hostent_t {
   std::string name;                      ///< The official name of the host
   std::vector<std::string> aliases;      ///< The alias names, in the order the resolver returned them
   std::vector<struct in_addr> addresses; ///< The addresses, in the order the resolver returned them
};

/** @brief One entry of the host name cache
 *
 * Name resolution is on the path of every connection, so results are cached -
 * including the failures, which is what `resolve_error` is for: a host that
 * does not resolve must not be looked up again on every attempt.
 *
 * Made with `new` and released with HostResolve::free_hostspec(). The entry holds
 * the address and the resolver result by value; an entry copies like a value.
 */
struct cl_com_host_spec_t {
   /// The resolver result, set only if the lookup succeeded
   std::optional<cl_com_hostent_t> hostent;
   /// The address, set once it is known
   std::optional<struct in_addr> address;
   std::string unresolved_name;          ///< The name as the caller gave it, empty for an entry looked up by address
   std::string resolved_name;            ///< The name the resolver returned, empty while it does not resolve
   int resolve_error{0};                 ///< The `CL_RETVAL_*` code from `cl_com_gethostbyname()`
   long last_resolve_time{0};            ///< When the lookup was last done, for expiry
   long creation_time{0};                ///< When this entry was created

};

/** @brief Application hook for a descriptor the commlib does not own
 *
 * Lets an application put its own descriptors into the commlib's `poll()`
 * instead of running a second event loop beside it.
 *
 * @param fd          the descriptor
 * @param read_ready  it is readable
 * @param write_ready it is writable
 * @param user_data   whatever was registered along with it
 * @param err_val     non-zero when `poll()` reported an error on it
 *
 * @return #CL_RETVAL_OK to keep the descriptor registered
 *
 * @warning Any other return value **removes the descriptor from the list**.
 *
 * @warning The callback runs while the file descriptor list of the handle is locked. It must not register or
 * unregister descriptors or set a write wish (cl_com_external_fd_register(), cl_com_external_fd_unregister(),
 * cl_com_external_fd_set_write_ready()): the lock is not recursive, the call deadlocks (undefined behaviour of
 * std::mutex). To drop its own descriptor, a callback returns a value other than #CL_RETVAL_OK; a broken
 * descriptor is dropped whatever its callback returns.
 */
typedef int   (*cl_fd_func_t)(int fd, bool read_ready, bool write_ready, void *user_data, int err_val);

/** @brief One registered application descriptor */
struct cl_com_fd_data_t {
   int fd;                            ///< The descriptor
   cl_select_method_t select_mode;    ///< What it is watched for
   bool read_ready;                   ///< `poll()` says it is readable
   bool write_ready;                  ///< `poll()` says it is writable
   bool ready_for_writing;            ///< The application says it has something to write
   cl_fd_func_t callback;             ///< Called when it becomes ready
   void *user_data;                   ///< Passed back to the callback
};


/** @brief One message, in flight or waiting
 *
 * The same struct is used in both directions. `message_snd_pointer` and
 * `message_rcv_pointer` are how a half-transferred message survives a socket
 * that blocked: they say how much of `payload` has already gone out or come
 * in.
 *
 * The payload is owned by the message (CS-3262): a message is made with
 * cl_com_create_message() (ocs::uti::create()) and freed with
 * cl_com_free_message() (ocs::uti::destroy()), never with c_alloc() or
 * c_free(), because the payload has a destructor. Whoever wants to keep the
 * bytes beyond the message moves them out, e.g. into a pack buffer.
 */
struct cl_com_message_t {
   cl_message_state_t message_state;      ///< How far it has got
   cl_xml_mih_data_format_t message_df;   ///< Data format from the MIH: binary, XML, or one of the protocol messages
   cl_xml_ack_type_t message_mat;         ///< Acknowledge type: none, on receipt, or after the application processed it
   int message_ack_flag;                  ///< Set once the acknowledgement is done
   /// Set while a thread waits for the acknowledgement of this message (cl_commlib_check_for_ack() blocking, a
   /// synchronous cl_commlib_send_message()); such a message holds up the close of its connection (CS-3458)
   bool message_ack_awaited;
   /// Set when this message is the response to a SIM, i.e. a `qping` answer; released with the message
   std::unique_ptr<ocs::comm::StatusInfo> message_sirm;
   unsigned long message_tag;             ///< The application's own tag
   unsigned long message_id;              ///< Id of this message
   unsigned long message_response_id;     ///< The id this message answers, if it answers one
   unsigned long message_length;          ///< Payload length: announced by the MIH, then `payload.size()`
   unsigned long message_snd_pointer;     ///< How much has been written out so far
   unsigned long message_rcv_pointer;     ///< How much has been read in so far
   struct timeval message_receive_time;   ///< When it arrived
   struct timeval message_remove_time;    ///< When it may be discarded unread
   struct timeval message_send_time;      ///< When it went out
   struct timeval message_insert_time;    ///< When it was queued
   ocs::ByteBuffer payload;               ///< The payload, empty until it is allocated or handed over
};


/** @brief The same counters as #cl_com_handle_statistic_t, per connection */
struct cl_com_con_statistic_t {
   struct timeval last_update;        ///< When the counters below were last reset
   unsigned long bytes_sent;          ///< Payload bytes sent since then
   unsigned long bytes_received;      ///< Payload bytes received since then
   unsigned long real_bytes_sent;     ///< Bytes on the wire, headers included
   unsigned long real_bytes_received; ///< Bytes off the wire, headers included
};
