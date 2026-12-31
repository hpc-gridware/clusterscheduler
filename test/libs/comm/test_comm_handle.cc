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
 * @brief Module test that pins the handle API of the commlib before cl_commlib.cc is refactored (CS-3788)
 *
 * Every expectation documents what the current code does, also where it is odd; such checks say "current
 * behaviour" in their text. The scenarios:
 *   - HAPI-01 cl_com_get_handle(): lookup by name and id, id 0, duplicates, not found after shutdown (both modes);
 *   - HAPI-02 the connection limit of a service: CL_ON_MAX_COUNT_DISABLE_ACCEPT and
 *     CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_CLIENTS;
 *   - HAPI-03 cl_com_get_actual_statistic_data() and the status function of the application;
 *   - HAPI-04 cl_commlib_get_last_message_time() and cl_commlib_get_connect_time();
 *   - HAPI-05 parameters, descriptors, the send queue count, the auto close mode and invalid arguments;
 *   - HAPI-06 cl_commlib_shutdown_handle(): return for messages, the deadline of the first call, IJS style zero
 *     timeouts (CS-3194), and the handle list lock held during the wait (known defect);
 *   - HAPI-07 cl_com_application_debug() and the delivery of its line to a debug client;
 *   - HAPI-08 cl_com_cleanup_commlib() with live handles and the return codes of cl_commlib_trigger();
 *   - HAPI-09 the message timeout: unread messages are discarded by the queue cleanup, at most once a minute
 *     (both modes);
 *   - HAPI-10 cl_com_ignore_timeouts() in the trigger without threads: CL_OPENING and CL_CONNECTING are given up
 *     at once, CL_ACCEPTING waits for its timeout;
 *   - HAPI-11 cl_commlib_trigger(handle, 1) with threads: the upper bound of the wait, the wake-up by a message;
 *   - HAPI-12 the timeouts of the synchronous receive and of the blocking cl_commlib_check_for_ack() (both modes).
 *
 * The servers listen on free ports, so the test runs next to a cluster. The test binary defines gettimeofday(), so
 * that HAPI-09 can move the clock of the commlib forward, and, on Linux, accept(), so that HAPI-07 can let a debug
 * client appear to come from a reserved port. Without commlib threads a closing connection waits for its peer,
 * which lives in the same thread; the close timeouts are cut to a second before every shutdown, and the "close
 * connection timeout" errors this logs are expected.
 */

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#if defined(__linux__)
#include <dlfcn.h>
#endif

#include "comm/cl_commlib.h"
#include "comm/ocs_CommLimits.h"
#include "comm/ocs_CommTypes.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_EndpointList.h"
#include "comm/ocs_Message.h"
#include "uti/ocs_ByteBuffer.h"

#include "ocs_module_test.h"

namespace {
   /// seconds the test binary's gettimeofday() adds to the real time, moved by HAPI-09 only
   std::atomic<long> clock_offset{0};

   /** @brief Names the type of the second parameter of a gettimeofday(), which differs between C libraries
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

#if defined(__linux__)
   std::atomic<int> accept_fd{-1};         ///< accept() on this socket reports the fake port, -1 for none
   std::atomic<int> accept_fake_port{0};   ///< the client port accept() reports for accept_fd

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
#endif
} // namespace

/**
 * @brief The clock of the commlib linked into this binary: the real time plus #clock_offset
 *
 * The static commlib calls this definition instead of the one of the C library. It repeats the exception
 * specification of the declaration in <sys/time.h>, which glibc declares noexcept.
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

#if defined(__linux__)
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
#endif

namespace {
   constexpr unsigned long SERVER_ID = 1;           ///< component id of the server handles
   constexpr unsigned long CLIENT_ID = 2;           ///< component id of most client handles
   constexpr unsigned long TEST_TAG = 4713;         ///< tag of the test messages
   constexpr int SELECT_USEC = 10000;               ///< select timeout of the handles: 10 ms
   constexpr double RECEIVE_SECONDS = 10.0;         ///< how long a message or a state change may take
   constexpr unsigned long STATUS_VALUE = 4711;     ///< what the status function of HAPI-03 reports
   constexpr const char *STATUS_INFO = "hapi status";   ///< the info it reports

   /// the handles a scenario created and did not shut down yet; triggered without threads, shut down at its end
   std::vector<cl_com_handle_t *> live_handles;

   /**
    * @brief Seconds since a point of the steady clock
    * @param start the point
    * @return the seconds, with fractions
    */
   double
   ocs_test_since(const std::chrono::steady_clock::time_point start) {
      return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
   }

   /**
    * @brief The seconds of the commlib clock, the test binary's gettimeofday()
    * @return the seconds since the epoch, #clock_offset included
    */
   long
   ocs_test_now_sec() {
      struct timeval now{};
      gettimeofday(&now, nullptr);
      return static_cast<long>(now.tv_sec);
   }

   /**
    * @brief Move every live handle once without waiting, when the commlib runs without threads
    * @return nothing
    */
   void
   ocs_test_trigger_all() {
      if (cl_commlib_get_thread_state() != CL_NO_THREAD) {
         return;
      }
      for (cl_com_handle_t *handle : live_handles) {
         cl_commlib_trigger(handle, 0);
      }
   }

