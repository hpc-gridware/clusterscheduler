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
 * @brief Module test of the commlib connection layer, pinned before it becomes ocs::comm::Connection (CS-3762)
 *
 * Every check pins what the code does today, through the public `cl_com_*` / `cl_commlib_*` API and a plain socket
 * that speaks the protocol by hand. Where a check has to look into a connection or a handle, it does so through the
 * adapter functions near the top of this file, so that a later rename of the connection changes only them. A check
 * marked "current behaviour" pins something that looks questionable, so that a change of it is a decision and not an
 * accident. Each label starts with the id of its check (CONN-01a ...), which also names it on failure.
 *
 * - CONN-01 the CRM decisions of the service: destination host that does not resolve (a), that resolves to another
 *   name (b), rdata host that resolves to another name (c), destination endpoint name or id that is not the
 *   service's (d), endpoint already connected (e: the first connection is asked for its status with a SIM and stays
 *   reachable by name once the rejected one is gone), admission refused (f), debug client from a port above 1023
 *   (g), admitted client (h: known endpoint with the port and autoclose mode of its CM), automatic client ids for
 *   component id 0 (i).
 * - CONN-02 CM errors: a CM longer than the connection buffer and an unparsable CM close the connection without a
 *   CRM; the service keeps working.
 * - CONN-03 the GMSH and CM a client writes, with the port and autoclose mode from the handle or a known endpoint.
 * - CONN-04 the eight name getters of a connection for every value of their enums.
 * - CONN-05 frames of a client: the GMSH announces exactly the MIH bytes sent, the MIH is literal for every ack type,
 *   for a tag and a response id at their largest digit count, and for the AM.
 * - CONN-06 handshake timeouts (Linux): an accepted client that sends no CM, a client whose service sends no CRM.
 * - CONN-07 connection transfer timeout (Linux): an idle accepted connection is cut without a close handshake, an
 *   idle connection the client opened is kept.
 * - CONN-08 close handshake on the wire: CCM and CCRM bytes, the CCRM held back while a message is unread, a CCM the
 *   peer never answers (Linux).
 * - CONN-09 SIM/SIRM: the SIRM of the service for an ordinary and for a qping peer, cl_commlib_get_endpoint_status()
 *   against a service played by hand.
 * - CONN-10 debug client (Linux): from a reserved port it is admitted, switches the handle to CL_DEBUG_CLIENT_ALL and
 *   gets a debug line for a message of another client.
 * - CONN-11 partial progress in the handshake (Linux): short writes in CL_COM_READ_SEND_CRM and CL_COM_SEND_CM, a CRM
 *   arriving in parts in CL_COM_SEND_READ_GMSH and CL_COM_SEND_READ_CRM.
 *
 * Not pinned here: the timeout branches of the read and write threads and the rule that a selected connection is not
 * freed (`is_read_selected`): they need CL_RW_THREAD, and which thread reaches which branch first cannot be made
 * deterministic in one process without changing the code, so they stay covered by the testsuite and the load test
 * only. The ACCEPTING timeout of a TLS service and the asymmetry of the OPENING and ACCEPTING timeouts under
 * cl_com_ignore_timeouts(true) need a TLS setup with certificates or a connection held in CL_ACCEPTING, which plain
 * TCP leaves at the first poll, and are not pinned either.
 *
 * The commlib runs without threads (CL_NO_THREAD): the handles move only when the test thread triggers them. A
 * peer played by hand runs in a thread of its own only where the commlib call blocks (close, endpoint status); it
 * uses sockets only. The time the commlib reads comes from the test's own gettimeofday(), which adds an offset the
 * test moves forward instead of waiting. The handles listen on free ports, so the test runs next to a cluster.
 */

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#if defined(__linux__)
#include <dlfcn.h>
#endif

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/msg_commlib.h"
#include "comm/ocs_AckMessage.h"
#include "comm/ocs_CloseMessage.h"
#include "comm/ocs_ConnectMessage.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_StatusMessage.h"
#include "comm/ocs_XmlTypes.h"
#include "uti/ocs_ByteBuffer.h"
#include "uti/ocs_string_format.h"
#include "uti/ocs_strerror.h"

#include "ocs_module_test.h"

namespace {
   constexpr unsigned long SERVER_ID = 1;    ///< component id of the server handle
   constexpr unsigned long CLIENT_ID = 7;    ///< component id of the client handle
   constexpr unsigned long TEST_TAG = 4711;  ///< tag of the test messages
   constexpr double WAIT_SECONDS = 10.0;     ///< how long a wait for the commlib may take
   constexpr int QUIET_ROUNDS = 20;          ///< triggers that show that something does not happen
   /// a host name in SGE_COMMLIB_DEBUG_NO_RESOLVE: its lookup fails without asking a name service
   constexpr const char *UNRESOLVABLE_HOST = "ocs-conn-unresolvable.invalid";
   /// a host name in SGE_COMMLIB_DEBUG_RESOLVE: it resolves to itself without asking a name service
   constexpr const char *SELF_RESOLVING_HOST = "ocs-conn-other-host.invalid";
   constexpr const char *REFUSAL_TEXT = "ocs conn test: service is starting"; ///< text of the refusing admission
   constexpr const char *STATUS_INFO = "ocs conn status";                     ///< info of the status function
   constexpr unsigned long STATUS_VALUE = 4242;                               ///< value of the status function

   cl_com_handle_t *server = nullptr;   ///< the service handle of the current scenario, nullptr if none
   cl_com_handle_t *client = nullptr;   ///< the client handle of the current scenario, nullptr if none

   /** @brief An error the commlib handed to the application */
   struct SeenError {
      int code{0};        ///< the commlib error code
      std::string info;   ///< the text that came with it
   };

   /// the errors the error function got, in their order; only the test thread calls commlib functions
   std::vector<SeenError> errors_seen;

   /**
    * @brief Error function of the commlib: records the code and the text it hands to the application
    * @param commlib_error the error
    * @return nothing
    */
   void
   ocs_test_error(const cl_application_error_list_elem_t *commlib_error) {
      if (commlib_error != nullptr) {
         errors_seen.push_back({commlib_error->cl_error, commlib_error->cl_info});
      }
   }

   /**
    * @brief Whether the error function got an error
    * @param code the commlib error code
    * @param info the text it must carry, the empty string for any
    * @return true if it was seen
    */
   bool
   ocs_test_error_seen(const int code, const std::string &info) {
      for (const SeenError &error : errors_seen) {
         if (error.code == code && (info.empty() || error.info == info)) {
            return true;
         }
      }
      return false;
   }

   /**
    * @brief How often the error function got a code
    * @param code the commlib error code
    * @return the count
    */
   int
   ocs_test_error_count(const int code) {
      int count = 0;
      for (const SeenError &error : errors_seen) {
         count += error.code == code ? 1 : 0;
      }
      return count;
   }

   /**
    * @brief Print the errors the error function got, for the diagnosis of a failed check
    * @return nothing
    */
   void
   ocs_test_print_errors() {
      for (const SeenError &error : errors_seen) {
         printf("   error function: %s (%s)\n", cl_get_error_text(error.code), error.info.c_str());
      }
   }

   /**
    * @brief Seconds of a clock that the test does not move, for the deadlines of its waits
    * @return the seconds
    */
   double
   ocs_test_monotonic() {
      struct timespec ts{};
      clock_gettime(CLOCK_MONOTONIC, &ts);
      return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
   }

   /**
    * @brief Compare bytes and print both when they differ
    * @param what what is compared, for the output
    * @param got the bytes seen
    * @param expected the bytes expected
    * @return true if they are equal
    */
   bool
   ocs_test_same(const char *what, const std::string &got, const std::string &expected) {
      if (got == expected) {
         return true;
      }
      printf("   %s differs\n   got:      \"%s\"\n   expected: \"%s\"\n", what, got.c_str(), expected.c_str());
      return false;
   }

   /**
    * @brief Bytes of a buffer the value classes wrote
    * @param buffer the buffer
    * @return the bytes as a string
    */
   std::string
   ocs_test_string(const ocs::ByteBuffer &buffer) {
      return std::string(buffer.data(), buffer.size());
   }
} // namespace

#if defined(__linux__)
/*
 * The seams of the test binary. The commlib is linked into it, so its calls of write(), connect(), accept() and
 * gettimeofday() reach these definitions instead of the C library's. They behave like the C library's unless the
 * test armed them, and then only for the socket the test named.
 */
namespace {
   std::atomic<int> write_fd{-1};             ///< the socket write() cuts into short writes, -1 for none
   std::atomic<std::size_t> write_chunk{5};   ///< the most bytes one write() to it writes
   std::atomic<int> writes_altered{0};        ///< how many write() calls were cut
   /// the next connect() to this TCP port makes its socket the one write() cuts, 0 for none
   std::atomic<int> track_connect_port{0};
   std::atomic<int> accept_fd{-1};            ///< accept() on this socket reports the fake port, -1 for none
   std::atomic<int> accept_fake_port{0};      ///< the client port accept() reports for accept_fd
   std::atomic<long> clock_offset{0};         ///< seconds the test binary's gettimeofday() adds

   /**
    * @brief The C library's definition of a function this binary replaces
    * @tparam Function the pointer type of the function
    * @param name the name of the function
    * @return the function, nullptr if it cannot be found
    */
   template <typename Function>
   Function
   ocs_test_next(const char *name) {
      return reinterpret_cast<Function>(dlsym(RTLD_NEXT, name));
   }

   /**
    * @brief Let write() cut the writes to one socket into pieces
    * @param fd the socket, -1 to have it set by the next connect() to @p port
    * @param chunk the most bytes a write writes
    * @param port with @p fd -1: the TCP port whose next connect() names the socket
    * @return nothing
    */
   void
   ocs_test_arm_short_write(const int fd, const std::size_t chunk, const int port) {
      write_chunk = chunk;
      writes_altered = 0;
      track_connect_port = fd < 0 ? port : 0;
      write_fd = fd;
   }

   /**
    * @brief Let write() behave as usual for every socket again
    * @return nothing
    */
   void
   ocs_test_disarm_short_write() {
      track_connect_port = 0;
      write_fd = -1;
   }

   /**
    * @brief Names the type of the second parameter of a gettimeofday(), which differs between C libraries
    *
    * Only used in decltype, as in ocs_test_time_hook.h.
    *
    * @tparam R the return type
    * @tparam T the type of the first parameter
    * @tparam Z the type of the second parameter, the one named
    * @param func the function
    * @return nothing, the function is not defined
    */
   template <typename R, typename T, typename Z>
   Z ocs_test_gettimeofday_zone(R (*func)(T, Z));

   /** @brief The time zone parameter type of the declaration in <sys/time.h> */
   using GettimeofdayZoneType = decltype(ocs_test_gettimeofday_zone(&::gettimeofday));
} // namespace

/**
 * @brief The test binary's write(): writes at most write_chunk bytes per call to the socket the test named
 * @param fd the descriptor
 * @param buf the bytes
 * @param count how many
 * @return the bytes written, or -1 with errno set
 */
extern "C" ssize_t
write(const int fd, const void *buf, const size_t count) noexcept(
        noexcept(::write(std::declval<int>(), std::declval<const void *>(), std::declval<size_t>()))) {
   using WriteFunction = ssize_t (*)(int, const void *, size_t);
   static const WriteFunction next_write = ocs_test_next<WriteFunction>("write");
   if (next_write == nullptr) {
      errno = ENOSYS;
      return -1;
   }
   if (fd >= 0 && fd == write_fd.load() && count > write_chunk.load()) {
      ++writes_altered;
      return next_write(fd, buf, write_chunk.load());
   }
   return next_write(fd, buf, count);
}

/**
 * @brief The test binary's connect(): names the socket of the next connect to the tracked port for write()
 * @param fd the socket
 * @param addr the address to connect to
 * @param len its length
 * @return 0 on success, -1 with errno set
 */
extern "C" int
connect(const int fd, const struct sockaddr *addr, const socklen_t len) noexcept(
        noexcept(::connect(std::declval<int>(), std::declval<const struct sockaddr *>(), std::declval<socklen_t>()))) {
   using ConnectFunction = int (*)(int, const struct sockaddr *, socklen_t);
   static const ConnectFunction next_connect = ocs_test_next<ConnectFunction>("connect");
   if (next_connect == nullptr) {
      errno = ENOSYS;
      return -1;
   }
   const int tracked = track_connect_port.load();
   if (tracked != 0 && addr != nullptr && addr->sa_family == AF_INET && len >= sizeof(struct sockaddr_in) &&
       ntohs(reinterpret_cast<const struct sockaddr_in *>(addr)->sin_port) == tracked) {
      track_connect_port = 0;
      write_fd = fd;
   }
   return next_connect(fd, addr, len);
}

/**
 * @brief The test binary's accept(): reports the fake client port for the socket the test named
 * @param fd the listening socket
 * @param addr receives the address of the client
 * @param len the size of @p addr, receives the size of the address
 * @return the new socket, or -1 with errno set
 */
extern "C" int
accept(const int fd, struct sockaddr *addr, socklen_t *len) noexcept(
        noexcept(::accept(std::declval<int>(), std::declval<struct sockaddr *>(), std::declval<socklen_t *>()))) {
   using AcceptFunction = int (*)(int, struct sockaddr *, socklen_t *);
   static const AcceptFunction next_accept = ocs_test_next<AcceptFunction>("accept");
   if (next_accept == nullptr) {
      errno = ENOSYS;
      return -1;
   }
   const int new_fd = next_accept(fd, addr, len);
   const int fake_port = accept_fake_port.load();
   if (new_fd >= 0 && fake_port != 0 && fd == accept_fd.load() && addr != nullptr && len != nullptr &&
       *len >= sizeof(struct sockaddr_in) && addr->sa_family == AF_INET) {
      reinterpret_cast<struct sockaddr_in *>(addr)->sin_port = htons(static_cast<uint16_t>(fake_port));
   }
   return new_fd;
}

/**
 * @brief The test binary's gettimeofday(): the real time plus the offset the test moved the clock by
 *
 * It repeats the exception specification of the declaration in <sys/time.h>, as ocs_test_time_hook.h does.
 *
 * @param tv receives the time
 * @param tz ignored, as by every current C library
 * @return 0 on success, -1 on an error
 */
extern "C" int
gettimeofday(struct timeval *tv, [[maybe_unused]] GettimeofdayZoneType tz) noexcept(
        noexcept(::gettimeofday(std::declval<struct timeval *>(), std::declval<GettimeofdayZoneType>()))) {
   struct timespec ts{};
   if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
      return -1;
   }
   tv->tv_sec = ts.tv_sec + clock_offset.load();
   tv->tv_usec = static_cast<decltype(tv->tv_usec)>(ts.tv_nsec / 1000);
   return 0;
}
#endif

namespace {
   /*
    * The adapter to the internals: the only functions of the test that read fields of a connection. A later step of
    * the refactoring that renames or moves them changes these functions, not the checks. Fields of a handle (local
    * endpoint, timeouts, start time) and of a message are read by the checks directly.
    */

