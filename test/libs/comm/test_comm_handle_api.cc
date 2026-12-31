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
 * @brief Module test of the handle API around the endpoint and the external fd lists (CS-3262)
 *
 * Covers the commlib functions on top of ocs::comm::EndpointList and ocs::comm::FdList (steps 8g and 8h of the
 * commlib redesign) through a server and a client handle in one process, without threads (CL_NO_THREAD):
 *   - SEARCH-01 cl_commlib_search_endpoint() over the connections of a handle;
 *   - SEARCH-02 cl_commlib_search_endpoint() over the known endpoints: name matching, order, duplicates;
 *   - EXTFD-01 cl_com_external_fd_register(), _set_write_ready() and _unregister() and their codes;
 *   - EXTFD-02 a registered descriptor that becomes readable gets its callback from cl_commlib_trigger();
 *   - REFUSE-01 a connection refused with "service not ready" is found by its serial only, not by the serial of
 *     another connection of the same handle (CS-3522);
 *   - REFUSE-02 the bounded record of refused connections;
 *   - REFUSE-03 a new connection to an endpoint that admitted an earlier one is refused: only the new serial reads
 *     as refused, and its message never reaches the service (CS-3522).
 */

#include <cstdio>
#include <csignal>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <sys/time.h>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/ocs_Message.h"
#include "comm/ocs_ConnectionList.h"
#include "uti/ocs_ByteBuffer.h"

#include "ocs_module_test.h"

namespace {
   constexpr unsigned long SERVER_ID = 1;   ///< component id of the server handle
   constexpr unsigned long CLIENT_ID = 2;   ///< component id of the client handle, not the server's
   constexpr unsigned long KNOWN_ID = 7;    ///< component id of the known endpoint that has no connection
   constexpr unsigned long SHARER_ID = 8;   ///< component id of the client handle REFUSE-01 sends through
   constexpr unsigned long STARTING_ID = 9; ///< component id of the server handle that refuses for now
   constexpr unsigned long TEST_TAG = 4712; ///< tag of the test message
   constexpr int QUIET_TRIGGERS = 50;       ///< how often the handles are moved before "nothing arrived" is judged
   constexpr int RECEIVE_SECONDS = 20;      ///< how long a message or a callback may take

   cl_com_handle_t *server = nullptr; ///< the receiving handle, listening on a free port
   cl_com_handle_t *client = nullptr; ///< the sending handle
   cl_com_handle_t *sharer = nullptr;   ///< a client handle without connect port, connecting by known endpoints
   cl_com_handle_t *starting = nullptr; ///< a second server, refusing endpoints while REFUSE-01 or -03 runs

   int callback_calls = 0;      ///< how often fd_callback() was called
   int callback_fd = -1;        ///< the descriptor of its last call
   bool callback_read = false;  ///< the read flag of its last call


   /**
    * @brief Move both handles once
    * @return nothing
    */
   void
   trigger_all() {
      cl_commlib_trigger(client, 0);
      cl_commlib_trigger(server, 0);
      if (sharer != nullptr) {
         cl_commlib_trigger(sharer, 0);
      }
      if (starting != nullptr) {
         cl_commlib_trigger(starting, 0);
      }
   }

