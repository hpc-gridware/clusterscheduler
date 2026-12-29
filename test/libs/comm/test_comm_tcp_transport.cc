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
 * @brief Module test of the plain TCP transport of the commlib, pinned before it is dissolved into classes (CS-3748)
 *
 * The transport (cl_tcp_framework.cc) is reached only through the commlib API; no check calls a `cl_com_tcp_*`
 * function. Where a check has to look at a connection, it does so through the adapter functions at the top of this
 * file, so that a later rename of the transport changes only them. Every check pins what the code does today; a
 * check marked "current behaviour" pins something that looks questionable, so that a change of it is a decision
 * and not an accident.
 *
 * The checks:
 *
 * - TCPT-01 write side (Linux): a short write and EAGAIN only delay a message, which arrives intact (T02, T03);
 *   EPIPE closes the connection with CL_RETVAL_PIPE_ERROR (T04), another write error with CL_RETVAL_SEND_ERROR
 *   (T05), a write that makes no progress until the write timeout with CL_RETVAL_SEND_TIMEOUT (T06); the handles
 *   work again afterwards (T01, T07). The test binary defines write() itself and changes it for one socket only.
 * - TCPT-02 partial reads: a plain socket that speaks the protocol by hand sends its connect message and a message
 *   one byte at a time, the server triggered after every byte; the connect is admitted and was read one byte at a
 *   time (T10, Linux counts the reads), the message arrives intact and its GMSH was read in parts (T11); the orderly
 *   close of the peer is reported as CL_RETVAL_READ_ERROR (T12).
 * - TCPT-03 broken GMSH: a GMSH with `dl` 0 or without its end tag closes the connection with CL_RETVAL_GMSH_ERROR
 *   (T20, T21), one with a `dl` above the maximum message length with CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR (T22).
 * - TCPT-04 connect timeout (Linux): connect() is made to report EINPROGRESS and SO_ERROR to stay at EINPROGRESS;
 *   the open is reported incomplete until the clock of the test binary passes the timeout, then it fails with
 *   CL_RETVAL_CONNECT_TIMEOUT, closes the socket and tells the error function (T30 - T34). Current behaviour: a
 *   connect still in progress whose SO_ERROR reads 0 counts as connected (T35).
 * - TCPT-05 CL_COMMLIB_DELAYED_LISTEN: the service port is bound (T40) but refuses connects (T41) and nothing is
 *   accepted (T42) until the listen is released; then a round trip works (T43).
 * - TCPT-06 CL_TCP_RESERVED_PORT: a client from a port above 1023 is denied in the CRM (T50), and the error
 *   function gets CL_RETVAL_NO_RESERVED_PORT_CONNECTION (T51).
 * - TCPT-07 poll modes: CL_R_SELECT on an idle service settles to CL_RETVAL_SELECT_TIMEOUT (T60), CL_W_SELECT
 *   without connections returns CL_RETVAL_NO_SELECT_DESCRIPTORS (T61), a pending connect makes CL_R_SELECT mark the
 *   service ready (T62).
 * - TCPT-08 failed socket setup (Linux, CS-3750): an open whose setsockopt(SO_REUSEADDR) fails returns
 *   CL_RETVAL_SETSOCKOPT_ERROR (T70) and leaves no descriptor open (T71); a service handle whose SO_REUSEADDR fails
 *   is not created (T72) and leaves no descriptor open (T73).
 *
 * The commlib runs without threads (CL_NO_THREAD): the handles move only when the test thread triggers them, so a
 * changed write() can be aimed at one socket without a race. The time the commlib reads comes from the test's own
 * gettimeofday(), which adds an offset the test moves forward instead of waiting. The server listens on a free
 * port, so the test runs next to a cluster.
 */

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#if defined(__linux__)
#include <dlfcn.h>
#endif

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/ocs_ConnectMessage.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_MessageHeader.h"
#include "comm/ocs_XmlTypes.h"
#include "uti/ocs_ByteBuffer.h"

#include "ocs_module_test.h"

namespace {
   constexpr unsigned long SERVER_ID = 1;     ///< component id of the server handle
   constexpr unsigned long TEST_TAG = 4711;   ///< tag of the test messages
   constexpr double WAIT_SECONDS = 5.0;       ///< how long a wait for the commlib may take
   [[maybe_unused]] constexpr int UNCONNECTED_PORT = 1; ///< the port of TCPT-04, never really connected to
   [[maybe_unused]] constexpr int CONNECT_TIMEOUT = 2; ///< the connect timeout of TCPT-04, in seconds
   [[maybe_unused]] constexpr int SEND_TIMEOUT = 2;    ///< the write timeout of TCPT-01, in seconds

   cl_com_handle_t *server = nullptr;   ///< the service handle of the current scenario, nullptr if none
   cl_com_handle_t *client = nullptr;   ///< the client handle of the current scenario, nullptr if none

   /// how often the error function got each commlib error code
   std::map<int, int> errors_seen;

   /**
    * @brief Error function of the commlib: counts the codes it hands to the application
    * @param commlib_error the error
    * @return nothing
    */
   void
   ocs_test_error(const cl_application_error_list_elem_t *commlib_error) {
      if (commlib_error != nullptr) {
         ++errors_seen[commlib_error->cl_error];
      }
   }

   /**
    * @brief How often the error function got a code
    * @param code the commlib error code
    * @return the count
    */
   int
   ocs_test_errors(const int code) {
      const auto found = errors_seen.find(code);
      return found == errors_seen.end() ? 0 : found->second;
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
} // namespace

#if defined(__linux__)
/*
 * The seams of the test binary. The commlib is linked into it, so its calls of write(), connect(), getsockopt() and
 * gettimeofday() reach these definitions instead of the C library's. They behave like the C library's unless the
 * test armed them, and then only for the socket the test named. Without threads in the commlib, only the test thread
 * calls them while they are armed.
 */
namespace {
   /** @brief What the changed write() does to the socket the test named */
   enum class WriteMode {
      pass,              ///< write as usual
      short_write,       ///< write at most write_chunk bytes per call
      eagain_alternate,  ///< fail every other call with EAGAIN, writing nothing
      eagain_always,     ///< fail every call with EAGAIN, writing nothing
      fail               ///< fail every call with write_errno
   };