   /** @brief A connection of a handle as the checks see it */
   struct ConnView {
      bool found{false};       ///< whether the connection was found
      std::string state;       ///< the name of its state
      std::string sub_state;   ///< the name of its sub state
      int fd{-1};              ///< its socket, -1 if it has none
   };

   /**
    * @brief Look at the first connection of a handle a predicate selects, under the lock of the connection list
    * @tparam Predicate a callable taking a ocs::comm::Connection pointer and returning bool
    * @param handle the handle, may be nullptr
    * @param predicate selects the connection
    * @return the view, found false if there is none
    */
   template <typename Predicate>
   ConnView
   ocs_test_view_if(cl_com_handle_t *handle, Predicate predicate) {
      ConnView view;
      if (handle == nullptr) {
         return view;
      }
      const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
      for (ocs::comm::Connection *const connection : handle->connection_list->connections(lock)) {
         if (predicate(connection)) {
            view.found = true;
            view.state = cl_com_get_connection_state(connection);
            view.sub_state = cl_com_get_connection_sub_state(connection);
            if (cl_com_connection_get_fd(connection, &view.fd) != CL_RETVAL_OK) {
               view.fd = -1;
            }
            break;
         }
      }
      return view;
   }

   /**
    * @brief Look at the connection a service accepted from a client port
    * @param handle the service handle
    * @param port the port of the client socket, as accept() reported it
    * @return the view
    */
   ConnView
   ocs_test_view_by_port(cl_com_handle_t *handle, const int port) {
      return ocs_test_view_if(handle, [port](ocs::comm::Connection *connection) {
         int in_port = 0;
         return cl_com_connection_get_client_socket_in_port(connection, &in_port) == CL_RETVAL_OK && in_port == port;
      });
   }

   /**
    * @brief Look at the connection of a handle to an endpoint name
    * @param handle the handle
    * @param name the component name of the peer
    * @param id the component id of the peer
    * @return the view
    */
   ConnView
   ocs_test_view_by_name(cl_com_handle_t *handle, const char *name, const unsigned long id) {
      return ocs_test_view_if(handle, [name, id](ocs::comm::Connection *connection) {
         // direct field access: the remote endpoint has no getter (renamed with the connection class)
         return connection->remote != nullptr && connection->remote->comp_name == name &&
                connection->remote->comp_id == id;
      });
   }

   /**
    * @brief Look at the first connection of a handle
    * @param handle the handle
    * @return the view
    */
   ConnView
   ocs_test_first_view(cl_com_handle_t *handle) {
      return ocs_test_view_if(handle, []([[maybe_unused]] ocs::comm::Connection *connection) { return true; });
   }

   /**
    * @brief The number of connections of a handle
    * @param handle the handle, may be nullptr
    * @return the number of its connections, 0 without a handle
    */
   unsigned long
   ocs_test_connections(cl_com_handle_t *handle) {
      return handle == nullptr ? 0 : handle->connection_list->size();
   }

   /**
    * @brief The debug client mode of a handle
    * @param handle the handle
    * @return the mode
    */
   cl_debug_client_t
   ocs_test_dc_mode(cl_com_handle_t *handle) {
      // direct field access of the handle, the mode has no getter
      return handle->debug_client_setup->dc_mode;
   }

   /**
    * @brief The listening socket of a service handle
    * @param handle the handle
    * @return the socket, -1 if it has none
    */
   [[maybe_unused]] int
   ocs_test_service_fd(cl_com_handle_t *handle) {
      int fd = -1;
      // direct field access of the handle: the service connection has no getter
      if (handle->service_handler == nullptr ||
          cl_com_connection_get_fd(handle->service_handler, &fd) != CL_RETVAL_OK) {
         return -1;
      }
      return fd;
   }

   /**
    * @brief Set the eight enum fields of a connection that the name getters read
    * @param connection the connection, made only for the getters
    * @param framework the framework type
    * @param type the connection type
    * @param service the service handler flag
    * @param write_flag the data write flag
    * @param read_flag the data read flag
    * @param state the state
    * @param sub_state the sub state
    * @param flow the data flow type
    * @return nothing
    */
   void
   ocs_test_set_enums(ocs::comm::Connection &connection, const cl_framework_t framework, const cl_connection_t type,
                      const cl_service_handler_t service, const cl_data_ready_flag_t write_flag,
                      const cl_data_ready_flag_t read_flag, const cl_connection_state_t state,
                      const cl_connection_sub_state_type sub_state, const cl_xml_connection_type_t flow) {
      // direct field access: the getters take the connection, the fields have no setters
      connection.framework_type = framework;
      connection.connection_type = type;
      connection.service_handler_flag = service;
      connection.data_write_flag = write_flag;
      connection.data_read_flag = read_flag;
      connection.connection_state = state;
      connection.connection_sub_state = sub_state;
      connection.data_flow_type = flow;
   }

   /*
    * Handles and the waits of the scenarios
    */