   /**
    * @brief Wait until a condition holds; without threads the live handles are triggered meanwhile
    * @param done the condition
    * @param seconds how long to wait at most
    * @return whether the condition holds at the end
    */
   bool
   ocs_test_wait(const std::function<bool()> &done, const double seconds) {
      const auto start = std::chrono::steady_clock::now();
      while (ocs_test_since(start) < seconds) {
         if (done()) {
            return true;
         }
         if (cl_commlib_get_thread_state() == CL_NO_THREAD) {
            ocs_test_trigger_all();
         } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
         }
      }
      return done();
   }

   /**
    * @brief Let the commlib work for a while: trigger the live handles without threads, sleep with threads
    * @param seconds how long
    * @return nothing
    */
   void
   ocs_test_hold(const double seconds) {
      ocs_test_wait([]() { return false; }, seconds);
   }

   /**
    * @brief Create a server handle on a free port and list it as live
    * @param name the component name
    * @param id the component id
    * @param select_sec the seconds of the select timeout, added to #SELECT_USEC
    * @return the handle, nullptr if it cannot be created
    */
   cl_com_handle_t *
   ocs_test_server(const char *name, const unsigned long id, const int select_sec = 0) {
      int error = CL_RETVAL_OK;
      cl_com_handle_t *handle = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT,
                                                     name, id, select_sec, select_sec > 0 ? 0 : SELECT_USEC);
      int port = 0;
      if (handle == nullptr || cl_com_get_service_port(handle, &port) != CL_RETVAL_OK || port <= 0) {
         printf("   no server handle %s: %s\n", name, ocs::comm::error_text(error));
         if (handle != nullptr) {
            cl_commlib_shutdown_handle(handle, false);
         }
         return nullptr;
      }
      live_handles.push_back(handle);
      return handle;
   }

   /**
    * @brief Create a client handle and list it as live
    * @param name the component name
    * @param id the component id
    * @param port the port it connects to, 0 for none
    * @param data_flow CL_CM_CT_MESSAGE, or CL_CM_CT_STREAM for a debug client
    * @return the handle, nullptr if it cannot be created
    */
   cl_com_handle_t *
   ocs_test_client(const char *name, const unsigned long id, const int port,
                   const cl_xml_connection_type_t data_flow = CL_CM_CT_MESSAGE) {
      int error = CL_RETVAL_OK;
      cl_com_handle_t *handle = cl_com_create_handle(&error, CL_CT_TCP, data_flow, false, port, CL_TCP_DEFAULT, name,
                                                     id, 0, SELECT_USEC);
      if (handle == nullptr) {
         printf("   no client handle %s: %s\n", name, ocs::comm::error_text(error));
         return nullptr;
      }
      live_handles.push_back(handle);
      return handle;
   }

   /**
    * @brief The service port of a server handle
    * @param server the handle
    * @return the port, 0 if it has none
    */
   int
   ocs_test_port(cl_com_handle_t *server) {
      int port = 0;
      if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK) {
         return 0;
      }
      return port;
   }

   /**
    * @brief Take a handle out of the live list, after it was shut down by the scenario itself
    * @param handle the handle
    * @return nothing
    */
   void
   ocs_test_forget(cl_com_handle_t *handle) {
      live_handles.erase(std::remove(live_handles.begin(), live_handles.end(), handle), live_handles.end());
   }

   /**
    * @brief Cut the acknowledge and close timeouts of a handle to a second and shut it down for good
    * @param handle the handle
    * @return the result of cl_commlib_shutdown_handle()
    */
   int
   ocs_test_shutdown(cl_com_handle_t *handle) {
      if (handle == nullptr) {
         return CL_RETVAL_PARAMS;
      }
      ocs_test_forget(handle);
      handle->acknowledge_timeout = 1;
      handle->close_connection_timeout = 1;
      return cl_commlib_shutdown_handle(handle, false);
   }

   /**
    * @brief Shut down every handle the scenario left live, the newest first
    * @return nothing
    */
   void
   ocs_test_shutdown_all() {
      for (cl_com_handle_t *handle : live_handles) {
         handle->acknowledge_timeout = 1;
         handle->close_connection_timeout = 1;
      }
      while (!live_handles.empty()) {
         cl_com_handle_t *handle = live_handles.back();
         live_handles.pop_back();
         cl_commlib_shutdown_handle(handle, false);
      }
   }

   /**
    * @brief Send a short message from one handle to another
    * @param from the sending handle
    * @param to the receiving handle
    * @param tag the tag of the message
    * @return the result of cl_commlib_send_message()
    */
   int
   ocs_test_send(cl_com_handle_t *from, cl_com_handle_t *to, const unsigned long tag = TEST_TAG) {
      const std::string text = "hapi";
      return cl_commlib_send_message(from, to->local->comp_host.c_str(), to->local->comp_name.c_str(),
                                     to->local->comp_id, CL_MIH_MAT_NAK,
                                     ocs::ByteBuffer::copy_of(text.data(), text.size()), nullptr, 0, tag, false);
   }

   /**
    * @brief Receive one message, waiting for it
    * @param handle the receiving handle
    * @param[out] tag receives the tag of the message, may be nullptr
    * @return true if a message arrived
    */
   bool
   ocs_test_receive(cl_com_handle_t *handle, unsigned long *tag = nullptr) {
      bool received = false;
      ocs_test_wait([handle, tag, &received]() {
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         if (message != nullptr) {
            if (tag != nullptr) {
               *tag = message->message_tag;
            }
            cl_com_free_message(&message);
            received = true;
         }
         return received;
      }, RECEIVE_SECONDS);
      return received;
   }

   /**
    * @brief Send a message and receive it at the other side
    * @param from the sending handle
    * @param to the receiving handle
    * @return true if the message arrived with its tag
    */
   bool
   ocs_test_round_trip(cl_com_handle_t *from, cl_com_handle_t *to) {
      unsigned long tag = 0;
      return from != nullptr && to != nullptr && ocs_test_send(from, to) == CL_RETVAL_OK &&
             ocs_test_receive(to, &tag) && tag == TEST_TAG;
   }

   /**
    * @brief The number of messages a handle has ready for the application
    * @param handle the handle
    * @return messages_ready_for_read, read under its mutex
    */
   unsigned long
   ocs_test_ready(cl_com_handle_t *handle) {
      pthread_mutex_lock(&handle->messages_ready_mutex);
      const unsigned long ready = handle->messages_ready_for_read;
      pthread_mutex_unlock(&handle->messages_ready_mutex);
      return ready;
   }

   /**
    * @brief The number of connections of a handle
    * @param handle the handle
    * @return the size of its connection list
    */
   std::size_t
   ocs_test_connections(cl_com_handle_t *handle) {
      const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
      return handle->connection_list->size(lock);
   }

   /**
    * @brief The component names of the peers of a handle, sorted
    * @param handle the handle
    * @return the names
    */
   std::vector<std::string>
   ocs_test_peer_names(cl_com_handle_t *handle) {
      std::vector<std::string> names;
      {
         const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
         for (const ocs::comm::Connection *connection : handle->connection_list->connections(lock)) {
            names.push_back(connection->remote != nullptr ? connection->remote->comp_name : std::string());
         }
      }
      std::sort(names.begin(), names.end());
      return names;
   }

   /**
    * @brief Connect a client to a server and leave a message of the server unread at the client
    *
    * A client that holds an unread message does not answer a connection close message (CCM): for the server it is
    * a silent peer.
    *
    * @param server the server handle
    * @param client the client handle, connecting to the server's port
    * @param server_unread true to leave the client's first message unread at the server too
    * @return true if both messages arrived
    */
   bool
   ocs_test_silent_peer(cl_com_handle_t *server, cl_com_handle_t *client, const bool server_unread) {
      if (server == nullptr || client == nullptr) {
         return false;
      }
      bool connected = false;
      if (server_unread) {
         connected = ocs_test_send(client, server) == CL_RETVAL_OK &&
                     ocs_test_wait([server]() { return ocs_test_ready(server) == 1; }, RECEIVE_SECONDS);
      } else {
         connected = ocs_test_round_trip(client, server);
      }
      return connected && ocs_test_send(server, client) == CL_RETVAL_OK &&
             ocs_test_wait([client]() { return ocs_test_ready(client) == 1; }, RECEIVE_SECONDS);
   }

   /**
    * @brief HAPI-01: cl_com_get_handle()
    * @return nothing
    */
   void
   test_get_handle() {
      cl_com_handle_t *first = ocs_test_client("hapi_pair", 3, 0);
      cl_com_handle_t *second = ocs_test_client("hapi_pair", 4, 0);
      if (first == nullptr || second == nullptr) {
         ocs::module_test::error("setup", "no client handles");
         return;
      }
      CHECK(1, "id 0 finds the first handle of a name in creation order, name and id find each handle",
            cl_com_get_handle("hapi_pair", 0) == first && cl_com_get_handle("hapi_pair", 3) == first &&
            cl_com_get_handle("hapi_pair", 4) == second);
      CHECK(2, "an unknown name, a known name with an unknown id and a nullptr name find nothing",
            cl_com_get_handle("hapi_nobody", 0) == nullptr && cl_com_get_handle("hapi_pair", 5) == nullptr &&
            cl_com_get_handle(nullptr, 3) == nullptr);

      int error = CL_RETVAL_OK;
      cl_com_handle_t *duplicate = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, 0,
                                                        CL_TCP_DEFAULT, "hapi_pair", 3, 0, SELECT_USEC);
      CHECK(3, "a second create with the same name and id returns nullptr with CL_RETVAL_LOCAL_ENDPOINT_NOT_UNIQUE "
               "and leaves the first handle listed",
            duplicate == nullptr && error == CL_RETVAL_LOCAL_ENDPOINT_NOT_UNIQUE &&
            cl_com_get_handle("hapi_pair", 3) == first);
      if (duplicate != nullptr) {
         cl_commlib_shutdown_handle(duplicate, false);
      }
      error = CL_RETVAL_OK;
      cl_com_handle_t *zero = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT,
                                                   "hapi_zero", 0, 0, SELECT_USEC);
      CHECK(4, "a service handle with component id 0 is refused with CL_RETVAL_PARAMS",
            zero == nullptr && error == CL_RETVAL_PARAMS);
      if (zero != nullptr) {
         cl_commlib_shutdown_handle(zero, false);
      }

      const int first_down = ocs_test_shutdown(first);
      CHECK(5, "after the shutdown of the first handle it is not found, and id 0 finds the second",
            first_down == CL_RETVAL_OK && cl_com_get_handle("hapi_pair", 3) == nullptr &&
            cl_com_get_handle("hapi_pair", 0) == second);
      cl_com_handle_t *again = ocs_test_client("hapi_pair", 3, 0);
      CHECK(6, "name and id are free again; the new handle is appended, so id 0 still finds the older second handle",
            again != nullptr && cl_com_get_handle("hapi_pair", 3) == again &&
            cl_com_get_handle("hapi_pair", 0) == second);
      const int second_down = ocs_test_shutdown(second);
      const int again_down = ocs_test_shutdown(again);
      CHECK(7, "after the shutdown of all handles of the name it is not found any more",
            second_down == CL_RETVAL_OK && again_down == CL_RETVAL_OK && cl_com_get_handle("hapi_pair", 0) == nullptr);
   }

   /**
    * @brief HAPI-02: the connection limit of a service, without commlib threads
    * @return nothing
    */
   void
   test_max_connections() {
      cl_com_handle_t *server = ocs_test_server("hapi_srv", SERVER_ID);
      const int port = ocs_test_port(server);
      cl_com_handle_t *a = ocs_test_client("hapi_a", 11, port);
      cl_com_handle_t *b = ocs_test_client("hapi_b", 12, port);
      cl_com_handle_t *c = ocs_test_client("hapi_c", 13, port);
      if (server == nullptr || a == nullptr || b == nullptr || c == nullptr) {
         ocs::module_test::error("setup", "no handles");
         return;
      }
      const std::string host = server->local->comp_host;

      unsigned long max = 0;
      const bool limit = cl_com_set_max_connections(server, 2) == CL_RETVAL_OK &&
                         cl_com_get_max_connections(server, &max) == CL_RETVAL_OK && max == 2;
      CHECK(11, "cl_com_set_max_connections() sets the limit; 0, a nullptr handle or a nullptr result are "
                "CL_RETVAL_PARAMS and leave it",
            limit && cl_com_set_max_connections(server, 0) == CL_RETVAL_PARAMS &&
            cl_com_set_max_connections(nullptr, 2) == CL_RETVAL_PARAMS &&
            cl_com_get_max_connections(nullptr, &max) == CL_RETVAL_PARAMS &&
            cl_com_get_max_connections(server, nullptr) == CL_RETVAL_PARAMS &&
            cl_com_get_max_connections(server, &max) == CL_RETVAL_OK && max == 2);

      // the close mode is set only once both clients are connected, so that no check runs in between
      const bool connected = ocs_test_round_trip(a, server) && ocs_test_round_trip(b, server);
      cl_com_set_max_connection_close_mode(server, CL_ON_MAX_COUNT_DISABLE_ACCEPT);
      cl_commlib_trigger(server, 0);
      CHECK(12, "with two connections and CL_ON_MAX_COUNT_DISABLE_ACCEPT the next trigger of the server marks the "
                "limit as reached",
            connected && ocs_test_connections(server) == 2 && server->max_connection_count_reached);

      const bool sent = ocs_test_send(c, server) == CL_RETVAL_OK;
      const bool kept_out = !ocs_test_wait([server]() {
         return ocs_test_ready(server) > 0 || ocs_test_connections(server) > 2;
      }, 2.0);
      CHECK(13, "a third client is not accepted while two are connected: for 2 s the server keeps two connections "
                "and receives nothing",
            sent && kept_out && ocs_test_connections(server) == 2);

      // without threads the close waits for the removal of the connection while it triggers the server only: the
      // close response of the untriggered peer never comes, and the close timeout, cut to a second, ends the wait
      server->close_connection_timeout = 1;
      const int closed = cl_commlib_close_connection(server, host.c_str(), "hapi_a", 11, false);
      unsigned long tag = 0;
      const bool arrived = ocs_test_receive(server, &tag);
      const std::vector<std::string> names = ocs_test_peer_names(server);
      CHECK(14, "once the server closed the connection of the first client the third one is accepted and its "
                "message arrives; the server is connected to the second and the third client",
            closed == CL_RETVAL_OK && arrived && tag == TEST_TAG &&
            names == std::vector<std::string>({"hapi_b", "hapi_c"}));

      // two connections again: the next check marks the limit once more
      cl_commlib_trigger(server, 0);
      const bool reached_again = server->max_connection_count_reached;
      const int off = cl_com_set_max_connection_close_mode(server, CL_ON_MAX_COUNT_OFF);
      CHECK(15, "cl_com_set_max_connection_close_mode() sets the mode and resets the reached flag at once; a nullptr "
                "handle is CL_RETVAL_PARAMS",
            reached_again && off == CL_RETVAL_OK && !server->max_connection_count_reached &&
            server->max_con_close_mode == CL_ON_MAX_COUNT_OFF &&
            cl_com_set_max_connection_close_mode(nullptr, CL_ON_MAX_COUNT_OFF) == CL_RETVAL_PARAMS);

      cl_com_handle_t *closer = ocs_test_server("hapi_closer", SERVER_ID);
      const int closer_port = ocs_test_port(closer);
      cl_com_handle_t *x = ocs_test_client("hapi_x", 21, closer_port);
      cl_com_handle_t *y = ocs_test_client("hapi_y", 22, closer_port);
      if (closer == nullptr || x == nullptr || y == nullptr) {
         ocs::module_test::error("setup", "no handles for CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_CLIENTS");
         return;
      }
      // the connections take the auto close mode of the handle when they are made
      cl_com_set_auto_close_mode(x, CL_CM_AC_ENABLED);
      cl_com_set_auto_close_mode(y, CL_CM_AC_ENABLED);
      cl_com_set_max_connections(closer, 2);
      // y is received last; the message to x afterwards makes the connection of x the one used last
      const bool both = ocs_test_round_trip(x, closer) && ocs_test_round_trip(y, closer) &&
                        ocs_test_round_trip(closer, x);
      cl_com_set_max_connection_close_mode(closer, CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_CLIENTS);
      const bool one_left = ocs_test_wait([closer, x]() {
         return ocs_test_connections(closer) == 1 && ocs_test_connections(x) == 0;
      }, RECEIVE_SECONDS);
      const std::vector<std::string> left = ocs_test_peer_names(closer);
      CHECK(16, "with CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_CLIENTS at the limit the server closes an auto-close client: "
                "not y, whose message the application received last although its connection is the oldest, but x",
            both && one_left && left == std::vector<std::string>({"hapi_y"}));
      if (!one_left) {
         printf("   server connections %zu, x connections %zu\n", ocs_test_connections(closer),
                ocs_test_connections(x));
      }
   }

   /**
    * @brief The status function of the application in HAPI-03
    * @param[out] info receives the info text
    * @return #STATUS_VALUE
    */
   unsigned long
   ocs_test_status(std::string *info) {
      *info = STATUS_INFO;
      return STATUS_VALUE;
   }

   /**
    * @brief HAPI-03: statistics, without commlib threads
    * @return nothing
    */
   void
   test_statistics() {
      cl_com_handle_t *server = ocs_test_server("hapi_srv", SERVER_ID);
      cl_com_handle_t *client = ocs_test_client("hapi_cli", CLIENT_ID, ocs_test_port(server));
      if (server == nullptr || client == nullptr) {
         ocs::module_test::error("setup", "no handles");
         return;
      }
      cl_com_set_status_func(ocs_test_status);
      bool sent = ocs_test_round_trip(client, server);
      for (int i = 0; i < 3 && sent; ++i) {
         sent = ocs_test_send(client, server) == CL_RETVAL_OK;
      }
      const bool waiting = sent && ocs_test_wait([server]() { return ocs_test_ready(server) == 3; }, RECEIVE_SECONDS);

      cl_com_handle_statistic_t *stats = nullptr;
      int ret = cl_com_get_actual_statistic_data(server, &stats);
      CHECK(21, "the statistics of the server show one connection, the three unread messages and nothing unsent",
            waiting && ret == CL_RETVAL_OK && stats != nullptr && stats->nr_of_connections == 1 &&
            stats->unread_message_count == 3 && stats->unsend_message_count == 0);
      CHECK(22, "the application status and info come from the status function",
            stats != nullptr && stats->application_status == STATUS_VALUE && stats->application_info == STATUS_INFO);
      CHECK(23, "current behaviour: the byte counters and the new connection count of the copy are 0, because the "
                "update resets them before the copy is taken",
            stats != nullptr && stats->bytes_sent == 0 && stats->bytes_received == 0 && stats->real_bytes_sent == 0 &&
            stats->real_bytes_received == 0 && stats->new_connections == 0);
      if (stats != nullptr) {
         printf("   server statistics: connections %lu, unread %lu, unsent %lu, status %lu, info \"%s\"\n",
                stats->nr_of_connections, stats->unread_message_count, stats->unsend_message_count,
                stats->application_status, stats->application_info.c_str());
      }
      const int freed = cl_com_free_handle_statistic(&stats);
      CHECK(24, "freeing the copy resets the pointer; freeing nothing is CL_RETVAL_PARAMS",
            freed == CL_RETVAL_OK && stats == nullptr && cl_com_free_handle_statistic(&stats) == CL_RETVAL_PARAMS &&
            cl_com_free_handle_statistic(nullptr) == CL_RETVAL_PARAMS);

      cl_com_set_status_func(nullptr);
      ret = cl_com_get_actual_statistic_data(server, &stats);
      CHECK(25, "without a status function the status is 99999; current behaviour: the info of the last call of the "
                "status function stays",
            ret == CL_RETVAL_OK && stats != nullptr && stats->application_status == 99999 &&
            stats->application_info == STATUS_INFO);
      cl_com_free_handle_statistic(&stats);

      ret = cl_com_get_actual_statistic_data(client, &stats);
      CHECK(26, "a handle whose statistics never got an info reports \"not available\"; the client has one connection "
                "and nothing unsent",
            ret == CL_RETVAL_OK && stats != nullptr && stats->application_info == "not available" &&
            stats->application_status == 99999 && stats->nr_of_connections == 1 && stats->unsend_message_count == 0);
      cl_com_free_handle_statistic(&stats);

      cl_com_handle_statistic_t own{};
      cl_com_handle_statistic_t *set = &own;
      CHECK(27, "a nullptr handle, a nullptr result and a result that is set already are CL_RETVAL_PARAMS",
            cl_com_get_actual_statistic_data(nullptr, &stats) == CL_RETVAL_PARAMS && stats == nullptr &&
            cl_com_get_actual_statistic_data(server, nullptr) == CL_RETVAL_PARAMS &&
            cl_com_get_actual_statistic_data(server, &set) == CL_RETVAL_PARAMS && set == &own);
   }

   /**
    * @brief HAPI-04: last message time and connect time, without commlib threads
    * @return nothing
    */
   void
   test_times() {
      cl_com_handle_t *server = ocs_test_server("hapi_srv", SERVER_ID);
      cl_com_handle_t *client = ocs_test_client("hapi_cli", CLIENT_ID, ocs_test_port(server));
      if (server == nullptr || client == nullptr) {
         ocs::module_test::error("setup", "no handles");
         return;
      }
      const char *host = server->local->comp_host.c_str();

      unsigned long last = 99;
      const int unknown_before = cl_commlib_get_last_message_time(server, host, "hapi_cli", CLIENT_ID, &last);
      CHECK(31, "before any message the client is an unknown endpoint: CL_RETVAL_UNKNOWN_ENDPOINT, the time is set "
                "to 0",
            unknown_before == CL_RETVAL_UNKNOWN_ENDPOINT && last == 0);

      const long start = ocs_test_now_sec();
      const bool first = ocs_test_round_trip(client, server);
      const long end = ocs_test_now_sec();
      unsigned long first_time = 0;
      int ret = cl_commlib_get_last_message_time(server, host, "hapi_cli", CLIENT_ID, &first_time);
      CHECK(32, "after a message from the client its endpoint has a last message time between the send and the "
                "receive",
            first && ret == CL_RETVAL_OK && static_cast<long>(first_time) >= start &&
            static_cast<long>(first_time) <= end);

      std::this_thread::sleep_for(std::chrono::milliseconds(1100));
      const bool second = ocs_test_round_trip(client, server);
      unsigned long second_time = 0;
      ret = cl_commlib_get_last_message_time(server, host, "hapi_cli", CLIENT_ID, &second_time);
      CHECK(33, "a message received more than a second later advances the time",
            second && ret == CL_RETVAL_OK && second_time > first_time);

      unsigned long connect_time = 0;
      ret = cl_commlib_get_connect_time(server, host, "hapi_cli", CLIENT_ID, &connect_time);
      CHECK(34, "the connect time of the connection is set at connect, during the first exchange",
            ret == CL_RETVAL_OK && static_cast<long>(connect_time) >= start && static_cast<long>(connect_time) <= end);

      last = 99;
      const int unknown = cl_commlib_get_last_message_time(server, host, "hapi_nobody", 9, &last);
      CHECK(35, "an unknown endpoint is CL_RETVAL_UNKNOWN_ENDPOINT with time 0; id 0 and a nullptr handle are "
                "CL_RETVAL_PARAMS",
            unknown == CL_RETVAL_UNKNOWN_ENDPOINT && last == 0 &&
            cl_commlib_get_last_message_time(server, host, "hapi_cli", 0, &last) == CL_RETVAL_PARAMS &&
            cl_commlib_get_last_message_time(nullptr, host, "hapi_cli", CLIENT_ID, &last) == CL_RETVAL_PARAMS);

      connect_time = 99;
      const int no_connection = cl_commlib_get_connect_time(server, host, "hapi_nobody", 9, &connect_time);
      CHECK(36, "current behaviour: the connect time of an endpoint without connection is CL_RETVAL_OK with time 0; "
                "id 0 and a nullptr result are CL_RETVAL_PARAMS",
            no_connection == CL_RETVAL_OK && connect_time == 0 &&
            cl_commlib_get_connect_time(server, host, "hapi_cli", 0, &connect_time) == CL_RETVAL_PARAMS &&
            cl_commlib_get_connect_time(server, host, "hapi_cli", CLIENT_ID, nullptr) == CL_RETVAL_PARAMS);
   }

   /**
    * @brief HAPI-05: parameters, descriptors, the send queue, the auto close mode, without commlib threads
    * @return nothing
    */
   void
   test_parameters() {
      cl_com_handle_t *server = ocs_test_server("hapi_srv", SERVER_ID);
      const int server_port = ocs_test_port(server);
      cl_com_handle_t *client = ocs_test_client("hapi_cli", CLIENT_ID, server_port);
      ocs::comm::EndpointList *endpoints = cl_com_get_endpoint_list();
      if (server == nullptr || client == nullptr || endpoints == nullptr) {
         ocs::module_test::error("setup", "no handles or no endpoint list");
         return;
      }
      const char *host = server->local->comp_host.c_str();

      const int heard = cl_commlib_set_connection_param(server, HEARD_FROM_TIMEOUT, 100);
      CHECK(41, "HEARD_FROM_TIMEOUT sets the heard-from timeout of the handle and the entry life time of the "
                "endpoint list to the value plus the open connection timeout",
            heard == CL_RETVAL_OK && server->last_heard_from_timeout == 100 &&
            endpoints->entry_life_time() == 100 + server->open_connection_timeout);
      const long life = endpoints->entry_life_time();
      CHECK(42, "current behaviour: an unknown parameter and a nullptr handle return CL_RETVAL_OK and change nothing",
            cl_commlib_set_connection_param(server, 99, 5) == CL_RETVAL_OK &&
            cl_commlib_set_connection_param(nullptr, HEARD_FROM_TIMEOUT, 5) == CL_RETVAL_OK &&
            endpoints->entry_life_time() == life && server->last_heard_from_timeout == 100);

      // sweeps with a time of the test's choice: the first before the life time of the entries has passed, the
      // second after it and at least a refresh interval later
      const long t0 = ocs_test_now_sec();
      cl_com_append_known_endpoint_from_name(host, "hapi_known", 31, 4711, CL_CM_AC_DISABLED, false);
      cl_com_append_known_endpoint_from_name(host, "hapi_static", 32, 4712, CL_CM_AC_DISABLED, true);
      [[maybe_unused]] const std::vector<ocs::comm::EndpointEntry> early = endpoints->refresh(t0 + life - 20);
      int port = 0;
      const bool kept = cl_com_get_known_endpoint_port_from_name(host, "hapi_known", 31, &port) == CL_RETVAL_OK &&
                        port == 4711;
      const std::vector<ocs::comm::EndpointEntry> late = endpoints->refresh(t0 + life + 5);
      const bool expired = late.size() == 1 && late[0].comp_name == "hapi_known" &&
                           cl_com_get_known_endpoint_port_from_name(host, "hapi_known", 31, &port) ==
                           CL_RETVAL_UNKNOWN_ENDPOINT;
      CHECK(43, "a non-static known endpoint survives a sweep before that entry life time has passed and is removed "
                "by a sweep after it; a static one stays",
            kept && expired &&
            cl_com_get_known_endpoint_port_from_name(host, "hapi_static", 32, &port) == CL_RETVAL_OK);

      std::string value;
      const bool param = cl_com_set_parameter_list_value("hapi_param", "17") == CL_RETVAL_OK &&
                         cl_com_get_parameter_list_value("hapi_param", &value) == CL_RETVAL_OK && value == "17";
      CHECK(44, "a commlib parameter is stored and read back; it leaves the entry life time of the endpoint list",
            param && endpoints->entry_life_time() == life);

      int service_fd = -1;
      if (server->service_handler != nullptr) {
         server->service_handler->get_fd(&service_fd);
      }
      std::vector<int> fds{-5};
      const int server_fds = cl_com_set_handle_fds(server, &fds);
      const bool only_service = server_fds == CL_RETVAL_OK && service_fd >= 0 && fds == std::vector<int>({service_fd});
      std::vector<int> client_fds{-5};
      const int client_ret = cl_com_set_handle_fds(client, &client_fds);
      CHECK(45, "cl_com_set_handle_fds() reports the service descriptor of an unconnected server; an unconnected "
                "client has none: CL_RETVAL_UNKNOWN and an emptied vector; nullptr arguments are CL_RETVAL_PARAMS",
            only_service && client_ret == CL_RETVAL_UNKNOWN && client_fds.empty() &&
            cl_com_set_handle_fds(nullptr, &fds) == CL_RETVAL_PARAMS &&
            cl_com_set_handle_fds(server, nullptr) == CL_RETVAL_PARAMS);

      // the server is not triggered by the send: the new connection cannot get its connect response, and the
      // message waits in its send list
      const unsigned long before_send = cl_com_messages_in_send_queue(client);
      const bool sent = ocs_test_send(client, server) == CL_RETVAL_OK;
      const unsigned long queued = cl_com_messages_in_send_queue(client);
      CHECK(46, "without a connection the send queue count is 0; a message on a new connection whose server was not "
                "triggered yet waits in its send list: 1",
            before_send == 0 && sent && queued == 1);
      const bool drained = ocs_test_wait([client]() { return cl_com_messages_in_send_queue(client) == 0; },
                                         RECEIVE_SECONDS);
      unsigned long tag = 0;
      const bool arrived = ocs_test_receive(server, &tag);
      CHECK(47, "cl_commlib_trigger() of both handles drains it to 0 and the message arrives; a nullptr handle "
                "counts 0",
            drained && arrived && tag == TEST_TAG && cl_com_messages_in_send_queue(nullptr) == 0);

      const int connected_fds = cl_com_set_handle_fds(server, &fds);
      CHECK(48, "with a connection the server reports the service descriptor first and the connection's after it",
            connected_fds == CL_RETVAL_OK && fds.size() == 2 && fds[0] == service_fd && fds[1] >= 0 &&
            fds[1] != service_fd);

      cl_xml_connection_autoclose_t mode = CL_CM_AC_UNDEFINED;
      const bool by_default = cl_com_get_auto_close_mode(client, &mode) == CL_RETVAL_OK && mode == CL_CM_AC_DISABLED;
      const bool changed = cl_com_set_auto_close_mode(client, CL_CM_AC_ENABLED) == CL_RETVAL_OK &&
                           cl_com_get_auto_close_mode(client, &mode) == CL_RETVAL_OK && mode == CL_CM_AC_ENABLED;
      CHECK(49, "the auto close mode of a handle is CL_CM_AC_DISABLED after its creation and is set and read back; "
                "nullptr arguments are CL_RETVAL_PARAMS",
            by_default && changed && cl_com_set_auto_close_mode(nullptr, CL_CM_AC_ENABLED) == CL_RETVAL_PARAMS &&
            cl_com_get_auto_close_mode(nullptr, &mode) == CL_RETVAL_PARAMS &&
            cl_com_get_auto_close_mode(client, nullptr) == CL_RETVAL_PARAMS);

      int client_service = 0;
      int server_connect = 0;
      int client_connect = 0;
      CHECK(50, "further setters refuse invalid arguments with CL_RETVAL_PARAMS; a client has no service port "
                "(CL_RETVAL_UNKNOWN, -1), a server no connect port (CL_RETVAL_UNKNOWN), a client its server's port",
            cl_com_set_synchron_receive_timeout(server, 0) == CL_RETVAL_PARAMS &&
            cl_com_set_synchron_receive_timeout(nullptr, 5) == CL_RETVAL_PARAMS &&
            cl_com_set_wait_for_ccrm_ignored_timeouts(nullptr, true) == CL_RETVAL_PARAMS &&
            cl_com_get_service_port(client, &client_service) == CL_RETVAL_UNKNOWN && client_service == -1 &&
            cl_com_get_connect_port(server, &server_connect) == CL_RETVAL_UNKNOWN &&
            cl_com_get_connect_port(client, &client_connect) == CL_RETVAL_OK && client_connect == server_port);
   }

   /**
    * @brief HAPI-06: shutdown of a handle, with commlib threads
    * @return nothing
    */
   void
   test_shutdown() {
      // a bystander pair that must not notice the other shutdowns
      cl_com_handle_t *server_d = ocs_test_server("hapi_srv_d", SERVER_ID);
      cl_com_handle_t *client_d = ocs_test_client("hapi_cli_d", CLIENT_ID, ocs_test_port(server_d));
      cl_com_handle_t *server_a = ocs_test_server("hapi_srv_a", SERVER_ID);
      cl_com_handle_t *client_a = ocs_test_client("hapi_cli_a", CLIENT_ID, ocs_test_port(server_a));
      if (server_d == nullptr || client_d == nullptr || server_a == nullptr || client_a == nullptr) {
         ocs::module_test::error("setup", "no handles");
         return;
      }
      const bool bystander = ocs_test_round_trip(client_d, server_d);

      // both sides hold an unread message: the server returns for it, the client does not answer the CCM
      const bool primed = ocs_test_silent_peer(server_a, client_a, true);
      // the closing connection waits for the close handshake only for the close timeout and is then destroyed:
      // 3 s, so that it outlives the repeated call a second later
      server_a->acknowledge_timeout = 1;
      server_a->close_connection_timeout = 3;
      const long before = ocs_test_now_sec();
      const int first = cl_commlib_shutdown_handle(server_a, true);
      const long after = ocs_test_now_sec();
      // a shutdown that did not return for messages freed the handle, it must not be touched any more
      bool listed = first == CL_RETVAL_MESSAGE_IN_BUFFER;
      if (!listed) {
         ocs_test_forget(server_a);
      }
      const long deadline = listed ? server_a->shutdown_timeout : 0;
      CHECK(51, "shutdown(handle, true) returns CL_RETVAL_MESSAGE_IN_BUFFER while a message is unread, keeps the "
                "handle listed and sets the deadline to now plus acknowledge and close timeout",
            primed && listed && cl_com_get_handle("hapi_srv_a", SERVER_ID) == server_a && deadline >= before + 4 &&
            deadline <= after + 4);

      std::this_thread::sleep_for(std::chrono::milliseconds(1100));
      int repeated = CL_RETVAL_UNKNOWN;
      if (listed) {
         repeated = cl_commlib_shutdown_handle(server_a, true);
         listed = repeated == CL_RETVAL_MESSAGE_IN_BUFFER;
         if (!listed) {
            ocs_test_forget(server_a);
         }
      }
      CHECK(52, "a repeated shutdown(handle, true) a second later returns CL_RETVAL_MESSAGE_IN_BUFFER and keeps the "
                "deadline of the first call",
            listed && server_a->shutdown_timeout == deadline);

      // the silent peer never answers: the close timeout destroys the connection, its unread message is parked
      const bool timed_out = listed && ocs_test_wait([server_a]() {
         return ocs_test_connections(server_a) == 0;
      }, 6.0);
      const bool parked = timed_out && ocs_test_ready(server_a) == 1 &&
                          cl_com_get_handle("hapi_srv_a", SERVER_ID) == server_a;
      CHECK(53, "after the close timeout the connection to the silent peer is destroyed, its unread message stays "
                "ready for the application (CS-3627) and the handle stays listed",
            timed_out && parked);

      int late = CL_RETVAL_UNKNOWN;
      double late_seconds = -1.0;
      if (listed) {
         ocs_test_forget(server_a);
         const auto late_start = std::chrono::steady_clock::now();
         late = cl_commlib_shutdown_handle(server_a, true);
         late_seconds = ocs_test_since(late_start);
         if (late == CL_RETVAL_MESSAGE_IN_BUFFER) {
            live_handles.push_back(server_a);
         }
      }
      CHECK(54, "current behaviour: without a connection shutdown(handle, true) no longer returns for the parked "
                "unread message; it returns CL_RETVAL_OK at once and frees the handle with the message",
            parked && late == CL_RETVAL_OK && late_seconds < 1.5 &&
            cl_com_get_handle("hapi_srv_a", SERVER_ID) == nullptr);

      auto start = std::chrono::steady_clock::now();
      cl_com_handle_t *server_b = ocs_test_server("hapi_srv_b", SERVER_ID);
      cl_com_handle_t *client_b = ocs_test_client("hapi_cli_b", CLIENT_ID, ocs_test_port(server_b));
      const bool primed_b = ocs_test_silent_peer(server_b, client_b, false);
      if (server_b == nullptr) {
         ocs::module_test::error("setup", "no second server");
         return;
      }
      // the close time is compared in whole seconds (cl_commlib.cc ~1569): a timeout of 2 waits at least 1 s
      server_b->acknowledge_timeout = 1;
      server_b->close_connection_timeout = 2;
      std::atomic<cl_com_handle_t *> found{nullptr};
      std::chrono::steady_clock::time_point asked{};
      std::chrono::steady_clock::time_point answered{};
      std::thread getter([&found, &asked, &answered]() {
         std::this_thread::sleep_for(std::chrono::milliseconds(200));
         asked = std::chrono::steady_clock::now();
         found = cl_com_get_handle("hapi_cli_d", CLIENT_ID);
         answered = std::chrono::steady_clock::now();
      });
      ocs_test_forget(server_b);
      start = std::chrono::steady_clock::now();
      const int waited_down = cl_commlib_shutdown_handle(server_b, false);
      const auto ended = std::chrono::steady_clock::now();
      getter.join();
      const double shutdown_seconds = std::chrono::duration<double>(ended - start).count();
      const double blocked_seconds = std::chrono::duration<double>(answered - asked).count();
      const double after_shutdown = std::chrono::duration<double>(answered - ended).count();
      printf("   shutdown with a silent peer took %.3f s, cl_com_get_handle() waited %.3f s\n", shutdown_seconds,
             blocked_seconds);
      CHECK(55, "shutdown(handle, false) with a silent peer, which holds an unread message and does not answer the "
                "CCM, waits for the close timeout of the connection (2 s, compared in whole seconds) and returns "
                "CL_RETVAL_OK",
            primed_b && waited_down == CL_RETVAL_OK && shutdown_seconds >= 0.9 && shutdown_seconds < 4.5);
      CHECK(56, "known defect, not contract: cl_com_get_handle() of another thread blocks while the shutdown waits "
                "(it holds the handle list lock), and returns the asked handle within 1 s after the shutdown",
            found.load() == client_d && blocked_seconds >= 0.3 && after_shutdown < 1.0);

      cl_com_handle_t *server_c = ocs_test_server("hapi_srv_c", SERVER_ID);
      cl_com_handle_t *client_c = ocs_test_client("hapi_cli_c", CLIENT_ID, ocs_test_port(server_c));
      const bool primed_c = ocs_test_silent_peer(server_c, client_c, false);
      if (server_c == nullptr) {
         ocs::module_test::error("setup", "no third server");
         return;
      }
      // what comm_shutdown_connection() of the IJS does after a lost connection (CS-3194)
      server_c->acknowledge_timeout = 0;
      server_c->close_connection_timeout = 0;
      ocs_test_forget(server_c);
      start = std::chrono::steady_clock::now();
      const int ijs_down = cl_commlib_shutdown_handle(server_c, false);
      const double ijs_seconds = ocs_test_since(start);
      CHECK(57, "with acknowledge and close timeout 0, as the IJS sets them after a lost connection (CS-3194), the "
                "shutdown returns CL_RETVAL_OK at once despite the silent peer",
            primed_c && ijs_down == CL_RETVAL_OK && ijs_seconds < 1.0 &&
            cl_com_get_handle("hapi_srv_c", SERVER_ID) == nullptr);
      const bool still = ocs_test_round_trip(client_d, server_d);
      CHECK(58, "another handle is unaffected: its timeouts keep their defaults, timeouts are not ignored process "
                "wide, and it still exchanges a message",
            bystander && still && server_d->acknowledge_timeout == CL_DEFINE_ACK_TIMEOUT &&
            server_d->close_connection_timeout == CL_DEFINE_DELETE_MESSAGES_TIMEOUT_AFTER_CCRM &&
            client_d->acknowledge_timeout == CL_DEFINE_ACK_TIMEOUT &&
            client_d->close_connection_timeout == CL_DEFINE_DELETE_MESSAGES_TIMEOUT_AFTER_CCRM &&
            !cl_com_get_ignore_timeouts_flag());
   }

