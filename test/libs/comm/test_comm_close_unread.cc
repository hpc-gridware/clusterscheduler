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
 * @brief Module test: a message received on a connection that closes is not lost (CS-3627)
 *
 * A client that ends after SIGINT or SIGTERM ignores the commlib timeouts and closes its connection once the
 * connection close message (CCM) is written, without waiting for the close response (CCRM). Until CS-3627 the
 * peer deleted the messages of such a connection which its application had not taken yet: whether a completely
 * received request was processed depended on the application taking it within milliseconds. Now the messages a
 * closing connection has received completely stay ready for the application, in their order, also relative to a
 * new connection of the same endpoint, until the application takes them or the message timeout of the handle
 * discards them.
 *
 * The client side runs in both thread modes: CL_NO_THREAD, which most clients use, and CL_RW_THREAD, which DRMAA
 * uses. It does not wait for the CCRM (cl_com_set_wait_for_ccrm_ignored_timeouts() is not set), and the server
 * application takes the messages only after a delay far above every wait of the client.
 *
 * The flag that makes the commlib ignore timeouts belongs to the process, so the server runs in a child process
 * with commlib threads, like sge_qmaster. The parent tells it through a pipe what to do and learns through a second
 * pipe what it received. The test binary defines gettimeofday(), so that the server can move the clock of the
 * commlib forward past the message timeout of its handle.
 */

#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <ctime>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/ocs_Message.h"
#include "comm/ocs_ConnectionList.h"
#include "uti/ocs_ByteBuffer.h"

#include "ocs_module_test.h"

namespace {
   /** @brief Seconds the commlib clock of this process is ahead of the real one; only the server moves it */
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
   timespec now{};
   if (clock_gettime(CLOCK_REALTIME, &now) != 0) {
      return -1;
   }
   tv->tv_sec = now.tv_sec + clock_offset.load(std::memory_order_relaxed);
   tv->tv_usec = static_cast<decltype(tv->tv_usec)>(now.tv_nsec / 1000);
   return 0;
}

namespace {
   constexpr unsigned long SERVER_ID = 1;    ///< component id of the server handle
   constexpr unsigned long CLIENT_ID = 1;    ///< component id of the client handles, the same for all of them
   constexpr int TAKE_DELAY_MS = 4000;       ///< how long the server application waits before it receives
   constexpr int RECEIVE_MS = 3000;          ///< how long the server application tries to receive
   constexpr int UNCONNECTED_WAIT_MS = 10000; ///< how long the server waits for a closed client to be removed
   constexpr int SETTLE_MS = 20000;          ///< the longest the server waits for its service thread to sweep
   constexpr double SHUTDOWN_BOUND = 5.0;    ///< the longest a client shutdown may take, in seconds
   constexpr std::size_t MAX_TAGS = 4;       ///< the most messages one command reports

   /** @brief What the parent asks the server process to do */
   struct ServerCommand {
      char what;          ///< 'R' receive after delay_ms, 'T' let the message time out after delay_ms,
                          ///< 'W' wait up to delay_ms until no client is connected, 'S' send a message with
                          ///< tag expected to the client, 'Y' send one and wait for its response, 'A' receive up
                          ///< to expected messages and answer each with its tag + 100, 'Q' quit
      int delay_ms;       ///< see what
      int expected;       ///< 'R': how many messages to receive at most
   };

   /** @brief What the server process reports for a command */
   struct ServerAnswer {
      int count{0};                                ///< how many messages the server application received
      std::array<unsigned long, MAX_TAGS> tags{};  ///< their tags, in the order they were received
      unsigned long ready_after{0};                ///< messages still counted as ready afterwards
      std::size_t carriers_after{0};               ///< carriers of closed connections left afterwards
      unsigned long ready_before{0};               ///< 'R', 'T': messages counted as ready before receiving
      std::size_t carriers_before{0};              ///< 'R', 'T': carriers before receiving
      int receive_ret{CL_RETVAL_OK};               ///< 'Y': what the receive of the response returned
   };

   int server_port = 0;  ///< the service port of the server process
   int to_server = -1;   ///< write end of the command pipe
   int from_server = -1; ///< read end of the answer pipe

   /**
    * @brief Read exactly one object from a pipe
    * @param fd the read end
    * @param data where the bytes go
    * @param size how many bytes
    * @return true if all bytes were read
    */
   bool
   ocs_test_read_all(const int fd, void *data, const size_t size) {
      auto *bytes = static_cast<char *>(data);
      size_t done = 0;
      while (done < size) {
         const ssize_t got = read(fd, bytes + done, size - done);
         if (got <= 0) {
            return false;
         }
         done += static_cast<size_t>(got);
      }
      return true;
   }

   /**
    * @brief Write exactly one object to a pipe
    * @param fd the write end
    * @param data the bytes
    * @param size how many bytes
    * @return true if all bytes were written
    */
   bool
   ocs_test_write_all(const int fd, const void *data, const size_t size) {
      const auto *bytes = static_cast<const char *>(data);
      size_t done = 0;
      while (done < size) {
         const ssize_t put = write(fd, bytes + done, size - done);
         if (put <= 0) {
            return false;
         }
         done += static_cast<size_t>(put);
      }
      return true;
   }