   std::atomic<int> write_fd{-1};                        ///< the socket write() changes, -1 for none
   std::atomic<WriteMode> write_mode{WriteMode::pass};   ///< what write() does to it
   std::atomic<std::size_t> write_chunk{1};              ///< the most bytes a short write writes
   std::atomic<int> write_errno{0};                      ///< the errno of WriteMode::fail
   std::atomic<int> writes_altered{0};                   ///< how many write() calls were changed
   std::atomic<bool> count_reads{false};                 ///< read() counts the calls that return a single byte
   std::atomic<int> one_byte_reads{0};                   ///< how many read() calls returned a single byte
   std::atomic<bool> write_toggle{false};                ///< the turn of WriteMode::eagain_alternate

   /// the next connect() to this TCP port reports EINPROGRESS without connecting, 0 for none; the port keeps the
   /// connects of the name resolution, which may run in between, out of it
   std::atomic<int> connect_in_progress{0};
   std::atomic<int> connect_fd{-1};               ///< the socket of the last connect() that reported EINPROGRESS
   std::atomic<bool> so_error_in_progress{false}; ///< SO_ERROR of connect_fd reads EINPROGRESS

   std::atomic<long> clock_offset{0};             ///< seconds the test binary's gettimeofday() adds
   std::atomic<bool> fail_reuseaddr{false};       ///< setsockopt(SO_REUSEADDR) fails with EINVAL
   std::atomic<int> reuseaddr_failed{0};          ///< how many setsockopt(SO_REUSEADDR) calls were made to fail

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
    * @brief Make write() change its behaviour for one socket
    * @param fd the socket
    * @param mode what write() does to it
    * @param error the errno of WriteMode::fail
    * @param chunk the most bytes a short write writes
    * @return nothing
    */
   void
   ocs_test_arm_write(const int fd, const WriteMode mode, const int error, const std::size_t chunk) {
      write_mode = mode;
      write_errno = error;
      write_chunk = chunk;
      writes_altered = 0;
      write_toggle = false;
      write_fd = fd;
   }

   /**
    * @brief Let write() behave as usual for every socket again
    * @return nothing
    */
   void
   ocs_test_disarm_write() {
      write_fd = -1;
      write_mode = WriteMode::pass;
   }

   /**
    * @brief Names the type of the second parameter of a gettimeofday(), which differs between C libraries
    *
    * Only used in decltype, as in ocs_test_time_hook.h.
    *
    * @param func the function
    * @return nothing, the function is not defined
    */
   template <typename R, typename T, typename Z>
   Z ocs_test_gettimeofday_zone(R (*func)(T, Z));