   /**
    * @brief Create the service handle of a scenario, listening on a free port
    * @return true if it exists and has a port
    */
   bool
   ocs_test_server_up() {
      int error = CL_RETVAL_OK;
      server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "server",
                                    SERVER_ID, 0, 10000);
      int port = 0;
      if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK || port <= 0) {
         printf("   no server handle: %s\n", cl_get_error_text(error));
         return false;
      }
      return true;
   }

   /**
    * @brief Create the client handle of a scenario
    * @param port the port it connects to
    * @return true if it exists
    */
   bool
   ocs_test_client_up(const int port) {
      int error = CL_RETVAL_OK;
      client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT, "client",
                                    CLIENT_ID, 0, 10000);
      if (client == nullptr) {
         printf("   no client handle: %s\n", cl_get_error_text(error));
         return false;
      }
      return true;
   }

   /**
    * @brief Shut the handles of a scenario down
    *
    * Without threads a closing connection waits for the close response of a peer that lives in this same thread;
    * the close timeout is cut to a second, as in test_comm_loopback.
    *
    * @return nothing
    */
   void
   ocs_test_down() {
      if (client != nullptr) {
         client->close_connection_timeout = 1;
         cl_commlib_shutdown_handle(client, false);
         client = nullptr;
      }
      if (server != nullptr) {
         server->close_connection_timeout = 1;
         cl_commlib_shutdown_handle(server, false);
         server = nullptr;
      }
   }

   /**
    * @brief Move both handles of the scenario once, without waiting
    * @return nothing
    */
   void
   ocs_test_trigger() {
      if (client != nullptr) {
         cl_commlib_trigger(client, 0);
      }
      if (server != nullptr) {
         cl_commlib_trigger(server, 0);
      }
   }

   /**
    * @brief Trigger the handles a number of times
    * @param rounds how often
    * @return nothing
    */
   void
   ocs_test_trigger_rounds(const int rounds) {
      for (int i = 0; i < rounds; ++i) {
         ocs_test_trigger();
      }
   }

   /**
    * @brief Trigger the handles until a condition holds
    * @tparam Condition a callable returning bool
    * @param condition the condition
    * @param seconds how long to try
    * @return whether the condition held in time
    */
   template <typename Condition>
   bool
   ocs_test_wait_until(Condition condition, const double seconds = WAIT_SECONDS) {
      const double deadline = ocs_test_monotonic() + seconds;
      while (true) {
         ocs_test_trigger();
         if (condition()) {
            return true;
         }
         if (ocs_test_monotonic() > deadline) {
            return false;
         }
         usleep(1000);
      }
   }

   /**
    * @brief Wait until the error function got an error
    * @param code the commlib error code
    * @param info the text it must carry, the empty string for any
    * @return true if it arrived
    */
   bool
   ocs_test_error_arrives(const int code, const std::string &info) {
      const bool seen = ocs_test_wait_until([code, &info]() { return ocs_test_error_seen(code, info); }, 3.0);
      if (!seen) {
         printf("   the error function did not get %s (%s)\n", cl_get_error_text(code), info.c_str());
         ocs_test_print_errors();
      }
      return seen;
   }

   /**
    * @brief The host name the commlib resolved for this host
    * @return the name, "localhost" if it cannot be resolved
    */
   std::string
   ocs_test_own_host() {
      std::string host;
      if (ocs::comm::HostResolve::gethostname(&host, nullptr, nullptr, nullptr) != CL_RETVAL_OK) {
         host = "localhost";
      }
      return host;
   }

   /**
    * @brief An endpoint
    * @param host the host name
    * @param name the component name
    * @param id the component id
    * @return the endpoint
    */
   cl_com_endpoint_t
   ocs_test_endpoint(const std::string &host, const char *name, const unsigned long id) {
      cl_com_endpoint_t endpoint;
      endpoint.comp_host = host;
      endpoint.comp_name = name;
      endpoint.comp_id = id;
      return endpoint;
   }

   /**
    * @brief A test payload
    * @param size its length
    * @param seed what makes payloads differ
    * @return the payload
    */
   std::string
   ocs_test_payload(const std::size_t size, const unsigned seed) {
      std::string payload(size, '\0');
      for (std::size_t i = 0; i < size; ++i) {
         payload[i] = static_cast<char>((i * 31 + seed) & 0xff);
      }
      return payload;
   }

   /**
    * @brief Receive the next message at a handle, triggering both handles
    * @param handle the handle
    * @return the message, nullptr if none arrived within WAIT_SECONDS; free it with cl_com_free_message()
    */
   cl_com_message_t *
   ocs_test_receive(cl_com_handle_t *handle) {
      cl_com_message_t *message = nullptr;
      ocs_test_wait_until([handle, &message]() {
         cl_com_endpoint_t *sender = nullptr;
         cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         return message != nullptr;
      });
      return message;
   }

   /**
    * @brief Receive the next message at a handle and tell whether it carries a payload
    * @param handle the handle
    * @param payload the payload it must carry
    * @param tag the tag it must carry
    * @return true if it arrived with exactly that payload and tag
    */
   bool
   ocs_test_receive_is(cl_com_handle_t *handle, const std::string &payload, const unsigned long tag) {
      cl_com_message_t *message = ocs_test_receive(handle);
      const bool same = message != nullptr && message->message_tag == tag &&
                        std::string(message->payload.data(), message->payload.size()) == payload;
      if (message != nullptr) {
         cl_com_free_message(&message);
      }
      if (!same) {
         printf("   %s\n", message == nullptr ? "no message arrived" : "the message differs");
      }
      return same;
   }

   /*
    * The wire format as the test writes and expects it
    */

   /**
    * @brief A frame as it goes over the wire, written by the test with the literal format of today
    *
    * The GMSH announces the length of the MIH, the MIH the length of the payload.
    *
    * @param mid the message id
    * @param df the data format
    * @param mat the ack type
    * @param tag the tag
    * @param rid the response id
    * @param payload the payload
    * @return GMSH, MIH and payload
    */
   std::string
   ocs_test_frame_bytes(const unsigned long mid, const cl_xml_mih_data_format_t df, const cl_xml_ack_type_t mat,
                        const unsigned long tag, const unsigned long rid, const std::string &payload) {
      char mih[512];
      const int mih_length = snprintf(mih, sizeof(mih),
                                      "<mih version=\"0.1\"><mid>%lu</mid><dl>%zu</dl><df>%s</df><mat>%s</mat>"
                                      "<tag>%lu</tag><rid>%lu</rid></mih>",
                                      mid, payload.size(), ocs::comm::mih_data_format_name(df),
                                      ocs::comm::ack_type_name(mat), tag, rid);
      char gmsh[64];
      snprintf(gmsh, sizeof(gmsh), "<gmsh><dl>%d</dl></gmsh>", mih_length);
      return std::string(gmsh) + mih + payload;
   }

   /**
    * @brief The GMSH and CM of a connect, written by the value class the commlib uses
    * @param dst the endpoint the client connects to
    * @param rdata the endpoint of the client
    * @param ct the connection type
    * @param ac the autoclose mode
    * @param port the port the client listens on, 0 for none
    * @return the bytes, empty if they could not be written
    */
   std::string
   ocs_test_cm_bytes(const cl_com_endpoint_t &dst, const cl_com_endpoint_t &rdata, const cl_xml_connection_type_t ct,
                     const cl_xml_connection_autoclose_t ac, const unsigned long port) {
      ocs::comm::ConnectMessage cm;
      cm.df = CL_CM_DF_BIN;
      cm.ct = ct;
      cm.ac = ac;
      cm.port = port;
      cm.dst = dst;
      cm.rdata = rdata;
      std::vector<unsigned char> buffer(8192);
      ocs::comm::FormatResult sizes;
      if (cm.format(buffer.data(), buffer.size(), sizes) != CL_RETVAL_OK) {
         return {};
      }
      return std::string(reinterpret_cast<const char *>(buffer.data()), sizes.gmsh_size + sizes.message_size);
   }

   /**
    * @brief The GMSH and CRM of a connect response, written by the value class the commlib uses
    *
    * The parameters are the commlib's own parameter list, as the service sends it.
    *
    * @param cs the condition
    * @param text the status text, unescaped
    * @param rdata the endpoint the response names
    * @return the bytes, empty if they could not be written
    */
   std::string
   ocs_test_crm_bytes(const cl_xml_connection_status_t cs, const std::string &text, const cl_com_endpoint_t &rdata) {
      std::string params;
      cl_com_get_parameter_list_string(&params);
      ocs::comm::ConnectResponse crm;
      crm.cs_condition = cs;
      crm.cs_text = text;
      crm.rdata = rdata;
      crm.params = std::move(params);
      std::vector<unsigned char> buffer(8192);
      ocs::comm::FormatResult sizes;
      if (crm.format(buffer.data(), buffer.size(), sizes) != CL_RETVAL_OK) {
         return {};
      }
      return std::string(reinterpret_cast<const char *>(buffer.data()), sizes.gmsh_size + sizes.message_size);
   }

   /*
    * The plain sockets that play a peer by hand
    */

   /** @brief A plain socket and what arrived on it and was not taken yet */
   struct RawPeer {
      int fd{-1};        ///< the socket, -1 for none
      std::string in;    ///< bytes that arrived and were not taken
      bool eof{false};   ///< the peer closed the connection or it broke
   };

   /** @brief One frame as it arrived: GMSH, MIH and payload */
   struct Frame {
      std::string gmsh;                        ///< the GMSH bytes
      std::string mih;                         ///< the MIH bytes, as many as the GMSH announced
      std::string payload;                     ///< the payload bytes, as many as the MIH announced
      ocs::comm::MessageInfoHeader header;     ///< the parsed MIH

      /**
       * @brief The frame as it was on the wire
       * @return GMSH, MIH and payload
       */
      [[nodiscard]] std::string
      bytes() const {
         return gmsh + mih + payload;
      }
   };

   /**
    * @brief Read from a plain socket until a condition holds
    * @tparam Done a callable returning bool, which looks at the bytes that arrived
    * @param peer the socket and its bytes
    * @param done the condition
    * @param drive trigger the handles while waiting; false in a thread of its own, which only waits for the socket
    * @param seconds how long to try
    * @return whether the condition held in time
    */
   template <typename Done>
   bool
   ocs_test_raw_read_until(RawPeer &peer, Done done, const bool drive, const double seconds = WAIT_SECONDS) {
      const double deadline = ocs_test_monotonic() + seconds;
      while (true) {
         if (done()) {
            return true;
         }
         if (peer.fd < 0 || peer.eof) {
            return false;
         }
         char chunk[4096];
         const ssize_t got = recv(peer.fd, chunk, sizeof(chunk), MSG_DONTWAIT);
         if (got > 0) {
            peer.in.append(chunk, static_cast<std::size_t>(got));
            continue;
         }
         if (got == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
            peer.eof = true;
            continue;
         }
         if (ocs_test_monotonic() > deadline) {
            return false;
         }
         if (drive) {
            ocs_test_trigger();
            usleep(1000);
         } else {
            pollfd pending{peer.fd, POLLIN, 0};
            poll(&pending, 1, 50);
         }
      }
   }

   /** @brief What the front of the bytes of a peer holds */
   enum class FrameRead {
      incomplete,  ///< not a whole frame yet
      complete,    ///< a whole frame, taken
      malformed    ///< something that is no frame
   };

   /**
    * @brief Take one frame from the front of the bytes of a peer
    * @param in the bytes; a whole frame is removed from them
    * @param frame receives the frame
    * @return what the front of the bytes holds
    */
   FrameRead
   ocs_test_take_frame(std::string &in, Frame &frame) {
      static const std::string head = "<gmsh><dl>";
      static const std::string tail = "</dl></gmsh>";
      if (in.size() < head.size()) {
         return head.compare(0, in.size(), in) == 0 ? FrameRead::incomplete : FrameRead::malformed;
      }
      if (in.compare(0, head.size(), head) != 0) {
         return FrameRead::malformed;
      }
      const std::size_t end = in.find(tail);
      if (end == std::string::npos) {
         return in.size() > 64 ? FrameRead::malformed : FrameRead::incomplete;
      }
      unsigned long dl = 0;
      for (std::size_t pos = head.size(); pos < end; ++pos) {
         if (in[pos] < '0' || in[pos] > '9') {
            return FrameRead::malformed;
         }
         dl = dl * 10 + static_cast<unsigned long>(in[pos] - '0');
      }
      const std::size_t gmsh_size = end + tail.size();
      if (in.size() < gmsh_size + dl) {
         return FrameRead::incomplete;
      }
      std::vector<unsigned char> mih(in.begin() + static_cast<std::ptrdiff_t>(gmsh_size),
                                     in.begin() + static_cast<std::ptrdiff_t>(gmsh_size + dl));
      mih.push_back(0); // the parser may read one byte beyond the length
      ocs::comm::MessageInfoHeader header;
      if (header.parse(mih.data(), dl) != CL_RETVAL_OK) {
         return FrameRead::malformed;
      }
      if (in.size() < gmsh_size + dl + header.dl) {
         return FrameRead::incomplete;
      }
      frame.gmsh = in.substr(0, gmsh_size);
      frame.mih = in.substr(gmsh_size, dl);
      frame.payload = in.substr(gmsh_size + dl, header.dl);
      frame.header = header;
      in.erase(0, gmsh_size + dl + header.dl);
      return FrameRead::complete;
   }

   /**
    * @brief Read the next frame from a plain socket
    * @param peer the socket and its bytes
    * @param frame receives the frame
    * @param drive trigger the handles while waiting
    * @return true if a whole frame arrived in time
    */
   bool
   ocs_test_read_frame(RawPeer &peer, Frame &frame, const bool drive) {
      FrameRead result = FrameRead::incomplete;
      ocs_test_raw_read_until(peer, [&peer, &frame, &result]() {
         result = ocs_test_take_frame(peer.in, frame);
         return result != FrameRead::incomplete;
      }, drive);
      if (result == FrameRead::malformed) {
         printf("   no frame: \"%s\"\n", peer.in.substr(0, 200).c_str());
      } else if (result == FrameRead::incomplete) {
         printf("   no whole frame arrived, %zu bytes\n", peer.in.size());
      }
      return result == FrameRead::complete;
   }

   /**
    * @brief Read frames until one of a data format arrives; the frames before it are dropped
    * @param peer the socket and its bytes
    * @param df the data format
    * @param frame receives the frame
    * @param drive trigger the handles while waiting
    * @return true if it arrived
    */
   bool
   ocs_test_read_frame_of(RawPeer &peer, const cl_xml_mih_data_format_t df, Frame &frame, const bool drive) {
      while (ocs_test_read_frame(peer, frame, drive)) {
         if (frame.header.df == df) {
            return true;
         }
         printf("   skipping a frame of type %s\n", ocs::comm::mih_data_format_name(frame.header.df));
      }
      return false;
   }

   /**
    * @brief Whether nothing arrives at a plain socket while the handles are triggered
    * @param peer the socket and its bytes
    * @return true if no byte arrived and the socket is still open
    */
   bool
   ocs_test_raw_quiet(RawPeer &peer) {
      for (int i = 0; i < QUIET_ROUNDS; ++i) {
         ocs_test_trigger();
         char chunk[256];
         const ssize_t got = recv(peer.fd, chunk, sizeof(chunk), MSG_DONTWAIT);
         if (got > 0) {
            peer.in.append(chunk, static_cast<std::size_t>(got));
         } else if (got == 0) {
            peer.eof = true;
         }
      }
      return peer.in.empty() && !peer.eof;
   }

   /**
    * @brief Read from a plain socket until its peer closed the connection
    * @param peer the socket and its bytes
    * @return true if the connection ended in time
    */
   bool
   ocs_test_raw_wait_eof(RawPeer &peer) {
      return ocs_test_raw_read_until(peer, [&peer]() { return peer.eof; }, true);
   }

   /**
    * @brief Send bytes over a plain socket
    * @param fd the socket
    * @param bytes the bytes
    * @return true if every byte was sent
    */
   bool
   ocs_test_raw_send(const int fd, const std::string &bytes) {
      std::size_t sent = 0;
      while (fd >= 0 && sent < bytes.size()) {
         const ssize_t done = send(fd, bytes.data() + sent, bytes.size() - sent, 0);
         if (done <= 0) {
            return false;
         }
         sent += static_cast<std::size_t>(done);
      }
      return fd >= 0;
   }

   /**
    * @brief Close a plain socket
    * @param peer the socket and its bytes
    * @return nothing
    */
   void
   ocs_test_raw_close(RawPeer &peer) {
      if (peer.fd >= 0) {
         close(peer.fd);
      }
      peer.fd = -1;
   }

   /**
    * @brief The local port of a socket
    * @param fd the socket
    * @return the port, 0 if it cannot be found
    */
   int
   ocs_test_local_port(const int fd) {
      struct sockaddr_in addr{};
      socklen_t length = sizeof(addr);
      if (getsockname(fd, reinterpret_cast<struct sockaddr *>(&addr), &length) != 0) {
         return 0;
      }
      return ntohs(addr.sin_port);
   }

   /**
    * @brief Connect a plain socket to the port of the server
    * @return the socket, -1 if it could not be connected
    */
   int
   ocs_test_raw_connect() {
      int port = 0;
      if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK) {
         return -1;
      }
      const int fd = socket(AF_INET, SOCK_STREAM, 0);
      if (fd < 0) {
         return -1;
      }
      struct sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(static_cast<uint16_t>(port));
      addr.sin_addr = server->local->addr;
      if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0) {
         printf("   connect to the server failed: %s\n", ocs_strerror(errno));
         close(fd);
         return -1;
      }
      return fd;
   }

   /**
    * @brief Open a plain listening socket on a free port of every address
    * @param port receives the port
    * @return the socket, -1 if it could not be set up
    */
   int
   ocs_test_listen(int &port) {
      port = 0;
      const int fd = socket(AF_INET, SOCK_STREAM, 0);
      struct sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_ANY);
      if (fd < 0 || bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0 || listen(fd, 4) != 0) {
         printf("   cannot set up a listening socket\n");
         if (fd >= 0) {
            close(fd);
         }
         return -1;
      }
      port = ocs_test_local_port(fd);
      return fd;
   }

   /**
    * @brief Accept a connection on a plain listening socket
    * @param listener the socket
    * @param drive trigger the handles while waiting
    * @return the new socket, -1 if none came in time
    */
   int
   ocs_test_accept(const int listener, const bool drive) {
      const double deadline = ocs_test_monotonic() + WAIT_SECONDS;
      while (listener >= 0 && ocs_test_monotonic() < deadline) {
         pollfd pending{listener, POLLIN, 0};
         if (poll(&pending, 1, drive ? 0 : 50) == 1) {
            const int fd = accept(listener, nullptr, nullptr);
            if (fd >= 0) {
               return fd;
            }
         }
         if (drive) {
            ocs_test_trigger();
            usleep(1000);
         }
      }
      printf("   nothing connected to the listening socket\n");
      return -1;
   }

   /** @brief The outcome of a connect a plain socket made to the server */
   struct RawTry {
      RawPeer peer;                                    ///< the socket, open only if the caller kept it
      int port{0};                                     ///< its local port
      std::string answer;                              ///< GMSH and CRM as they arrived, empty if none
      cl_xml_connection_status_t cs{CL_CRM_CS_UNDEFINED}; ///< the condition of the CRM
      bool gone{false};                                ///< the server dropped the connection on its own
   };

   /**
    * @brief Send a CM over a plain socket and read the GMSH and CRM the server answers with
    * @param peer the socket and its bytes
    * @param cm the GMSH and CM
    * @param result receives the answer and its condition
    * @return true if a CRM arrived and could be parsed
    */
   bool
   ocs_test_raw_handshake(RawPeer &peer, const std::string &cm, RawTry &result) {
      if (!ocs_test_raw_send(peer.fd, cm) ||
          !ocs_test_raw_read_until(peer, [&peer]() { return peer.in.find("</crm>") != std::string::npos; }, true)) {
         printf("   no CRM arrived, got %zu bytes\n", peer.in.size());
         return false;
      }
      const std::size_t end = peer.in.find("</crm>") + 6;
      result.answer = peer.in.substr(0, end);
      peer.in.erase(0, end);
      const std::size_t start = result.answer.find("<crm");
      if (start == std::string::npos) {
         return false;
      }
      std::vector<unsigned char> crm(result.answer.begin() + static_cast<std::ptrdiff_t>(start), result.answer.end());
      const unsigned long length = crm.size();
      crm.push_back(0); // the parser may read one byte beyond the length
      ocs::comm::ConnectResponse response;
      if (response.parse(crm.data(), length) != CL_RETVAL_OK) {
         return false;
      }
      result.cs = response.cs_condition;
      return true;
   }

   /**
    * @brief Connect a plain socket to the server and send a CM
    *
    * Without @p keep the function waits until the server dropped the connection on its own, which a refused client
    * expects, and closes the socket then.
    *
    * @param cm the GMSH and CM
    * @param keep keep the socket open and do not wait
    * @return the outcome
    */
   RawTry
   ocs_test_raw_try(const std::string &cm, const bool keep) {
      RawTry result;
      result.peer.fd = ocs_test_raw_connect();
      if (result.peer.fd < 0) {
         return result;
      }
      result.port = ocs_test_local_port(result.peer.fd);
      ocs_test_raw_handshake(result.peer, cm, result);
      if (!keep) {
         const int port = result.port;
         result.gone = ocs_test_wait_until([port]() { return !ocs_test_view_by_port(server, port).found; });
         ocs_test_raw_close(result.peer);
      }
      return result;
   }

   /**
    * @brief The GMSH and CM of a plain client of the server
    * @param name the component name of the client
    * @param id the component id of the client, 0 asks the server for one
    * @param ct the connection type
    * @param ac the autoclose mode
    * @param port the port the client claims to listen on
    * @return the bytes
    */
   std::string
   ocs_test_raw_cm(const char *name, const unsigned long id, const cl_xml_connection_type_t ct = CL_CM_CT_MESSAGE,
                   const cl_xml_connection_autoclose_t ac = CL_CM_AC_DISABLED, const unsigned long port = 0) {
      const std::string &host = server->local->comp_host;
      return ocs_test_cm_bytes(ocs_test_endpoint(host, "server", SERVER_ID), ocs_test_endpoint(host, name, id), ct, ac,
                               port);
   }

   /**
    * @brief Close a plain socket and wait until the server has no connection left
    * @param peer the socket and its bytes
    * @return true if the server has no connection
    */
   bool
   ocs_test_raw_close_all(RawPeer &peer) {
      ocs_test_raw_close(peer);
      return ocs_test_wait_until([]() { return ocs_test_connections(server) == 0; });
   }

   /**
    * @brief Play the service for the client handle: accept its connection and read its GMSH and CM
    * @param listener the listening socket
    * @param peer receives the socket and its bytes
    * @param cm receives the GMSH and CM as they arrived
    * @return true if the CM arrived
    */
   bool
   ocs_test_serve_cm(const int listener, RawPeer &peer, std::string &cm) {
      peer.fd = ocs_test_accept(listener, true);
      if (peer.fd < 0 ||
          !ocs_test_raw_read_until(peer, [&peer]() { return peer.in.find("</cm>") != std::string::npos; }, true)) {
         return false;
      }
      const std::size_t end = peer.in.find("</cm>") + 5;
      cm = peer.in.substr(0, end);
      peer.in.erase(0, end);
      return true;
   }

   /**
    * @brief The GMSH and CRM with which the service played by hand admits the client handle
    * @return the bytes; rdata names the host of the client, which the client compares with its own
    */
   std::string
   ocs_test_admitting_crm() {
      return ocs_test_crm_bytes(CL_CRM_CS_CONNECTED, MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_OK,
                                ocs_test_endpoint(client->local->comp_host, "server", SERVER_ID));
   }

   /**
    * @brief Admit the client handle by hand and wait until its connection is connected
    * @param peer the socket of the service played by hand
    * @return true if the connection is connected
    */
   bool
   ocs_test_serve_crm(RawPeer &peer) {
      return ocs_test_raw_send(peer.fd, ocs_test_admitting_crm()) && ocs_test_wait_until([]() {
         return ocs_test_first_view(client).state == "CL_CONNECTED";
      });
   }

   /**
    * @brief Send a message from the client handle to the service played by hand
    * @param payload the payload
    * @param ack_type the ack type
    * @param response_mid the id of the message it answers, 0 for none
    * @param tag the tag
    * @return what cl_commlib_send_message() returns
    */
   int
   ocs_test_client_send(const std::string &payload, const cl_xml_ack_type_t ack_type, const unsigned long response_mid,
                        const unsigned long tag) {
      const std::string host = ocs_test_own_host();
      return cl_commlib_send_message(client, host.c_str(), "server", SERVER_ID, ack_type,
                                     ocs::ByteBuffer::copy_of(payload.data(), payload.size()), nullptr, response_mid,
                                     tag, false);
   }

   /**
    * @brief Admission function that refuses every endpoint for now
    * @param comp_host the host of the endpoint
    * @param comp_name its name
    * @param comp_id its id
    * @param refusal_text receives the reason
    * @return false, the endpoint is refused
    */
   bool
   ocs_test_refuse([[maybe_unused]] const char *comp_host, [[maybe_unused]] const char *comp_name,
                   [[maybe_unused]] unsigned long comp_id, std::string *refusal_text) {
      if (refusal_text != nullptr) {
         *refusal_text = REFUSAL_TEXT;
      }
      return false;
   }

   /**
    * @brief Status function of the application, answered in a SIRM
    * @param info_message receives the info text
    * @return the status value
    */
   unsigned long
   ocs_test_status(std::string *info_message) {
      if (info_message != nullptr) {
         *info_message = STATUS_INFO;
      }
      return STATUS_VALUE;
   }
} // namespace

