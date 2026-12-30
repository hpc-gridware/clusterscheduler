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
 * @brief One connection of a commlib handle
 */

#include <cstdint>
#include <memory>
#include <string>

#include <sys/time.h>

#include "comm/cl_data_types.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_Endpoint.h"
#include "comm/ocs_MessageHeader.h"

namespace ocs::comm {

   /** @brief One connection of a #cl_com_handle_t
    *
    * Three endpoints rather than two: #local and #remote are the connection as
    * it exists, while #client_dst is who the client *asked* for in its CM. They
    * differ when a client reached us under a name we do not call ourselves,
    * which is what makes the mismatch diagnosable instead of just a refusal.
    *
    * An aggregate without a constructor of its own: create() creates it value-initialized and fills it in,
    * destroy() destroys it. All fields are public.
    */
   struct Connection {

      /** @brief Number of this connection, unique within the process and never reused, 0 for none (CS-3522)
       *
       * Set once when the connection is created. A sender learns the serial of the connection its message is queued
       * on and can ask afterwards whether exactly that connection was refused, see ocs::comm::RefusedConnections. */
      uint64_t serial;

      /** @brief A SIM is out asking whether the peer is still there; set means one is already in flight, so a second
       *         is not sent */
      bool check_endpoint_flag;
      unsigned long check_endpoint_mid;   ///< Message id of that SIM

      cl_error_func_t error_func;         ///< Application hook called on errors, may be nullptr
      /// Application hook turning a numeric tag into a name for debug clients, may be nullptr
      cl_tag_name_func_t tag_name_func;

      std::unique_ptr<cl_com_endpoint_t> remote;      ///< The peer
      std::unique_ptr<cl_com_endpoint_t> local;       ///< Us
      std::unique_ptr<cl_com_endpoint_t> client_dst;  ///< Who the client addressed in its CM, which need not be #local

      unsigned long last_send_message_id;       ///< Id given to the last message sent
      unsigned long last_received_message_id;   ///< Id of the last message received

      ocs::comm::MessageListPtr received_message_list;   ///< Messages read off this connection
      ocs::comm::MessageListPtr send_message_list;       ///< Messages queued for this connection

      cl_com_handle_t *handler;   ///< The handle this connection belongs to


      cl_framework_t framework_type;               ///< Transport, which decides whose read/write functions are used
      cl_tcp_connect_t tcp_connect_mode;           ///< Whether the socket was created on a reserved port
      cl_connection_t connection_type;             ///< Which directions this connection carries
      cl_service_handler_t service_handler_flag;   ///< Whether this is the listening socket or a peer
      cl_data_ready_flag_t data_write_flag;        ///< There is something to write
      /// ...and `poll()` says the socket will take it. Set by ocs::comm::ConnectionPoll::wait()
      cl_data_ready_flag_t fd_ready_for_write;
      cl_data_ready_flag_t data_read_flag;         ///< There is something to read

      cl_connection_state_t connection_state;              ///< Where the connection is
      /// Where inside that state; only meaningful together with it
      cl_connection_sub_state_type connection_sub_state;

      bool was_accepted;    ///< Came in through `accept()`
      bool was_opened;      ///< Went out through `connect()`
      /** @brief The application closed the connection discarding its unread messages: they are deleted with the
       *         connection, not kept for the application (CS-3627); set under the connection list lock */
      bool discard_unread_on_close;
      /** @brief This is the carrier of the messages a closed connection had ready for the application, not a
       *         connection (CS-3627): no socket, not in the connection list, see ocs_comm_park_ready_messages() */
      bool is_carrier;
      std::string client_host_name;           ///< The peer's resolved host name, empty if its address did not resolve
      cl_xml_connection_status_t crm_state;   ///< What we answered, or were answered, in the CRM
      std::string crm_state_error;            ///< Why, when #crm_state is a denial - the text a rejected client is told

      /** @name Data flow
       * @{ */
      cl_xml_connection_type_t data_flow_type;   ///< Stream or message oriented
      cl_xml_data_format_t data_format_type;     ///< Binary or XML payload
      /** @} */

      /** @name The read and write buffers
       *
       * Both buffers carry three positions rather than one, because filling and
       * consuming are separate steps: bytes arrive into `_pos`, and `_processed`
       * follows behind as they are parsed out.
       * @{ */
      unsigned long data_buffer_size;      ///< Size of both buffers
      std::unique_ptr<cl_byte_t[]> data_read_buffer;    ///< Buffer bytes are read into
      std::unique_ptr<cl_byte_t[]> data_write_buffer;   ///< Buffer bytes are written from
      /// The length prefix of the message currently being read
      std::unique_ptr<ocs::comm::GeneralHeader> read_gmsh_header;

      long read_buffer_timeout_time;       ///< When the read in progress gives up
      long write_buffer_timeout_time;      ///< When the write in progress gives up

      unsigned long data_write_buffer_pos;         ///< How far the buffer is filled
      unsigned long data_write_buffer_processed;   ///< How much of that has gone out
      unsigned long data_write_buffer_to_send;     ///< Position of the last byte that has to go
      unsigned long data_read_buffer_pos;          ///< How far the buffer is filled
      unsigned long data_read_buffer_processed;    ///< How much of that has been parsed out
      /** @} */

      /// Last time anything moved, base of #cl_com_handle_t::connection_timeout
      struct timeval last_transfer_time;
      struct timeval connection_close_time;     ///< When the CCRM arrived
      struct timeval connection_connect_time;   ///< When the CM/CRM handshake completed
      long shutdown_timeout;                    ///< How long this connection's shutdown may take