   /** @brief The time zone parameter type of the declaration in <sys/time.h> */
   using GettimeofdayZoneType = decltype(ocs_test_gettimeofday_zone(&::gettimeofday));
} // namespace

/**
 * @brief The test binary's write(): changes the writes to the socket the test named, see WriteMode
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
   if (fd < 0 || fd != write_fd.load()) {
      return next_write(fd, buf, count);
   }
   switch (write_mode.load()) {
      case WriteMode::pass:
         break;
      case WriteMode::short_write:
         if (count > write_chunk.load()) {
            ++writes_altered;
            return next_write(fd, buf, write_chunk.load());
         }
         break;
      case WriteMode::eagain_alternate:
         if (!write_toggle.exchange(!write_toggle.load())) {
            ++writes_altered;
            errno = EAGAIN;
            return -1;
         }
         break;
      case WriteMode::eagain_always:
         ++writes_altered;
         errno = EAGAIN;
         return -1;
      case WriteMode::fail:
         ++writes_altered;
         errno = write_errno.load();
         return -1;
   }
   return next_write(fd, buf, count);
}

/**
 * @brief The test binary's read(): counts the calls that return a single byte while the test asks for it
 * @param fd the descriptor
 * @param buf where the bytes go
 * @param count the most bytes to read
 * @return the bytes read, or -1 with errno set
 */
extern "C" ssize_t
read(const int fd, void *buf, const size_t count) noexcept(
        noexcept(::read(std::declval<int>(), std::declval<void *>(), std::declval<size_t>()))) {
   using ReadFunction = ssize_t (*)(int, void *, size_t);
   static const ReadFunction next_read = ocs_test_next<ReadFunction>("read");
   if (next_read == nullptr) {
      errno = ENOSYS;
      return -1;
   }
   const ssize_t got = next_read(fd, buf, count);
   if (got == 1 && count_reads.load()) {
      ++one_byte_reads;
   }
   return got;
}

/**
 * @brief The test binary's connect(): reports EINPROGRESS once, without connecting, for the port the test armed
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
   const int armed_port = connect_in_progress.load();
   if (armed_port != 0 && addr != nullptr && addr->sa_family == AF_INET && len >= sizeof(struct sockaddr_in) &&
       ntohs(reinterpret_cast<const struct sockaddr_in *>(addr)->sin_port) == armed_port) {
      connect_in_progress = 0;
      connect_fd = fd;
      errno = EINPROGRESS;
      return -1;
   }
   if (next_connect == nullptr) {
      errno = ENOSYS;
      return -1;
   }
   return next_connect(fd, addr, len);
}

/**
 * @brief The test binary's getsockopt(): SO_ERROR of the armed socket reads EINPROGRESS, when the test armed it
 * @param fd the socket
 * @param level the protocol level
 * @param optname the option
 * @param optval receives its value
 * @param optlen the size of @p optval, receives the size of the value
 * @return 0 on success, -1 with errno set
 */
extern "C" int
getsockopt(const int fd, const int level, const int optname, void *optval, socklen_t *optlen) noexcept(
        noexcept(::getsockopt(std::declval<int>(), std::declval<int>(), std::declval<int>(), std::declval<void *>(),
                              std::declval<socklen_t *>()))) {
   using GetsockoptFunction = int (*)(int, int, int, void *, socklen_t *);
   static const GetsockoptFunction next_getsockopt = ocs_test_next<GetsockoptFunction>("getsockopt");
   if (so_error_in_progress.load() && fd >= 0 && fd == connect_fd.load() && level == SOL_SOCKET &&
       optname == SO_ERROR && optval != nullptr && optlen != nullptr && *optlen >= sizeof(int)) {
      *static_cast<int *>(optval) = EINPROGRESS;
      *optlen = sizeof(int);
      return 0;
   }
   if (next_getsockopt == nullptr) {
      errno = ENOSYS;
      return -1;
   }
   return next_getsockopt(fd, level, optname, optval, optlen);
}

/**
 * @brief The test binary's setsockopt(): fails SO_REUSEADDR with EINVAL while the test asks for it
 * @param fd the socket
 * @param level the protocol level
 * @param optname the option
 * @param optval its value
 * @param optlen the length of the value
 * @return 0 on success, -1 with errno set
 */
extern "C" int
setsockopt(const int fd, const int level, const int optname, const void *optval, const socklen_t optlen) noexcept(
        noexcept(::setsockopt(std::declval<int>(), std::declval<int>(), std::declval<int>(),
                              std::declval<const void *>(), std::declval<socklen_t>()))) {
   using SetsockoptFunction = int (*)(int, int, int, const void *, socklen_t);
   static const SetsockoptFunction next_setsockopt = ocs_test_next<SetsockoptFunction>("setsockopt");
   if (fail_reuseaddr.load() && level == SOL_SOCKET && optname == SO_REUSEADDR) {
      ++reuseaddr_failed;
      errno = EINVAL;
      return -1;
   }
   if (next_setsockopt == nullptr) {
      errno = ENOSYS;
      return -1;
   }
   return next_setsockopt(fd, level, optname, optval, optlen);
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
    * The adapter to the transport internals: the only functions of the test that look into a connection. A later
    * step of the refactoring that renames or moves them changes these functions, not the checks.
    */

   /**
    * @brief The socket of the first connection of a handle
    * @param handle the handle
    * @return the socket, -1 if the handle has no connection with one
    */
   [[maybe_unused]] int
   ocs_test_connection_fd(cl_com_handle_t *handle) {
      const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
      for (cl_com_connection_t *const connection : handle->connection_list->connections(lock)) {
         int fd = -1;
         if (cl_com_connection_get_fd(connection, &fd) == CL_RETVAL_OK && fd >= 0) {
            return fd;
         }
      }
      return -1;
   }

   /**
    * @brief The socket of a connection that is in no connection list
    * @param connection the connection
    * @return the socket, -1 if it has none
    */
   [[maybe_unused]] int
   ocs_test_socket_of(cl_com_connection_t *connection) {
      int fd = -1;
      if (cl_com_connection_get_fd(connection, &fd) != CL_RETVAL_OK) {
         return -1;
      }
      return fd;
   }

   /**
    * @brief One step of opening a connection of the client handle to the host of the client, as the poll loop does
    *
    * The first step hands the endpoints over, the following ones continue the open.
    *
    * @param connection the connection, made with cl_com_setup_connection()
    * @param timeout the connect timeout in seconds
    * @return what cl_com_open_connection() returns
    */
   [[maybe_unused]] int
   ocs_test_open_step(cl_com_connection_t *connection, const int timeout) {
      if (connection->connection_state != CL_DISCONNECTED) {
         return cl_com_open_connection(connection, timeout, nullptr, nullptr);
      }
      cl_com_endpoint_t *remote = cl_com_create_endpoint(client->local->comp_host.c_str(), "server", SERVER_ID,
                                                         &client->local->addr);
      cl_com_endpoint_t *local = cl_com_dup_endpoint(client->local.get());
      const int ret = cl_com_open_connection(connection, timeout, remote, local);
      cl_com_free_endpoint(&remote);
      cl_com_free_endpoint(&local);
      return ret;
   }

   /*
    * Handles, messages and the waits of the scenarios
    */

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
    * @brief Create the service handle of a scenario, listening on a free port
    * @param mode the connect mode of the handle
    * @return true if it exists and has a port
    */
   bool
   ocs_test_server_up(const cl_tcp_connect_t mode) {
      int error = CL_RETVAL_OK;
      server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, mode, "server", SERVER_ID, 0,
                                    10000);
      int port = 0;
      if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK || port <= 0) {
         printf("   no server handle: %s\n", cl_get_error_text(error));
         return false;
      }
      return true;
   }

   /**
    * @brief Create the client handle of a scenario, connecting to the port of the server
    * @return true if it exists
    */
   bool
   ocs_test_client_up() {
      int port = 0;
      if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK) {
         return false;
      }
      int error = CL_RETVAL_OK;
      client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT, "client", 1, 0,
                                    10000);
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
    * @brief The byte at a position of a test payload
    * @param index the position
    * @param seed what makes payloads differ
    * @return the byte
    */
   char
   ocs_test_byte(const std::size_t index, const unsigned seed) {
      return static_cast<char>((index * 31 + seed) & 0xff);
   }

   /**
    * @brief A test payload
    * @param size its length
    * @param seed what makes payloads differ
    * @return the payload
    */
   ocs::ByteBuffer
   ocs_test_payload(const std::size_t size, const unsigned seed) {
      ocs::ByteBuffer payload;
      payload.resize(size);
      for (std::size_t i = 0; i < size; ++i) {
         payload.data()[i] = ocs_test_byte(i, seed);
      }
      return payload;
   }

   /**
    * @brief Whether a received message carries a test payload exactly
    * @param message the message, may be nullptr
    * @param size the expected length
    * @param seed the seed it was made with
    * @return true if length, tag and every byte match
    */
   bool
   ocs_test_payload_is(const cl_com_message_t *message, const std::size_t size, const unsigned seed) {
      if (message == nullptr || message->message_length != size || message->payload.size() != size ||
          message->message_tag != TEST_TAG) {
         return false;
      }
      for (std::size_t i = 0; i < size; ++i) {
         if (message->payload.data()[i] != ocs_test_byte(i, seed)) {
            return false;
         }
      }
      return true;
   }

   /**
    * @brief Send a test payload from the client to the server
    * @param size its length
    * @param seed what makes it differ
    * @return what cl_commlib_send_message() returns
    */
   int
   ocs_test_send(const std::size_t size, const unsigned seed) {
      return cl_commlib_send_message(client, server->local->comp_host.c_str(), "server", SERVER_ID, CL_MIH_MAT_NAK,
                                     ocs_test_payload(size, seed), nullptr, 0, TEST_TAG, false);
   }

   /**
    * @brief Receive the next message at the server, triggering both handles
    * @return the message, nullptr if none arrived within WAIT_SECONDS; free it with cl_com_free_message()
    */
   cl_com_message_t *
   ocs_test_receive() {
      cl_com_message_t *message = nullptr;
      ocs_test_wait_until([&message]() {
         cl_com_endpoint_t *sender = nullptr;
         cl_commlib_receive_message(server, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         return message != nullptr;
      });
      return message;
   }

   /**
    * @brief Send a payload from the client and check what arrives at the server
    * @param size its length
    * @param seed what makes it differ
    * @return true if it arrived exactly
    */
   bool
   ocs_test_round_trip(const std::size_t size, const unsigned seed) {
      const int ret = ocs_test_send(size, seed);
      cl_com_message_t *message = ret == CL_RETVAL_OK ? ocs_test_receive() : nullptr;
      const bool arrived = ocs_test_payload_is(message, size, seed);
      if (message != nullptr) {
         cl_com_free_message(&message);
      }
      if (!arrived) {
         printf("   round trip of %zu bytes: send returned %s, %s\n", size, cl_get_error_text(ret),
                message == nullptr ? "nothing arrived" : "the message differs");
      }
      return arrived;
   }

   /*
    * The plain socket that plays a client by hand
    */

   /**
    * @brief Connect a plain socket to the port of the server
    * @param error receives the errno of a failed connect, 0 on success
    * @return the socket, -1 if it could not be connected
    */
   int
   ocs_test_raw_connect(int &error) {
      error = 0;
      int port = 0;
      cl_com_get_service_port(server, &port);
      const int fd = socket(AF_INET, SOCK_STREAM, 0);
      if (fd < 0) {
         error = errno;
         return -1;
      }
      struct sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(static_cast<uint16_t>(port));
      addr.sin_addr = server->local->addr;
      if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0) {
         error = errno;
         close(fd);
         return -1;
      }
      return fd;
   }

   /**
    * @brief Send bytes over the plain socket
    * @param fd the socket
    * @param bytes the bytes
    * @param slowly send them one at a time and trigger the handles after every byte
    * @return true if every byte was sent
    */
   bool
   ocs_test_raw_send(const int fd, const std::string &bytes, const bool slowly) {
      if (!slowly) {
         return send(fd, bytes.data(), bytes.size(), 0) == static_cast<ssize_t>(bytes.size());
      }
      for (const char byte : bytes) {
         if (send(fd, &byte, 1, 0) != 1) {
            return false;
         }
         ocs_test_trigger();
         ocs_test_trigger();
      }
      return true;
   }

   /**
    * @brief Connect the plain socket by hand: send a CM, read the CRM of the server
    * @param fd the socket
    * @param slowly send the CM one byte at a time
    * @return the condition of the CRM, CL_CRM_CS_UNDEFINED if none arrived or it could not be parsed
    */
   cl_xml_connection_status_t
   ocs_test_raw_handshake(const int fd, const bool slowly) {
      cl_com_endpoint_t service;
      service.comp_host = server->local->comp_host;
      service.comp_name = "server";
      service.comp_id = SERVER_ID;
      service.addr = server->local->addr;
      cl_com_endpoint_t self = service;
      self.comp_name = "rawclient";
      self.comp_id = 0;

      ocs::comm::ConnectMessage cm;
      cm.df = CL_CM_DF_BIN;
      cm.ct = CL_CM_CT_MESSAGE;
      cm.ac = CL_CM_AC_DISABLED;
      cm.port = 0;
      cm.dst = service;
      cm.rdata = self;
      std::vector<unsigned char> buffer(8192);
      ocs::comm::FormatResult sizes;
      if (cm.format(buffer.data(), buffer.size(), sizes) != CL_RETVAL_OK ||
          !ocs_test_raw_send(fd, std::string(reinterpret_cast<const char *>(buffer.data()),
                                             sizes.gmsh_size + sizes.message_size), slowly)) {
         return CL_CRM_CS_UNDEFINED;
      }

      std::string answer;
      const double deadline = ocs_test_monotonic() + WAIT_SECONDS;
      while (answer.find("</crm>") == std::string::npos && ocs_test_monotonic() < deadline) {
         ocs_test_trigger();
         char chunk[1024];
         const ssize_t got = recv(fd, chunk, sizeof(chunk), MSG_DONTWAIT);
         if (got > 0) {
            answer.append(chunk, static_cast<std::size_t>(got));
         } else if (got == 0) {
            break;
         } else {
            usleep(1000);
         }
      }
      const std::size_t start = answer.find("<crm");
      const std::size_t end = answer.find("</crm>");
      if (start == std::string::npos || end == std::string::npos || end < start) {
         printf("   no CRM arrived, got %zu bytes\n", answer.size());
         return CL_CRM_CS_UNDEFINED;
      }
      std::vector<unsigned char> crm(answer.begin() + static_cast<std::ptrdiff_t>(start),
                                     answer.begin() + static_cast<std::ptrdiff_t>(end + 6));
      const unsigned long length = crm.size();
      crm.push_back(0); // the parser may read one byte beyond the length
      ocs::comm::ConnectResponse response;
      if (response.parse(crm.data(), length) != CL_RETVAL_OK) {
         return CL_CRM_CS_UNDEFINED;
      }
      return response.cs_condition;
   }

   /**
    * @brief A message as it goes over the wire: GMSH, MIH and payload
    * @param size the payload length
    * @param seed what makes the payload differ
    * @return the bytes, empty if the headers could not be written
    */
   std::string
   ocs_test_raw_message(const std::size_t size, const unsigned seed) {
      ocs::comm::MessageInfoHeader mih;
      mih.mid = 1;
      mih.dl = size;
      mih.df = CL_MIH_DF_BIN;
      mih.mat = CL_MIH_MAT_NAK;
      mih.tag = TEST_TAG;
      mih.rid = 0;
      std::vector<unsigned char> buffer(4096);
      ocs::comm::FormatResult sizes;
      if (mih.format_with_gmsh(buffer.data(), buffer.size(), sizes) != CL_RETVAL_OK) {
         return {};
      }
      std::string wire(reinterpret_cast<const char *>(buffer.data()), sizes.gmsh_size);
      if (mih.format(buffer.data(), buffer.size()) <= 0) {
         return {};
      }
      wire += reinterpret_cast<const char *>(buffer.data());
      const ocs::ByteBuffer payload = ocs_test_payload(size, seed);
      wire.append(payload.data(), payload.size());
      return wire;
   }

   /**
    * @brief Close the plain socket and wait until the server has dropped its connection
    * @param fd the socket, -1 for none
    * @return nothing
    */
   void
   ocs_test_raw_close(const int fd) {
      if (fd >= 0) {
         close(fd);
      }
      ocs_test_wait_until([]() { return ocs_test_connections(server) == 0; });
   }
} // namespace