/**
 * @brief CONN-01: the CRM decisions of the service, each with the exact CRM and the application error
 * @return nothing; CHECK records the results
 */
static void
test_crm_decisions() {
   const bool up = ocs_test_server_up();
   const std::string host = up ? server->local->comp_host : std::string();
   char address[INET_ADDRSTRLEN] = "";
   if (up) {
      inet_ntop(AF_INET, &server->local->addr, address, sizeof(address));
   }
   const std::string ip = address;
   std::string ip_host;
   if (up) {
      ocs::comm::HostResolve::cached_by_name(ip.c_str(), &ip_host, nullptr, nullptr, nullptr);
   }
   printf("   service host %s, address %s resolves to %s\n", host.c_str(), ip.c_str(), ip_host.c_str());
   std::string text;

   // (a) the destination host does not resolve
   errors_seen.clear();
   const cl_com_endpoint_t self_a = ocs_test_endpoint(host, "rawa", 11);
   RawTry a;
   if (up) {
      a = ocs_test_raw_try(ocs_test_cm_bytes(ocs_test_endpoint(UNRESOLVABLE_HOST, "server", SERVER_ID), self_a,
                                             CL_CM_CT_MESSAGE, CL_CM_AC_DISABLED, 0), false);
   }
   ocs::uti::sprintf_assign(text, MSG_CL_CRM_ERROR_MESSAGE2_SS, UNRESOLVABLE_HOST, "(HOST_NOT_RESOLVABLE)");
   CHECK(101, "CONN-01a: a CM whose dst host does not resolve gets a denying CRM naming \"(HOST_NOT_RESOLVABLE)\", "
              "then the connection is dropped",
         up && ocs_test_same("CRM", a.answer, ocs_test_crm_bytes(CL_CRM_CS_DENIED, text, self_a)) && a.gone);
   std::string cant_resolve;
   ocs::uti::sprintf_assign(cant_resolve, MSG_CL_TCP_FW_CANT_RESOLVE_DESTINATION_HOST_S, UNRESOLVABLE_HOST);
   ocs::uti::sprintf_assign(text, MSG_CL_TCP_FW_REMOTE_DESTINATION_HOSTNAME_X_NOT_Y_SS, UNRESOLVABLE_HOST,
                            "(HOST_NOT_RESOLVABLE)");
   CHECK(102, "CONN-01a: the error function gets CL_RETVAL_GETHOSTNAME_ERROR and CL_RETVAL_LOCAL_HOSTNAME_ERROR with "
              "their texts",
         up && ocs_test_error_arrives(CL_RETVAL_GETHOSTNAME_ERROR, cant_resolve) &&
         ocs_test_error_arrives(CL_RETVAL_LOCAL_HOSTNAME_ERROR, text));

   // (b) the destination host resolves to another name: the address of the service host as a string
   errors_seen.clear();
   const cl_com_endpoint_t self_b = ocs_test_endpoint(host, "rawb", 12);
   RawTry b;
   if (up) {
      b = ocs_test_raw_try(ocs_test_cm_bytes(ocs_test_endpoint(ip, "server", SERVER_ID), self_b, CL_CM_CT_MESSAGE,
                                             CL_CM_AC_DISABLED, 0), false);
   }
   ocs::uti::sprintf_assign(text, MSG_CL_CRM_ERROR_MESSAGE2_SS, ip.c_str(), ip_host.c_str());
   CHECK(103, "CONN-01b: a CM whose dst host resolves to another name gets a denying CRM naming both",
         up && !ip_host.empty() && ocs_test_same("CRM", b.answer, ocs_test_crm_bytes(CL_CRM_CS_DENIED, text, self_b)) &&
         b.gone);
   ocs::uti::sprintf_assign(text, MSG_CL_TCP_FW_REMOTE_DESTINATION_HOSTNAME_X_NOT_Y_SS, ip.c_str(), ip_host.c_str());
   CHECK(104, "CONN-01b: the error function gets CL_RETVAL_LOCAL_HOSTNAME_ERROR naming both",
         up && ocs_test_error_arrives(CL_RETVAL_LOCAL_HOSTNAME_ERROR, text));

   // current behaviour: the dst host is held only against its own resolution, not against the service host
   RawTry other;
   if (up) {
      other = ocs_test_raw_try(ocs_test_cm_bytes(ocs_test_endpoint(SELF_RESOLVING_HOST, "server", SERVER_ID),
                                                 ocs_test_endpoint(host, "rawother", 13), CL_CM_CT_MESSAGE,
                                                 CL_CM_AC_DISABLED, 0), true);
   }
   CHECK(105, "CONN-01b: current behaviour: a dst host other than the service host that resolves to itself is "
              "admitted",
         up && other.cs == CL_CRM_CS_CONNECTED);
   if (up) {
      ocs_test_raw_close_all(other.peer);
   }

   // (c) the rdata host resolves to another name
   errors_seen.clear();
   RawTry c;
   if (up) {
      c = ocs_test_raw_try(ocs_test_cm_bytes(ocs_test_endpoint(host, "server", SERVER_ID),
                                             ocs_test_endpoint(ip, "rawc", 14), CL_CM_CT_MESSAGE, CL_CM_AC_DISABLED, 0),
                           false);
   }
   ocs::uti::sprintf_assign(text, MSG_CL_CRM_ERROR_MESSAGE3_SS, ip.c_str(), ip_host.c_str());
   CHECK(106, "CONN-01c: a CM whose rdata host resolves to another name gets a denying CRM naming both, its rdata "
              "carries the resolved name",
         up && ocs_test_same("CRM", c.answer,
                             ocs_test_crm_bytes(CL_CRM_CS_DENIED, text, ocs_test_endpoint(ip_host, "rawc", 14))) &&
         c.gone);
   ocs::uti::sprintf_assign(text, MSG_CL_TCP_FW_REMOTE_RDATA_HOSTNAME_X_NOT_Y_SS, ip.c_str(), ip_host.c_str());
   CHECK(107, "CONN-01c: the error function gets CL_RETVAL_LOCAL_HOSTNAME_ERROR naming both",
         up && ocs_test_error_arrives(CL_RETVAL_LOCAL_HOSTNAME_ERROR, text));

   // (d) the destination endpoint is not the service
   errors_seen.clear();
   const cl_com_endpoint_t self_d = ocs_test_endpoint(host, "rawd", 15);
   RawTry d_name;
   RawTry d_id;
   if (up) {
      d_name = ocs_test_raw_try(ocs_test_cm_bytes(ocs_test_endpoint(host, "wrongname", SERVER_ID), self_d,
                                                  CL_CM_CT_MESSAGE, CL_CM_AC_DISABLED, 0), false);
      d_id = ocs_test_raw_try(ocs_test_cm_bytes(ocs_test_endpoint(host, "server", SERVER_ID + 1), self_d,
                                                CL_CM_CT_MESSAGE, CL_CM_AC_DISABLED, 0), false);
   }
   ocs::uti::sprintf_assign(text, MSG_CL_TCP_FW_ENDPOINT_X_DOESNT_MATCH_Y_SSUSSU, host.c_str(), "server",
                            static_cast<uint32_t>(SERVER_ID), host.c_str(), "wrongname",
                            static_cast<uint32_t>(SERVER_ID));
   CHECK(108, "CONN-01d: a CM to another component name gets a denying CRM, CL_RETVAL_ACCESS_DENIED reaches the "
              "error function",
         up && ocs_test_same("CRM", d_name.answer, ocs_test_crm_bytes(CL_CRM_CS_DENIED, text, self_d)) &&
         d_name.gone && ocs_test_error_arrives(CL_RETVAL_ACCESS_DENIED, text));
   ocs::uti::sprintf_assign(text, MSG_CL_TCP_FW_ENDPOINT_X_DOESNT_MATCH_Y_SSUSSU, host.c_str(), "server",
                            static_cast<uint32_t>(SERVER_ID), host.c_str(), "server",
                            static_cast<uint32_t>(SERVER_ID + 1));
   CHECK(109, "CONN-01d: a CM to another component id gets a denying CRM, CL_RETVAL_ACCESS_DENIED reaches the "
              "error function",
         up && ocs_test_same("CRM", d_id.answer, ocs_test_crm_bytes(CL_CRM_CS_DENIED, text, self_d)) && d_id.gone &&
         ocs_test_error_arrives(CL_RETVAL_ACCESS_DENIED, text));

   // (e) the endpoint is connected already
   errors_seen.clear();
   const cl_com_endpoint_t self_e = ocs_test_endpoint(host, "rawdup", 16);
   RawTry first;
   RawTry second;
   if (up) {
      first = ocs_test_raw_try(ocs_test_raw_cm("rawdup", 16), true);
      second = ocs_test_raw_try(ocs_test_raw_cm("rawdup", 16), false);
   }
   ocs::uti::sprintf_assign(text, MSG_CL_TCP_FW_ENDPOINT_X_ALREADY_CONNECTED_SSU, host.c_str(), "rawdup",
                            static_cast<uint32_t>(16));
   CHECK(110, "CONN-01e: a second client with the endpoint of a connected one gets an \"endpoint not unique\" CRM "
              "and is dropped",
         up && first.cs == CL_CRM_CS_CONNECTED &&
         ocs_test_same("CRM", second.answer, ocs_test_crm_bytes(CL_CRM_CS_ENDPOINT_NOT_UNIQUE, text, self_e)) &&
         second.gone);
   CHECK(111, "CONN-01e: the error function gets CL_RETVAL_ENDPOINT_NOT_UNIQUE with the endpoint",
         up && ocs_test_error_arrives(CL_RETVAL_ENDPOINT_NOT_UNIQUE, text));
   Frame sim;
   const bool sim_arrived = up && first.peer.fd >= 0 && ocs_test_read_frame(first.peer, sim, true);
   CHECK(112, "CONN-01e: the connection of the first client is checked: it gets a SIM",
         sim_arrived && sim.header.df == CL_MIH_DF_SIM &&
         ocs_test_same("SIM frame", sim.bytes(),
                       ocs_test_frame_bytes(sim.header.mid, CL_MIH_DF_SIM, CL_MIH_MAT_NAK, 0, 0,
                                            ocs_test_string(ocs::comm::StatusInfoRequest{}.format()))));
   bool reachable = false;
   if (up && first.peer.fd >= 0) {
      const std::string payload = ocs_test_payload(64, 16);
      Frame message;
      reachable = ocs_test_connections(server) == 1 &&
                  ocs_test_view_by_name(server, "rawdup", 16).state == "CL_CONNECTED" &&
                  cl_commlib_send_message(server, host.c_str(), "rawdup", 16, CL_MIH_MAT_NAK,
                                          ocs::ByteBuffer::copy_of(payload.data(), payload.size()), nullptr, 0,
                                          TEST_TAG, false) == CL_RETVAL_OK &&
                  ocs_test_read_frame_of(first.peer, CL_MIH_DF_BIN, message, true) &&
                  message.header.tag == TEST_TAG && message.payload == payload;
   }
   CHECK(113, "CONN-01e: once the second client is gone, the first one is the only connection and reachable by its "
              "name",
         reachable);
   if (up) {
      ocs_test_raw_close_all(first.peer);
   }

   // (f) the application refuses the endpoint for now
   errors_seen.clear();
   RawTry f;
   if (up) {
      cl_com_set_admission_func(ocs_test_refuse);
      f = ocs_test_raw_try(ocs_test_raw_cm("rawadm", 17), false);
      cl_com_set_admission_func(nullptr);
   }
   CHECK(114, "CONN-01f: a client the admission function refuses gets a \"not ready\" CRM with the refusal text and "
              "is dropped",
         up && ocs_test_same("CRM", f.answer, ocs_test_crm_bytes(CL_CRM_CS_NOT_READY, REFUSAL_TEXT,
                                                                 ocs_test_endpoint(host, "rawadm", 17))) &&
         f.gone);
   ocs_test_trigger_rounds(QUIET_ROUNDS);
   if (!errors_seen.empty()) {
      ocs_test_print_errors();
   }
   CHECK(115, "CONN-01f: current behaviour: the service hands no application error for the refusal",
         up && errors_seen.empty());

   // (g) a debug client from a port above 1023
   errors_seen.clear();
   RawTry g;
   if (up) {
      g = ocs_test_raw_try(ocs_test_raw_cm(CL_COM_DEBUG_CLIENT_NAME, 18, CL_CM_CT_STREAM), false);
   }
   ocs::uti::sprintf_assign(text, MSG_CL_TCP_FW_ENDPOINT_X_NOT_FROM_RESERVED_PORT_SSU, host.c_str(),
                            CL_COM_DEBUG_CLIENT_NAME, static_cast<uint32_t>(18));
   CHECK(116, "CONN-01g: a debug client from a port above 1023 gets a denying CRM and is dropped",
         up && ocs_test_same("CRM", g.answer, ocs_test_crm_bytes(CL_CRM_CS_DENIED, text,
                                                                 ocs_test_endpoint(host, CL_COM_DEBUG_CLIENT_NAME,
                                                                                   18))) &&
         g.gone);
   CHECK(117, "CONN-01g: the error function gets CL_RETVAL_NO_RESERVED_PORT_CONNECTION, debug messages stay off",
         up && ocs_test_error_arrives(CL_RETVAL_NO_RESERVED_PORT_CONNECTION, text) &&
         ocs_test_dc_mode(server) == CL_DEBUG_CLIENT_OFF);

   // (h) an admitted client
   RawTry h;
   if (up) {
      h = ocs_test_raw_try(ocs_test_raw_cm("rawok", 19, CL_CM_CT_MESSAGE, CL_CM_AC_ENABLED, 54321), true);
   }
   CHECK(118, "CONN-01h: an admitted client gets a CRM \"connected\" with the text \"ok\" and its own endpoint",
         up && ocs_test_same("CRM", h.answer, ocs_test_crm_bytes(CL_CRM_CS_CONNECTED,
                                                                 MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_OK,
                                                                 ocs_test_endpoint(host, "rawok", 19))));
   ConnView admitted;
   if (up) {
      const int port = h.port;
      ocs_test_wait_until([port, &admitted]() {
         admitted = ocs_test_view_by_port(server, port);
         return admitted.state == "CL_CONNECTED";
      });
   }
   CHECK(119, "CONN-01h: the connection of the admitted client is CL_CONNECTED/CL_COM_WORK",
         admitted.state == "CL_CONNECTED" && admitted.sub_state == "CL_COM_WORK");
   int known_port = 0;
   cl_xml_connection_autoclose_t known_ac = CL_CM_AC_UNDEFINED;
   if (up) {
      cl_com_get_known_endpoint_port_from_name(host.c_str(), "rawok", 19, &known_port);
      cl_com_get_known_endpoint_autoclose_mode_from_name(host.c_str(), "rawok", 19, &known_ac);
      ocs_test_raw_close_all(h.peer);
      cl_com_remove_known_endpoint_from_name(host.c_str(), "rawok", 19);
   }
   CHECK(120, "CONN-01h: the admitted client becomes a known endpoint with the port and autoclose mode of its CM",
         known_port == 54321 && known_ac == CL_CM_AC_ENABLED);

   // (i) component id 0 asks the service for an id
   RawTry auto1;
   RawTry fixed3;
   RawTry auto2;
   RawTry auto4;
   if (up) {
      auto1 = ocs_test_raw_try(ocs_test_raw_cm("rawauto", 0), true);
      fixed3 = ocs_test_raw_try(ocs_test_raw_cm("rawauto", 3), true);
      auto2 = ocs_test_raw_try(ocs_test_raw_cm("rawauto", 0), true);
      auto4 = ocs_test_raw_try(ocs_test_raw_cm("rawauto", 0), true);
   }
   const std::string ok = MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_OK;
   CHECK(121, "CONN-01i: clients with component id 0 get the ids 1 and 2 of a new service handle in their CRM",
         up && ocs_test_same("CRM", auto1.answer,
                             ocs_test_crm_bytes(CL_CRM_CS_CONNECTED, ok, ocs_test_endpoint(host, "rawauto", 1))) &&
         fixed3.cs == CL_CRM_CS_CONNECTED &&
         ocs_test_same("CRM", auto2.answer,
                       ocs_test_crm_bytes(CL_CRM_CS_CONNECTED, ok, ocs_test_endpoint(host, "rawauto", 2))));
   CHECK(122, "CONN-01i: the next automatic id skips id 3, which a client with that id holds, and is 4",
         up && ocs_test_same("CRM", auto4.answer,
                             ocs_test_crm_bytes(CL_CRM_CS_CONNECTED, ok, ocs_test_endpoint(host, "rawauto", 4))));
   ocs_test_raw_close(auto1.peer);
   ocs_test_raw_close(fixed3.peer);
   ocs_test_raw_close(auto2.peer);
   ocs_test_raw_close(auto4.peer);
   if (up) {
      ocs_test_wait_until([]() { return ocs_test_connections(server) == 0; });
   }
   ocs_test_down();
}