#if defined(__linux__)
   /**
    * @brief Whether a server has a connected stream connection from a debug client
    * @param server the server handle
    * @return true if it has one
    */
   bool
   ocs_test_debug_connected(cl_com_handle_t *server) {
      const ocs::comm::ConnectionList::Lock lock = server->connection_list->lock();
      for (const ocs::comm::Connection *connection : server->connection_list->connections(lock)) {
         if (connection->remote != nullptr && connection->remote->comp_name == CL_COM_DEBUG_CLIENT_NAME &&
             connection->data_flow_type == CL_CM_CT_STREAM && connection->connection_state == CL_CONNECTED) {
            return true;
         }
      }
      return false;
   }

   /**
    * @brief Append what a handle received to a stream
    * @param handle the receiving handle
    * @param[in,out] stream gets the payloads appended
    * @return nothing
    */
   void
   ocs_test_drain(cl_com_handle_t *handle, std::string &stream) {
      for (int i = 0; i < 100; ++i) {
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         if (message == nullptr) {
            return;
         }
         stream.append(message->payload.data(), message->payload.size());
         cl_com_free_message(&message);
      }
   }
#endif

   /**
    * @brief HAPI-07: application debug lines, without commlib threads
    * @return nothing
    */
   void
   test_application_debug() {
      cl_com_handle_t *server = ocs_test_server("hapi_srv", SERVER_ID);
      if (server == nullptr) {
         ocs::module_test::error("setup", "no server handle");
         return;
      }
      CHECK(61, "without a debug client a line is refused with CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED; a nullptr "
                "handle or line is CL_RETVAL_PARAMS",
            cl_com_application_debug(server, "hapi") == CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED &&
            cl_com_application_debug(nullptr, "hapi") == CL_RETVAL_PARAMS &&
            cl_com_application_debug(server, nullptr) == CL_RETVAL_PARAMS);

      server->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_MSG;
      const int msg_mode = cl_com_application_debug(server, "hapi");
      server->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_APP;
      const int queued = cl_com_application_debug(server, "hapi line one\nsecond");
      const std::vector<std::string> lines = server->debug_client_setup->dc_debug_list.snapshot();
      server->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_OFF;
      [[maybe_unused]] const std::vector<std::string> dropped = server->debug_client_setup->dc_debug_list.take_all();
      const std::string prefix = std::to_string(static_cast<unsigned long>(CL_DMT_APP_MESSAGE)) + "\t";
      const std::string suffix = "\thapi line one second\n";
      const bool formatted = lines.size() == 1 && lines[0].starts_with(prefix) && lines[0].ends_with(suffix) &&
                             std::count(lines[0].begin(), lines[0].end(), '\n') == 1;
      if (!formatted && !lines.empty()) {
         printf("   queued line: \"%s\"\n", lines[0].c_str());
      }
      CHECK(62, "CL_DEBUG_CLIENT_MSG refuses an application line; CL_DEBUG_CLIENT_APP queues it as "
                "\"<CL_DMT_APP_MESSAGE>\\t<time>\\t<text>\\n\", every newline of the text but the last replaced by a "
                "blank",
            msg_mode == CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED && queued == CL_RETVAL_OK && formatted);

#if defined(__linux__)
      // a debug client must connect from a reserved port; accept() of the test binary reports one
      const std::string host = server->local->comp_host;
      int service_fd = -1;
      if (server->service_handler != nullptr) {
         server->service_handler->get_fd(&service_fd);
      }
      accept_fd = service_fd;
      accept_fake_port = IPPORT_RESERVED - 1;
      cl_com_handle_t *debug = ocs_test_client(CL_COM_DEBUG_CLIENT_NAME, 0, ocs_test_port(server), CL_CM_CT_STREAM);
      const int opened = debug != nullptr
                         ? cl_commlib_open_connection(debug, host.c_str(), "hapi_srv", SERVER_ID)
                         : CL_RETVAL_PARAMS;
      const bool admitted = ocs_test_wait([server]() {
         return server->debug_client_setup->dc_mode == CL_DEBUG_CLIENT_ALL && ocs_test_debug_connected(server);
      }, RECEIVE_SECONDS);
      accept_fake_port = 0;
      accept_fd = -1;
      CHECK(63, "a stream client named debug_client from a reserved port is admitted and switches the server to "
                "CL_DEBUG_CLIENT_ALL",
            debug != nullptr && (opened == CL_RETVAL_OK || opened == CL_RETVAL_UNCOMPLETE_WRITE) && admitted);
      if (debug == nullptr || !admitted) {
         printf("   debug client not admitted: open %s, mode %d\n", ocs::comm::error_text(opened),
                static_cast<int>(server->debug_client_setup->dc_mode.load()));
         return;
      }

      const int delivered_ret = cl_com_application_debug(server, "hapi delivered line");
      const std::string delivered_suffix = "\thapi delivered line\n";
      std::string stream;
      const bool delivered = ocs_test_wait([debug, &stream, &delivered_suffix]() {
         ocs_test_drain(debug, stream);
         return stream.find(delivered_suffix) != std::string::npos;
      }, 5.0);
      bool tagged = false;
      if (const std::size_t end = stream.find(delivered_suffix); end != std::string::npos) {
         const std::size_t newline = stream.rfind('\n', end);
         const std::size_t begin = newline == std::string::npos ? 0 : newline + 1;
         tagged = stream.compare(begin, prefix.size(), prefix) == 0;
      }
      CHECK(64, "the debug client receives the line in its stream with the next once-a-second flush, as "
                "\"<CL_DMT_APP_MESSAGE>\\t<time>\\thapi delivered line\\n\"",
            delivered_ret == CL_RETVAL_OK && delivered && tagged);

      const int debug_down = ocs_test_shutdown(debug);
      const bool gone = ocs_test_wait([server]() { return ocs_test_connections(server) == 0; }, RECEIVE_SECONDS);
      const bool still_all = server->debug_client_setup->dc_mode == CL_DEBUG_CLIENT_ALL;
      const int orphan = cl_com_application_debug(server, "hapi orphan line");
      const bool switched_off = ocs_test_wait([server]() {
         return server->debug_client_setup->dc_mode == CL_DEBUG_CLIENT_OFF;
      }, 5.0);
      CHECK(65, "current behaviour: after the debug client left the mode stays CL_DEBUG_CLIENT_ALL and a line is "
                "still queued; the next flush finds no debug client, drops the line and switches the mode off",
            debug_down == CL_RETVAL_OK && gone && still_all && orphan == CL_RETVAL_OK && switched_off &&
            server->debug_client_setup->dc_debug_list.empty());
      CHECK(66, "afterwards an application line is refused again with CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED",
            cl_com_application_debug(server, "hapi") == CL_RETVAL_DEBUG_CLIENTS_NOT_ENABLED);
#else
      ocs::module_test::unsupported("Linux only: the test binary replaces accept() there to fake the reserved "
                                    "port of a debug client");
#endif
   }

   /**
    * @brief HAPI-08: cleanup of the commlib with live handles and the return codes of cl_commlib_trigger()
    *
    * Sets the commlib up and cleans it up itself, once without and twice with threads.
    *
    * @return nothing
    */
   void
   test_cleanup_and_trigger() {
      if (cl_com_setup_commlib(CL_NO_THREAD) != CL_RETVAL_OK) {
         ocs::module_test::error("setup", "cl_com_setup_commlib(CL_NO_THREAD) failed");
         return;
      }
      cl_com_handle_t *idle = ocs_test_server("hapi_idle_srv", SERVER_ID);
      const int first = idle != nullptr ? cl_commlib_trigger(idle, 1) : CL_RETVAL_PARAMS;
      auto start = std::chrono::steady_clock::now();
      const int second = idle != nullptr ? cl_commlib_trigger(idle, 1) : CL_RETVAL_PARAMS;
      const double second_seconds = ocs_test_since(start);
      printf("   triggers of an idle server without threads: %s, %s\n", ocs::comm::error_text(first),
             ocs::comm::error_text(second));
      CHECK(71, "without threads, current behaviour: the first trigger of a new idle server returns "
                "CL_RETVAL_NO_SELECT_DESCRIPTORS (the shortcut for a closed last connection), the next one waits the "
                "select timeout and returns CL_RETVAL_SELECT_TIMEOUT; a nullptr handle is CL_RETVAL_PARAMS",
            first == CL_RETVAL_NO_SELECT_DESCRIPTORS && second == CL_RETVAL_SELECT_TIMEOUT &&
            second_seconds >= 0.005 && cl_commlib_trigger(nullptr, 1) == CL_RETVAL_PARAMS);
      ocs_test_shutdown_all();
      cl_com_cleanup_commlib();

      if (cl_com_setup_commlib(CL_RW_THREAD) != CL_RETVAL_OK) {
         ocs::module_test::error("setup", "cl_com_setup_commlib(CL_RW_THREAD) failed");
         return;
      }
      cl_com_handle_t *server = ocs_test_server("hapi_srv", SERVER_ID);
      const int port = ocs_test_port(server);
      cl_com_handle_t *client = ocs_test_client("hapi_cli", CLIENT_ID, port);
      cl_com_handle_t *unconnected = ocs_test_client("hapi_idle", 3, port);
      if (server == nullptr || client == nullptr || unconnected == nullptr) {
         ocs::module_test::error("setup", "no handles");
         ocs_test_shutdown_all();
         cl_com_cleanup_commlib();
         return;
      }
      const bool ready = ocs_test_round_trip(client, server) && ocs_test_send(client, server) == CL_RETVAL_OK &&
                         ocs_test_wait([server]() { return ocs_test_ready(server) == 1; }, RECEIVE_SECONDS);
      start = std::chrono::steady_clock::now();
      const int with_message = cl_commlib_trigger(server, 1);
      const double with_message_seconds = ocs_test_since(start);
      CHECK(72, "with threads a trigger while a message is ready returns CL_RETVAL_THREADS_ENABLED at once",
            ready && with_message == CL_RETVAL_THREADS_ENABLED && with_message_seconds < 0.5);

      const bool taken = ocs_test_receive(server);
      int last = CL_RETVAL_THREADS_ENABLED;
      double timeout_seconds = 0.0;
      for (int round = 0; round < 1000 && last == CL_RETVAL_THREADS_ENABLED; ++round) {
         start = std::chrono::steady_clock::now();
         last = cl_commlib_trigger(server, 1);
         timeout_seconds = ocs_test_since(start);
      }
      CHECK(73, "without a ready message it returns CL_RETVAL_THREADS_ENABLED for each pending wake-up of the "
                "application condition, then CL_RETVAL_CONDITION_WAIT_TIMEOUT after the select timeout",
            taken && last == CL_RETVAL_CONDITION_WAIT_TIMEOUT && timeout_seconds >= 0.005);

      // a server with a select timeout of 2 s; the pending wake-ups of its creation are consumed first, the last
      // trigger of that loop waits the full select timeout
      cl_com_handle_t *slow = ocs_test_server("hapi_slow", SERVER_ID, 2);
      cl_com_handle_t *slow_client = ocs_test_client("hapi_slow_cli", 4, ocs_test_port(slow));
      if (slow != nullptr && slow_client != nullptr) {
         int pending = 0;
         while (cl_commlib_trigger(slow, 1) == CL_RETVAL_THREADS_ENABLED && pending < 20) {
            ++pending;
         }
         std::atomic<int> slow_sent{CL_RETVAL_UNKNOWN};
         std::thread sender([slow, slow_client, &slow_sent]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            slow_sent = ocs_test_send(slow_client, slow);
         });
         start = std::chrono::steady_clock::now();
         const int woken = cl_commlib_trigger(slow, 1);
         const double woken_seconds = ocs_test_since(start);
         sender.join();
         printf("   %d pending wake-ups consumed, the waiting trigger returned %s after %.3f s\n", pending,
                ocs::comm::error_text(woken), woken_seconds);
         CHECK(74, "once the pending wake-ups are consumed, a trigger waits and returns CL_RETVAL_THREADS_ENABLED "
                   "before its select timeout of 2 s when a client connects and sends",
               slow_sent.load() == CL_RETVAL_OK && woken == CL_RETVAL_THREADS_ENABLED && woken_seconds >= 0.05 &&
               woken_seconds < 1.9);
      } else {
         CHECK(74, "a server with a select timeout of 2 s and its client are created", false);
      }
      ocs_test_shutdown(slow_client);
      ocs_test_shutdown(slow);

      // three live handles, the server with an unread message
      const bool unread = ocs_test_send(client, server) == CL_RETVAL_OK &&
                          ocs_test_wait([server]() { return ocs_test_ready(server) == 1; }, RECEIVE_SECONDS);
      for (cl_com_handle_t *handle : live_handles) {
         handle->acknowledge_timeout = 1;
         handle->close_connection_timeout = 1;
      }
      start = std::chrono::steady_clock::now();
      const int cleaned = cl_com_cleanup_commlib();
      const double cleanup_seconds = ocs_test_since(start);
      live_handles.clear();
      CHECK(75, "cl_com_cleanup_commlib() with three live handles, the server with an unread message, shuts them all "
                "down and returns CL_RETVAL_OK within their close timeouts",
            unread && cleaned == CL_RETVAL_OK && cleanup_seconds < 6.0);
      // a handle that could not be shut down would keep the handle list, and cl_com_get_handle() would find it
      CHECK(76, "afterwards no handle is found, and a second cleanup is CL_RETVAL_PARAMS",
            cl_com_get_handle("hapi_srv", SERVER_ID) == nullptr &&
            cl_com_get_handle("hapi_cli", CLIENT_ID) == nullptr && cl_com_get_handle("hapi_idle", 3) == nullptr &&
            cl_com_cleanup_commlib() == CL_RETVAL_PARAMS);

      const int again = cl_com_setup_commlib(CL_RW_THREAD);
      cl_com_handle_t *renewed = again == CL_RETVAL_OK ? ocs_test_server("hapi_srv", SERVER_ID) : nullptr;
      CHECK(77, "the commlib is set up again and a handle with the name and id of a cleaned up one is created",
            again == CL_RETVAL_OK && renewed != nullptr && cl_com_get_handle("hapi_srv", SERVER_ID) == renewed);
      ocs_test_shutdown_all();
      cl_com_cleanup_commlib();
   }

   /**
    * @brief HAPI-09: unread messages are discarded after the message timeout, at most once a minute
    *
    * The test binary's gettimeofday() moves the clock of the commlib forward; the clock is set back before the
    * scenario ends.
    *
    * @return nothing
    */
   void
   test_message_timeout() {
      cl_com_handle_t *server = ocs_test_server("hapi_srv", SERVER_ID);
      cl_com_handle_t *client = ocs_test_client("hapi_cli", CLIENT_ID, ocs_test_port(server));
      if (server == nullptr || client == nullptr) {
         ocs::module_test::error("setup", "no handles");
         return;
      }
      // set under the messages ready mutex, under which the commlib reads it when it discards messages
      pthread_mutex_lock(&server->messages_ready_mutex);
      server->message_timeout = 5;
      pthread_mutex_unlock(&server->messages_ready_mutex);
      const bool waiting = ocs_test_send(client, server) == CL_RETVAL_OK &&
                           ocs_test_wait([server]() { return ocs_test_ready(server) == 1; }, RECEIVE_SECONDS);
      ocs_test_hold(0.3);
      CHECK(81, "an unread message stays ready while the handle is younger than a minute: the queue cleanup did not "
                "run yet",
            waiting && ocs_test_ready(server) == 1);

      clock_offset = 70;
      const bool discarded = ocs_test_wait([server]() { return ocs_test_ready(server) == 0; }, 5.0);
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;
      const int received = cl_commlib_receive_message(server, nullptr, nullptr, 0, false, 0, &message, &sender);
      cl_com_free_endpoint(&sender);
      const bool nothing = message == nullptr;
      if (message != nullptr) {
         cl_com_free_message(&message);
      }
      CHECK(82, "70 s later the queue cleanup (service thread, or the trigger without threads) discards it, its "
                "message timeout of 5 s has passed: nothing is ready, a receive returns CL_RETVAL_NO_MESSAGE",
            discarded && received == CL_RETVAL_NO_MESSAGE && nothing);

      const bool second = ocs_test_send(client, server) == CL_RETVAL_OK &&
                          ocs_test_wait([server]() { return ocs_test_ready(server) == 1; }, RECEIVE_SECONDS);
      clock_offset = 100;
      ocs_test_hold(0.5);
      CHECK(83, "a message received right after that cleanup stays when the clock moves 30 s further, past its "
                "message timeout: the cleanup runs at most once a minute",
            second && ocs_test_ready(server) == 1);

      clock_offset = 131;
      const bool second_gone = ocs_test_wait([server]() { return ocs_test_ready(server) == 0; }, 5.0);
      CHECK(84, "it is discarded once a minute has passed since the last cleanup", second_gone);

      clock_offset = 0;
      CHECK(85, "the discarding leaves both handles usable: a new message still arrives",
            ocs_test_round_trip(client, server));
   }

   /**
    * @brief The state of the first connection of a handle
    * @param handle the handle
    * @return its connection_state, -1 if the handle has no connection
    */
   int
   ocs_test_first_state(cl_com_handle_t *handle) {
      const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
      const ocs::comm::ConnectionList::Connections &connections = handle->connection_list->connections(lock);
      return connections.empty() ? -1 : static_cast<int>(connections.front()->connection_state);
   }

   /**
    * @brief Connect a plain socket to a port of the loopback address, blocking
    * @param port the port
    * @return the connected socket, -1 on an error
    */
   int
   ocs_test_raw_connect(const int port) {
      int fd = socket(AF_INET, SOCK_STREAM, 0);
      struct sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      addr.sin_port = htons(static_cast<uint16_t>(port));
      if (fd >= 0 && connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0) {
         close(fd);
         fd = -1;
      }
      return fd;
   }

   /**
    * @brief Close a plain socket if it is open
    * @param[in,out] fd the socket, set to -1
    * @return nothing
    */
   void
   ocs_test_close_fd(int &fd) {
      if (fd >= 0) {
         close(fd);
      }
      fd = -1;
   }