#if defined(__linux__)
/**
 * @brief Make a write of the client fail in a way and wait until the connection is closed with an error code
 *
 * A round trip opens the connection first; its socket is the one write() changes. Both sides must be gone before
 * the function returns, else the next connect of the client would meet the server's old connection.
 *
 * @param mode what write() does to the socket
 * @param error the errno of WriteMode::fail
 * @param expected the code the error function must get
 * @param past_timeout move the clock past the write timeout once the message is stuck
 * @return true if the error function got @p expected and both connections are closed
 */
static bool
ocs_test_write_failure(const WriteMode mode, const int error, const int expected, const bool past_timeout) {
   if (!ocs_test_round_trip(100, 70)) {
      return false;
   }
   const int fd = ocs_test_connection_fd(client);
   if (fd < 0) {
      printf("   the client has no connection\n");
      return false;
   }
   const int before = ocs_test_errors(expected);
   ocs_test_arm_write(fd, mode, error, 1);
   const bool sent = ocs_test_send(1000, 71) == CL_RETVAL_OK;
   if (sent && past_timeout) {
      // the message starts and meets the blocked socket, then the write timeout passes
      ocs_test_wait_until([]() { return writes_altered.load() > 0; });
      clock_offset += client->write_timeout + 1;
   }
   const bool closed = sent && ocs_test_wait_until([before, expected]() {
      return ocs_test_errors(expected) > before && ocs_test_connections(client) == 0 &&
             ocs_test_connections(server) == 0;
   });
   const int altered = writes_altered;
   ocs_test_disarm_write();
   clock_offset = 0;
   if (!closed || altered == 0) {
      printf("   %s: %d before, %d after, %d writes changed, connections client %lu server %lu\n",
             cl_get_error_text(expected), before, ocs_test_errors(expected), altered, ocs_test_connections(client),
             ocs_test_connections(server));
   }
   return closed && altered > 0;
}
#endif