   /**
    * @brief Receive messages on a handle for a while, up to a number of them
    * @param handle the receiving handle
    * @param milliseconds how long to try
    * @param expected the most messages to receive
    * @param[out] answer gets the count and the tags of the received messages
    * @return nothing
    */
   void
   ocs_test_receive(cl_com_handle_t *handle, const int milliseconds, const int expected, ServerAnswer *answer) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
      while (answer->count < expected && std::chrono::steady_clock::now() < end) {
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         if (message != nullptr) {
            if (answer->count < static_cast<int>(MAX_TAGS)) {
               answer->tags[answer->count] = message->message_tag;
            }
            answer->count++;
            cl_com_free_message(&message);
         } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
         }
      }
   }

   /**
    * @brief The number of messages a handle counts as ready for the application
    * @param handle the handle
    * @return the count, read under the messages ready mutex
    */
   unsigned long
   ocs_test_ready_count(cl_com_handle_t *handle) {
      pthread_mutex_lock(&handle->messages_ready_mutex);
      const unsigned long count = handle->messages_ready_for_read;
      pthread_mutex_unlock(&handle->messages_ready_mutex);
      return count;
   }

   /**
    * @brief Wait until the service thread of a handle released what taken or discarded messages kept
    * @param handle the handle
    * @param milliseconds how long to wait at most
    * @return nothing; the caller reads the counts afterwards
    */
   void
   ocs_test_wait_settled(cl_com_handle_t *handle, const int milliseconds) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
      while ((ocs_test_ready_count(handle) != 0 || handle->parked_connection_count.load() != 0) &&
             std::chrono::steady_clock::now() < end) {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
   }

   /**
    * @brief Wait until a handle has no connection left
    * @param handle the handle
    * @param milliseconds how long to wait at most
    * @return the number of connections left
    */
   int
   ocs_test_wait_unconnected(cl_com_handle_t *handle, const int milliseconds) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
      while (true) {
         std::size_t left = 0;
         {
            const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
            left = handle->connection_list->size(lock);
         }
         if (left == 0 || std::chrono::steady_clock::now() >= end) {
            return static_cast<int>(left);
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
   }

   /**
    * @brief The server process: provide the service and handle the commands of the parent until 'Q'
    * @param commands read end of the command pipe
    * @param answers write end of the answer pipe; gets the port first, then one ServerAnswer per command
    * @return the exit status of the child
    */
   int
   ocs_test_server_process(const int commands, const int answers) {
      signal(SIGPIPE, SIG_IGN);
      int port = 0;
      cl_com_handle_t *server = nullptr;
      if (cl_com_setup_commlib(CL_RW_THREAD) == CL_RETVAL_OK) {
         int error = CL_RETVAL_OK;
         server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "server",
                                       SERVER_ID, 0, 100000);
         if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK) {
            port = 0;
         }
      }
      if (!ocs_test_write_all(answers, &port, sizeof(port)) || port <= 0) {
         return 1;
      }
      ServerCommand command{};
      while (ocs_test_read_all(commands, &command, sizeof(command)) && command.what != 'Q') {
         ServerAnswer answer;
         if (command.what == 'W') {
            answer.count = ocs_test_wait_unconnected(server, command.delay_ms);
            ocs_test_write_all(answers, &answer, sizeof(answer));
            continue;
         }
         if (command.what == 'S') {
            ocs::ByteBuffer payload;
            payload.resize(64);
            const int ret = cl_commlib_send_message(server, server->local->comp_host.c_str(), "client", CLIENT_ID,
                                                    CL_MIH_MAT_NAK, std::move(payload), nullptr, 0,
                                                    static_cast<unsigned long>(command.expected), false);
            answer.count = ret == CL_RETVAL_OK ? 1 : 0;
            ocs_test_write_all(answers, &answer, sizeof(answer));
            continue;
         }
         if (command.what == 'Y') {
            unsigned long mid = 0;
            answer.receive_ret = cl_commlib_send_message(server, server->local->comp_host.c_str(), "client",
                                                         CLIENT_ID, CL_MIH_MAT_NAK, ocs::ByteBuffer::copy_of("y", 1),
                                                         &mid, 0, static_cast<unsigned long>(command.expected),
                                                         false);
            const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(RECEIVE_MS);
            while (answer.receive_ret == CL_RETVAL_OK && answer.count == 0 &&
                   std::chrono::steady_clock::now() < end) {
               cl_com_message_t *message = nullptr;
               cl_com_endpoint_t *sender = nullptr;
               const int ret = cl_commlib_receive_message(server, nullptr, nullptr, 0, false, mid, &message, &sender);
               cl_com_free_endpoint(&sender);
               if (message != nullptr) {
                  answer.tags[0] = message->message_tag;
                  answer.count = 1;
                  cl_com_free_message(&message);
               } else if (ret != CL_RETVAL_NO_MESSAGE && ret != CL_RETVAL_OK) {
                  answer.receive_ret = ret;
               }
            }
            ocs_test_write_all(answers, &answer, sizeof(answer));
            continue;
         }
         if (command.what == 'A') {
            const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(RECEIVE_MS);
            int received = 0;
            while (received < command.expected && std::chrono::steady_clock::now() < end) {
               cl_com_message_t *message = nullptr;
               cl_com_endpoint_t *sender = nullptr;
               cl_commlib_receive_message(server, nullptr, nullptr, 0, false, 0, &message, &sender);
               if (message != nullptr && sender != nullptr) {
                  if (received < static_cast<int>(MAX_TAGS)) {
                     answer.tags[received] = message->message_tag;
                  }
                  received++;
                  // the answer to the message of the closed connection is dropped by the commlib (CS-3627)
                  if (cl_commlib_send_message(server, sender->comp_host.c_str(), sender->comp_name.c_str(),
                                              sender->comp_id, CL_MIH_MAT_NAK, ocs::ByteBuffer::copy_of("a", 1),
                                              nullptr, message->message_id, message->message_tag + 100,
                                              false) == CL_RETVAL_OK) {
                     answer.count++;
                  }
               } else {
                  std::this_thread::sleep_for(std::chrono::milliseconds(1));
               }
               cl_com_free_endpoint(&sender);
               cl_com_free_message(&message);
            }
            ocs_test_write_all(answers, &answer, sizeof(answer));
            continue;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(command.delay_ms));
         answer.ready_before = ocs_test_ready_count(server);
         answer.carriers_before = server->parked_connection_count.load();
         if (command.what == 'T') {
            // move the commlib clock past the message timeout and the minute between two sweeps, then wait for
            // the sweep of the service thread; the clock is not moved back, so this is the last command that
            // receives
            clock_offset.store(server->message_timeout + 120, std::memory_order_relaxed);
            const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(SETTLE_MS);
            while (ocs_test_ready_count(server) != 0 && std::chrono::steady_clock::now() < end) {
               std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            ocs_test_receive(server, 100, 1, &answer);
         } else {
            ocs_test_receive(server, RECEIVE_MS, command.expected, &answer);
         }
         // wait until the service thread released what the taken or discarded messages kept
         ocs_test_wait_settled(server, SETTLE_MS);
         answer.ready_after = ocs_test_ready_count(server);
         answer.carriers_after = server->parked_connection_count.load();
         ocs_test_write_all(answers, &answer, sizeof(answer));
      }
      cl_commlib_shutdown_handle(server, false);
      cl_com_cleanup_commlib();
      return 0;
   }

   /**
    * @brief Send one message from a new client handle, then shut it down with ignored timeouts
    *
    * The client does not wait for the CCRM, so its connection is closed as soon as the CCM is written. The commlib
    * of the client side must be set up.
    *
    * @param mode the thread mode of the client side
    * @param tag the tag of the message
    * @param[out] shutdown_seconds how long the shutdown of the client took
    * @param ack_tag if not 0, a message with this tag that asks for an acknowledge (#CL_MIH_MAT_ACK) is sent first
    * @param sync_tag if not 0, a message with this tag that asks for a synchronous acknowledge (#CL_MIH_MAT_SYNC)
    *        is sent next
    * @return true if the client handle could be set up and the messages were sent
    */
   bool
   ocs_test_send_and_close(const cl_thread_mode_t mode, const unsigned long tag, double *shutdown_seconds,
                           const unsigned long ack_tag = 0, const unsigned long sync_tag = 0) {
      *shutdown_seconds = -1.0;
      // the select timeout of a GDI client handle: 1 s
      int error = CL_RETVAL_OK;
      cl_com_handle_t *client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, server_port,
                                                     CL_TCP_DEFAULT, "client", CLIENT_ID, 1, 0);
      if (client == nullptr) {
         printf("   no client handle: %s\n", ocs::comm::error_text(error));
         return false;
      }

      int ret = CL_RETVAL_OK;
      if (ack_tag != 0) {
         // the client does not wait for the acknowledge, it ends before the server application took the message
         ret = cl_commlib_send_message(client, client->local->comp_host.c_str(), "server", SERVER_ID, CL_MIH_MAT_ACK,
                                       ocs::ByteBuffer::copy_of("ack", 3), nullptr, 0, ack_tag, false);
      }
      if (ret == CL_RETVAL_OK && sync_tag != 0) {
         ret = cl_commlib_send_message(client, client->local->comp_host.c_str(), "server", SERVER_ID, CL_MIH_MAT_SYNC,
                                       ocs::ByteBuffer::copy_of("sync", 4), nullptr, 0, sync_tag, false);
      }
      if (ret == CL_RETVAL_OK) {
         ocs::ByteBuffer payload;
         payload.resize(64);
         ret = cl_commlib_send_message(client, client->local->comp_host.c_str(), "server", SERVER_ID,
                                       CL_MIH_MAT_NAK, std::move(payload), nullptr, 0, tag, false);
      }
      if (ret != CL_RETVAL_OK) {
         printf("   send returned %s\n", ocs::comm::error_text(ret));
         cl_commlib_shutdown_handle(client, false);
         return false;
      }
      // the message is in the receive list of the server before the shutdown starts; without commlib threads
      // the client moves the data only when it is triggered
      const auto written = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
      while (std::chrono::steady_clock::now() < written) {
         if (mode == CL_NO_THREAD) {
            cl_commlib_trigger(client, 0);
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }

      cl_com_ignore_timeouts(true);
      const auto start = std::chrono::steady_clock::now();
      cl_commlib_shutdown_handle(client, false);
      const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
      cl_com_ignore_timeouts(false);
      *shutdown_seconds = took.count();
      printf("   the shutdown of the client with tag %lu took %.2f s\n", tag, *shutdown_seconds);
      return true;
   }

   /**
    * @brief Wait until the server removed every client connection
    * @return true if it did within #UNCONNECTED_WAIT_MS
    */
   bool
   ocs_test_wait_server_unconnected() {
      const ServerCommand wait{'W', UNCONNECTED_WAIT_MS, 0};
      ServerAnswer left;
      if (!ocs_test_write_all(to_server, &wait, sizeof(wait)) ||
          !ocs_test_read_all(from_server, &left, sizeof(left)) || left.count != 0) {
         printf("   the server still has %d connection(s)\n", left.count);
         return false;
      }
      return true;
   }

   /**
    * @brief Run clients one after the other, each sending one message and closing, then ask the server
    * @param mode the thread mode of the client side
    * @param tags the tags of the messages, one client each, at most #MAX_TAGS
    * @param command what the server does with the messages
    * @param[out] answer what the server reported
    * @param[out] max_shutdown_seconds the longest shutdown of a client
    * @return true if every client sent its message and the server answered
    */
   bool
   ocs_test_clients_then_server(const cl_thread_mode_t mode, const std::vector<unsigned long> &tags,
                                const ServerCommand command, ServerAnswer *answer, double *max_shutdown_seconds) {
      *max_shutdown_seconds = -1.0;
      if (cl_com_setup_commlib(mode) != CL_RETVAL_OK) {
         printf("   cl_com_setup_commlib() failed\n");
         return false;
      }
      bool sent = true;
      for (std::size_t i = 0; i < tags.size(); i++) {
         double took = -1.0;
         sent = sent && ocs_test_send_and_close(mode, tags[i], &took);
         if (took > *max_shutdown_seconds) {
            *max_shutdown_seconds = took;
         }
         // the server refuses a second connection of the same endpoint as not unique while it still has the
         // first one, so the next client connects only once the server removed the connection of this one; after
         // the last one the server is asked only once its connection is removed, too
         sent = sent && ocs_test_wait_server_unconnected();
      }
      cl_com_cleanup_commlib();
      if (!ocs_test_write_all(to_server, &command, sizeof(command)) ||
          !ocs_test_read_all(from_server, answer, sizeof(*answer))) {
         return false;
      }
      printf("   the server received %d message(s), tags", answer->count);
      for (int i = 0; i < answer->count && i < static_cast<int>(MAX_TAGS); i++) {
         printf(" %lu", answer->tags[i]);
      }
      printf(", before %lu ready in %zu carrier(s), after %lu ready in %zu carrier(s)\n", answer->ready_before,
             answer->carriers_before, answer->ready_after, answer->carriers_after);
      return sent;
   }
} // namespace