/**
 * @brief CONN-02: a CM longer than the connection buffer and an unparsable CM
 * @return nothing; CHECK records the results
 */
static void
test_cm_errors() {
   const bool up = ocs_test_server_up();
   errors_seen.clear();

   // a GMSH announcing 5000 bytes: more than the 4 KiB connection buffer takes
   RawPeer overflow;
   overflow.fd = up ? ocs_test_raw_connect() : -1;
   const int overflow_port = overflow.fd >= 0 ? ocs_test_local_port(overflow.fd) : 0;
   const bool overflow_sent = ocs_test_raw_send(overflow.fd, "<gmsh><dl>5000</dl></gmsh>");
   const bool overflow_ended = overflow_sent && ocs_test_raw_wait_eof(overflow);
   const bool overflow_gone = overflow_ended && ocs_test_wait_until([overflow_port]() {
      return !ocs_test_view_by_port(server, overflow_port).found;
   });
   CHECK(201, "CONN-02a: a CM longer than the connection buffer closes the connection without a CRM",
         overflow_gone && overflow.in.empty());
   CHECK(202, "CONN-02a: current behaviour: CL_RETVAL_STREAM_BUFFER_OVERFLOW does not reach the error function",
         up && ocs_test_error_count(CL_RETVAL_STREAM_BUFFER_OVERFLOW) == 0);
   ocs_test_raw_close(overflow);

   // a CM without a port element, which the parser refuses
   const std::string broken = "<cm version=\"0.1\"><df>bin</df><ct>message</ct></cm>";
   RawPeer unparsable;
   unparsable.fd = up ? ocs_test_raw_connect() : -1;
   const int unparsable_port = unparsable.fd >= 0 ? ocs_test_local_port(unparsable.fd) : 0;
   const bool unparsable_sent =
           ocs_test_raw_send(unparsable.fd, "<gmsh><dl>" + std::to_string(broken.size()) + "</dl></gmsh>" + broken);
   const bool unparsable_ended = unparsable_sent && ocs_test_raw_wait_eof(unparsable);
   const bool unparsable_gone = unparsable_ended && ocs_test_wait_until([unparsable_port]() {
      return !ocs_test_view_by_port(server, unparsable_port).found;
   });
   CHECK(203, "CONN-02b: an unparsable CM closes the connection without a CRM",
         unparsable_gone && unparsable.in.empty());
   ocs_test_raw_close(unparsable);

   RawTry after;
   if (up) {
      after = ocs_test_raw_try(ocs_test_raw_cm("rawafter", 21), true);
   }
   CHECK(204, "CONN-02b: the service keeps working: the next client is admitted", after.cs == CL_CRM_CS_CONNECTED);
   if (up) {
      ocs_test_raw_close_all(after.peer);
   }
   ocs_test_down();
}

/**
 * @brief CONN-03: the GMSH and CM a client writes
 * @return nothing; CHECK records the results
 */
static void
test_client_cm() {
   const std::string host = ocs_test_own_host();
   int port = 0;
   const int listener = ocs_test_listen(port);

   // a client handle: the port it connects to is its own, it listens on none, autoclose is off
   const bool client_ok = listener >= 0 && ocs_test_client_up(port);
   RawPeer peer;
   std::string cm;
   const bool sent = client_ok && ocs_test_client_send("hello", CL_MIH_MAT_NAK, 0, TEST_TAG) == CL_RETVAL_OK &&
                     ocs_test_serve_cm(listener, peer, cm);
   CHECK(301, "CONN-03a: a client writes a GMSH and a CM with its endpoint in rdata, port 0 and autoclose disabled",
         sent && ocs_test_same("CM", cm, ocs_test_cm_bytes(ocs_test_endpoint(host, "server", SERVER_ID),
                                                           ocs_test_endpoint(client->local->comp_host, "client",
                                                                             CLIENT_ID),
                                                           CL_CM_CT_MESSAGE, CL_CM_AC_DISABLED, 0)));
   ConnView waiting;
   if (sent) {
      ocs_test_wait_until([&waiting]() {
         waiting = ocs_test_first_view(client);
         return waiting.sub_state == "CL_COM_SEND_READ_GMSH";
      });
   }
   CHECK(302, "CONN-03a: once the CM is out, the client waits in CL_CONNECTING/CL_COM_SEND_READ_GMSH",
         waiting.state == "CL_CONNECTING" && waiting.sub_state == "CL_COM_SEND_READ_GMSH");
   ocs_test_raw_close(peer);
   if (client_ok) {
      ocs_test_wait_until([]() { return ocs_test_connections(client) == 0; });
   }
   ocs_test_down();

   // a service handle sending to a known endpoint: the port and the autoclose mode come from the endpoint, the
   // service port of the handle goes into the CM
   const bool server_ok = listener >= 0 && ocs_test_server_up();
   int service_port = 0;
   RawPeer known;
   std::string known_cm;
   bool known_sent = false;
   if (server_ok) {
      cl_com_get_service_port(server, &service_port);
      cl_com_append_known_endpoint_from_name(host.c_str(), "rawsvc", 1, port, CL_CM_AC_ENABLED, false);
      known_sent = cl_commlib_send_message(server, host.c_str(), "rawsvc", 1, CL_MIH_MAT_NAK,
                                           ocs::ByteBuffer::copy_of("hello", 5), nullptr, 0, TEST_TAG,
                                           false) == CL_RETVAL_OK &&
                   ocs_test_serve_cm(listener, known, known_cm);
   }
   CHECK(303, "CONN-03b: a service handle connects to the port of a known endpoint and writes its service port and "
              "the autoclose mode of the endpoint into the CM",
         known_sent && ocs_test_same("CM", known_cm, ocs_test_cm_bytes(ocs_test_endpoint(host, "rawsvc", 1),
                                                                       ocs_test_endpoint(host, "server", SERVER_ID),
                                                                       CL_CM_CT_MESSAGE, CL_CM_AC_ENABLED,
                                                                       static_cast<unsigned long>(service_port))));
   ocs_test_raw_close(known);
   if (server_ok) {
      cl_com_remove_known_endpoint_from_name(host.c_str(), "rawsvc", 1);
      ocs_test_wait_until([]() { return ocs_test_connections(server) == 0; });
   }
   ocs_test_down();
   if (listener >= 0) {
      close(listener);
   }
}

namespace {
/** @brief A sub state, its name and the state it belongs to */
struct SubStateName {
   cl_connection_sub_state_type sub_state;   ///< the sub state
   const char *name;                         ///< its name
   cl_connection_state_t state;              ///< the state whose getter knows it
};
} // namespace

/**
 * @brief CONN-04: the names the eight getters give every value of their enums
 * @return nothing; CHECK records the results
 */
static void
test_name_tables() {
   ocs::comm::Connection connection{};
   const auto set = [&connection](const cl_framework_t framework, const cl_connection_t type,
                                  const cl_service_handler_t service, const cl_data_ready_flag_t flag,
                                  const cl_connection_state_t state, const cl_connection_sub_state_type sub_state,
                                  const cl_xml_connection_type_t flow) {
      ocs_test_set_enums(connection, framework, type, service, flag, flag, state, sub_state, flow);
   };
   const auto expect = [](const char *getter, const char *got, const char *expected) {
      if (strcmp(got, expected) != 0) {
         printf("   %s: \"%s\", expected \"%s\"\n", getter, got, expected);
         return false;
      }
      return true;
   };

   bool framework_ok = true;
   const std::pair<cl_framework_t, const char *> frameworks[] = {
      {CL_CT_UNDEFINED, "CL_CT_UNDEFINED"}, {CL_CT_TCP, "CL_CT_TCP"}, {CL_CT_SSL_TLS, "CL_CT_SSL_TLS"},
      {static_cast<cl_framework_t>(3), "unexpected framework type"}};
   for (const auto &[value, name] : frameworks) {
      set(value, CL_COM_SEND, CL_COM_CONNECTION, CL_COM_DATA_READY, CL_CONNECTED, CL_COM_WORK, CL_CM_CT_MESSAGE);
      framework_ok = expect("cl_com_get_framework_type", cl_com_get_framework_type(&connection), name) && framework_ok;
   }
   CHECK(401, "CONN-04a: cl_com_get_framework_type() names every framework type", framework_ok);

   bool type_ok = true;
   const std::pair<cl_connection_t, const char *> types[] = {
      {CL_COM_RECEIVE, "CL_COM_RECEIVE"}, {CL_COM_SEND, "CL_COM_SEND"}, {CL_COM_SEND_RECEIVE, "CL_COM_SEND_RECEIVE"},
      {CL_COM_UNDEFINED, "CL_COM_UNDEFINED"}, {static_cast<cl_connection_t>(0), "unknown"}};
   for (const auto &[value, name] : types) {
      set(CL_CT_TCP, value, CL_COM_CONNECTION, CL_COM_DATA_READY, CL_CONNECTED, CL_COM_WORK, CL_CM_CT_MESSAGE);
      type_ok = expect("cl_com_get_connection_type", cl_com_get_connection_type(&connection), name) && type_ok;
   }
   CHECK(402, "CONN-04b: cl_com_get_connection_type() names every connection type", type_ok);

   bool service_ok = true;
   const std::pair<cl_service_handler_t, const char *> services[] = {
      {CL_COM_SERVICE_HANDLER, "CL_COM_SERVICE_HANDLER"}, {CL_COM_CONNECTION, "CL_COM_CONNECTION"},
      {CL_COM_SERVICE_UNDEFINED, "CL_COM_SERVICE_UNDEFINED"}, {static_cast<cl_service_handler_t>(0), "unknown"}};
   for (const auto &[value, name] : services) {
      set(CL_CT_TCP, CL_COM_SEND, value, CL_COM_DATA_READY, CL_CONNECTED, CL_COM_WORK, CL_CM_CT_MESSAGE);
      service_ok = expect("cl_com_get_service_handler_flag", cl_com_get_service_handler_flag(&connection), name) &&
                   service_ok;
   }
   CHECK(403, "CONN-04c: cl_com_get_service_handler_flag() names every service handler flag", service_ok);

   bool flags_ok = true;
   const std::pair<cl_data_ready_flag_t, const char *> flags[] = {
      {CL_COM_DATA_READY, "CL_COM_DATA_READY"}, {CL_COM_DATA_NOT_READY, "CL_COM_DATA_NOT_READY"},
      {static_cast<cl_data_ready_flag_t>(0), "unknown"}};
   for (const auto &[value, name] : flags) {
      set(CL_CT_TCP, CL_COM_SEND, CL_COM_CONNECTION, value, CL_CONNECTED, CL_COM_WORK, CL_CM_CT_MESSAGE);
      flags_ok = expect("cl_com_get_data_write_flag", cl_com_get_data_write_flag(&connection), name) && flags_ok;
      flags_ok = expect("cl_com_get_data_read_flag", cl_com_get_data_read_flag(&connection), name) && flags_ok;
   }
   CHECK(404, "CONN-04d: cl_com_get_data_write_flag() and cl_com_get_data_read_flag() name every data flag", flags_ok);

   const std::pair<cl_connection_state_t, const char *> states[] = {
      {CL_DISCONNECTED, "CL_DISCONNECTED"}, {CL_OPENING, "CL_OPENING"}, {CL_ACCEPTING, "CL_ACCEPTING"},
      {CL_CONNECTING, "CL_CONNECTING"}, {CL_CONNECTED, "CL_CONNECTED"}, {CL_CLOSING, "CL_CLOSING"},
      {static_cast<cl_connection_state_t>(0), "unknown"}};
   bool state_ok = true;
   for (const auto &[value, name] : states) {
      set(CL_CT_TCP, CL_COM_SEND, CL_COM_CONNECTION, CL_COM_DATA_READY, value, CL_COM_WORK, CL_CM_CT_MESSAGE);
      state_ok = expect("cl_com_get_connection_state", cl_com_get_connection_state(&connection), name) && state_ok;
   }
   CHECK(405, "CONN-04e: cl_com_get_connection_state() names every state", state_ok);

   const SubStateName sub_states[] = {
      {CL_COM_SUB_STATE_UNDEFINED, "CL_COM_SUB_STATE_UNDEFINED", CL_DISCONNECTED},
      {CL_COM_OPEN_INIT, "CL_COM_OPEN_INIT", CL_OPENING},
      {CL_COM_OPEN_CONNECT, "CL_COM_OPEN_CONNECT", CL_OPENING},
      {CL_COM_OPEN_CONNECT_IN_PROGRESS, "CL_COM_OPEN_CONNECT_IN_PROGRESS", CL_OPENING},
      {CL_COM_OPEN_CONNECTED, "CL_COM_OPEN_CONNECTED", CL_OPENING},
      {CL_COM_OPEN_SSL_CONNECT_INIT, "CL_COM_OPEN_SSL_CONNECT_INIT", CL_OPENING},
      {CL_COM_OPEN_SSL_CONNECT, "CL_COM_OPEN_SSL_CONNECT", CL_OPENING},
      {CL_COM_ACCEPT_INIT, "CL_COM_ACCEPT_INIT", CL_ACCEPTING},
      {CL_COM_ACCEPT, "CL_COM_ACCEPT", CL_ACCEPTING},
      {CL_COM_READ_INIT, "CL_COM_READ_INIT", CL_CONNECTING},
      {CL_COM_READ_GMSH, "CL_COM_READ_GMSH", CL_CONNECTING},
      {CL_COM_READ_CM, "CL_COM_READ_CM", CL_CONNECTING},
      {CL_COM_READ_INIT_CRM, "CL_COM_READ_INIT_CRM", CL_CONNECTING},
      {CL_COM_READ_SEND_CRM, "CL_COM_READ_SEND_CRM", CL_CONNECTING},
      {CL_COM_SEND_INIT, "CL_COM_SEND_INIT", CL_CONNECTING},
      {CL_COM_SEND_CM, "CL_COM_SEND_CM", CL_CONNECTING},
      {CL_COM_SEND_READ_GMSH, "CL_COM_SEND_READ_GMSH", CL_CONNECTING},
      {CL_COM_SEND_READ_CRM, "CL_COM_SEND_READ_CRM", CL_CONNECTING},
      {CL_COM_WORK, "CL_COM_WORK", CL_CONNECTED},
      {CL_COM_RECEIVED_CCM, "CL_COM_RECEIVED_CCM", CL_CONNECTED},
      {CL_COM_SENDING_CCM, "CL_COM_SENDING_CCM", CL_CONNECTED},
      {CL_COM_WAIT_FOR_CCRM, "CL_COM_WAIT_FOR_CCRM", CL_CONNECTED},
      {CL_COM_SENDING_CCRM, "CL_COM_SENDING_CCRM", CL_CONNECTED},
      {CL_COM_DONE, "CL_COM_DONE", CL_CONNECTED},
      {CL_COM_DO_SHUTDOWN, "CL_COM_DO_SHUTDOWN", CL_CLOSING},
      {CL_COM_SHUTDOWN_DONE, "CL_COM_SHUTDOWN_DONE", CL_CLOSING}};
   bool sub_state_ok = true;
   for (const auto &[state, state_name] : states) {
      for (const SubStateName &entry : sub_states) {
         set(CL_CT_TCP, CL_COM_SEND, CL_COM_CONNECTION, CL_COM_DATA_READY, state, entry.sub_state, CL_CM_CT_MESSAGE);
         const char *expected = entry.state == state ? entry.name : "UNEXPECTED CONNECTION SUB STATE";
         if (!expect("cl_com_get_connection_sub_state", cl_com_get_connection_sub_state(&connection), expected)) {
            printf("   in state %s\n", state_name);
            sub_state_ok = false;
         }
      }
   }
   CHECK(406, "CONN-04f: cl_com_get_connection_sub_state() names a sub state only within its state",
         sub_state_ok);

   bool flow_ok = true;
   const std::pair<cl_xml_connection_type_t, const char *> flows[] = {
      {CL_CM_CT_STREAM, "CL_COM_STREAM"}, {CL_CM_CT_MESSAGE, "CL_COM_MESSAGE"}, {CL_CM_CT_UNDEFINED, "unknown"}};
   for (const auto &[value, name] : flows) {
      set(CL_CT_TCP, CL_COM_SEND, CL_COM_CONNECTION, CL_COM_DATA_READY, CL_CONNECTED, CL_COM_WORK, value);
      flow_ok = expect("cl_com_get_data_flow_type", cl_com_get_data_flow_type(&connection), name) && flow_ok;
   }
   CHECK(407, "CONN-04g: current behaviour: cl_com_get_data_flow_type() names the flow types CL_COM_STREAM and "
              "CL_COM_MESSAGE, not by their enum names",
         flow_ok);

   const bool null_ok = expect("framework", cl_com_get_framework_type(nullptr), "nullptr") &&
                        expect("type", cl_com_get_connection_type(nullptr), "nullptr") &&
                        expect("service", cl_com_get_service_handler_flag(nullptr), "nullptr") &&
                        expect("write flag", cl_com_get_data_write_flag(nullptr), "nullptr") &&
                        expect("read flag", cl_com_get_data_read_flag(nullptr), "nullptr") &&
                        expect("state", cl_com_get_connection_state(nullptr), "nullptr") &&
                        expect("sub state", cl_com_get_connection_sub_state(nullptr), "nullptr") &&
                        expect("flow", cl_com_get_data_flow_type(nullptr), "nullptr");
   CHECK(408, "CONN-04h: every getter names a missing connection \"nullptr\"", null_ok);
}