/**
 * @brief TCPT-01: what the write side makes of short writes, EAGAIN, EPIPE, another error and a write timeout
 * @return nothing; CHECK records the results
 */
static void
test_write_side() {
#if !defined(__linux__)
   ocs::module_test::unsupported("Linux only: the test binary replaces write() and gettimeofday() there");
#else
   const bool up = ocs_test_server_up(CL_TCP_DEFAULT) && ocs_test_client_up();
   CHECK(1, "a round trip opens the connection the write checks use",
         up && ocs_test_round_trip(300, 1) && ocs_test_connection_fd(client) >= 0);

   bool short_ok = false;
   int short_altered = 0;
   if (up) {
      ocs_test_arm_write(ocs_test_connection_fd(client), WriteMode::short_write, 0, 13);
      short_ok = ocs_test_round_trip(2000, 2);
      short_altered = writes_altered;
      ocs_test_disarm_write();
   }
   CHECK(2, "short writes of 13 bytes delay a message of 2000 bytes, which arrives intact",
         short_ok && short_altered > 0);

   bool eagain_ok = false;
   int eagain_altered = 0;
   if (up) {
      ocs_test_arm_write(ocs_test_connection_fd(client), WriteMode::eagain_alternate, 0, 1);
      eagain_ok = ocs_test_round_trip(2000, 3);
      eagain_altered = writes_altered;
      ocs_test_disarm_write();
   }
   CHECK(3, "EAGAIN on every other write delays a message, which arrives intact", eagain_ok && eagain_altered > 0);

   CHECK(4, "EPIPE closes the connection and reports CL_RETVAL_PIPE_ERROR",
         up && ocs_test_write_failure(WriteMode::fail, EPIPE, CL_RETVAL_PIPE_ERROR, false));
   CHECK(5, "another write error (ECONNRESET) closes the connection and reports CL_RETVAL_SEND_ERROR",
         up && ocs_test_write_failure(WriteMode::fail, ECONNRESET, CL_RETVAL_SEND_ERROR, false));

   bool timed_out = false;
   if (up) {
      client->write_timeout = SEND_TIMEOUT;
      timed_out = ocs_test_write_failure(WriteMode::eagain_always, 0, CL_RETVAL_SEND_TIMEOUT, true);
      client->write_timeout = CL_DEFINE_WRITE_TIMEOUT;
   }
   CHECK(6, "a write without progress past the write timeout closes the connection and reports "
            "CL_RETVAL_SEND_TIMEOUT", timed_out);
   CHECK(7, "after the failures a new connection carries a round trip", up && ocs_test_round_trip(500, 7));
   ocs_test_down();
#endif
}

/// the fewest reads of a single byte that show a connect message was read as it arrived
constexpr int MIN_ONE_BYTE_READS = 50;
/// the fewest reads of a single byte that show the GMSH of a message was read in parts; once connected the server
/// reads only when the application asks, so the message itself arrives in few reads
constexpr int MIN_PARTIAL_GMSH_READS = 2;

/**
 * @brief TCPT-02: a connect message and a message that arrive one byte at a time, and the close of the peer
 * @return nothing; CHECK records the results
 */
static void
test_partial_read() {
   const bool up = ocs_test_server_up(CL_TCP_DEFAULT);
   int error = 0;
   const int fd = up ? ocs_test_raw_connect(error) : -1;
#if defined(__linux__)
   // the server must really have read the bytes one at a time, not all at once at the end
   one_byte_reads = 0;
   count_reads = true;
#endif
   const cl_xml_connection_status_t status = fd >= 0 ? ocs_test_raw_handshake(fd, true) : CL_CRM_CS_UNDEFINED;
#if defined(__linux__)
   const int cm_reads = one_byte_reads.exchange(0);
   printf("   %d reads of a single byte for the connect message\n", cm_reads);
#else
   const int cm_reads = MIN_ONE_BYTE_READS;
#endif
   CHECK(10, "a connect message sent one byte at a time is admitted and read one byte at a time",
         status == CL_CRM_CS_CONNECTED && cm_reads >= MIN_ONE_BYTE_READS);

   bool arrived = false;
   if (status == CL_CRM_CS_CONNECTED) {
      const std::string wire = ocs_test_raw_message(300, 11);
      if (!wire.empty() && ocs_test_raw_send(fd, wire, true)) {
         cl_com_message_t *message = ocs_test_receive();
         arrived = ocs_test_payload_is(message, 300, 11);
         if (message != nullptr) {
            cl_com_free_message(&message);
         }
      }
   }
#if defined(__linux__)
   count_reads = false;
   const int message_reads = one_byte_reads.exchange(0);
   printf("   %d reads of a single byte for the message\n", message_reads);
#else
   const int message_reads = MIN_PARTIAL_GMSH_READS;
#endif
   CHECK(11, "a message sent one byte at a time arrives intact with its tag, its GMSH read in parts",
         arrived && message_reads >= MIN_PARTIAL_GMSH_READS);

   const int before = ocs_test_errors(CL_RETVAL_READ_ERROR);
   bool closed = false;
   if (fd >= 0) {
      close(fd);
      closed = ocs_test_wait_until([before]() {
         return ocs_test_errors(CL_RETVAL_READ_ERROR) > before && ocs_test_connections(server) == 0;
      });
   }
   CHECK(12, "the orderly close of the peer closes the connection and reports CL_RETVAL_READ_ERROR", closed);
   ocs_test_down();
}