/**
 * @brief The server takes a message whose connection closed long before
 * @param mode the thread mode of the client side
 * @param first_check the id of the first of the three CHECKs this run records
 * @return nothing; CHECK records the results
 */
static void
ocs_test_message_survives_close(const cl_thread_mode_t mode, const int first_check) {
   ServerAnswer answer;
   double took = -1.0;
   const bool ok = ocs_test_clients_then_server(mode, {11}, {'R', TAKE_DELAY_MS, 1}, &answer, &took);
   CHECK(first_check, "the client closed its connection without waiting for the server application",
         ok && took >= 0.0 && took < SHUTDOWN_BOUND);
   CHECK(first_check + 1, "the server application receives the message after its connection was closed and removed",
         ok && answer.carriers_before == 1 && answer.ready_before == 1 && answer.count == 1 && answer.tags[0] == 11);
   CHECK(first_check + 2, "no message is counted as ready and no carrier is left after the application took it",
         ok && answer.ready_after == 0 && answer.carriers_after == 0);
}

/**
 * @brief Messages of a closed connection come before those of the next connection of the same endpoint
 * @param mode the thread mode of the client side
 * @param first_check the id of the first of the two CHECKs this run records
 * @return nothing; CHECK records the results
 */
static void
ocs_test_order_across_reconnect(const cl_thread_mode_t mode, const int first_check) {
   ServerAnswer answer;
   double took = -1.0;
   const bool ok = ocs_test_clients_then_server(mode, {21, 22, 23}, {'R', TAKE_DELAY_MS, 3}, &answer, &took);
   CHECK(first_check, "the server application receives the messages of three removed connections of one endpoint",
         ok && answer.carriers_before == 3 && answer.count == 3);
   CHECK(first_check + 1, "the messages come in the order they were sent, no carrier is left afterwards",
         ok && answer.count == 3 && answer.tags[0] == 21 && answer.tags[1] == 22 && answer.tags[2] == 23 &&
         answer.carriers_after == 0);
}