/**
 * @brief CONN-05: the frames a client writes, against the literal format
 * @return nothing; CHECK records the results
 */
static void
test_frames() {
   int port = 0;
   const int listener = ocs_test_listen(port);
   const bool up = listener >= 0 && ocs_test_client_up(port);
   RawPeer peer;
   std::string cm;
   const std::string first_payload = ocs_test_payload(100, 1);
   const bool connected = up && ocs_test_client_send(first_payload, CL_MIH_MAT_NAK, 0, TEST_TAG) == CL_RETVAL_OK &&
                          ocs_test_serve_cm(listener, peer, cm) && ocs_test_serve_crm(peer);
   Frame frame;
   const bool first = connected && ocs_test_read_frame(peer, frame, true);
   CHECK(501, "CONN-05a: the first message of a connection: the GMSH announces exactly the MIH bytes, the MIH is "
              "literal with mid 1",
         first && ocs_test_same("frame", frame.bytes(),
                                ocs_test_frame_bytes(1, CL_MIH_DF_BIN, CL_MIH_MAT_NAK, TEST_TAG, 0, first_payload)));

   // a message with the largest message id, to be acknowledged: the client answers it with an AM once it took it
   bool am_ok = false;
   if (first) {
      const bool sent = ocs_test_raw_send(peer.fd, ocs_test_frame_bytes(CL_DEFINE_MAX_MESSAGE_ID, CL_MIH_DF_BIN,
                                                                        CL_MIH_MAT_ACK, 99, 0, "ping"));
      ocs::comm::AckMessage ack;
      ack.mid = CL_DEFINE_MAX_MESSAGE_ID;
      am_ok = sent && ocs_test_receive_is(client, "ping", 99) && ocs_test_read_frame(peer, frame, true) &&
              ocs_test_same("AM frame", frame.bytes(), ocs_test_frame_bytes(2, CL_MIH_DF_AM, CL_MIH_MAT_NAK, 0, 0,
                                                                            ocs_test_string(ack.format())));
   }
   CHECK(502, "CONN-05b: the AM for a message with mid 65535 is literal, with the next mid of the connection", am_ok);

   bool max_ok = false;
   constexpr unsigned long max_tag = std::numeric_limits<unsigned long>::max();
   if (am_ok) {
      const std::string payload = ocs_test_payload(7, 3);
      max_ok = ocs_test_client_send(payload, CL_MIH_MAT_NAK, CL_DEFINE_MAX_MESSAGE_ID, max_tag) == CL_RETVAL_OK &&
               ocs_test_read_frame(peer, frame, true) &&
               ocs_test_same("frame", frame.bytes(), ocs_test_frame_bytes(3, CL_MIH_DF_BIN, CL_MIH_MAT_NAK, max_tag,
                                                                          CL_DEFINE_MAX_MESSAGE_ID, payload));
   }
   CHECK(503, "CONN-05c: a tag and a response id at their largest digit count: the GMSH announces exactly the MIH "
              "bytes, the MIH is literal",
         max_ok);

   bool ack_types_ok = false;
   if (max_ok) {
      const std::string ack_payload = ocs_test_payload(40, 4);
      const std::string sync_payload = ocs_test_payload(41, 5);
      Frame sync_frame;
      ack_types_ok = ocs_test_client_send(ack_payload, CL_MIH_MAT_ACK, 0, TEST_TAG) == CL_RETVAL_OK &&
                     ocs_test_read_frame(peer, frame, true) &&
                     ocs_test_same("frame", frame.bytes(), ocs_test_frame_bytes(4, CL_MIH_DF_BIN, CL_MIH_MAT_ACK,
                                                                                TEST_TAG, 0, ack_payload)) &&
                     ocs_test_client_send(sync_payload, CL_MIH_MAT_SYNC, 0, TEST_TAG) == CL_RETVAL_OK &&
                     ocs_test_read_frame(peer, sync_frame, true) &&
                     ocs_test_same("frame", sync_frame.bytes(), ocs_test_frame_bytes(5, CL_MIH_DF_BIN,
                                                                                     CL_MIH_MAT_SYNC, TEST_TAG, 0,
                                                                                     sync_payload));
   }
   CHECK(504, "CONN-05d: messages with ack type ack and sync carry it literally in their MIH", ack_types_ok);
   ocs_test_raw_close(peer);
   if (up) {
      ocs_test_wait_until([]() { return ocs_test_connections(client) == 0; });
   }
   ocs_test_down();
   if (listener >= 0) {
      close(listener);
   }
}

/**
 * @brief CONN-06: an accepted client that sends no CM, a client whose service sends no CRM
 * @return nothing; CHECK records the results
 */
static void
test_handshake_timeouts() {
#if !defined(__linux__)
   ocs::module_test::unsupported("Linux only: the test binary replaces gettimeofday() there");
#else
   constexpr int open_timeout = 60;
   const bool up = ocs_test_server_up();
   RawPeer silent;
   int silent_port = 0;
   bool accepted = false;
   if (up) {
      server->open_connection_timeout = open_timeout;
      server->connection_timeout = 10 * open_timeout;
      silent.fd = ocs_test_raw_connect();
      silent_port = silent.fd >= 0 ? ocs_test_local_port(silent.fd) : 0;
      accepted = silent.fd >= 0 && ocs_test_wait_until([silent_port]() {
         return ocs_test_view_by_port(server, silent_port).found;
      });
   }
   bool kept = false;
   if (accepted) {
      clock_offset = open_timeout / 2;
      ocs_test_trigger_rounds(QUIET_ROUNDS);
      const ConnView view = ocs_test_view_by_port(server, silent_port);
      printf("   silent client half way to the timeout: %s/%s\n", view.state.c_str(), view.sub_state.c_str());
      kept = view.found;
   }
   CHECK(601, "CONN-06a: an accepted client that sends no CM is kept before the open connection timeout", kept);
   bool dropped = false;
   if (accepted) {
      clock_offset = open_timeout + 2;
      dropped = ocs_test_wait_until([silent_port]() { return !ocs_test_view_by_port(server, silent_port).found; }) &&
                ocs_test_raw_wait_eof(silent) && silent.in.empty();
   }
   CHECK(602, "CONN-06a: once the open connection timeout passed, it is dropped without a CRM", dropped);
   clock_offset = 0;
   ocs_test_raw_close(silent);
   ocs_test_down();

   int port = 0;
   const int listener = ocs_test_listen(port);
   const bool client_ok = listener >= 0 && ocs_test_client_up(port);
   RawPeer mute;
   std::string cm;
   bool waiting = false;
   if (client_ok) {
      client->open_connection_timeout = open_timeout;
      client->connection_timeout = 10 * open_timeout;
      waiting = ocs_test_client_send("hello", CL_MIH_MAT_NAK, 0, TEST_TAG) == CL_RETVAL_OK &&
                ocs_test_serve_cm(listener, mute, cm) && ocs_test_wait_until([]() {
                   return ocs_test_first_view(client).sub_state == "CL_COM_SEND_READ_GMSH";
                });
   }
   bool client_kept = false;
   if (waiting) {
      clock_offset = open_timeout / 2;
      ocs_test_trigger_rounds(QUIET_ROUNDS);
      const ConnView view = ocs_test_first_view(client);
      client_kept = view.state == "CL_CONNECTING" && view.sub_state == "CL_COM_SEND_READ_GMSH";
   }
   CHECK(603, "CONN-06b: a client whose service sends no CRM waits in CL_COM_SEND_READ_GMSH before the timeout",
         client_kept);
   bool client_dropped = false;
   if (waiting) {
      clock_offset = open_timeout + 2;
      client_dropped = ocs_test_wait_until([]() { return ocs_test_connections(client) == 0; });
   }
   CHECK(604, "CONN-06b: once the open connection timeout passed, the client drops the connection", client_dropped);
   clock_offset = 0;
   ocs_test_raw_close(mute);
   ocs_test_down();
   if (listener >= 0) {
      close(listener);
   }
#endif
}

/**
 * @brief CONN-07: the connection transfer timeout of an accepted and of an opened connection
 * @return nothing; CHECK records the results
 */
static void
test_transfer_timeout() {
#if !defined(__linux__)
   ocs::module_test::unsupported("Linux only: the test binary replaces gettimeofday() there");
#else
   constexpr int transfer_timeout = 100;
   const bool up = ocs_test_server_up();
   RawTry idle;
   if (up) {
      server->connection_timeout = transfer_timeout;
      idle = ocs_test_raw_try(ocs_test_raw_cm("rawidle", 31), true);
   }
   bool kept = false;
   bool cut = false;
   if (idle.cs == CL_CRM_CS_CONNECTED) {
      clock_offset = transfer_timeout / 2;
      ocs_test_trigger_rounds(QUIET_ROUNDS);
      kept = ocs_test_view_by_name(server, "rawidle", 31).state == "CL_CONNECTED";
      clock_offset = transfer_timeout + 1;
      cut = kept && ocs_test_wait_until([]() { return !ocs_test_view_by_name(server, "rawidle", 31).found; });
   }
   CHECK(701, "CONN-07a: an idle accepted connection is kept before the transfer timeout and cut after it",
         kept && cut);
   const bool ended = cut && ocs_test_raw_wait_eof(idle.peer);
   if (!idle.peer.in.empty()) {
      printf("   the peer got %zu bytes before the end\n", idle.peer.in.size());
   }
   CHECK(702, "CONN-07a: current behaviour: the cut connection ends without a close handshake",
         ended && idle.peer.in.empty());
   clock_offset = 0;
   ocs_test_raw_close(idle.peer);
   ocs_test_down();

   int port = 0;
   const int listener = ocs_test_listen(port);
   const bool client_ok = listener >= 0 && ocs_test_client_up(port);
   RawPeer peer;
   std::string cm;
   Frame frame;
   bool opened = false;
   if (client_ok) {
      client->connection_timeout = transfer_timeout;
      opened = ocs_test_client_send("hello", CL_MIH_MAT_NAK, 0, TEST_TAG) == CL_RETVAL_OK &&
               ocs_test_serve_cm(listener, peer, cm) && ocs_test_serve_crm(peer) &&
               ocs_test_read_frame(peer, frame, true);
   }
   bool client_kept = false;
   if (opened) {
      clock_offset = transfer_timeout + 1;
      ocs_test_trigger_rounds(QUIET_ROUNDS);
      const ConnView view = ocs_test_first_view(client);
      client_kept = view.state == "CL_CONNECTED" && view.sub_state == "CL_COM_WORK";
   }
   CHECK(703, "CONN-07b: an idle connection the client opened is kept past the transfer timeout", client_kept);
   clock_offset = 0;
   ocs_test_raw_close(peer);
   if (client_ok) {
      ocs_test_wait_until([]() { return ocs_test_connections(client) == 0; });
   }
   ocs_test_down();
   if (listener >= 0) {
      close(listener);
   }
#endif
}