/**
 * @brief Connect the plain socket, send a broken GMSH and wait until the server closes the connection
 * @param header the GMSH
 * @param expected the code the error function must get
 * @return true if the connect was admitted, the error function got @p expected and the connection is closed
 */
static bool
ocs_test_broken_header(const std::string &header, const int expected) {
   int error = 0;
   const int fd = ocs_test_raw_connect(error);
   const bool admitted = fd >= 0 && ocs_test_raw_handshake(fd, false) == CL_CRM_CS_CONNECTED;
   const int before = ocs_test_errors(expected);
   const bool closed = admitted && ocs_test_raw_send(fd, header, false) &&
                       ocs_test_wait_until([before, expected]() {
                          return ocs_test_errors(expected) > before && ocs_test_connections(server) == 0;
                       });
   if (!closed) {
      printf("   \"%s\": admitted %s, %s %d before, %d after, %lu server connections\n", header.c_str(),
             admitted ? "yes" : "no", cl_get_error_text(expected), before, ocs_test_errors(expected),
             ocs_test_connections(server));
   }
   ocs_test_raw_close(fd);
   return closed;
}

/**
 * @brief TCPT-03: a broken GMSH from a connected peer closes its connection with an error code
 * @return nothing; CHECK records the results
 */
static void
test_broken_gmsh() {
   const bool up = ocs_test_server_up(CL_TCP_DEFAULT);
   CHECK(20, "a GMSH with dl 0 closes the connection and reports CL_RETVAL_GMSH_ERROR",
         up && ocs_test_broken_header("<gmsh><dl>0</dl></gmsh>", CL_RETVAL_GMSH_ERROR));
   CHECK(21, "a GMSH without its end tag closes the connection and reports CL_RETVAL_GMSH_ERROR",
         up && ocs_test_broken_header("<gmsh><dl>5</dl></gxsh>", CL_RETVAL_GMSH_ERROR));
   const std::string overlong = "<gmsh><dl>" + std::to_string(ocs::comm::MAX_MESSAGE_LENGTH + 1) + "</dl></gmsh>";
   CHECK(22, "a GMSH with dl above the maximum message length closes the connection and reports "
             "CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR",
         up && ocs_test_broken_header(overlong, CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR));
   ocs_test_down();
}

/**
 * @brief TCPT-04: a connect that stays in progress until the connect timeout
 * @return nothing; CHECK records the results
 */
static void
test_connect_timeout() {
#if !defined(__linux__)
   ocs::module_test::unsupported("Linux only: the test binary replaces connect(), getsockopt() and gettimeofday() "
                                 "there");
#else
   // the port is never connected to: connect() reports EINPROGRESS without connecting
   int error = CL_RETVAL_OK;
   client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, UNCONNECTED_PORT, CL_TCP_DEFAULT,
                                 "client", 1, 0, 10000);
   cl_com_connection_t *connection = nullptr;
   const bool prepared = client != nullptr && cl_com_setup_connection(client, &connection) == CL_RETVAL_OK;
   CHECK(30, "a client handle and a connection are prepared", prepared);

   int first = CL_RETVAL_UNKNOWN;
   int second = CL_RETVAL_UNKNOWN;
   int third = CL_RETVAL_UNKNOWN;
   int socket_after = -1;
   const int before = ocs_test_errors(CL_RETVAL_CONNECT_TIMEOUT);
   if (prepared) {
      connect_in_progress = UNCONNECTED_PORT;
      so_error_in_progress = true;
      first = ocs_test_open_step(connection, CONNECT_TIMEOUT);
      second = ocs_test_open_step(connection, CONNECT_TIMEOUT);
      clock_offset += CONNECT_TIMEOUT + 1;
      third = ocs_test_open_step(connection, CONNECT_TIMEOUT);
      socket_after = ocs_test_socket_of(connection);
      so_error_in_progress = false;
      connect_fd = -1;
      // the error reaches the error function with the next call of the application
      cl_commlib_trigger(client, 0);
      clock_offset = 0;
      printf("   open steps returned %s, %s, %s\n", cl_get_error_text(first), cl_get_error_text(second),
             cl_get_error_text(third));
   }
   if (connection != nullptr) {
      cl_com_close_connection(&connection);
   }
   CHECK(31, "the first open step reports the connect in progress as CL_RETVAL_UNCOMPLETE_WRITE",
         first == CL_RETVAL_UNCOMPLETE_WRITE);
   CHECK(32, "an open step before the timeout reports CL_RETVAL_UNCOMPLETE_WRITE again",
         second == CL_RETVAL_UNCOMPLETE_WRITE);
   CHECK(33, "an open step past the timeout returns CL_RETVAL_CONNECT_TIMEOUT and closes the socket",
         third == CL_RETVAL_CONNECT_TIMEOUT && socket_after < 0);
   CHECK(34, "the error function gets CL_RETVAL_CONNECT_TIMEOUT", ocs_test_errors(CL_RETVAL_CONNECT_TIMEOUT) > before);

   // current behaviour: SO_ERROR is 0 also while a connect is still in progress, and 0 counts as connected; in the
   // poll loop the step runs only once poll() reports the socket, so the timeout branch above is not reached there
   cl_com_connection_t *pending = nullptr;
   int pending_first = CL_RETVAL_UNKNOWN;
   int pending_second = CL_RETVAL_UNKNOWN;
   if (client != nullptr && cl_com_setup_connection(client, &pending) == CL_RETVAL_OK) {
      connect_in_progress = UNCONNECTED_PORT;
      pending_first = ocs_test_open_step(pending, CONNECT_TIMEOUT);
      pending_second = ocs_test_open_step(pending, CONNECT_TIMEOUT);
      connect_fd = -1;
   }
   if (pending != nullptr) {
      cl_com_close_connection(&pending);
   }
   CHECK(35, "current behaviour: a connect in progress whose SO_ERROR reads 0 counts as connected",
         pending_first == CL_RETVAL_UNCOMPLETE_WRITE && pending_second == CL_RETVAL_OK);
   connect_in_progress = 0;
   ocs_test_down();
#endif
}

/**
 * @brief TCPT-05: CL_COMMLIB_DELAYED_LISTEN keeps the service from accepting until it is released
 * @return nothing; CHECK records the results
 */