   /**
    * @brief Send one message to a server handle and receive it, so that both have a connection
    * @param from the sending handle, nullptr for the client
    * @param[out] serial receives the serial of the connection the message was queued on, may be nullptr
    * @param to the receiving server handle, nullptr for the server
    * @return true if the message arrived
    */
   bool
   round_trip(cl_com_handle_t *from = nullptr, uint64_t *serial = nullptr, cl_com_handle_t *to = nullptr) {
      cl_com_handle_t *receiver = to != nullptr ? to : server;
      ocs::ByteBuffer payload;
      payload.resize(16);
      memset(payload.data(), 'x', payload.size());
      if (cl_commlib_send_message(from != nullptr ? from : client, receiver->local->comp_host.c_str(),
                                  receiver->local->comp_name.c_str(), receiver->local->comp_id, CL_MIH_MAT_NAK,
                                  std::move(payload), nullptr, 0, TEST_TAG, false, serial) != CL_RETVAL_OK) {
         return false;
      }
      struct timeval start{};
      gettimeofday(&start, nullptr);
      while (true) {
         trigger_all();
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         const int ret = cl_commlib_receive_message(receiver, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         const bool received = ret == CL_RETVAL_OK && message != nullptr;
         if (message != nullptr) {
            cl_com_free_message(&message);
         }
         if (received) {
            return true;
         }
         struct timeval now{};
         gettimeofday(&now, nullptr);
         if (now.tv_sec - start.tv_sec > RECEIVE_SECONDS) {
            return false;
         }
      }
   }

   /**
    * @brief Move all handles for a while and check that the receiver got no message meanwhile
    * @param receiver the server handle that must not receive anything
    * @return true when no message arrived
    */
   bool
   nothing_delivered(cl_com_handle_t *receiver) {
      for (int i = 0; i < QUIET_TRIGGERS; ++i) {
         trigger_all();
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         cl_commlib_receive_message(receiver, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         if (message != nullptr) {
            cl_com_free_message(&message);
            return false;
         }
      }
      return true;
   }

   /**
    * @brief Number of connections a handle has
    * @param handle the handle
    * @return the number of entries in its connection list
    */
   size_t
   connection_count(cl_com_handle_t *handle) {
      const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
      return handle->connection_list->connections(lock).size();
   }

   /**
    * @brief Callback of the external descriptor: notes the call and drains one byte
    * @param fd the descriptor
    * @param read_ready whether it is readable
    * @param write_ready whether it is writable
    * @param user_data unused
    * @param err_val the poll() events of a broken descriptor, else 0
    * @return CL_RETVAL_OK
    */
   int
   fd_callback(const int fd, const bool read_ready, [[maybe_unused]] const bool write_ready,
               [[maybe_unused]] void *user_data, [[maybe_unused]] const int err_val) {
      ++callback_calls;
      callback_fd = fd;
      callback_read = read_ready;
      if (read_ready) {
         char byte = 0;
         [[maybe_unused]] const ssize_t got = read(fd, &byte, 1);
      }
      return CL_RETVAL_OK;
   }

   /**
    * @brief SEARCH-01: the connections of a handle
    * @return nothing
    */
   void
   test_search_connected() {
      const bool connected = round_trip();
      CHECK(1, "a round trip connects client and server", connected);

      std::vector<ocs::comm::EndpointEntry> matches(3);
      char name[] = "client";
      int ret = cl_commlib_search_endpoint(server, nullptr, name, 0, true, matches);
      CHECK(2, "the server finds the client connection by name, and the result is cleared first",
            ret == CL_RETVAL_OK && matches.size() == 1 && matches[0].comp_name == "client" &&
            matches[0].comp_id == CLIENT_ID);

      char upper[] = "CLIENT";
      ret = cl_commlib_search_endpoint(server, nullptr, upper, 0, true, matches);
      CHECK(3, "a connection matches its name case-insensitively", ret == CL_RETVAL_OK && matches.size() == 1);

      ret = cl_commlib_search_endpoint(server, nullptr, nullptr, CLIENT_ID, true, matches);
      const bool by_id = ret == CL_RETVAL_OK && matches.size() == 1;
      char nobody[] = "nobody";
      ret = cl_commlib_search_endpoint(server, nullptr, nobody, 0, true, matches);
      CHECK(4, "a connection is found by id; an unknown name finds nothing",
            by_id && ret == CL_RETVAL_OK && matches.empty());

      matches.resize(2);
      CHECK(5, "a nullptr handle is CL_RETVAL_PARAMS and leaves the result empty",
            cl_commlib_search_endpoint(nullptr, nullptr, name, 0, true, matches) == CL_RETVAL_PARAMS &&
            matches.empty());
   }

   /**
    * @brief SEARCH-02: known endpoints
    * @return nothing
    */
   void
   test_search_known() {
      // relies on the connection SEARCH-01 made, which the frame runs first
      const char *host = server->local->comp_host.c_str();
      const int defined = cl_com_append_known_endpoint_from_name(host, "known_comp", KNOWN_ID, 1234,
                                                                 CL_CM_AC_ENABLED, true);
      std::vector<ocs::comm::EndpointEntry> matches;
      char known[] = "known_comp";
      int ret = cl_commlib_search_endpoint(server, nullptr, known, 0, false, matches);
      CHECK(11, "a known endpoint without a connection is found, with its port, autoclose mode and static flag",
            defined == CL_RETVAL_OK && ret == CL_RETVAL_OK && matches.size() == 1 &&
            matches[0].service_port == 1234 && matches[0].autoclose == CL_CM_AC_ENABLED && matches[0].is_static);

      ret = cl_commlib_search_endpoint(server, nullptr, known, 0, true, matches);
      const bool skipped = ret == CL_RETVAL_OK && matches.empty();
      char known_upper[] = "KNOWN_COMP";
      ret = cl_commlib_search_endpoint(server, nullptr, known_upper, 0, false, matches);
      CHECK(12, "only_connected skips it, and a known endpoint matches its name case-sensitively",
            skipped && ret == CL_RETVAL_OK && matches.empty());

      // the endpoint of the client connection becomes a known endpoint too, with its own port
      cl_com_endpoint_t *remote = nullptr;
      {
         const ocs::comm::ConnectionList::Lock lock = server->connection_list->lock();
         const ocs::comm::ConnectionList::Connections &connections = server->connection_list->connections(lock);
         if (!connections.empty()) {
            remote = cl_com_dup_endpoint(connections.front()->remote.get());
         }
      }
      const int appended = remote != nullptr ? cl_com_append_known_endpoint(remote, 4321, CL_CM_AC_DISABLED, false)
                                             : CL_RETVAL_PARAMS;
      char client_name[] = "client";
      ret = cl_commlib_search_endpoint(server, nullptr, client_name, 0, false, matches);
      CHECK(13, "an endpoint that is connected and known is reported once, with the data of the known endpoint",
            appended == CL_RETVAL_OK && ret == CL_RETVAL_OK && matches.size() == 1 &&
            matches[0].service_port == 4321);

      // the connect of the client made the server a known endpoint too, before known_comp was defined
      ret = cl_commlib_search_endpoint(server, host, nullptr, 0, false, matches);
      const bool in_order = ret == CL_RETVAL_OK && matches.size() == 3 && matches[0].comp_name == "client" &&
                            matches[1].comp_name == "server" && matches[2].comp_name == "known_comp";
      CHECK(14, "by host, the connection comes first, the known endpoints follow in the order they were defined",
            in_order);
      if (!in_order) {
         for (const ocs::comm::EndpointEntry &match : matches) {
            printf("      match %s/%s/%lu port %d\n", match.comp_host.c_str(), match.comp_name.c_str(), match.comp_id,
                   match.service_port);
         }
      }

      const int removed = remote != nullptr ? cl_com_remove_known_endpoint(remote) : CL_RETVAL_PARAMS;
      cl_com_free_endpoint(&remote);
      CHECK(15, "a known endpoint is removed, a static one is not",
            removed == CL_RETVAL_OK &&
            cl_com_remove_known_endpoint_from_name(host, "known_comp", KNOWN_ID) == CL_RETVAL_UNKNOWN_ENDPOINT);
   }

   /**
    * @brief EXTFD-01: register, write wish, unregister
    * @return nothing
    */
   void
   test_external_fd_codes() {
      int fds[2] = {-1, -1};
      if (pipe(fds) != 0) {
         CHECK(21, "a pipe is created", false);
         return;
      }
      int service_fd = -1;
      if (server->service_handler != nullptr) {
         server->service_handler->get_fd(&service_fd);
      }

      CHECK(21, "a descriptor is registered, and registering it again is accepted",
            cl_com_external_fd_register(client, fds[0], fd_callback, CL_R_SELECT, nullptr) == CL_RETVAL_OK &&
            cl_com_external_fd_register(client, fds[0], fd_callback, CL_R_SELECT, nullptr) == CL_RETVAL_OK);
      CHECK(22, "a nullptr handle or callback and an invalid descriptor are CL_RETVAL_PARAMS",
            cl_com_external_fd_register(nullptr, fds[0], fd_callback, CL_R_SELECT, nullptr) == CL_RETVAL_PARAMS &&
            cl_com_external_fd_register(client, fds[0], nullptr, CL_R_SELECT, nullptr) == CL_RETVAL_PARAMS &&
            cl_com_external_fd_register(client, -1, fd_callback, CL_R_SELECT, nullptr) == CL_RETVAL_PARAMS);
      CHECK(23, "the service descriptor of the handle is CL_RETVAL_DUP_SOCKET_FD_ERROR",
            service_fd >= 0 &&
            cl_com_external_fd_register(server, service_fd, fd_callback, CL_R_SELECT, nullptr) ==
            CL_RETVAL_DUP_SOCKET_FD_ERROR);
      CHECK(24, "a write wish is taken for a registered descriptor only",
            cl_com_external_fd_set_write_ready(client, fds[0]) == CL_RETVAL_OK &&
            cl_com_external_fd_set_write_ready(client, fds[1]) == CL_RETVAL_PARAMS &&
            cl_com_external_fd_set_write_ready(nullptr, fds[0]) == CL_RETVAL_PARAMS);
      CHECK(25, "unregistering works once, then the descriptor is unknown: it was replaced, not duplicated",
            cl_com_external_fd_unregister(client, fds[0]) == CL_RETVAL_OK &&
            cl_com_external_fd_unregister(client, fds[0]) == CL_RETVAL_PARAMS &&
            cl_com_external_fd_unregister(nullptr, fds[0]) == CL_RETVAL_PARAMS);
      // whatever the checks found, the descriptor must not stay registered after its close
      cl_com_external_fd_unregister(client, fds[0]);
      close(fds[0]);
      close(fds[1]);
   }

   /**
    * @brief EXTFD-02: the callback of a readable descriptor
    * @return nothing
    */
   void
   test_external_fd_callback() {
      int fds[2] = {-1, -1};
      if (pipe(fds) != 0) {
         CHECK(31, "a pipe is created", false);
         return;
      }
      callback_calls = 0;
      cl_com_external_fd_register(client, fds[0], fd_callback, CL_R_SELECT, nullptr);
      trigger_all();
      const bool quiet = callback_calls == 0;
      const char byte = 'b';
      const bool written = write(fds[1], &byte, 1) == 1;
      struct timeval start{};
      gettimeofday(&start, nullptr);
      while (callback_calls == 0) {
         trigger_all();
         struct timeval now{};
         gettimeofday(&now, nullptr);
         if (now.tv_sec - start.tv_sec > RECEIVE_SECONDS) {
            break;
         }
      }
      CHECK(31, "a descriptor without data gets no call, a readable one gets its callback with the read flag",
            quiet && written && callback_calls >= 1 && callback_fd == fds[0] && callback_read);
      const int unregistered = cl_com_external_fd_unregister(client, fds[0]);
      const int calls = callback_calls;
      const bool rewritten = write(fds[1], &byte, 1) == 1;
      for (int i = 0; i < 20; ++i) {
         trigger_all();
      }
      CHECK(32, "an unregistered descriptor gets no call any more",
            unregistered == CL_RETVAL_OK && rewritten && callback_calls == calls);
      close(fds[0]);
      close(fds[1]);
   }

   /**
    * @brief Admission hook of REFUSE-01: refuses every endpoint for now, as qmaster does while it starts up
    * @param comp_host host of the connecting endpoint, unused
    * @param comp_name name of the connecting endpoint, unused
    * @param comp_id id of the connecting endpoint, unused
    * @param[out] refusal_text receives the reason
    * @return false, the endpoint is refused
    */
   bool
   refuse_all([[maybe_unused]] const char *comp_host, [[maybe_unused]] const char *comp_name,
              [[maybe_unused]] const unsigned long comp_id, std::string *refusal_text) {
      *refusal_text = "test service starting";
      return false;
   }

   /**
    * @brief REFUSE-01: the refusal of one connection does not count for another connection of the same handle
    *
    * This is the situation of a client whose threads share one handle: one thread's request went out on an
    * admitted connection, another thread's new connection is refused. Only the refused connection's own messages
    * may be sent again (CS-3522).
    * @return nothing
    */
   void
   test_refused_serial() {
      int error = CL_RETVAL_OK;
      int server_port = 0;
      cl_com_get_service_port(server, &server_port);
      // without a connect port of its own the handle connects to the port of the known endpoint, as GDI does
      sharer = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, 0, CL_TCP_DEFAULT, "sharer",
                                    SHARER_ID, 0, 10000);
      starting = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "starting",
                                      STARTING_ID, 0, 10000);
      int port = 0;
      if (sharer == nullptr || starting == nullptr || cl_com_get_service_port(starting, &port) != CL_RETVAL_OK ||
          port <= 0) {
         CHECK(41, "a second client and a second server handle are created", false);
         return;
      }
      const char *host = starting->local->comp_host.c_str();
      cl_com_append_known_endpoint_from_name(host, "server", SERVER_ID, server_port, CL_CM_AC_DISABLED, true);
      cl_com_append_known_endpoint_from_name(host, "starting", STARTING_ID, port, CL_CM_AC_DISABLED, true);

      uint64_t admitted_serial = 0;
      const bool delivered = round_trip(sharer, &admitted_serial);
      cl_com_set_admission_func(refuse_all);

      ocs::ByteBuffer payload;
      payload.resize(16);
      memset(payload.data(), 'y', payload.size());
      uint64_t refused_serial = 0;
      unsigned long mid = 0;
      const int sent = cl_commlib_send_message(sharer, host, "starting", STARTING_ID, CL_MIH_MAT_NAK,
                                               std::move(payload), &mid, 0, TEST_TAG, false, &refused_serial);
      CHECK(41, "the message to the refusing server is queued on a new connection with a serial of its own",
            delivered && admitted_serial != 0 && sent == CL_RETVAL_OK && refused_serial != 0 &&
            refused_serial != admitted_serial);

      std::string reason;
      bool refused = false;
      struct timeval start{};
      gettimeofday(&start, nullptr);
      while (!refused) {
         trigger_all();
         refused = cl_com_connection_refused_not_ready(sharer, refused_serial, &reason);
         struct timeval now{};
         gettimeofday(&now, nullptr);
         if (now.tv_sec - start.tv_sec > RECEIVE_SECONDS) {
            break;
         }
      }
      CHECK(42, "the refused connection is found by its serial, with the reason the service gave",
            refused && reason == "test service starting");
      CHECK(43, "the admitted connection of the same handle is not taken as refused",
            !cl_com_connection_refused_not_ready(sharer, admitted_serial, nullptr));
      CHECK(44, "an unknown serial, a nullptr handle and another handle never read as refused",
            !cl_com_connection_refused_not_ready(sharer, 0, nullptr) &&
            !cl_com_connection_refused_not_ready(nullptr, refused_serial, nullptr) &&
            !cl_com_connection_refused_not_ready(client, refused_serial, nullptr));
      CHECK(45, "the message of the refused connection never reached the refusing server",
            nothing_delivered(starting));

      cl_com_set_admission_func(nullptr);
      sharer->close_connection_timeout = 1;
      cl_commlib_shutdown_handle(sharer, false);
      sharer = nullptr;
      starting->close_connection_timeout = 1;
      cl_commlib_shutdown_handle(starting, false);
      starting = nullptr;
   }