namespace {
/** @brief A peer played by hand in a thread of its own that waits for the CCM of the service */
struct CcmPeer {
   RawPeer peer;                       ///< the socket of an admitted client and its bytes
   bool answer{true};                  ///< answer the CCM with a CCRM; else move the clock past the close timeout
   long bump{0};                       ///< seconds the clock is moved by when the CCM is not answered
   Frame ccm;                          ///< the CCM as it arrived
   std::atomic<bool> got_ccm{false};   ///< whether the CCM arrived
   std::atomic<bool> bumped{false};    ///< whether the clock was moved
};
} // namespace

/**
 * @brief Thread body of the peer that waits for the CCM: answers it or moves the clock
 * @param task the peer
 * @return nothing
 */
static void
ocs_test_ccm_peer(CcmPeer *task) {
   if (!ocs_test_read_frame_of(task->peer, CL_MIH_DF_CCM, task->ccm, false)) {
      return;
   }
   task->got_ccm = true;
   if (task->answer) {
      ocs_test_raw_send(task->peer.fd, ocs_test_frame_bytes(1, CL_MIH_DF_CCRM, CL_MIH_MAT_NAK, 0, 0,
                                                            ocs_test_string(ocs::comm::CloseResponse{}.format())));
   } else {
      // set before the clock moves: the close the main thread waits in can end right after the move
      task->bumped = true;
#if defined(__linux__)
      clock_offset += task->bump;
#endif
   }
}

/**
 * @brief CONN-08: the close handshake on the wire
 * @return nothing; CHECK records the results
 */
static void
test_close_handshake() {
   const bool up = ocs_test_server_up();
   const std::string host = up ? server->local->comp_host : std::string();
   const std::string ccm_payload = ocs_test_string(ocs::comm::CloseRequest{}.format());
   const std::string ccrm_payload = ocs_test_string(ocs::comm::CloseResponse{}.format());

   // the service closes, the peer answers
   CcmPeer answering;
   int closed = CL_RETVAL_UNKNOWN;
   if (up) {
      RawTry admitted = ocs_test_raw_try(ocs_test_raw_cm("rawclose", 41), true);
      answering.peer = admitted.peer;
      if (admitted.cs == CL_CRM_CS_CONNECTED) {
         std::thread peer_thread(ocs_test_ccm_peer, &answering);
         closed = cl_commlib_close_connection(server, host.c_str(), "rawclose", 41, false);
         peer_thread.join();
      }
   }
   CHECK(801, "CONN-08a: cl_commlib_close_connection() sends a CCM, literal, as the first message of the connection",
         answering.got_ccm &&
         ocs_test_same("CCM frame", answering.ccm.bytes(),
                       ocs_test_frame_bytes(1, CL_MIH_DF_CCM, CL_MIH_MAT_NAK, 0, 0, ccm_payload)));
   CHECK(802, "CONN-08a: answered with a CCRM, the close returns CL_RETVAL_OK and the connection is gone",
         closed == CL_RETVAL_OK && ocs_test_connections(server) == 0);
   ocs_test_raw_close(answering.peer);

   // the peer closes while a message of it is unread
   RawTry peer;
   if (up) {
      peer = ocs_test_raw_try(ocs_test_raw_cm("rawccm", 42), true);
   }
   bool held = false;
   bool ccrm_ok = false;
   if (peer.cs == CL_CRM_CS_CONNECTED) {
      const std::string payload = ocs_test_payload(50, 42);
      held = ocs_test_raw_send(peer.peer.fd, ocs_test_frame_bytes(1, CL_MIH_DF_BIN, CL_MIH_MAT_NAK, TEST_TAG, 0,
                                                                  payload) +
                                             ocs_test_frame_bytes(2, CL_MIH_DF_CCM, CL_MIH_MAT_NAK, 0, 0,
                                                                  ccm_payload)) &&
             ocs_test_wait_until([]() {
                return ocs_test_view_by_name(server, "rawccm", 42).sub_state == "CL_COM_RECEIVED_CCM";
             }) &&
             ocs_test_raw_quiet(peer.peer);
      Frame frame;
      ccrm_ok = held && ocs_test_receive_is(server, payload, TEST_TAG) && ocs_test_read_frame(peer.peer, frame, true) &&
                ocs_test_same("CCRM frame", frame.bytes(),
                              ocs_test_frame_bytes(1, CL_MIH_DF_CCRM, CL_MIH_MAT_NAK, 0, 0, ccrm_payload));
   }
   CHECK(803, "CONN-08b: a CCM after an unread message leaves the connection in CL_COM_RECEIVED_CCM, no CCRM is sent",
         held);
   CHECK(804, "CONN-08b: once the application took the message, the CCRM follows, literal", ccrm_ok);
   if (up) {
      ocs_test_raw_close_all(peer.peer);
   }

#if defined(__linux__)
   // the peer never answers the CCM
   constexpr int close_timeout = 30;
   CcmPeer mute;
   mute.answer = false;
   mute.bump = close_timeout + 2;
   int mute_closed = CL_RETVAL_UNKNOWN;
   bool bumped_before = false;
   double elapsed = 0.0;
   if (up) {
      server->close_connection_timeout = close_timeout;
      RawTry admitted = ocs_test_raw_try(ocs_test_raw_cm("rawmute", 43), true);
      mute.peer = admitted.peer;
      if (admitted.cs == CL_CRM_CS_CONNECTED) {
         const double start = ocs_test_monotonic();
         std::thread peer_thread(ocs_test_ccm_peer, &mute);
         mute_closed = cl_commlib_close_connection(server, host.c_str(), "rawmute", 43, false);
         bumped_before = mute.bumped;
         elapsed = ocs_test_monotonic() - start;
         peer_thread.join();
      }
   }
   printf("   the unanswered close took %.1f seconds\n", elapsed);
   CHECK(805, "CONN-08c: a CCM the peer never answers: the close returns once the clock passed the close timeout, "
              "the connection is gone",
         mute_closed == CL_RETVAL_OK && bumped_before && elapsed < close_timeout / 2.0 &&
         ocs_test_connections(server) == 0);
   clock_offset = 0;
   ocs_test_raw_close(mute.peer);
   ocs_test_down();
#else
   ocs_test_down();
   ocs::module_test::unsupported("CONN-08c is Linux only: the test binary replaces gettimeofday() there");
#endif
}

namespace {
/** @brief A service played by hand in a thread of its own that answers a SIM */
struct SirmService {
   int listener{-1};                   ///< the listening socket
   std::string crm;                    ///< the GMSH and CRM it admits the client with
   ocs::comm::StatusInfo sirm;         ///< what it answers, its mid is set to the SIM's
   RawPeer peer;                       ///< the socket of the client, closed by the test
   Frame sim;                          ///< the SIM as it arrived
   std::atomic<bool> got_sim{false};   ///< whether the SIM arrived
};
} // namespace

/**
 * @brief Thread body of the service that answers a SIM: accept, admit, read the SIM, answer with a SIRM
 * @param task the service
 * @return nothing
 */
static void
ocs_test_sirm_service(SirmService *task) {
   task->peer.fd = ocs_test_accept(task->listener, false);
   RawPeer &peer = task->peer;
   if (peer.fd < 0 ||
       !ocs_test_raw_read_until(peer, [&peer]() { return peer.in.find("</cm>") != std::string::npos; }, false)) {
      return;
   }
   peer.in.erase(0, peer.in.find("</cm>") + 5);
   if (!ocs_test_raw_send(peer.fd, task->crm) || !ocs_test_read_frame_of(peer, CL_MIH_DF_SIM, task->sim, false)) {
      return;
   }
   task->got_sim = true;
   task->sirm.mid = task->sim.header.mid;
   ocs::ByteBuffer payload;
   if (task->sirm.format(payload) == CL_RETVAL_OK) {
      ocs_test_raw_send(peer.fd, ocs_test_frame_bytes(1, CL_MIH_DF_SIRM, CL_MIH_MAT_NAK, 0, 0,
                                                      ocs_test_string(payload)));
   }
}

/**
 * @brief Send a SIM from a plain client to the server and read the SIRM
 * @param name the component name of the client
 * @param id its component id
 * @param frame receives the SIRM frame
 * @param sirm receives the parsed SIRM
 * @return true if a SIRM arrived and could be parsed
 */
static bool
ocs_test_raw_sim(const char *name, const unsigned long id, Frame &frame, ocs::comm::StatusInfo &sirm) {
   RawTry peer = ocs_test_raw_try(ocs_test_raw_cm(name, id), true);
   bool parsed = false;
   const std::string sim = ocs_test_frame_bytes(1, CL_MIH_DF_SIM, CL_MIH_MAT_NAK, 0, 0,
                                                ocs_test_string(ocs::comm::StatusInfoRequest{}.format()));
   if (peer.cs == CL_CRM_CS_CONNECTED && ocs_test_raw_send(peer.peer.fd, sim) &&
       ocs_test_read_frame_of(peer.peer, CL_MIH_DF_SIRM, frame, true)) {
      std::vector<unsigned char> payload(frame.payload.begin(), frame.payload.end());
      payload.push_back(0); // the parser may read one byte beyond the length
      parsed = sirm.parse(payload.data(), frame.payload.size()) == CL_RETVAL_OK;
   }
   ocs_test_raw_close_all(peer.peer);
   return parsed;
}

/**
 * @brief CONN-09: SIM and SIRM
 * @return nothing; CHECK records the results
 */
static void
test_status() {
   const bool up = ocs_test_server_up();
   const unsigned long start = up ? static_cast<unsigned long>(server->start_time.tv_sec) : 0;
   Frame frame;
   ocs::comm::StatusInfo sirm;
   const bool plain = up && ocs_test_raw_sim("rawsim", 51, frame, sirm);
   CHECK(901, "CONN-09a: a SIM of an ordinary peer gets a SIRM with its mid, the start time of the handle and the "
              "info \"not available\"",
         plain && sirm.mid == 1 && sirm.starttime == start && sirm.info && *sirm.info == "not available" &&
         ocs_test_same("SIRM frame", frame.bytes(),
                       ocs_test_frame_bytes(1, CL_MIH_DF_SIRM, CL_MIH_MAT_NAK, 0, 0, frame.payload)));

   ocs::comm::StatusInfo qping_sirm;
   bool qping = false;
   if (up) {
      cl_com_set_status_func(ocs_test_status);
      qping = ocs_test_raw_sim("qping", 52, frame, qping_sirm);
      cl_com_set_status_func(nullptr);
   }
   printf("   SIRM for qping: status %lu, connections %lu, info \"%s\"\n", qping_sirm.application_status,
          qping_sirm.application_connections_noc, qping_sirm.info ? qping_sirm.info->c_str() : "");
   CHECK(902, "CONN-09b: a SIM of a peer named qping gets the current status and info of the application and the "
              "number of connections",
         qping && qping_sirm.application_status == STATUS_VALUE && qping_sirm.info && *qping_sirm.info == STATUS_INFO &&
         qping_sirm.application_connections_noc == 1);
   ocs_test_down();

   // cl_commlib_get_endpoint_status() blocks until the SIRM is there, so the service is played in a thread
   int port = 0;
   SirmService service;
   service.listener = ocs_test_listen(port);
   const bool client_ok = service.listener >= 0 && ocs_test_client_up(port);
   std::unique_ptr<ocs::comm::StatusInfo> status;
   int status_ret = CL_RETVAL_UNKNOWN;
   if (client_ok) {
      service.crm = ocs_test_admitting_crm();
      service.sirm.starttime = 1000;
      service.sirm.runtime = 20;
      service.sirm.application_messages_brm = 3;
      service.sirm.application_messages_bwm = 4;
      service.sirm.application_connections_noc = 5;
      service.sirm.application_status = 6;
      service.sirm.info = "ocs conn sirm";
      std::string host = ocs_test_own_host();
      std::thread service_thread(ocs_test_sirm_service, &service);
      status_ret = cl_commlib_get_endpoint_status(client, host.data(), "server", SERVER_ID, status);
      service_thread.join();
   }
   CHECK(903, "CONN-09c: cl_commlib_get_endpoint_status() sends a SIM, literal, as the first message of the "
              "connection",
         service.got_sim &&
         ocs_test_same("SIM frame", service.sim.bytes(),
                       ocs_test_frame_bytes(1, CL_MIH_DF_SIM, CL_MIH_MAT_NAK, 0, 0,
                                            ocs_test_string(ocs::comm::StatusInfoRequest{}.format()))));
   CHECK(904, "CONN-09c: it returns CL_RETVAL_OK with every field of the SIRM",
         status_ret == CL_RETVAL_OK && status != nullptr && status->mid == 1 && status->starttime == 1000 &&
         status->runtime == 20 && status->application_messages_brm == 3 && status->application_messages_bwm == 4 &&
         status->application_connections_noc == 5 && status->application_status == 6 && status->info &&
         *status->info == "ocs conn sirm");
   ocs_test_raw_close(service.peer);
   if (client_ok) {
      ocs_test_wait_until([]() { return ocs_test_connections(client) == 0; });
   }
   ocs_test_down();
   if (service.listener >= 0) {
      close(service.listener);
   }
}

/**
 * @brief CONN-10: a debug client from a reserved port
 * @return nothing; CHECK records the results
 */