/**
 * @brief Trigger a handle without commlib threads for a while
 * @param handle the handle
 * @param milliseconds how long
 * @return nothing
 */
static void
ocs_test_trigger_for(cl_com_handle_t *handle, const int milliseconds) {
   const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
   while (std::chrono::steady_clock::now() < end) {
      cl_commlib_trigger(handle, 0);
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
   }
}

/**
 * @brief A client answers a message of the server, sends a request and closes without waiting for the CCRM
 *
 * The client sends request 50 to connect, takes the message the server sends it, answers it with response 51 and
 * sends request 52. The commlib of the client side runs without threads; it is set up and cleaned up here.
 *
 * @return true if every step worked
 */
static bool
ocs_test_answer_and_close() {
   if (cl_com_setup_commlib(CL_NO_THREAD) != CL_RETVAL_OK) {
      printf("   cl_com_setup_commlib() failed\n");
      return false;
   }
   int error = CL_RETVAL_OK;
   cl_com_handle_t *client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, server_port,
                                                  CL_TCP_DEFAULT, "client", CLIENT_ID, 1, 0);
   if (client == nullptr) {
      printf("   no client handle: %s\n", ocs::comm::error_text(error));
      cl_com_cleanup_commlib();
      return false;
   }
   const std::string server_host = client->local->comp_host;

   // request 50 opens the connection, then the server sends its message over it
   bool ok = cl_commlib_send_message(client, server_host.c_str(), "server", SERVER_ID, CL_MIH_MAT_NAK,
                                     ocs::ByteBuffer::copy_of("request", 7), nullptr, 0, 50, false) == CL_RETVAL_OK;
   ocs_test_trigger_for(client, 200);
   const ServerCommand send_one{'S', 0, 60};
   ServerAnswer sent;
   ok = ok && ocs_test_write_all(to_server, &send_one, sizeof(send_one)) &&
        ocs_test_read_all(from_server, &sent, sizeof(sent)) && sent.count == 1;

   // take the message of the server and answer it
   unsigned long request_id = 0;
   const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(RECEIVE_MS);
   while (ok && request_id == 0 && std::chrono::steady_clock::now() < end) {
      cl_commlib_trigger(client, 0);
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;
      cl_commlib_receive_message(client, nullptr, nullptr, 0, false, 0, &message, &sender);
      cl_com_free_endpoint(&sender);
      if (message != nullptr) {
         request_id = message->message_id;
         cl_com_free_message(&message);
      } else {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
   }
   ok = ok && request_id != 0;
   ok = ok && cl_commlib_send_message(client, server_host.c_str(), "server", SERVER_ID, CL_MIH_MAT_NAK,
                                      ocs::ByteBuffer::copy_of("response", 8), nullptr, request_id, 51,
                                      false) == CL_RETVAL_OK;
   ok = ok && cl_commlib_send_message(client, server_host.c_str(), "server", SERVER_ID, CL_MIH_MAT_NAK,
                                      ocs::ByteBuffer::copy_of("request", 7), nullptr, 0, 52, false) == CL_RETVAL_OK;
   ocs_test_trigger_for(client, 200);
   printf("   the client answered message id %lu of the server: %s\n", request_id, ok ? "yes" : "no");

   cl_com_ignore_timeouts(true);
   cl_commlib_shutdown_handle(client, false);
   cl_com_ignore_timeouts(false);
   cl_com_cleanup_commlib();
   return ok;
}