static void
test_delayed_listen() {
   cl_commlib_set_global_param(CL_COMMLIB_DELAYED_LISTEN, true);
   const bool up = ocs_test_server_up(CL_TCP_DEFAULT);
   int port = 0;
   if (up) {
      cl_com_get_service_port(server, &port);
   }
   CHECK(40, "with a delayed listen the service handle has its port already", up && port > 0);

   int error = 0;
   const int fd = up ? ocs_test_raw_connect(error) : -1;
   if (fd >= 0) {
      close(fd);
   }
   CHECK(41, "a connect to the port is refused while the listen is delayed", up && fd < 0 && error == ECONNREFUSED);

   const unsigned long accepted_before = up ? server->statistic->new_connections : 0;
   for (int i = 0; up && i < 10; ++i) {
      cl_commlib_trigger(server, 0);
   }
   CHECK(42, "triggering the service accepts nothing while the listen is delayed",
         up && server->statistic->new_connections == accepted_before && ocs_test_connections(server) == 0);

   cl_commlib_set_global_param(CL_COMMLIB_DELAYED_LISTEN, false);
   bool released = false;
   if (up) {
      // the next poll of the service makes it listen; the client connects only after that
      cl_commlib_trigger(server, 0);
      released = ocs_test_client_up() && ocs_test_round_trip(500, 43) &&
                 server->statistic->new_connections > accepted_before;
   }
   CHECK(43, "once the listen is released the service accepts and a round trip works", released);
   ocs_test_down();
}

/**
 * @brief TCPT-06: a service with CL_TCP_RESERVED_PORT denies a client from a port above 1023
 * @return nothing; CHECK records the results
 */
static void
test_reserved_port() {
   const bool up = ocs_test_server_up(CL_TCP_RESERVED_PORT);
   int error = 0;
   const int fd = up ? ocs_test_raw_connect(error) : -1;
   const int before = ocs_test_errors(CL_RETVAL_NO_RESERVED_PORT_CONNECTION);
   const cl_xml_connection_status_t status = fd >= 0 ? ocs_test_raw_handshake(fd, false) : CL_CRM_CS_UNDEFINED;
   const bool reported = fd >= 0 && ocs_test_wait_until([before]() {
      return ocs_test_errors(CL_RETVAL_NO_RESERVED_PORT_CONNECTION) > before;
   });
   CHECK(50, "a client from a port above 1023 gets a CRM that denies it", status == CL_CRM_CS_DENIED);
   CHECK(51, "the error function gets CL_RETVAL_NO_RESERVED_PORT_CONNECTION", reported);
   if (up) {
      ocs_test_raw_close(fd);
   }
   ocs_test_down();
}

/**
 * @brief TCPT-07: the poll of a service in CL_R_SELECT and CL_W_SELECT mode
 * @return nothing; CHECK records the results
 */
static void
test_poll_modes() {
   const bool up = ocs_test_server_up(CL_TCP_DEFAULT);
   cl_com_poll_t poll_handle{};

   int idle = CL_RETVAL_UNKNOWN;
   for (int i = 0; up && i < 5 && idle != CL_RETVAL_SELECT_TIMEOUT; ++i) {
      idle = cl_com_open_connection_request_handler(&poll_handle, server, 0, 10000, CL_R_SELECT);
   }
   CHECK(60, "CL_R_SELECT on an idle service settles to CL_RETVAL_SELECT_TIMEOUT", idle == CL_RETVAL_SELECT_TIMEOUT);

   const int write_only = up ? cl_com_open_connection_request_handler(&poll_handle, server, 0, 10000, CL_W_SELECT)
                             : CL_RETVAL_UNKNOWN;
   CHECK(61, "CL_W_SELECT without connections returns CL_RETVAL_NO_SELECT_DESCRIPTORS",
         write_only == CL_RETVAL_NO_SELECT_DESCRIPTORS);

   int error = 0;
   const unsigned long accepted_before = up ? server->statistic->new_connections : 0;
   const int fd = up ? ocs_test_raw_connect(error) : -1;
   int ready = CL_RETVAL_UNKNOWN;
   for (int i = 0; fd >= 0 && i < 50 && ready != CL_RETVAL_OK; ++i) {
      ready = cl_com_open_connection_request_handler(&poll_handle, server, 0, 100000, CL_R_SELECT);
   }
   CHECK(62, "a pending connect makes CL_R_SELECT return CL_RETVAL_OK with the service marked ready",
         ready == CL_RETVAL_OK && server->service_handler->data_read_flag == CL_COM_DATA_READY);
   cl_com_free_poll_array(&poll_handle);

   if (fd >= 0) {
      close(fd);
      // the server accepts the closed connection and drops it
      ocs_test_wait_until([accepted_before]() {
         return server->statistic->new_connections > accepted_before && ocs_test_connections(server) == 0;
      });
   }
   ocs_test_down();
}

#if defined(__linux__)
/**
 * @brief How many descriptors the process has open
 * @return the number of entries in /proc/self/fd, -1 if it cannot be read
 */
static int
ocs_test_open_fds() {
   std::error_code error;
   int count = 0;
   for (std::filesystem::directory_iterator it("/proc/self/fd", error), end; !error && it != end; it.increment(error)) {
      ++count;
   }
   return error ? -1 : count;
}
#endif

/**
 * @brief TCPT-08: a socket whose setup fails is closed, on the client and on the service side (CS-3750)
 * @return nothing; CHECK records the results
 */
static void
test_setup_failure_closes_socket() {
#if !defined(__linux__)
   ocs::module_test::unsupported("Linux only: the test binary replaces setsockopt() and counts /proc/self/fd there");
#else
   int error = CL_RETVAL_OK;
   client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, UNCONNECTED_PORT, CL_TCP_DEFAULT,
                                 "client", 1, 0, 10000);
   cl_com_connection_t *connection = nullptr;
   const bool prepared = client != nullptr && cl_com_setup_connection(client, &connection) == CL_RETVAL_OK;
   int open_ret = CL_RETVAL_UNKNOWN;
   int client_before = -1;
   int client_after = -2;
   if (prepared) {
      client_before = ocs_test_open_fds();
      reuseaddr_failed = 0;
      fail_reuseaddr = true;
      open_ret = ocs_test_open_step(connection, CONNECT_TIMEOUT);
      fail_reuseaddr = false;
      client_after = ocs_test_open_fds();
      printf("   client: open returned %s, %d descriptors before, %d after, %d setsockopt calls failed\n",
             cl_get_error_text(open_ret), client_before, client_after, reuseaddr_failed.load());
   }
   if (connection != nullptr) {
      cl_com_close_connection(&connection);
   }
   CHECK(70, "an open whose SO_REUSEADDR fails returns CL_RETVAL_SETSOCKOPT_ERROR",
         prepared && open_ret == CL_RETVAL_SETSOCKOPT_ERROR && reuseaddr_failed > 0);
   CHECK(71, "an open whose SO_REUSEADDR fails leaves no descriptor open",
         client_before >= 0 && client_after == client_before);
   ocs_test_down();

   const int service_before = ocs_test_open_fds();
   reuseaddr_failed = 0;
   fail_reuseaddr = true;
   server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "server", SERVER_ID,
                                 0, 10000);
   fail_reuseaddr = false;
   const bool refused = server == nullptr;
   const int service_after = ocs_test_open_fds();
   printf("   service: handle %s, %d descriptors before, %d after, %d setsockopt calls failed\n",
          refused ? "refused" : "created", service_before, service_after, reuseaddr_failed.load());
   CHECK(72, "a service handle whose SO_REUSEADDR fails is not created", refused && reuseaddr_failed > 0);
   CHECK(73, "a service handle whose SO_REUSEADDR fails leaves no descriptor open",
         service_before >= 0 && service_after == service_before);
   ocs_test_down();