static void
test_debug_client() {
#if !defined(__linux__)
   ocs::module_test::unsupported("Linux only: the test binary replaces accept() and gettimeofday() there");
#else
   const bool up = ocs_test_server_up();
   const std::string host = up ? server->local->comp_host : std::string();
   RawTry debug;
   if (up) {
      accept_fd = ocs_test_service_fd(server);
      accept_fake_port = IPPORT_RESERVED - 1;
      debug = ocs_test_raw_try(ocs_test_raw_cm(CL_COM_DEBUG_CLIENT_NAME, 61, CL_CM_CT_STREAM), true);
      accept_fake_port = 0;
      accept_fd = -1;
   }
   CHECK(1001, "CONN-10a: a stream client named debug_client from a reserved port on the service host is admitted",
         up && ocs_test_same("CRM", debug.answer,
                             ocs_test_crm_bytes(CL_CRM_CS_CONNECTED, MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_OK,
                                                ocs_test_endpoint(host, CL_COM_DEBUG_CLIENT_NAME, 61))));
   CHECK(1002, "CONN-10a: the handle switches debug messages to CL_DEBUG_CLIENT_ALL",
         up && ocs_test_dc_mode(server) == CL_DEBUG_CLIENT_ALL);

   bool line_ok = false;
   if (debug.cs == CL_CRM_CS_CONNECTED) {
      RawTry peer = ocs_test_raw_try(ocs_test_raw_cm("rawdbgpeer", 62), true);
      const std::string payload = ocs_test_payload(30, 62);
      const bool received = peer.cs == CL_CRM_CS_CONNECTED &&
                            ocs_test_raw_send(peer.peer.fd, ocs_test_frame_bytes(1, CL_MIH_DF_BIN, CL_MIH_MAT_NAK,
                                                                                 TEST_TAG, 0, payload)) &&
                            ocs_test_receive_is(server, payload, TEST_TAG);
      // the debug lines go out with the work the handle does once a second: the clock is moved by a second per round
      const std::string tag_field = "\t" + std::to_string(TEST_TAG) + "\t";
      for (int round = 0; received && !line_ok && round < 10; ++round) {
         clock_offset += 1;
         ocs_test_raw_read_until(debug.peer, [&debug, &tag_field]() {
            return debug.peer.in.find("rawdbgpeer") != std::string::npos &&
                   debug.peer.in.find(tag_field) != std::string::npos;
         }, true, 1.0);
         line_ok = debug.peer.in.find("rawdbgpeer") != std::string::npos &&
                   debug.peer.in.find(tag_field) != std::string::npos;
      }
      if (!line_ok) {
         printf("   debug stream: \"%s\"\n", debug.peer.in.substr(0, 400).c_str());
      }
      ocs_test_raw_close(peer.peer);
   }
   CHECK(1003, "CONN-10b: a message of another client produces a debug line with its sender and tag in the stream",
         line_ok);
   clock_offset = 0;
   ocs_test_raw_close(debug.peer);
   if (up) {
      ocs_test_wait_until([]() { return ocs_test_connections(server) == 0; });
   }
   ocs_test_down();
#endif
}

/**
 * @brief CONN-11: partial progress in the middle of the handshake
 * @return nothing; CHECK records the results
 */
static void
test_partial_progress() {
#if !defined(__linux__)
   ocs::module_test::unsupported("Linux only: the test binary replaces write() and connect() there");
#else
   // the service writes its CRM in pieces of 5 bytes
   const bool up = ocs_test_server_up();
   const std::string host = up ? server->local->comp_host : std::string();
   RawPeer raw;
   raw.fd = up ? ocs_test_raw_connect() : -1;
   const int raw_port = raw.fd >= 0 ? ocs_test_local_port(raw.fd) : 0;
   ConnView view;
   const bool accepted = raw.fd >= 0 && ocs_test_wait_until([raw_port, &view]() {
      view = ocs_test_view_by_port(server, raw_port);
      return view.found && view.fd >= 0;
   });
   bool seen_in_send_crm = false;
   bool crm_complete = false;
   int altered = 0;
   if (accepted) {
      ocs_test_arm_short_write(view.fd, 5, 0);
      if (ocs_test_raw_send(raw.fd, ocs_test_raw_cm("rawshort", 71))) {
         crm_complete = ocs_test_raw_read_until(raw, [&raw, raw_port, &seen_in_send_crm]() {
            if (raw.in.find("</crm>") != std::string::npos) {
               return true;
            }
            const ConnView now = ocs_test_view_by_port(server, raw_port);
            seen_in_send_crm = seen_in_send_crm || (!raw.in.empty() && now.state == "CL_CONNECTING" &&
                                                    now.sub_state == "CL_COM_READ_SEND_CRM");
            return false;
         }, true);
      }
      altered = writes_altered;
      ocs_test_disarm_short_write();
   }
   CHECK(1101, "CONN-11a: a CRM written in pieces leaves the connection in CL_CONNECTING/CL_COM_READ_SEND_CRM with "
               "part of it at the peer",
         seen_in_send_crm && altered > 1);
   const bool admitted = crm_complete && ocs_test_wait_until([raw_port]() {
      return ocs_test_view_by_port(server, raw_port).state == "CL_CONNECTED";
   });
   CHECK(1102, "CONN-11a: the CRM arrives intact and the connection gets connected",
         admitted && ocs_test_same("CRM", raw.in.substr(0, raw.in.find("</crm>") + 6),
                                   ocs_test_crm_bytes(CL_CRM_CS_CONNECTED, MSG_CL_TCP_FW_CONNECTION_STATUS_TEXT_OK,
                                                      ocs_test_endpoint(host, "rawshort", 71))));
   if (up) {
      ocs_test_raw_close_all(raw);
   }
   ocs_test_down();

   // the client writes its CM in pieces of 5 bytes
   const std::string own_host = ocs_test_own_host();
   int port = 0;
   const int listener = ocs_test_listen(port);
   const bool client_ok = listener >= 0 && ocs_test_client_up(port);
   RawPeer peer;
   bool seen_in_send_cm = false;
   bool cm_complete = false;
   int cm_altered = 0;
   if (client_ok) {
      ocs_test_arm_short_write(-1, 5, port);
      if (ocs_test_client_send("hello", CL_MIH_MAT_NAK, 0, TEST_TAG) == CL_RETVAL_OK) {
         peer.fd = ocs_test_accept(listener, true);
         cm_complete = peer.fd >= 0 && ocs_test_raw_read_until(peer, [&peer, &seen_in_send_cm]() {
            if (peer.in.find("</cm>") != std::string::npos) {
               return true;
            }
            const ConnView now = ocs_test_first_view(client);
            seen_in_send_cm = seen_in_send_cm || (!peer.in.empty() && now.sub_state == "CL_COM_SEND_CM");
            return false;
         }, true);
      }
      cm_altered = writes_altered;
      ocs_test_disarm_short_write();
   }
   CHECK(1103, "CONN-11b: a CM written in pieces leaves the client in CL_COM_SEND_CM with part of it at the service",
         seen_in_send_cm && cm_altered > 1);
   CHECK(1104, "CONN-11b: the CM arrives intact",
         cm_complete && ocs_test_same("CM", peer.in.substr(0, peer.in.find("</cm>") + 5),
                                      ocs_test_cm_bytes(ocs_test_endpoint(own_host, "server", SERVER_ID),
                                                        ocs_test_endpoint(client->local->comp_host, "client",
                                                                          CLIENT_ID),
                                                        CL_CM_CT_MESSAGE, CL_CM_AC_DISABLED, 0)));
   if (cm_complete) {
      peer.in.erase(0, peer.in.find("</cm>") + 5);
   }

   // the service answers with a CRM that arrives in parts
   bool in_gmsh = false;
   bool in_crm = false;
   bool connected = false;
   if (cm_complete) {
      const std::string crm = ocs_test_admitting_crm();
      const std::size_t gmsh_size = crm.find("</gmsh>") + 7;
      const std::size_t half_gmsh = gmsh_size / 2;
      const std::size_t half_crm = gmsh_size + (crm.size() - gmsh_size) / 2;
      if (ocs_test_raw_send(peer.fd, crm.substr(0, half_gmsh))) {
         ocs_test_trigger_rounds(QUIET_ROUNDS);
         const ConnView now = ocs_test_first_view(client);
         in_gmsh = now.state == "CL_CONNECTING" && now.sub_state == "CL_COM_SEND_READ_GMSH";
      }
      if (in_gmsh && ocs_test_raw_send(peer.fd, crm.substr(half_gmsh, half_crm - half_gmsh)) &&
          ocs_test_wait_until([]() { return ocs_test_first_view(client).sub_state == "CL_COM_SEND_READ_CRM"; })) {
         ocs_test_trigger_rounds(QUIET_ROUNDS);
         const ConnView now = ocs_test_first_view(client);
         in_crm = now.state == "CL_CONNECTING" && now.sub_state == "CL_COM_SEND_READ_CRM";
      }
      connected = in_crm && ocs_test_raw_send(peer.fd, crm.substr(half_crm)) && ocs_test_wait_until([]() {
         const ConnView now = ocs_test_first_view(client);
         return now.state == "CL_CONNECTED" && now.sub_state == "CL_COM_WORK";
      });
   }
   CHECK(1105, "CONN-11c: with half a GMSH the client stays in CL_COM_SEND_READ_GMSH, with half a CRM in "
               "CL_COM_SEND_READ_CRM",
         in_gmsh && in_crm);
   CHECK(1106, "CONN-11c: with the rest of the CRM the client gets CL_CONNECTED/CL_COM_WORK", connected);
   ocs_test_raw_close(peer);
   if (client_ok) {
      ocs_test_wait_until([]() { return ocs_test_connections(client) == 0; });
   }
   ocs_test_down();
   if (listener >= 0) {
      close(listener);
   }
#endif
}

/**
 * @brief Run the scenarios of the connection layer with the commlib set up without threads
 * @param argc number of arguments
 * @param argv the arguments, see ocs::module_test::run()
 * @return 0 if every check passed, 1 otherwise, 2 on a usage error
 */
int
main(int argc, char *argv[]) {
   // a writer whose peer went away gets EPIPE instead of being killed, as in the daemons
   signal(SIGPIPE, SIG_IGN);
   // read by the first cl_com_setup_commlib(): one host name that never resolves, one that resolves to itself
   setenv("SGE_COMMLIB_DEBUG_NO_RESOLVE", UNRESOLVABLE_HOST, 1);
   setenv("SGE_COMMLIB_DEBUG_RESOLVE", SELF_RESOLVING_HOST, 1);
   if (cl_com_setup_commlib(CL_NO_THREAD) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }
   cl_com_set_error_func(ocs_test_error);

   const int ret = ocs::module_test::run(argc, argv, {
      {"CONN-01", "CRM decisions of the service",
       "the CRM a service answers a CM with, byte for byte, and the application error, for a dst host that does not "
       "resolve or resolves to another name, an rdata host that resolves to another name, a dst endpoint that is not "
       "the service, an endpoint already connected, a refusing admission function, a debug client from a port above "
       "1023, an admitted client and clients asking for a component id",
       {"create a server handle", "connect plain sockets and send a CM for each case",
        "read the CRM, trigger until the server dropped a refused connection",
        "for the duplicate: read the frames of the first client and send it a message by name"},
       "each CRM equals the one the commlib writer gives for the expected condition, text and endpoint; the error "
       "function gets the expected codes and texts; the first of two equal endpoints is checked with a SIM and stays "
       "reachable; automatic ids are 1, 2 and 4",
       {}, {101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 121,
            122},
       test_crm_decisions},
      {"CONN-02", "CM errors",
       "a CM longer than the connection buffer and an unparsable CM close the connection without a CRM",
       {"connect a plain socket and send a GMSH announcing 5000 bytes", "connect another and send a CM without port",
        "connect a third with a valid CM"},
       "both connections end without a byte from the server, the overflow is not reported, the third client is "
       "admitted",
       {}, {201, 202, 203, 204}, test_cm_errors},
      {"CONN-03", "the CM of a client",
       "the GMSH and CM a client writes, with port and autoclose from the handle or a known endpoint",
       {"let a client handle send to a listening plain socket and read its CM",
        "let a service handle send to a known endpoint with autoclose enabled and read its CM"},
       "the CMs equal the ones the commlib writer gives, the client then waits in CL_COM_SEND_READ_GMSH",
       {}, {301, 302, 303}, test_client_cm},
      {"CONN-04", "name tables",
       "the names the eight getters of a connection give each value of their enums",
       {"set the enum fields of a connection to each value", "call the getters, also with nullptr"},
       "every name is the expected one, a sub state outside its state is UNEXPECTED CONNECTION SUB STATE",
       {}, {401, 402, 403, 404, 405, 406, 407, 408}, test_name_tables},
      {"CONN-05", "frames of a client",
       "the GMSH of a message announces exactly the MIH bytes sent; MIH and AM are literal",
       {"connect a client handle to a plain socket that admits it", "send messages with each ack type, the largest "
        "tag and response id", "send it a message to acknowledge and take it"},
       "each frame equals the literal GMSH, MIH and payload",
       {}, {501, 502, 503, 504}, test_frames},
      {"CONN-06", "handshake timeouts",
       "an accepted client without CM and a client without CRM are dropped after the open connection timeout, not "
       "before (Linux only)",
       {"connect a plain socket that sends nothing", "move the clock half way and past the timeout",
        "let a client connect to a plain socket that never answers its CM, move the clock the same way"},
       "both are kept half way and dropped past the timeout, the silent client gets no CRM",
       {}, {601, 602, 603, 604}, test_handshake_timeouts},
      {"CONN-07", "connection transfer timeout",
       "an idle accepted connection is cut after the transfer timeout without a close handshake, an idle opened one "
       "is kept (Linux only)",
       {"admit a plain socket, move the clock half way and past the transfer timeout",
        "connect a client to a plain socket, send a message, move the clock past the transfer timeout"},
       "the accepted connection is kept half way, then cut and its peer reads no byte; the opened one stays connected",
       {}, {701, 702, 703}, test_transfer_timeout},
      {"CONN-08", "close handshake on the wire",
       "CCM and CCRM bytes, the CCRM held back while a message is unread, a CCM the peer never answers (the last "
       "Linux only)",
       {"close the connection of an admitted plain socket, which answers the CCM",
        "let a plain socket send a message and a CCM, then take the message",
        "close the connection of a plain socket that never answers, which moves the clock past the close timeout"},
       "the frames are literal, no CCRM before the message was taken, both closes return CL_RETVAL_OK with the "
       "connection gone",
       {}, {801, 802, 803, 804, 805}, test_close_handshake},
      {"CONN-09", "SIM and SIRM",
       "the SIRM of a service for an ordinary and a qping peer, cl_commlib_get_endpoint_status() against a service "
       "played by hand",
       {"send SIMs from plain sockets named rawsim and qping", "ask a service played in a thread for its status"},
       "the SIRMs carry the expected fields, the SIM is literal, every field of the hand made SIRM arrives",
       {}, {901, 902, 903, 904}, test_status},
      {"CONN-10", "debug client",
       "a debug client from a reserved port is admitted, switches the debug messages on and gets a debug line for a "
       "message of another client (Linux only)",
       {"let accept() report port 1023, connect a stream client named debug_client",
        "let another plain client send a message", "move the clock a second per round and read the stream"},
       "the CRM admits it, the mode is CL_DEBUG_CLIENT_ALL, the stream carries a line with sender and tag",
       {}, {1001, 1002, 1003}, test_debug_client},
      {"CONN-11", "partial progress in the handshake",
       "short writes in CL_COM_READ_SEND_CRM and CL_COM_SEND_CM, a CRM arriving in parts in CL_COM_SEND_READ_GMSH and "
       "CL_COM_SEND_READ_CRM (Linux only)",
       {"let write() of the server socket write 5 bytes at most and send a CM",
        "let write() of the client socket write 5 bytes at most and read its CM",
        "answer with half a GMSH, then half a CRM, then the rest"},
       "the connections are seen in the middle states with partial data, the messages arrive intact and the "
       "connections get connected",
       {}, {1101, 1102, 1103, 1104, 1105, 1106}, test_partial_progress},
   });

   ocs_test_down();
   cl_com_cleanup_commlib();
   return ret;
}