/**
 * @brief A response received on a closed connection is deleted with it, the requests are kept
 *
 * Message ids count per connection, so a kept response would be taken for the answer to a request on a new
 * connection of the same endpoint, or make a synchronous receive fail with a protocol error.
 *
 * @param first_check the id of the first of the two CHECKs this run records
 * @return nothing; CHECK records the results
 */
static void
ocs_test_response_not_kept(const int first_check) {
   ServerAnswer answer;
   const bool sent = ocs_test_answer_and_close() && ocs_test_wait_server_unconnected();
   const ServerCommand receive{'R', TAKE_DELAY_MS, 3};
   const bool ok = sent && ocs_test_write_all(to_server, &receive, sizeof(receive)) &&
                   ocs_test_read_all(from_server, &answer, sizeof(answer));
   printf("   the server received %d message(s), tags %lu %lu, %lu still counted as ready, %zu carrier(s) left\n",
          answer.count, answer.tags[0], answer.tags[1], answer.ready_after, answer.carriers_after);
   CHECK(first_check, "the server application receives the two requests of the closed and removed connection",
         ok && answer.carriers_before == 1 && answer.ready_before == 2 && answer.count == 2 && answer.tags[0] == 50 &&
         answer.tags[1] == 52);
   CHECK(first_check + 1, "the response of the closed connection is neither ready nor kept in a carrier",
         ok && answer.ready_after == 0 && answer.carriers_after == 0);
}

/**
 * @brief Messages that ask for an acknowledge are deleted with their closed connection, a message without is kept
 *
 * The commlib acknowledged them on arrival, so their sender considers them delivered and handles the outcome
 * itself; a late processing must not happen. One message asks for #CL_MIH_MAT_ACK, one for #CL_MIH_MAT_SYNC.
 *
 * @param first_check the id of the first of the two CHECKs this run records
 * @return nothing; CHECK records the results
 */