   /**
    * @brief REFUSE-02: the record keeps the latest refusals only, and ignores serial 0
    * @return nothing
    */
   void
   test_refused_record() {
      ocs::comm::RefusedConnections record;
      record.record(0, "ignored");
      CHECK(51, "serial 0 is neither recorded nor found", !record.was_refused(0, nullptr));
      for (uint64_t serial = 1; serial <= ocs::comm::RefusedConnections::KEPT + 1; ++serial) {
         record.record(serial, "reason " + std::to_string(serial));
      }
      std::string reason;
      const bool newest = record.was_refused(ocs::comm::RefusedConnections::KEPT + 1, &reason);
      CHECK(52, "the newest refusal is found with its reason, the oldest fell out of the record",
            newest && reason == "reason " + std::to_string(ocs::comm::RefusedConnections::KEPT + 1) &&
            record.was_refused(2, nullptr) && !record.was_refused(1, nullptr));
   }

   /**
    * @brief REFUSE-03: a new connection to an endpoint that admitted an earlier one is refused
    *
    * The real case of a client whose qmaster restarted: its earlier connection to the endpoint was admitted and
    * carried a request, the endpoint went away, and the new connection to the same endpoint is refused while the
    * service starts up. Only the new connection reads as refused, and its message is never delivered (CS-3522).
    * @return nothing
    */
   void
   test_refused_same_endpoint() {
      int error = CL_RETVAL_OK;
      sharer = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, 0, CL_TCP_DEFAULT, "sharer",
                                    SHARER_ID, 0, 10000);
      starting = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "starting",
                                      STARTING_ID, 0, 10000);
      int port = 0;
      if (sharer == nullptr || starting == nullptr || cl_com_get_service_port(starting, &port) != CL_RETVAL_OK ||
          port <= 0) {
         CHECK(61, "a client and a server handle are created", false);
         return;
      }
      const char *host = starting->local->comp_host.c_str();
      cl_com_append_known_endpoint_from_name(host, "starting", STARTING_ID, port, CL_CM_AC_DISABLED, true);

      // the earlier connection, admitted, then closed on both sides; without threads a close waits for the peer
      sharer->close_connection_timeout = 1;
      starting->close_connection_timeout = 1;
      uint64_t admitted_serial = 0;
      const bool delivered = round_trip(sharer, &admitted_serial, starting);
      const int closed = cl_commlib_close_connection(sharer, host, "starting", STARTING_ID, false);
      struct timeval start{};
      gettimeofday(&start, nullptr);
      while (connection_count(sharer) != 0 || connection_count(starting) != 0) {
         trigger_all();
         struct timeval now{};
         gettimeofday(&now, nullptr);
         if (now.tv_sec - start.tv_sec > RECEIVE_SECONDS) {
            break;
         }
      }
      CHECK(61, "the earlier connection to the endpoint was admitted, delivered its message and is gone",
            delivered && admitted_serial != 0 && closed == CL_RETVAL_OK && connection_count(sharer) == 0 &&
            connection_count(starting) == 0);

      // the new connection to the same endpoint, while the service refuses
      cl_com_set_admission_func(refuse_all);
      ocs::ByteBuffer payload;
      payload.resize(16);
      memset(payload.data(), 'z', payload.size());
      uint64_t refused_serial = 0;
      bool queued = false;
      unsigned long mid = 0;
      const int sent = cl_commlib_send_message(sharer, host, "starting", STARTING_ID, CL_MIH_MAT_NAK,
                                               std::move(payload), &mid, 0, TEST_TAG, false, &refused_serial,
                                               &queued);
      CHECK(62, "the message to the same endpoint is queued on a new connection with a serial of its own",
            sent == CL_RETVAL_OK && queued && refused_serial != 0 && refused_serial != admitted_serial);

      std::string reason;
      bool refused = false;
      gettimeofday(&start, nullptr);
      while (!refused) {
         trigger_all();
         refused = cl_com_connection_refused_not_ready(sharer, refused_serial, &reason);
         struct timeval now{};
         gettimeofday(&now, nullptr);
         if (now.tv_sec - start.tv_sec > RECEIVE_SECONDS) {
            break;
         }
      }
      CHECK(63, "the new connection reads as refused with the reason, the admitted one to the same endpoint not",
            refused && reason == "test service starting" &&
            !cl_com_connection_refused_not_ready(sharer, admitted_serial, nullptr));
      CHECK(64, "the message of the refused connection never reached the server", nothing_delivered(starting));

      cl_com_set_admission_func(nullptr);
      cl_commlib_shutdown_handle(sharer, false);
      sharer = nullptr;
      cl_commlib_shutdown_handle(starting, false);
      starting = nullptr;
   }

} // namespace