#if defined(__linux__)
   /**
    * @brief Start a connect of a plain non-blocking socket to a port of the loopback address and wait for it
    * @param port the port
    * @param seconds how long the connect may take
    * @param[out] fd receives the socket, also when the connect is still in progress; -1 on an error
    * @return true if the connect completed within @p seconds
    */
   bool
   ocs_test_connect_within(const int port, const double seconds, int &fd) {
      fd = socket(AF_INET, SOCK_STREAM, 0);
      if (fd < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
         ocs_test_close_fd(fd);
         return false;
      }
      struct sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      addr.sin_port = htons(static_cast<uint16_t>(port));
      if (connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) == 0) {
         return true;
      }
      if (errno != EINPROGRESS) {
         ocs_test_close_fd(fd);
         return false;
      }
      struct pollfd pfd{fd, POLLOUT, 0};
      if (poll(&pfd, 1, static_cast<int>(seconds * 1000)) != 1) {
         return false;
      }
      int error = 0;
      socklen_t len = sizeof(error);
      return getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len) == 0 && error == 0;
   }

   /**
    * @brief Open a listener whose accept queue is full, so that a further connect to it hangs
    *
    * Linux drops a SYN while the accept queue of the listener is full, that is while it holds more connections than
    * the backlog. With a backlog of 1 two connections that are never accepted fill it. The fillers connect one after
    * the other, so that the SYN queue never counts as full and no SYN cookies are needed; every connect is bounded.
    * The last filler is the proof: its connect does not complete. Nothing ever accepts on the listener.
    *
    * @param[out] listen_fd receives the listening socket, -1 on an error
    * @param[out] fillers receives the sockets connected or connecting to the listener, to be closed by the caller
    * @return the port of the listener, 0 if its accept queue could not be shown to be full
    */
   int
   ocs_test_full_listener(int &listen_fd, std::vector<int> &fillers) {
      listen_fd = socket(AF_INET, SOCK_STREAM, 0);
      struct sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_addr.s_addr = htonl(INADDR_ANY);
      addr.sin_port = 0;
      socklen_t len = sizeof(addr);
      if (listen_fd < 0 || bind(listen_fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0 ||
          listen(listen_fd, 1) != 0 || getsockname(listen_fd, reinterpret_cast<struct sockaddr *>(&addr), &len) != 0) {
         return 0;
      }
      const int port = ntohs(addr.sin_port);
      for (int i = 0; i < 4; ++i) {
         int fd = -1;
         const bool connected = ocs_test_connect_within(port, 0.5, fd);
         if (fd >= 0) {
            fillers.push_back(fd);
         }
         if (!connected) {
            // the queue is full once a connect hangs after at least one filler got in
            return fd >= 0 && i > 0 ? port : 0;
         }
         // the last ACK of the handshake puts the filler into the accept queue; give a slow softirq a moment
         std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      return 0;
   }
#endif

   /**
    * @brief HAPI-10: cl_com_ignore_timeouts() in the trigger without threads, CL_OPENING and CL_CONNECTING against
    *        CL_ACCEPTING
    *
    * In cl_com_trigger() the timeout branches of CL_OPENING (cl_commlib.cc ~3790) and CL_CONNECTING (~3871) close
    * the connection at once when the ignore timeouts flag is set, the one of CL_ACCEPTING (~3830) compares the time
    * only. A plain TCP service puts an accepted connection into CL_CONNECTING, CL_ACCEPTING is the state of the TLS
    * handshake: the test sets it on an accepted connection itself. The flag is reset before the scenario ends.
    *
    * @return nothing
    */
   void
   test_ignore_timeouts() {
      cl_com_handle_t *server = ocs_test_server("hapi_srv", SERVER_ID);
      if (server == nullptr) {
         ocs::module_test::error("setup", "no server handle");
         return;
      }
      const std::string host = server->local->comp_host;
      const int server_port = ocs_test_port(server);

#if defined(__linux__)
      int listen_fd = -1;
      std::vector<int> fillers;
      const int dead_port = ocs_test_full_listener(listen_fd, fillers);
      cl_com_handle_t *opener = dead_port > 0 ? ocs_test_client("hapi_opener", 21, dead_port) : nullptr;
      int opened = CL_RETVAL_PARAMS;
      if (opener != nullptr) {
         opener->open_connection_timeout = 60;
         opened = cl_commlib_open_connection(opener, host.c_str(), "hapi_dead", SERVER_ID);
      }
      ocs_test_hold(0.3);
      const int stuck = opener != nullptr ? ocs_test_first_state(opener) : -1;
      CHECK(91, "a connect to a listener with a full accept queue hangs: without the ignore timeouts flag the "
                "connection stays in CL_OPENING for 0.3 s of triggers, its open connection timeout is 60 s",
            dead_port > 0 && opener != nullptr && (opened == CL_RETVAL_OK || opened == CL_RETVAL_UNCOMPLETE_WRITE) &&
            stuck == CL_OPENING);
      if (stuck != CL_OPENING) {
         printf("   opener: port %d, open %s, state %d\n", dead_port, ocs::comm::error_text(opened), stuck);
      }
      cl_com_ignore_timeouts(true);
      auto start = std::chrono::steady_clock::now();
      const bool given_up = opener != nullptr && ocs_test_wait([opener]() {
         return ocs_test_connections(opener) == 0;
      }, 3.0);
      const double given_up_seconds = ocs_test_since(start);
      cl_com_ignore_timeouts(false);
      CHECK(92, "current behaviour, not contract: with the ignore timeouts flag the triggers give the CL_OPENING "
                "connection up at once, long before its open connection timeout of 60 s",
            stuck == CL_OPENING && given_up && given_up_seconds < 1.5);
      for (int &fd : fillers) {
         ocs_test_close_fd(fd);
      }
      ocs_test_close_fd(listen_fd);
#endif

      // the open connection timeout is taken when the service accepts (cl_commlib.cc ~4001)
      server->open_connection_timeout = 60;
      int quiet_fd = ocs_test_raw_connect(server_port);
      const bool accepted = quiet_fd >= 0 && ocs_test_wait([server]() {
         return ocs_test_connections(server) == 1;
      }, RECEIVE_SECONDS);
      ocs_test_hold(0.2);
      const int accepted_state = ocs_test_first_state(server);
      CHECK(93, "a client that connects and sends nothing is accepted into CL_CONNECTING, not CL_ACCEPTING, and "
                "without the flag kept for 0.2 s of triggers, its open connection timeout is 60 s",
            accepted && ocs_test_connections(server) == 1 && accepted_state == CL_CONNECTING);
      cl_com_ignore_timeouts(true);
      auto quiet_start = std::chrono::steady_clock::now();
      const bool quiet_closed = ocs_test_wait([server]() { return ocs_test_connections(server) == 0; }, 3.0);
      const double quiet_seconds = ocs_test_since(quiet_start);
      cl_com_ignore_timeouts(false);
      CHECK(94, "current behaviour, not contract: with the flag the triggers close the CL_CONNECTING connection at "
                "once as well, long before its open connection timeout",
            accepted_state == CL_CONNECTING && quiet_closed && quiet_seconds < 1.5);
      ocs_test_close_fd(quiet_fd);

      server->open_connection_timeout = 2;
      int silent_fd = ocs_test_raw_connect(server_port);
      const bool silent_accepted = silent_fd >= 0 && ocs_test_wait([server]() {
         return ocs_test_connections(server) == 1;
      }, RECEIVE_SECONDS);
      const auto accepted_at = std::chrono::steady_clock::now();
      bool forced = false;
      if (silent_accepted) {
         const ocs::comm::ConnectionList::Lock lock = server->connection_list->lock();
         for (ocs::comm::Connection *connection : server->connection_list->connections(lock)) {
            if (connection->connection_state == CL_CONNECTING) {
               // the TLS accept state, nothing to read or to write, so that the timeout branch is taken
               connection->connection_state = CL_ACCEPTING;
               connection->connection_sub_state = CL_COM_ACCEPT_INIT;
               connection->data_write_flag = CL_COM_DATA_NOT_READY;
               forced = true;
            }
         }
      }
      cl_com_ignore_timeouts(true);
      ocs_test_hold(0.5);
      const bool kept = ocs_test_connections(server) == 1 && ocs_test_first_state(server) == CL_ACCEPTING;
      const bool silent_closed = ocs_test_wait([server]() { return ocs_test_connections(server) == 0; }, 5.0);
      const double silent_seconds = ocs_test_since(accepted_at);
      cl_com_ignore_timeouts(false);
      CHECK(95, "current behaviour, not contract: with the flag a connection in CL_ACCEPTING is not given up at "
                "once, it is kept for 0.5 s of triggers",
            forced && kept);
      // the deadline is the second of the accept plus 2, so at least 1 s after the accept
      CHECK(96, "it is closed by its open connection timeout of 2 s, compared in whole seconds: 0.8 to 4 s after "
                "the accept",
            forced && silent_closed && silent_seconds >= 0.8 && silent_seconds < 4.0);
      if (!silent_closed || silent_seconds < 0.8) {
         printf("   CL_ACCEPTING connection closed %d after %.3f s\n", silent_closed ? 1 : 0, silent_seconds);
      }
      ocs_test_close_fd(silent_fd);
   }

   /**
    * @brief Consume the pending wake-ups of the application condition of a handle, with commlib threads
    *
    * The last trigger, the first that finds no wake-up pending, waits the full select timeout of the handle.
    *
    * @param handle the handle, without a message ready for the application
    * @return the number of wake-ups consumed
    */
   int
   ocs_test_consume_wakeups(cl_com_handle_t *handle) {
      int pending = 0;
      while (cl_commlib_trigger(handle, 1) == CL_RETVAL_THREADS_ENABLED && pending < 50) {
         ++pending;
      }
      return pending;
   }

   /**
    * @brief HAPI-11: cl_commlib_trigger(handle, 1) with commlib threads, the parts HAPI-08 leaves out
    *
    * The upper bound of the wait when nothing arrives, and the wake-up of a waiting trigger by a message on an
    * established connection. An idle service is not woken by its read thread: its poll ends with a select timeout,
    * which triggers no condition (cl_commlib.cc ~8034, ~8299).
    *
    * @return nothing
    */
   void
   test_trigger_wait() {
      cl_com_handle_t *idle = ocs_test_server("hapi_idle_srv", SERVER_ID, 1);
      if (idle == nullptr) {
         ocs::module_test::error("setup", "no idle server");
         return;
      }
      ocs_test_consume_wakeups(idle);
      auto start = std::chrono::steady_clock::now();
      const int idle_ret = cl_commlib_trigger(idle, 1);
      const double idle_seconds = ocs_test_since(start);
      printf("   idle trigger returned %s after %.3f s\n", ocs::comm::error_text(idle_ret), idle_seconds);
      CHECK(101, "with threads, an idle server whose pending wake-ups are consumed waits its select timeout of 1 s "
                 "in cl_commlib_trigger(handle, 1), no longer, and returns CL_RETVAL_CONDITION_WAIT_TIMEOUT",
            idle_ret == CL_RETVAL_CONDITION_WAIT_TIMEOUT && idle_seconds >= 0.9 && idle_seconds < 3.0);

      cl_com_handle_t *server = ocs_test_server("hapi_wake_srv", SERVER_ID, 3);
      cl_com_handle_t *client = ocs_test_client("hapi_wake_cli", CLIENT_ID, ocs_test_port(server));
      if (server == nullptr || client == nullptr) {
         ocs::module_test::error("setup", "no server with a select timeout of 3 s or no client");
         return;
      }
      const bool connected = ocs_test_round_trip(client, server);
      const int pending = ocs_test_consume_wakeups(server);
      std::atomic<int> sent{CL_RETVAL_UNKNOWN};
      // taken before the thread starts, so that a late main thread cannot shorten the measured wait
      start = std::chrono::steady_clock::now();
      std::thread sender([client, server, &sent]() {
         std::this_thread::sleep_for(std::chrono::milliseconds(300));
         sent = ocs_test_send(client, server);
      });
      const int woken = cl_commlib_trigger(server, 1);
      const double woken_seconds = ocs_test_since(start);
      const unsigned long ready = ocs_test_ready(server);
      sender.join();
      printf("   %d pending wake-ups consumed, the trigger returned %s after %.3f s with %lu ready\n", pending,
             ocs::comm::error_text(woken), woken_seconds, ready);
      CHECK(102, "on an established connection a message arriving during the wait wakes cl_commlib_trigger(handle, "
                 "1) through the application condition: CL_RETVAL_THREADS_ENABLED after the send 0.3 s into the "
                 "wait, before the select timeout of 3 s, with the message ready",
            connected && sent.load() == CL_RETVAL_OK && woken == CL_RETVAL_THREADS_ENABLED &&
            woken_seconds >= 0.25 && woken_seconds < 2.8 && ready == 1);
   }

   /**
    * @brief Send a short message that asks for an acknowledgement, and get its message id
    * @param from the sending handle
    * @param to the receiving handle
    * @param mat the acknowledge type
    * @param[out] mid receives the message id
    * @return the result of cl_commlib_send_message()
    */
   int
   ocs_test_send_mat(cl_com_handle_t *from, cl_com_handle_t *to, const cl_xml_ack_type_t mat, unsigned long *mid) {
      const std::string text = "hapi ack";
      return cl_commlib_send_message(from, to->local->comp_host.c_str(), to->local->comp_name.c_str(),
                                     to->local->comp_id, mat, ocs::ByteBuffer::copy_of(text.data(), text.size()),
                                     mid, 0, TEST_TAG, false);
   }

   /**
    * @brief Trigger only one handle without waiting until its send list is empty, without commlib threads
    * @param handle the handle
    * @return true if the send list of its first connection became empty within #RECEIVE_SECONDS
    */
   bool
   ocs_test_flush_alone(cl_com_handle_t *handle) {
      const auto start = std::chrono::steady_clock::now();
      while (cl_com_messages_in_send_queue(handle) != 0) {
         if (ocs_test_since(start) > RECEIVE_SECONDS) {
            return false;
         }
         cl_commlib_trigger(handle, 0);
      }
      return true;
   }

   /**
    * @brief HAPI-12: the timeouts of the synchronous receive and of the blocking acknowledge check
    *
    * test_comm_loopback.cc covers the successful paths; this pins the waits and their timeouts. Without threads a
    * blocking call triggers only its own handle, so the peer is moved before the call or not at all.
    *
    * @return nothing
    */
   void
   test_synchronous() {
      const bool threaded = cl_commlib_get_thread_state() != CL_NO_THREAD;
      cl_com_handle_t *server = ocs_test_server("hapi_srv", SERVER_ID);
      cl_com_handle_t *client = ocs_test_client("hapi_cli", CLIENT_ID, ocs_test_port(server));
      if (server == nullptr || client == nullptr) {
         ocs::module_test::error("setup", "no handles");
         return;
      }
      const std::string host = server->local->comp_host;
      const bool connected = ocs_test_round_trip(client, server);

      cl_com_set_synchron_receive_timeout(server, 1);
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;
      auto start = std::chrono::steady_clock::now();
      int ret = cl_commlib_receive_message(server, nullptr, nullptr, 0, true, 0, &message, &sender);
      double seconds = ocs_test_since(start);
      cl_com_free_endpoint(&sender);
      const bool none = message == nullptr;
      if (message != nullptr) {
         cl_com_free_message(&message);
      }
      printf("   synchronous receive returned %s after %.3f s\n", ocs::comm::error_text(ret), seconds);
      // it ends once now.tv_sec > start.tv_sec + timeout (cl_commlib.cc ~6039, ~6238): after 1 to 2 s
      CHECK(111, "a synchronous receive with nothing coming returns CL_RETVAL_SYNC_RECEIVE_TIMEOUT without a message "
                 "after its timeout of 1 s, compared in whole seconds",
            connected && ret == CL_RETVAL_SYNC_RECEIVE_TIMEOUT && none && seconds >= 0.95 && seconds < 4.0);

      cl_com_set_synchron_receive_timeout(server, 5);
      std::atomic<int> sent{CL_RETVAL_UNKNOWN};
      std::thread late_sender;
      unsigned long ready_before = 0;
      // taken before the sender thread starts; without threads it is taken again right before the receive
      start = std::chrono::steady_clock::now();
      if (threaded) {
         late_sender = std::thread([client, server, &sent]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            sent = ocs_test_send(client, server);
         });
      } else {
         // the message waits unread in the socket of the server, which only the receive triggers
         sent = ocs_test_send(client, server);
         ocs_test_flush_alone(client);
         ready_before = ocs_test_ready(server);
         start = std::chrono::steady_clock::now();
      }
      ret = cl_commlib_receive_message(server, nullptr, nullptr, 0, true, 0, &message, &sender);
      seconds = ocs_test_since(start);
      if (late_sender.joinable()) {
         late_sender.join();
      }
      cl_com_free_endpoint(&sender);
      const bool tagged = message != nullptr && message->message_tag == TEST_TAG;
      if (message != nullptr) {
         cl_com_free_message(&message);
      }
      CHECK(112, "a synchronous receive with a timeout of 5 s returns a message that comes earlier at once: with "
                 "threads one sent 0.3 s into the wait, without threads one unread in the socket, as the receive "
                 "triggers its handle",
            sent.load() == CL_RETVAL_OK && ret == CL_RETVAL_OK && tagged && seconds < 2.0 &&
            (threaded ? seconds >= 0.25 : ready_before == 0));

      // a safety net only: a missing acknowledgement ends the blocking check after 5 s instead of 60 s
      client->acknowledge_timeout = 5;
      unsigned long mid = 0;
      const int acked_sent = ocs_test_send_mat(client, server, CL_MIH_MAT_ACK, &mid);
      bool arrived = true;
      if (!threaded) {
         // the server reads the message and queues the acknowledgement; triggered alone it writes the
         // acknowledgement, which the client reads in the blocking check
         arrived = ocs_test_wait([server]() { return ocs_test_ready(server) == 1; }, RECEIVE_SECONDS) &&
                   ocs_test_flush_alone(server);
      }
      start = std::chrono::steady_clock::now();
      ret = cl_commlib_check_for_ack(client, host.c_str(), "hapi_srv", SERVER_ID, mid, true);
      seconds = ocs_test_since(start);
      const unsigned long unread = ocs_test_ready(server);
      printf("   blocking acknowledge check returned %s after %.3f s, %lu unread at the peer\n",
             ocs::comm::error_text(ret), seconds, unread);
      CHECK(113, "a blocking cl_commlib_check_for_ack() returns CL_RETVAL_OK once the peer acknowledged a "
                 "CL_MIH_MAT_ACK message; current behaviour: the peer's commlib acknowledges on arrival "
                 "(CL_DO_SEND_ACK_AT_COMMLIB_LAYER), the application of the peer has not received it",
            acked_sent == CL_RETVAL_OK && mid != 0 && arrived && ret == CL_RETVAL_OK && seconds < 5.0 && unread == 1);
      const bool drained = ocs_test_receive(server);

      // without threads the untriggered server never reads an acknowledged message, with threads its read
      // thread does; a CL_MIH_MAT_SYNC message is read and never acknowledged: only CL_MIH_MAT_ACK gets
      // send_ack_message() (cl_commlib.cc ~4454, ~5969)
      client->acknowledge_timeout = 2;
      const cl_xml_ack_type_t mat = threaded ? CL_MIH_MAT_SYNC : CL_MIH_MAT_ACK;
      mid = 0;
      start = std::chrono::steady_clock::now();
      const int lost_sent = ocs_test_send_mat(client, server, mat, &mid);
      ret = cl_commlib_check_for_ack(client, host.c_str(), "hapi_srv", SERVER_ID, mid, true);
      seconds = ocs_test_since(start);
      printf("   blocking acknowledge check of a message never acknowledged returned %s after %.3f s\n",
             ocs::comm::error_text(ret), seconds);
      // the message is dropped once its send second plus the acknowledge timeout is reached (cl_commlib.cc ~4809),
      // at least 1 s after the send
      CHECK(114, "a blocking cl_commlib_check_for_ack() for a message that is never acknowledged returns "
                 "CL_RETVAL_MESSAGE_ACK_ERROR once the acknowledge timeout of 2 s, compared in whole seconds, "
                 "dropped the message: 0.95 to 5 s after the send",
            drained && lost_sent == CL_RETVAL_OK && mid != 0 && ret == CL_RETVAL_MESSAGE_ACK_ERROR &&
            seconds >= 0.95 && seconds < 5.0);
      // without threads the message still waits unread in the socket of the untriggered peer; triggered now, the
      // peer reads it and sends its acknowledgement late. With threads the peer read the message long ago.
      const unsigned long unread_before = ocs_test_ready(server);
      const bool read_now = ocs_test_wait([server]() { return ocs_test_ready(server) == 1; }, RECEIVE_SECONDS);
      ocs_test_hold(0.3);
      const int after = cl_commlib_check_for_ack(client, host.c_str(), "hapi_srv", SERVER_ID, mid, false);
      CHECK(115, "the reason: without threads the untriggered peer had not read the CL_MIH_MAT_ACK message, it reads "
                 "it once triggered; with threads, current behaviour, the peer has the CL_MIH_MAT_SYNC message ready "
                 "and never acknowledges it; either way the dropped message stays dropped "
                 "(CL_RETVAL_MESSAGE_ACK_ERROR without blocking)",
            (threaded || unread_before == 0) && read_now && after == CL_RETVAL_MESSAGE_ACK_ERROR);
   }

   /**
    * @brief Wrap a scenario body in a cl_com_setup_commlib() / cl_com_cleanup_commlib() cycle
    *
    * The handles the body left live are shut down before the cleanup; the clock offset and the ignore timeouts flag
    * are reset before.
    *
    * @param mode the thread mode
    * @param body the body
    * @return the wrapped body
    */
   std::function<void()>
   ocs_test_in_commlib(const cl_thread_mode_t mode, void (*body)()) {
      return [mode, body]() {
         if (cl_com_setup_commlib(mode) != CL_RETVAL_OK) {
            ocs::module_test::error("setup", "cl_com_setup_commlib() failed");
            return;
         }
         body();
         clock_offset = 0;
         cl_com_ignore_timeouts(false);
         ocs_test_shutdown_all();
         cl_com_cleanup_commlib();
      };
   }
} // namespace