static void
ocs_test_ack_message_not_kept(const int first_check) {
   ServerAnswer answer;
   double took = -1.0;
   bool ok = cl_com_setup_commlib(CL_NO_THREAD) == CL_RETVAL_OK;
   ok = ok && ocs_test_send_and_close(CL_NO_THREAD, 62, &took, 61, 63);
   cl_com_cleanup_commlib();
   ok = ok && ocs_test_wait_server_unconnected();
   const ServerCommand receive{'R', TAKE_DELAY_MS, 2};
   ok = ok && ocs_test_write_all(to_server, &receive, sizeof(receive)) &&
        ocs_test_read_all(from_server, &answer, sizeof(answer));
   printf("   the server received %d message(s), tags %lu %lu, %lu still counted as ready, %zu carrier(s) left\n",
          answer.count, answer.tags[0], answer.tags[1], answer.ready_after, answer.carriers_after);
   CHECK(first_check, "the server application receives the message without acknowledge of the removed connection",
         ok && answer.carriers_before == 1 && answer.ready_before == 1 && answer.count == 1 && answer.tags[0] == 62);
   CHECK(first_check + 1, "the messages that ask for an acknowledge are neither ready nor kept in a carrier",
         ok && answer.ready_after == 0 && answer.carriers_after == 0);
}

/**
 * @brief Connect a client handle without commlib threads and send one request
 * @param tag the tag of the request
 * @param[out] mid receives the message id of the request, may be nullptr
 * @return the handle, or nullptr if it could not be created or the request not be sent
 */
static cl_com_handle_t *
ocs_test_connect_and_send(const unsigned long tag, unsigned long *mid) {
   int error = CL_RETVAL_OK;
   cl_com_handle_t *client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, server_port,
                                                  CL_TCP_DEFAULT, "client", CLIENT_ID, 1, 0);
   if (client == nullptr) {
      printf("   no client handle: %s\n", ocs::comm::error_text(error));
      return nullptr;
   }
   if (cl_commlib_send_message(client, client->local->comp_host.c_str(), "server", SERVER_ID, CL_MIH_MAT_NAK,
                               ocs::ByteBuffer::copy_of("request", 7), mid, 0, tag, false) != CL_RETVAL_OK) {
      cl_commlib_shutdown_handle(client, false);
      return nullptr;
   }
   ocs_test_trigger_for(client, 200);
   return client;
}

/**
 * @brief Shut a client handle down with ignored timeouts
 * @param client the handle, may be nullptr
 * @return nothing
 */
static void
ocs_test_close_client(cl_com_handle_t *client) {
   if (client != nullptr) {
      cl_com_ignore_timeouts(true);
      cl_commlib_shutdown_handle(client, false);
      cl_com_ignore_timeouts(false);
   }
}

/**
 * @brief Let the client side of a scenario connect a first client, which sends a request and closes, then wait
 *        until the server removed its connection
 * @param tag the tag of the request
 * @return true if the request was sent and the connection is gone at the server
 */
static bool
ocs_test_park_one_request(const unsigned long tag) {
   double took = -1.0;
   return ocs_test_send_and_close(CL_NO_THREAD, tag, &took) && ocs_test_wait_server_unconnected();
}

/**
 * @brief A kept message does not make a synchronous receive of a response on a new connection fail
 *
 * The carrier keeps the message ids of the closed connection; a receive that waits for a response skips it,
 * instead of taking its message for a protocol error (the response id is above the last id sent on the carrier).
 *
 * @param first_check the id of the first of the two CHECKs this run records
 * @return nothing; CHECK records the results
 */
