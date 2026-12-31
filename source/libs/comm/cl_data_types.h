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
 * @brief The commlib's types: handles, connections and messages
 *
 * The enumerations - the wire protocol message states, the connection state machines, the SSL and debug client
 * modes - live in `ocs_CommTypes.h`.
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
#include "comm/ocs_CommTypes.h"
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
   // The thread pointers are stored by cl_com_create_handle() once a thread runs and read without a lock by the
   // other commlib threads to wake each other up (CS-3808). The write and the read thread are started before the
   // service thread, which accepts the connections, so both are known before any connection exists.
   std::atomic<ocs::comm::Thread *> service_thread{nullptr};   ///< Accepts connections and does the housekeeping
   std::atomic<ocs::comm::Thread *> read_thread{nullptr};      ///< Reads from connections
   std::atomic<ocs::comm::Thread *> write_thread{nullptr};     ///< Writes to connections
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