      std::unique_ptr<cl_com_con_statistic_t> statistic;   ///< Byte counters for this connection
      cl_xml_connection_autoclose_t auto_close_type;   ///< Whether the service may close this connection to make room
      /// A read thread is working on it. @warning While set the connection must not be deleted
      bool is_read_selected;
      /// A write thread is working on it. @warning While set the connection must not be deleted
      bool is_write_selected;

      /// The transport: socket, ports and TLS layer, for #CL_CT_TCP and #CL_CT_SSL_TLS alike (CS-3748)
      ocs::comm::TcpConnectionPtr tcp;

      /** @name Lifecycle
       * @{ */
      static int create(Connection **connection);
      static int destroy(Connection **connection);
      void dump() const;   ///< Defined only when `CL_DO_COMMUNICATION_DEBUG` is on
      /** @} */

      /** @name Transport, dispatched on #framework_type to ocs::comm::TcpConnection
       * @{ */
      int read_gmsh(unsigned long *only_one_read);
      int read(cl_byte_t *message, unsigned long size, unsigned long *only_one_read);
      int write(cl_byte_t *message, unsigned long size, unsigned long *only_one_write);
      int complete_accept(long timeout);
      int complete_shutdown() const;
      /** @} */

      /** @name Ports and socket of the transport
       * @{ */
      int get_service_port(int *port) const;
      int get_client_socket_in_port(int *port) const;
      int get_fd(int *fd) const;
      std::string get_ip() const;
      int get_connect_port(int *port) const;
      int set_connect_port(int port);
      /** @} */

      /** @name Turning the enum fields into names
       *
       * One per enum field. Their only callers are the diagnostic output - log lines, `qping -info` and the debug
       * client - which is why they all return a static string rather than filling a buffer.
       * @{ */
      [[nodiscard]] const char *framework_type_name() const;         ///< Name of the transport
      [[nodiscard]] const char *connection_type_name() const;        ///< Name of the direction
      [[nodiscard]] const char *service_handler_flag_name() const;   ///< Whether it is the listening socket
      [[nodiscard]] const char *data_write_flag_name() const;        ///< Whether there is data to write
      [[nodiscard]] const char *data_read_flag_name() const;         ///< Whether there is data to read
      [[nodiscard]] const char *state_name() const;                  ///< Name of the state
      [[nodiscard]] const char *sub_state_name() const;              ///< Name of the sub state within the state
      [[nodiscard]] const char *data_flow_type_name() const;         ///< Stream or message oriented
      /** @} */

      /** @name Debug clients
       * @{ */
      int add_debug_message(const char *message, cl_com_message_t *ms) const;
      /** @} */

      /** @name Client side: opening the connection to a service
       * @{ */
      int open(int timeout, cl_com_endpoint_t *remote_endpoint, cl_com_endpoint_t *local_endpoint);
      /** @} */

      /** @name Service side, only valid on the listening connection
       *
       * listen() makes this connection the service handler, accept() takes the connection requests queueing on
       * it, stop_listen() shuts the service down.
       * @{ */
      int listen(cl_com_endpoint_t *local_endpoint);
      int accept(Connection **new_connection);
      int stop_listen();
      /** @} */

      /** @name The CM/CRM connect handshake, defined in ocs_ConnectionHandshake.cc
       * @{ */
      int complete_request(ConnectionList &connection_list, const ConnectionList::Lock &connection_list_lock,
                           long timeout, cl_select_method_t select_mode);
      /** @} */

      /** @name Protocol messages queued on the send message list, defined in cl_commlib.cc
       *
       * They go through the send message list helpers of cl_commlib.cc, which the dtrace probes in
       * `source/scripts/dtrace/monitor.d` hook by name.
       * @{ */
      int send_ack_message(const cl_com_message_t *message);
      int send_ccm_message();
      int send_ccrm_message();
      int send_sim_message(unsigned long *mid);
      int send_sirm_message(const cl_com_message_t *message, unsigned long starttime, unsigned long runtime,
                            unsigned long buffered_read_messages, unsigned long buffered_write_messages,
                            unsigned long connection_count, unsigned long application_status, const char *infotext);
      /** @} */

   private:
      int send_protocol_message(ocs::ByteBuffer &&payload, cl_xml_mih_data_format_t df, unsigned long *mid);

      /** @name Service side sub-states of complete_request()
       *
       * Each handles one sub-state of an accepted connection. #CL_RETVAL_OK means the sub-state is done and
       * complete_request() goes on with the next one in the same call; any other code is returned by
       * complete_request() at once, with the state left as the method left it.
       * @{ */
      int service_read_init(long timeout);
      int service_read_gmsh();
      int service_read_cm(ConnectionList &connection_list, const ConnectionList::Lock &connection_list_lock);
      int service_decide_crm(ConnectionList &connection_list, const ConnectionList::Lock &connection_list_lock,
                             long timeout);
      int service_send_crm();
      /** @} */

      /** @name Client side sub-states of complete_request()
       *
       * Each handles one sub-state of a connection this side opened, same contract as the service side ones.
       * client_read_crm() handles the last sub-state checked, so its #CL_RETVAL_OK ends the call with #CL_RETVAL_OK.
       * @{ */
      int client_send_init(long timeout);
      int client_send_cm(long timeout);
      int client_read_gmsh();
      int client_read_crm();
      /** @} */
   };

} // namespace ocs::comm