/**
 * @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   // a writer whose peer went away gets EPIPE instead of being killed, as in the daemons
   signal(SIGPIPE, SIG_IGN);

   std::vector<ocs::module_test::Scenario> scenarios;
   for (const cl_thread_mode_t mode : {CL_NO_THREAD, CL_RW_THREAD}) {
      const std::string suffix = mode == CL_RW_THREAD ? "/rw" : "/no";
      scenarios.push_back({"HAPI-01" + suffix, "cl_com_get_handle() (CS-3788)",
                           "a handle is found by name and id, id 0 finds the first handle of a name, a duplicate is "
                           "refused, a handle is not found after its shutdown",
                           {"create two client handles of one name", "look them up by name and id, id 0 and unknown "
                            "names", "create a duplicate and a service with id 0", "shut down, create again, shut "
                            "down all"},
                           "every lookup finds the expected handle or nothing", {}, {1, 2, 3, 4, 5, 6, 7},
                           ocs_test_in_commlib(mode, test_get_handle)});
   }
   scenarios.push_back({"HAPI-02", "connection limit of a service (CS-3788)",
                        "CL_ON_MAX_COUNT_DISABLE_ACCEPT stops accepting at the limit; CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_"
                        "CLIENTS closes an auto-close client, sparing the connection of the last received message",
                        {"limit a server to two connections, connect two clients, disable accept",
                         "connect a third client", "close the first connection", "reset the close mode",
                         "limit a second server, connect two auto-close clients, close auto-close clients"},
                        "the third client waits until a connection is closed; the auto-close client x is closed, y "
                        "stays", {}, {11, 12, 13, 14, 15, 16},
                        ocs_test_in_commlib(CL_NO_THREAD, test_max_connections)});
   scenarios.push_back({"HAPI-03", "handle statistics (CS-3788)",
                        "cl_com_get_actual_statistic_data() reports connections, unread and unsent messages and the "
                        "status of the application",
                        {"set a status function", "send four messages, receive one",
                         "get the statistics with and without status function and of the client",
                         "call with invalid arguments"},
                        "the counts and the status are as described, the byte counters 0", {},
                        {21, 22, 23, 24, 25, 26, 27}, ocs_test_in_commlib(CL_NO_THREAD, test_statistics)});
   scenarios.push_back({"HAPI-04", "last message time and connect time (CS-3788)",
                        "cl_commlib_get_last_message_time() follows the received messages of an endpoint, "
                        "cl_commlib_get_connect_time() reports the connect",
                        {"ask before any message", "exchange a message, ask", "exchange another a second later, ask",
                         "ask for the connect time", "ask for unknown endpoints and with invalid arguments"},
                        "the times lie within the exchanges and advance; the codes are as described", {},
                        {31, 32, 33, 34, 35, 36}, ocs_test_in_commlib(CL_NO_THREAD, test_times)});
   scenarios.push_back({"HAPI-05", "handle parameters (CS-3788)",
                        "the heard-from timeout and the endpoint life time, commlib parameters, the descriptors of a "
                        "handle, the send queue count, the auto close mode and invalid arguments",
                        {"set HEARD_FROM_TIMEOUT, sweep the endpoint list", "set a commlib parameter",
                         "get the descriptors", "send to an untriggered server, count, trigger",
                         "set the auto close mode", "call setters with invalid arguments"},
                        "every value and code is as described", {}, {41, 42, 43, 44, 45, 46, 47, 48, 49, 50},
                        ocs_test_in_commlib(CL_NO_THREAD, test_parameters)});
   scenarios.push_back({"HAPI-06", "shutdown of a handle (CS-3788)",
                        "a shutdown returning for messages keeps the deadline of its first call and stops returning "
                        "once the connection timed out; a silent peer holds the shutdown until the deadline, with zero "
                        "timeouts it returns at once (CS-3194)",
                        {"shut down returning for messages twice, let the connection time out, shut down again",
                         "shut down with a silent peer while another thread looks up a handle",
                         "shut down with zero timeouts", "use a bystander pair"},
                        "the codes, the deadline and the durations are as described", {},
                        {51, 52, 53, 54, 55, 56, 57, 58}, ocs_test_in_commlib(CL_RW_THREAD, test_shutdown)});
   std::vector<int> debug_checks{61, 62};
#if defined(__linux__)
   debug_checks.insert(debug_checks.end(), {63, 64, 65, 66});
#endif
   scenarios.push_back({"HAPI-07", "application debug lines (CS-3788)",
                        "cl_com_application_debug() queues a line only in the modes for application lines; a debug "
                        "client receives it, and without a debug client the mode is switched off",
                        {"call it in the modes OFF, MSG and APP", "connect a debug client from a faked reserved port",
                         "send a line", "disconnect the debug client, send a line"},
                        "the codes, the line format and the delivery are as described", {}, debug_checks,
                        ocs_test_in_commlib(CL_NO_THREAD, test_application_debug)});
   scenarios.push_back({"HAPI-08", "commlib cleanup with live handles and trigger codes (CS-3788)",
                        "cl_commlib_trigger() codes without and with threads; cl_com_cleanup_commlib() shuts down the "
                        "live handles, and the commlib can be set up again",
                        {"trigger an idle server without threads", "trigger with threads with and without a message",
                         "clean up with three live handles", "set up again, create a handle"},
                        "every code is as described, no handle is left", {}, {71, 72, 73, 74, 75, 76, 77},
                        test_cleanup_and_trigger});
   for (const cl_thread_mode_t mode : {CL_NO_THREAD, CL_RW_THREAD}) {
      const std::string suffix = mode == CL_RW_THREAD ? "/rw" : "/no";
      scenarios.push_back({"HAPI-09" + suffix, "message timeout (CS-3788)",
                           "an unread message is discarded after the message timeout by the queue cleanup, which runs "
                           "at most once a minute",
                           {"set a message timeout of 5 s, leave a message unread", "move the clock 70 s",
                            "leave a second message unread, move the clock 30 s further, then 31 s more",
                            "exchange a message"},
                           "the messages are discarded only when the cleanup runs, the connection stays usable", {},
                           {81, 82, 83, 84, 85}, ocs_test_in_commlib(mode, test_message_timeout)});
   }
   std::vector<int> ignore_checks;
#if defined(__linux__)
   ignore_checks.insert(ignore_checks.end(), {91, 92});
#endif
   ignore_checks.insert(ignore_checks.end(), {93, 94, 95, 96});
   scenarios.push_back({"HAPI-10", "ignored timeouts in the trigger without threads (CS-3788)",
                        "with cl_com_ignore_timeouts(true) cl_com_trigger() gives connections in CL_OPENING and "
                        "CL_CONNECTING up at once, a connection in CL_ACCEPTING only at its open connection timeout",
                        {"connect to a listener with a full accept queue, set the flag", "connect a silent client, "
                         "set the flag", "connect another silent client, set it to CL_ACCEPTING, set the flag"},
                        "the opening and the connecting connection are closed at once, the accepting one 0.8 to 4 s "
                        "after the accept, by its open connection timeout of 2 s", {}, ignore_checks,
                        ocs_test_in_commlib(CL_NO_THREAD, test_ignore_timeouts)});
   scenarios.push_back({"HAPI-11", "trigger with threads: upper bound and wake-up (CS-3788)",
                        "cl_commlib_trigger(handle, 1) with threads waits at most the select timeout, and a message "
                        "on an established connection wakes it",
                        {"consume the wake-ups of an idle server, trigger", "connect a client to a second server, "
                         "consume its wake-ups, trigger while the client sends"},
                        "the idle trigger returns after the select timeout, the waiting one when the message arrives",
                        {}, {101, 102}, ocs_test_in_commlib(CL_RW_THREAD, test_trigger_wait)});
   for (const cl_thread_mode_t mode : {CL_NO_THREAD, CL_RW_THREAD}) {
      const std::string suffix = mode == CL_RW_THREAD ? "/rw" : "/no";
      scenarios.push_back({"HAPI-12" + suffix, "synchronous receive and blocking acknowledge check (CS-3788)",
                           "a synchronous receive ends at its timeout or with an earlier message; a blocking "
                           "cl_commlib_check_for_ack() ends with the acknowledgement or at the acknowledge timeout",
                           {"receive synchronously with nothing coming", "receive synchronously with a message "
                            "coming", "send with CL_MIH_MAT_ACK, check blocking",
                            "send a message that is never acknowledged, check blocking"},
                           "the codes and the durations are as described", {}, {111, 112, 113, 114, 115},
                           ocs_test_in_commlib(mode, test_synchronous)});
   }
   return ocs::module_test::run(argc, argv, scenarios);
}