/**
 * @brief Set up a server and a client handle without threads and run the scenarios over them
 * @param argc number of arguments
 * @param argv the arguments, see ocs::module_test::run()
 * @return 0 if every check passed, else 1
 */
int
main(int argc, char *argv[]) {
   signal(SIGPIPE, SIG_IGN);
   if (cl_com_setup_commlib(CL_NO_THREAD) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }
   int error = CL_RETVAL_OK;
   server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "server", SERVER_ID,
                                 0, 10000);
   int port = 0;
   if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK || port <= 0) {
      printf("no server handle: %s\n", ocs::comm::error_text(error));
      cl_com_cleanup_commlib();
      return 1;
   }
   client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT, "client",
                                 CLIENT_ID, 0, 10000);
   if (client == nullptr) {
      printf("no client handle: %s\n", ocs::comm::error_text(error));
      cl_commlib_shutdown_handle(server, false);
      cl_com_cleanup_commlib();
      return 1;
   }

   const int ret = ocs::module_test::run(argc, argv, {
      {"SEARCH-01", "searching the connections of a handle (CS-3262)",
       "cl_commlib_search_endpoint() finds a connection by name, case-insensitively, or by id, and clears its result",
       {"make a round trip from the client to the server", "search the server by name, upper-case name, id, "
        "unknown name and with a nullptr handle"},
       "one match each for the client, none for an unknown name, CL_RETVAL_PARAMS for nullptr",
       {}, {1, 2, 3, 4, 5}, test_search_connected},
      {"SEARCH-02", "searching known endpoints (CS-3262)",
       "without only_connected the known endpoints follow the connections; a known endpoint matches its name "
       "case-sensitively; an endpoint found twice is reported once with the known data",
       {"define a static known endpoint", "search it with and without only_connected and upper-case",
        "define the client connection as known with another port", "search by name and by host",
        "remove both known endpoints"},
       "the known endpoint is found with its data; the client once with the known port; by host the connection "
       "first, then the server (known since the client's connect), then the known endpoint",
       {}, {11, 12, 13, 14, 15}, test_search_known},
      {"EXTFD-01", "external descriptor API codes (CS-3262)",
       "cl_com_external_fd_register(), _set_write_ready() and _unregister() take and refuse what they did before "
       "step 8h",
       {"register a pipe twice", "register with bad arguments and the service descriptor",
        "set a write wish", "unregister twice"},
       "CL_RETVAL_OK for valid calls, CL_RETVAL_PARAMS or CL_RETVAL_DUP_SOCKET_FD_ERROR otherwise",
       {}, {21, 22, 23, 24, 25}, test_external_fd_codes},
      {"EXTFD-02", "external descriptor callback (CS-3262)",
       "cl_commlib_trigger() calls the callback of a registered descriptor that became readable",
       {"register a pipe", "trigger, write a byte, trigger", "unregister, write, trigger"},
       "a call with the read flag only after the write, none after unregister",
       {}, {31, 32}, test_external_fd_callback},
      {"REFUSE-01", "a refusal belongs to its connection (CS-3522)",
       "a connection refused with \"service not ready\" is found by the serial the send returned; another "
       "connection of the same handle, serial 0, a nullptr handle and another handle are not",
       {"make a round trip from a client handle without connect port and keep its serial",
        "send through the same handle to a second server that refuses every endpoint",
        "trigger until the refusal is recorded", "ask for the admitted serial, 0, nullptr and another handle",
        "receive on the refusing server"},
       "only the refused serial reads as refused, with the reason of the service; the server got nothing",
       {}, {41, 42, 43, 44, 45}, test_refused_serial},
      {"REFUSE-02", "the bounded record of refusals (CS-3522)",
       "ocs::comm::RefusedConnections keeps the latest KEPT refusals and ignores serial 0",
       {"record serial 0", "record KEPT + 1 serials", "ask for 0, the newest, the second and the first"},
       "0 and the first are not found, the second and the newest are, the newest with its reason",
       {}, {51, 52}, test_refused_record},
      {"REFUSE-03", "a refused reconnect to an admitting endpoint (CS-3522)",
       "an earlier connection to the endpoint was admitted; the new connection to the same endpoint is refused: "
       "its serial reads as refused, the admitted one's not, and its message is never delivered",
       {"make a round trip to the server and keep the serial", "close the connection on both sides",
        "let the server refuse every endpoint and send to it again", "trigger until the refusal is recorded",
        "ask for both serials", "receive on the server"},
       "only the new serial reads as refused, with the reason of the service; the server got nothing",
       {}, {61, 62, 63, 64}, test_refused_same_endpoint},
   });

   // without threads closing a connection waits for the peer's answer until the close timeout ends it
   client->close_connection_timeout = 1;
   server->close_connection_timeout = 1;
   cl_commlib_shutdown_handle(client, false);
   cl_commlib_shutdown_handle(server, false);
   cl_com_cleanup_commlib();
   return ret;
}