static void
ocs_test_response_wait_skips_carrier(const int first_check) {
   ServerAnswer answer;
   ServerAnswer drained;
   bool ok = cl_com_setup_commlib(CL_NO_THREAD) == CL_RETVAL_OK;
   ok = ok && ocs_test_park_one_request(71);
   cl_com_handle_t *client = ok ? ocs_test_connect_and_send(72, nullptr) : nullptr;
   ok = ok && client != nullptr;

   // the server sends message 170 to the new connection and waits for its response
   const ServerCommand await{'Y', 0, 170};
   ok = ok && ocs_test_write_all(to_server, &await, sizeof(await));
   bool answered = false;
   const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(RECEIVE_MS);
   while (ok && !answered && std::chrono::steady_clock::now() < end) {
      cl_commlib_trigger(client, 0);
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;
      cl_commlib_receive_message(client, nullptr, nullptr, 0, false, 0, &message, &sender);
      cl_com_free_endpoint(&sender);
      if (message != nullptr) {
         answered = cl_commlib_send_message(client, client->local->comp_host.c_str(), "server", SERVER_ID,
                                            CL_MIH_MAT_NAK, ocs::ByteBuffer::copy_of("response", 8), nullptr,
                                            message->message_id, 73, false) == CL_RETVAL_OK;
         cl_com_free_message(&message);
      } else {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
   }
   if (client != nullptr) {
      ocs_test_trigger_for(client, 300);
   }
   ok = ok && answered && ocs_test_read_all(from_server, &answer, sizeof(answer));
   ocs_test_close_client(client);
   cl_com_cleanup_commlib();
   ok = ok && ocs_test_wait_server_unconnected();

   // the kept request and the one of the second connection, closed by now as well, are still there, in their order
   const ServerCommand receive{'R', TAKE_DELAY_MS, 2};
   ok = ok && ocs_test_write_all(to_server, &receive, sizeof(receive)) &&
        ocs_test_read_all(from_server, &drained, sizeof(drained));
   printf("   the response wait returned %s with %d message(s), tag %lu; then %d message(s), tags %lu %lu\n",
          ocs::comm::error_text(answer.receive_ret), answer.count, answer.tags[0], drained.count, drained.tags[0],
          drained.tags[1]);
   CHECK(first_check, "the server receives the response on the new connection, not a protocol error",
         ok && answer.receive_ret == CL_RETVAL_OK && answer.count == 1 && answer.tags[0] == 73);
   CHECK(first_check + 1, "the kept request and the request of the new connection stay, in their order",
         ok && drained.carriers_before == 2 && drained.count == 2 && drained.tags[0] == 71 && drained.tags[1] == 72 &&
         drained.ready_after == 0 && drained.carriers_after == 0);
}

/**
 * @brief An answer to a kept message does not reach a new connection of the same endpoint
 *
 * The kept request and the request of the new connection both have message id 1, each on its connection. The
 * server answers both; the answer to the kept one must be dropped, or the client would take it for the answer to
 * its own request.
 *
 * @param first_check the id of the first of the two CHECKs this run records
 * @return nothing; CHECK records the results
 */
static void
ocs_test_answer_to_kept_message_dropped(const int first_check) {
   ServerAnswer answer;
   bool ok = cl_com_setup_commlib(CL_NO_THREAD) == CL_RETVAL_OK;
   ok = ok && ocs_test_park_one_request(81);
   unsigned long mid = 0;
   cl_com_handle_t *client = ok ? ocs_test_connect_and_send(82, &mid) : nullptr;
   ok = ok && client != nullptr;

   // the server takes both requests, the kept one first, and answers each
   const ServerCommand answer_all{'A', 0, 2};
   ok = ok && ocs_test_write_all(to_server, &answer_all, sizeof(answer_all)) &&
        ocs_test_read_all(from_server, &answer, sizeof(answer));

   // the client waits for the answer to its request, then collects whatever else arrives
   unsigned long response_tag = 0;
   std::vector<unsigned long> others;
   const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(RECEIVE_MS);
   while (ok && std::chrono::steady_clock::now() < end) {
      cl_commlib_trigger(client, 0);
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;
      cl_commlib_receive_message(client, nullptr, nullptr, 0, false, response_tag == 0 ? mid : 0, &message,
                                 &sender);
      cl_com_free_endpoint(&sender);
      if (message != nullptr) {
         if (response_tag == 0) {
            response_tag = message->message_tag;
         } else {
            others.push_back(message->message_tag);
         }
         cl_com_free_message(&message);
      } else {
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
   }
   ocs_test_close_client(client);
   cl_com_cleanup_commlib();
   printf("   the server took tags %lu %lu and sent %d answer(s); the client got answer %lu and %zu other(s)\n",
          answer.tags[0], answer.tags[1], answer.count, response_tag, others.size());
   CHECK(first_check, "the server takes the kept request first and answers both requests without an error",
         ok && answer.tags[0] == 81 && answer.tags[1] == 82 && answer.count == 2);
   CHECK(first_check + 1, "the client gets the answer to its own request and never the answer to the kept one",
         ok && response_tag == 182 && others.empty());
}

/**
 * @brief A message of a closed connection which the application does not take is discarded at the message timeout
 * @param check the id of the first of the two CHECKs this run records
 * @return nothing; CHECK records the results
 */
static void
ocs_test_message_timeout_bounds(const int check) {
   ServerAnswer answer;
   double took = -1.0;
   const bool ok = ocs_test_clients_then_server(CL_NO_THREAD, {41}, {'T', TAKE_DELAY_MS, 0}, &answer, &took);
   CHECK(check, "the message timeout sweep discards the message the carrier of the closed connection kept",
         ok && answer.ready_before == 1 && answer.carriers_before == 1 && answer.count == 0);
   CHECK(check + 1, "no message is counted as ready and no carrier is left after the sweep",
         ok && answer.ready_after == 0 && answer.carriers_after == 0);
}

/**
 * @brief Start the server process and run the scenarios
 * @param argc number of arguments
 * @param argv the arguments, see ocs::module_test::run()
 * @return 0 if every check passed, 1 if one failed
 */
int main(int argc, char *argv[]) {
   int commands[2];
   int answers[2];
   if (pipe(commands) != 0 || pipe(answers) != 0) {
      printf("pipe() failed\n");
      return 1;
   }
   // the child is forked before any commlib thread exists
   const pid_t child = fork();
   if (child < 0) {
      printf("fork() failed\n");
      return 1;
   }
   if (child == 0) {
      close(commands[1]);
      close(answers[0]);
      _exit(ocs_test_server_process(commands[0], answers[1]));
   }
   close(commands[0]);
   close(answers[1]);
   to_server = commands[1];
   from_server = answers[0];

   // a writer whose peer went away gets EPIPE instead of being killed, as in the daemons
   signal(SIGPIPE, SIG_IGN);
   int ret = 1;
   if (!ocs_test_read_all(from_server, &server_port, sizeof(server_port)) || server_port <= 0) {
      printf("the server process did not start its service\n");
   } else {
      const std::vector<std::string> survives_steps{
         "send a message from a client handle that does not wait for the CCRM",
         "ignore timeouts and shut the client handle down, its connection closes",
         "the server application, in its own process, receives 4 s later"};
      const std::vector<std::string> order_steps{
         "three client handles of the same endpoint, one after the other, each send a message and shut down with "
         "ignored timeouts",
         "the server application receives 4 s after the last one"};
      const std::vector<std::string> response_steps{
         "a client handle sends a request, answers a message of the server and sends another request",
         "it shuts down with ignored timeouts without waiting for the CCRM",
         "the server application receives 4 s later"};
      const std::vector<std::string> ack_steps{
         "a client handle sends a message that asks for an acknowledge and one that does not",
         "it shuts down with ignored timeouts without waiting for the acknowledge or the CCRM",
         "the server application receives 4 s later"};
      const std::vector<std::string> await_steps{
         "a client sends a request and closes, the server removes its connection and keeps the request",
         "a client of the same endpoint connects and sends a request",
         "the server sends it a message and waits for the response, which the client sends"};
      const std::vector<std::string> answer_steps{
         "a client sends a request and closes, the server removes its connection and keeps the request",
         "a client of the same endpoint connects and sends a request, both requests have message id 1",
         "the server takes both requests and answers each, the client waits for the answer to its request"};
      const std::vector<std::string> timeout_steps{
         "send a message from a client handle and shut it down with ignored timeouts",
         "the server moves its commlib clock past the message timeout and waits for the sweep",
         "the server application tries to receive"};
      ret = ocs::module_test::run(argc, argv, {
         {"UNREAD-01", "a message received on a connection that closes is not lost (CS-3627)",
          "the server application takes a message after the connection of a client without commlib threads, which "
          "did not wait for the CCRM, was closed and removed",
          survives_steps, "the shutdown ends within 5 s, the server receives the message, nothing stays ready",
          {}, {1, 2, 3}, [] { ocs_test_message_survives_close(CL_NO_THREAD, 1); }},
         {"UNREAD-02", "as UNREAD-01, with commlib threads (CS-3627)",
          "the same for a client side with commlib threads, as DRMAA has",
          survives_steps, "as UNREAD-01",
          {}, {4, 5, 6}, [] { ocs_test_message_survives_close(CL_RW_THREAD, 4); }},
         {"UNREAD-03", "the messages of closed connections keep their order across reconnects (CS-3627)",
          "messages of closed connections of one endpoint reach the application in the order they were sent",
          order_steps, "the server receives the three messages in the order they were sent",
          {}, {7, 8}, [] { ocs_test_order_across_reconnect(CL_NO_THREAD, 7); }},
         {"UNREAD-04", "a response of a closed connection is not kept (CS-3627)",
          "responses refer to message ids of the closed connection and are deleted with it, requests are kept",
          response_steps, "the server receives the two requests only, nothing stays ready, no carrier is left",
          {}, {9, 10}, [] { ocs_test_response_not_kept(9); }},
         {"UNREAD-05", "a message that asks for an acknowledge is not kept (CS-3627)",
          "a message of a closed connection whose sender waits for an acknowledge is deleted as before, a message "
          "without acknowledge of the same connection is kept",
          ack_steps, "the server receives the message without acknowledge only, nothing stays ready, no carrier",
          {}, {11, 12}, [] { ocs_test_ack_message_not_kept(11); }},
         {"UNREAD-06", "a kept message does not break the wait for a response (CS-3627)",
          "a synchronous receive with a response id skips the carrier of a closed connection",
          await_steps, "the server gets the response, the two requests stay in their order",
          {}, {13, 14}, [] { ocs_test_response_wait_skips_carrier(13); }},
         {"UNREAD-07", "an answer to a kept message is dropped (CS-3627)",
          "the answer to a message of a closed connection does not reach a new connection of the same endpoint",
          answer_steps, "the client gets the answer to its own request only",
          {}, {15, 16}, [] { ocs_test_answer_to_kept_message_dropped(15); }},
         {"UNREAD-08", "the message timeout bounds what closed connections keep (CS-3627)",
          "a message of a closed connection which the application does not take is discarded by the message "
          "timeout sweep of the handle",
          timeout_steps, "the server does not receive the message, nothing stays ready",
          {}, {17, 18}, [] { ocs_test_message_timeout_bounds(17); }},
      });
   }

   const ServerCommand quit{'Q', 0, 0};
   ocs_test_write_all(to_server, &quit, sizeof(quit));
   close(to_server);
   close(from_server);
   int status = 0;
   if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
      printf("the server process failed\n");
      ret = 1;
   }
   return ret;
}