#endif
}

/**
 * @brief Run the scenarios of the TCP transport with the commlib set up without threads
 * @param argc number of arguments
 * @param argv the arguments, see ocs::module_test::run()
 * @return 0 if every check passed, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   // a writer whose peer went away gets EPIPE instead of being killed, as in the daemons
   signal(SIGPIPE, SIG_IGN);
   if (cl_com_setup_commlib(CL_NO_THREAD) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }
   cl_com_set_error_func(ocs_test_error);

   const int ret = ocs::module_test::run(argc, argv, {
      {"TCPT-01", "write side: short write, EAGAIN, EPIPE, another error, write timeout",
       "a short write and EAGAIN only delay a message; EPIPE, another write error and a write without progress past "
       "the write timeout close the connection with CL_RETVAL_PIPE_ERROR, CL_RETVAL_SEND_ERROR and "
       "CL_RETVAL_SEND_TIMEOUT; the handles work again afterwards (Linux only)",
       {"make a round trip from a client to a server handle", "let write() of the client socket write 13 bytes at "
        "most, then fail every other call with EAGAIN, and make a round trip each time",
        "let write() fail with EPIPE, then with ECONNRESET, then with EAGAIN until the clock passed the write "
        "timeout, each time on a new connection", "make a round trip"},
       "the delayed messages arrive intact; each failure reaches the error function with its code and both sides "
       "close the connection; the last round trip works",
       {}, {1, 2, 3, 4, 5, 6, 7}, test_write_side},
      {"TCPT-02", "connect message and message arriving one byte at a time",
       "the server puts a GMSH, a CM, a MIH and a payload together that arrive in single bytes, and reports the "
       "orderly close of the peer",
       {"connect a plain socket to a server handle", "send a CM one byte at a time and read the CRM",
        "send a message one byte at a time and receive it at the server", "close the socket"},
       "the CRM admits the client, the message arrives intact with its tag, the close is reported as "
       "CL_RETVAL_READ_ERROR and the connection is gone",
       {}, {10, 11, 12}, test_partial_read},
      {"TCPT-03", "broken GMSH",
       "a GMSH with dl 0, without its end tag or with a dl above the maximum message length closes the connection "
       "of a connected peer with an error code",
       {"connect a plain socket and send a CM", "send the broken GMSH", "trigger until the connection is gone"},
       "the error function gets CL_RETVAL_GMSH_ERROR, CL_RETVAL_GMSH_ERROR and CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR "
       "and the server has no connection left",
       {}, {20, 21, 22}, test_broken_gmsh},
      {"TCPT-04", "connect timeout",
       "an open whose connect stays in progress is incomplete until the connect timeout and then fails with "
       "CL_RETVAL_CONNECT_TIMEOUT; current behaviour: SO_ERROR 0 of a connect in progress counts as connected "
       "(Linux only)",
       {"let connect() report EINPROGRESS and SO_ERROR read EINPROGRESS", "make two open steps",
        "move the clock past the timeout and make another open step",
        "repeat the first two steps with SO_ERROR as the kernel reports it"},
       "the steps return UNCOMPLETE_WRITE, UNCOMPLETE_WRITE and CONNECT_TIMEOUT, the socket is closed and the error "
       "function gets the timeout; with SO_ERROR 0 the second step returns OK",
       {}, {30, 31, 32, 33, 34, 35}, test_connect_timeout},
      {"TCPT-05", "delayed listen",
       "with CL_COMMLIB_DELAYED_LISTEN a service handle binds its port but neither listens nor accepts until the "
       "switch is released",
       {"set CL_COMMLIB_DELAYED_LISTEN and create a server handle", "connect a plain socket to its port",
        "trigger the server", "release the switch, trigger the server and make a round trip from a client"},
       "the port is known, the connect is refused, nothing is accepted; after the release the round trip works",
       {}, {40, 41, 42, 43}, test_delayed_listen},
      {"TCPT-06", "reserved port service",
       "a service handle with CL_TCP_RESERVED_PORT denies a client whose port is above 1023",
       {"create a server handle with CL_TCP_RESERVED_PORT", "connect a plain socket and send a CM"},
       "the CRM denies the client and the error function gets CL_RETVAL_NO_RESERVED_PORT_CONNECTION",
       {}, {50, 51}, test_reserved_port},
      {"TCPT-07", "poll modes",
       "the poll of a service handle in CL_R_SELECT and CL_W_SELECT mode",
       {"poll an idle service for reading until it times out", "poll it for writing",
        "connect a plain socket and poll for reading"},
       "SELECT_TIMEOUT for the idle service, NO_SELECT_DESCRIPTORS for writing without connections, OK with the "
       "service marked ready once a connect is pending",
       {}, {60, 61, 62}, test_poll_modes},
      {"TCPT-08", "failed socket setup (CS-3750)",
       "a client socket or a service socket whose SO_REUSEADDR cannot be set is closed again (Linux only)",
       {"let setsockopt(SO_REUSEADDR) fail", "make an open step of a client connection",
        "create a service handle"},
       "the open returns CL_RETVAL_SETSOCKOPT_ERROR, the service handle is not created, and the process has as "
       "many descriptors open as before",
       {}, {70, 71, 72, 73}, test_setup_failure_closes_socket},
   });

   ocs_test_down();
   cl_commlib_set_global_param(CL_COMMLIB_DELAYED_LISTEN, false);
   cl_com_cleanup_commlib();
   return ret;
}
