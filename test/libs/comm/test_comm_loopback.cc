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
 * @brief Module test of message payloads through commlib, server and client in one process (CS-3262)
 *
 * Pins what the payload redesign must keep: a payload arrives byte for byte with its length and tag, many
 * messages arrive in the order they were sent, cl_commlib_send_message() takes a moved ocs::ByteBuffer over (the
 * caller's buffer is empty afterwards), a buffer made with ocs::ByteBuffer::copy_of() leaves its source intact, an
 * empty buffer is refused, and invalid arguments are refused before the payload is taken over - the caller's buffer
 * still holds its bytes then. The GDI relies on that to give an unsent pack buffer its bytes back.
 *
 * Step 4 of CS-3262: an allocation of a size the peer chose (a received payload, the copy of a connect message for
 * the debug clients) that fails is reported as CL_RETVAL_MALLOC and closes that one connection; the receiving
 * handle goes on working. Debug builds force the failure through the fault point `comm_peer_sized_alloc`; in other
 * builds those scenarios are skipped.
 *
 * Every scenario runs twice, once per thread mode of the commlib, with a full cl_com_setup_commlib() /
 * cl_com_cleanup_commlib() cycle between the two rounds; the scenario ids carry the mode (`LOOPBACK-06/no`,
 * `LOOPBACK-06/rw`). Without threads (CL_NO_THREAD) both handles live in the test thread, which drives them with
 * cl_commlib_trigger(). With threads (CL_RW_THREAD, the mode of qmaster) every handle has its read, write and
 * service threads, which take the connection list, message and queue locks concurrently with the test thread; the
 * test thread then waits for messages and acknowledgements with the blocking calls and the select timeout of the
 * handles instead of polling. The server listens on a free port, so the test runs next to a cluster.
 *
 * LOOPBACK-07 runs with commlib threads only: two application threads send acknowledged messages on one client
 * handle at once and wait for the acknowledgements, as the former manual program test_multithread_io did against a
 * fixed host. Its concurrent blocking receives on the client handle are not repeated: the server here sends no
 * replies.
 */

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <csignal>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <sys/time.h>

#include "comm/cl_commlib.h"
#include "comm/ocs_Message.h"
#include "uti/ocs_ByteBuffer.h"
#include "uti/ocs_FaultPoint.h"
#include "uti/sge_rmon_macros.h"

#include "ocs_module_test.h"

namespace {
   constexpr unsigned long SERVER_ID = 1;       ///< component id of the server handle
   constexpr unsigned long TEST_TAG = 4711;     ///< tag of the test messages
   constexpr int RECEIVE_SECONDS = 20;          ///< how long a message may take to arrive
   constexpr std::size_t MiB = 1024 * 1024;     ///< one mebibyte

   [[maybe_unused]] constexpr unsigned long CLIENT2_ID = 2; ///< component id of the second client handle
   [[maybe_unused]] constexpr int CLOSE_SECONDS = 10;       ///< how long closing a failed connection may take

   /// what the commlib logs when it cannot allocate a size the peer announced
   constexpr const char *PEER_ALLOC_LOG = "cannot allocate the size announced by the peer";

   cl_com_handle_t *server = nullptr;  ///< the receiving handle, listening on a free port
   cl_com_handle_t *client = nullptr;  ///< the sending handle
   cl_com_handle_t *client2 = nullptr; ///< a second sending handle, for a connect that fails; nullptr until needed
   /// the thread mode the commlib is set up in, valid while commlib_up is set
   cl_thread_mode_t thread_mode = CL_NO_THREAD;
   bool commlib_up = false;            ///< whether the commlib is set up and server and client exist
   /// how often the commlib wrote PEER_ALLOC_LOG; the message may come from a commlib thread
   std::atomic<int> peer_alloc_failures{0};
   /// how often the commlib reported CL_RETVAL_MALLOC to the application, possibly from a commlib thread
   std::atomic<int> malloc_errors{0};

   /**
    * @brief Whether the commlib runs its own threads in the current round
    * @return true for CL_RW_THREAD
    */
   bool
   ocs_test_threaded() {
      return thread_mode == CL_RW_THREAD;
   }

   /**
    * @brief Debug message hook of the commlib: counts the failed allocations of a size the peer announced
    *
    * Called in the thread that writes the message, also in a commlib thread (CS-3534).
    *
    * @param layer the debug layer of the message, unused
    * @param message the message
    */
   void
   ocs_test_trace_hook([[maybe_unused]] const int layer, const char *const message) {
      if (std::string_view{message}.find(PEER_ALLOC_LOG) != std::string_view::npos) {
         ++peer_alloc_failures;
      }
   }

   /**
    * @brief Count the CL_RETVAL_MALLOC errors the commlib hands to the application
    * @param commlib_error the error
    * @return nothing
    */
   void
   ocs_test_error(const cl_application_error_list_elem_t *commlib_error) {
      if (commlib_error != nullptr && commlib_error->cl_error == CL_RETVAL_MALLOC) {
         ++malloc_errors;
      }
   }

   /**
    * @brief Move every handle of the test once, or, with commlib threads, wait a little for the server
    *
    * Without threads every handle is triggered once and does not wait. With threads the handles move by
    * themselves; the server is triggered synchronously, which waits on its application condition at most for its
    * select timeout unless a message is ready, so a loop around this function does not spin.
    *
    * @return nothing
    */
   void
   ocs_test_trigger_all() {
      if (ocs_test_threaded()) {
         cl_commlib_trigger(server, 1);
      } else {
         cl_commlib_trigger(client, 0);
         if (client2 != nullptr) {
            cl_commlib_trigger(client2, 0);
         }
         cl_commlib_trigger(server, 0);
      }
   }

   /**
    * @brief The number of connections of a handle
    * @param handle the handle
    * @return the number of its connections
    */
   [[maybe_unused]] unsigned long
   ocs_test_connections(cl_com_handle_t *handle) {
      return handle->connection_list->size();
   }

   /**
    * @brief The byte at a position of a test payload
    * @param index the position
    * @param seed what makes payloads differ
    * @return the byte
    */
   cl_byte_t
   ocs_test_byte(const std::size_t index, const unsigned seed) {
      return static_cast<cl_byte_t>((index * 31 + seed) & 0xff);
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
         payload.data()[i] = static_cast<char>(ocs_test_byte(i, seed));
      }
      return payload;
   }

   /**
    * @brief Whether bytes are those of a test payload
    * @param bytes the bytes, may be nullptr
    * @param size the expected length, also the number of bytes compared
    * @param seed the seed the payload was made with
    * @return true if @p bytes is set and every byte matches
    */
   bool
   ocs_test_bytes_are(const char *const bytes, const std::size_t size, const unsigned seed) {
      if (bytes == nullptr) {
         return false;
      }
      for (std::size_t i = 0; i < size; ++i) {
         if (static_cast<cl_byte_t>(bytes[i]) != ocs_test_byte(i, seed)) {
            return false;
         }
      }
      return true;
   }

   /**
    * @brief Send a payload from a client handle to the server
    * @param from the sending handle
    * @param payload the payload; taken over (empty afterwards) once the arguments have been checked
    * @return what cl_commlib_send_message() returns
    */
   int
   ocs_test_send_from(cl_com_handle_t *from, ocs::ByteBuffer &&payload) {
      return cl_commlib_send_message(from, server->local->comp_host.c_str(), "server", SERVER_ID, CL_MIH_MAT_NAK,
                                     std::move(payload), nullptr, 0, TEST_TAG, false);
   }

   /**
    * @brief Send a payload from the client to the server
    * @param payload the payload; taken over (empty afterwards) once the arguments have been checked
    * @return what cl_commlib_send_message() returns
    */
   int
   ocs_test_send(ocs::ByteBuffer &&payload) {
      return ocs_test_send_from(client, std::move(payload));
   }

   /**
    * @brief Receive the next message at the server
    *
    * Without threads both handles are triggered until the message is there. With threads the receive blocks, up
    * to the synchronous receive timeout of the server (RECEIVE_SECONDS).
    *
    * @return the message, nullptr if none arrived within RECEIVE_SECONDS; free it with cl_com_free_message()
    */
   cl_com_message_t *
   ocs_test_receive() {
      if (ocs_test_threaded()) {
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         const int ret = cl_commlib_receive_message(server, nullptr, nullptr, 0, true, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         if (ret == CL_RETVAL_OK && message != nullptr) {
            return message;
         }
         printf("   synchronous receive returned %s\n", ocs::comm::error_text(ret));
         if (message != nullptr) {
            cl_com_free_message(&message);
         }
         return nullptr;
      }
      struct timeval start{};
      gettimeofday(&start, nullptr);
      while (true) {
         ocs_test_trigger_all();
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         const int ret = cl_commlib_receive_message(server, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         if (ret == CL_RETVAL_OK && message != nullptr) {
            return message;
         }
         if (message != nullptr) {
            cl_com_free_message(&message);
         }
         struct timeval now{};
         gettimeofday(&now, nullptr);
         if (now.tv_sec - start.tv_sec > RECEIVE_SECONDS) {
            return nullptr;
         }
      }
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
      return message != nullptr && message->message_length == size && message->payload.size() == size &&
             message->message_tag == TEST_TAG && ocs_test_bytes_are(message->payload.data(), size, seed);
   }

   /**
    * @brief Send one payload of a size by moving it and check what arrives
    * @param size the length
    * @param seed what makes the payload differ
    * @param from the sending handle
    * @return true if commlib took the payload over (the caller's buffer is empty) and it arrived exactly
    */
   bool
   ocs_test_round_trip(const std::size_t size, const unsigned seed, cl_com_handle_t *from = client) {
      auto data = ocs_test_payload(size, seed);
      const int ret = ocs_test_send_from(from, std::move(data));
      const bool taken = data.empty() && data.data() == nullptr; // NOLINT(bugprone-use-after-move)
      cl_com_message_t *message = ret == CL_RETVAL_OK ? ocs_test_receive() : nullptr;
      const bool arrived = ocs_test_payload_is(message, size, seed);
      if (message != nullptr) {
         cl_com_free_message(&message);
      }
      if (ret != CL_RETVAL_OK) {
         printf("   send of %zu bytes returned %s\n", size, ocs::comm::error_text(ret));
      }
      return ret == CL_RETVAL_OK && taken && arrived;
   }
} // namespace

/**
 * @brief Payloads of 1 byte to 8 MiB arrive byte for byte with their length and tag
 * @return nothing; CHECK records the results
 */
static void
test_sizes() {
   CHECK(1, "a payload of 1 byte arrives exactly", ocs_test_round_trip(1, 1));
   CHECK(2, "a payload of 1000 bytes arrives exactly", ocs_test_round_trip(1000, 2));
   CHECK(3, "a payload of 1 MiB arrives exactly", ocs_test_round_trip(MiB, 3));
   CHECK(4, "a payload of 8 MiB + 1 byte arrives exactly", ocs_test_round_trip(8 * MiB + 1, 4));
}

/**
 * @brief Many small messages arrive complete and in the order they were sent
 * @return nothing; CHECK records the results
 */
static void
test_order() {
   constexpr unsigned COUNT = 200;
   bool sent = true;
   for (unsigned i = 0; i < COUNT && sent; ++i) {
      auto data = ocs_test_payload(16 + i, 100 + i);
      sent = ocs_test_send(std::move(data)) == CL_RETVAL_OK && data.empty(); // NOLINT(bugprone-use-after-move)
   }
   CHECK(10, "200 messages are taken over and queued", sent);

   bool in_order = sent;
   for (unsigned i = 0; i < COUNT && in_order; ++i) {
      cl_com_message_t *message = ocs_test_receive();
      in_order = ocs_test_payload_is(message, 16 + i, 100 + i);
      if (message != nullptr) {
         cl_com_free_message(&message);
      }
      if (!in_order) {
         printf("   message %u is missing or out of order\n", i);
      }
   }
   CHECK(11, "the 200 messages arrive complete and in the order they were sent", in_order);
}

/**
 * @brief A copy_of() send leaves its source intact; invalid arguments are refused before the payload is taken over,
 *        so the caller's buffer still holds its bytes; an empty buffer is refused
 * @return nothing; CHECK records the results
 */
static void
test_ownership() {
   auto data = ocs_test_payload(64, 7);
   const char *const original = data.data();
   const int copied = ocs_test_send(ocs::ByteBuffer::copy_of(data.data(), data.size()));
   CHECK(20, "a send of a copy_of() leaves the source bytes unchanged",
         copied == CL_RETVAL_OK && data.data() == original && data.size() == 64 &&
         ocs_test_bytes_are(data.data(), 64, 7));
   cl_com_message_t *message = ocs_test_receive();
   CHECK(21, "the copy arrives exactly", ocs_test_payload_is(message, 64, 7));
   if (message != nullptr) {
      cl_com_free_message(&message);
   }

   // refusals before the payload is taken over: the caller's buffer is not moved from
   const int no_handle = cl_commlib_send_message(nullptr, server->local->comp_host.c_str(), "server", SERVER_ID,
                                                 CL_MIH_MAT_NAK, std::move(data), nullptr, 0, TEST_TAG, false);
   // NOLINTNEXTLINE(bugprone-use-after-move)
   const bool kept_no_handle = data.data() == original && data.size() == 64 && ocs_test_bytes_are(data.data(), 64, 7);
   const int no_id = cl_commlib_send_message(client, server->local->comp_host.c_str(), "server", 0, CL_MIH_MAT_NAK,
                                             std::move(data), nullptr, 0, TEST_TAG, false);
   // NOLINTNEXTLINE(bugprone-use-after-move)
   const bool kept_no_id = data.data() == original && data.size() == 64 && ocs_test_bytes_are(data.data(), 64, 7);
   CHECK(22, "no handle and component id 0 are refused, and the buffer is not moved from",
         no_handle == CL_RETVAL_HANDLE_NOT_FOUND && no_id == CL_RETVAL_UNKNOWN_ENDPOINT && kept_no_handle &&
         kept_no_id);
   CHECK(23, "an empty ByteBuffer is refused", ocs_test_send(ocs::ByteBuffer()) == CL_RETVAL_PARAMS);

   // past the argument checks the payload is taken over, also when the send fails: here the host cannot be resolved
   auto unsent = ocs_test_payload(32, 9);
   const int no_host = cl_commlib_send_message(client, "no-such-host.invalid", "server", SERVER_ID, CL_MIH_MAT_NAK,
                                               std::move(unsent), nullptr, 0, TEST_TAG, false);
   CHECK(24, "a payload whose host cannot be resolved is refused, but taken over",
         no_host != CL_RETVAL_OK && unsent.empty() && unsent.data() == nullptr); // NOLINT(bugprone-use-after-move)
}

#if defined(ENABLE_DEBUG_CHECKS)
/**
 * @brief Trigger the handles until a forced peer-sized allocation failure has closed its connection
 *
 * Done means: the commlib logged the failed allocation, the server is down to @p server_connections connections
 * and the sender has no connection left (it noticed the close and will open a new one for its next send). No
 * message may arrive at the server meanwhile.
 *
 * @param sender the handle whose connection fails
 * @param failures_before peer_alloc_failures before the failure was armed
 * @param server_connections the number of server connections expected once the failed one is gone
 * @param received set true if a message arrived at the server
 * @return true if all of that happened within CLOSE_SECONDS
 */
static bool
ocs_test_wait_for_failed_connection(cl_com_handle_t *sender, const int failures_before,
                                    const unsigned long server_connections, bool &received) {
   struct timeval start{};
   gettimeofday(&start, nullptr);
   while (true) {
      ocs_test_trigger_all();
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender_endpoint = nullptr;
      cl_commlib_receive_message(server, nullptr, nullptr, 0, false, 0, &message, &sender_endpoint);
      cl_com_free_endpoint(&sender_endpoint);
      if (message != nullptr) {
         received = true;
         cl_com_free_message(&message);
      }
      if (peer_alloc_failures > failures_before && ocs_test_connections(server) == server_connections &&
          ocs_test_connections(sender) == 0) {
         return true;
      }
      struct timeval now{};
      gettimeofday(&now, nullptr);
      if (now.tv_sec - start.tv_sec > CLOSE_SECONDS) {
         printf("   failures %d -> %d, server connections %lu (want %lu), sender connections %lu\n", failures_before,
                peer_alloc_failures.load(), ocs_test_connections(server), server_connections,
                ocs_test_connections(sender));
         return false;
      }
   }
}
#endif

/**
 * @brief A received payload whose memory cannot be had closes the connection with CL_RETVAL_MALLOC; the server
 *        handle goes on working
 * @return nothing; CHECK records the results
 */
static void
test_peer_sized_payload() {
#if !defined(ENABLE_DEBUG_CHECKS)
   ocs::module_test::unsupported("debug only: the fault point comm_peer_sized_alloc exists in debug builds only");
#else
   // a connection that the failure can close
   CHECK(30, "a round trip before the failure works", ocs_test_round_trip(100, 30));
   const unsigned long connections = ocs_test_connections(server);
   const int failures_before = peer_alloc_failures;
   const int malloc_errors_before = malloc_errors;

   ocs::uti::fault_point_arm("comm_peer_sized_alloc");
   const int sent = ocs_test_send(ocs_test_payload(1000, 31));
   bool received = false;
   const bool closed = sent == CL_RETVAL_OK &&
                       ocs_test_wait_for_failed_connection(client, failures_before, connections - 1, received);
   ocs::uti::fault_point_arm("");
   // the error reaches the application with the next callback round
   ocs_test_trigger_all();

   CHECK(31, "the failed payload allocation closes the connection and is reported as CL_RETVAL_MALLOC",
         closed && malloc_errors > malloc_errors_before);
   CHECK(32, "the message whose payload could not be allocated does not arrive", !received);
   CHECK(33, "after the failure the server receives again over a new connection", ocs_test_round_trip(1000, 33));
#endif
}

/**
 * @brief A connect message whose copy for the debug clients cannot be allocated closes that connection; the server
 *        handle goes on working
 * @return nothing; CHECK records the results
 */
static void
test_peer_sized_connect() {
#if !defined(ENABLE_DEBUG_CHECKS)
   ocs::module_test::unsupported("debug only: the fault point comm_peer_sized_alloc exists in debug builds only");
#else
   int error = CL_RETVAL_OK;
   int port = 0;
   cl_com_get_service_port(server, &port);
   client2 = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT, "client2",
                                  CLIENT2_ID, 0, 10000);
   CHECK(40, "a second client handle is created", client2 != nullptr);
   if (client2 == nullptr) {
      printf("   no second client handle: %s\n", ocs::comm::error_text(error));
      return;
   }
   client2->close_connection_timeout = 1;

   const unsigned long connections = ocs_test_connections(server);
   const int failures_before = peer_alloc_failures;
   // the connect message is copied only while debug clients get the message traffic
   server->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_MSG;
   ocs::uti::fault_point_arm("comm_peer_sized_alloc");
   const int sent = ocs_test_send_from(client2, ocs_test_payload(100, 41));
   bool received = false;
   const bool closed = sent == CL_RETVAL_OK &&
                       ocs_test_wait_for_failed_connection(client2, failures_before, connections, received);
   ocs::uti::fault_point_arm("");
   server->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_OFF;

   CHECK(41, "the failed copy of the connect message closes the new connection, nothing arrives",
         closed && !received);
   CHECK(42, "after the failure the second client connects and its payload arrives",
         ocs_test_round_trip(1000, 42, client2));
   CHECK(43, "the first client still reaches the server", ocs_test_round_trip(1000, 43));
#endif
}

/**
 * @brief Send a payload from the client to the server that the server has to acknowledge
 * @param seed the seed of the payload
 * @param mid receives the id of the message
 * @return what cl_commlib_send_message() returns
 */
static int
ocs_test_send_acknowledged(const unsigned seed, unsigned long &mid) {
   return cl_commlib_send_message(client, server->local->comp_host.c_str(), "server", SERVER_ID, CL_MIH_MAT_ACK,
                                  ocs_test_payload(32, seed), &mid, 0, TEST_TAG, false);
}

/**
 * @brief Wait until the server's acknowledgement of a message has reached the client
 *
 * The server sends the acknowledgement when its application takes the message. Without threads both handles are
 * triggered until the acknowledgement is there, and every received message is taken and freed on the way; the wait
 * cannot block, as a synchronous send would, because both handles live in this thread. With threads the check
 * blocks, as the synchronous send of qrsh -inherit does; the caller has taken the message at the server before.
 *
 * @param mid the id of the message
 * @return true if cl_commlib_check_for_ack() reported the acknowledgement within RECEIVE_SECONDS
 */
static bool
ocs_test_wait_for_ack(const unsigned long mid) {
   if (ocs_test_threaded()) {
      const int ret = cl_commlib_check_for_ack(client, server->local->comp_host.c_str(), "server", SERVER_ID, mid,
                                               true);
      if (ret != CL_RETVAL_OK) {
         printf("   acknowledgement of message %lu: %s\n", mid, ocs::comm::error_text(ret));
      }
      return ret == CL_RETVAL_OK;
   }
   struct timeval start{};
   gettimeofday(&start, nullptr);
   while (true) {
      ocs_test_trigger_all();
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;
      cl_commlib_receive_message(server, nullptr, nullptr, 0, false, 0, &message, &sender);
      cl_com_free_endpoint(&sender);
      if (message != nullptr) {
         cl_com_free_message(&message);
      }
      const int ret = cl_commlib_check_for_ack(client, server->local->comp_host.c_str(), "server", SERVER_ID, mid,
                                               false);
      if (ret == CL_RETVAL_OK) {
         return true;
      }
      if (ret != CL_RETVAL_MESSAGE_WAIT_FOR_ACK) {
         printf("   acknowledgement of message %lu: %s\n", mid, ocs::comm::error_text(ret));
         return false;
      }
      struct timeval now{};
      gettimeofday(&now, nullptr);
      if (now.tv_sec - start.tv_sec > RECEIVE_SECONDS) {
         printf("   acknowledgement of message %lu did not arrive\n", mid);
         return false;
      }
   }
}

/**
 * @brief Take messages at the server, as its application does, which makes the server acknowledge them
 * @param count how many
 * @return true if all of them arrived
 */
static bool
ocs_test_take(const unsigned count) {
   bool all = true;
   for (unsigned i = 0; i < count && all; ++i) {
      cl_com_message_t *message = ocs_test_receive();
      all = message != nullptr;
      if (message != nullptr) {
         cl_com_free_message(&message);
      }
   }
   return all;
}

/**
 * @brief A message sent with CL_MIH_MAT_ACK is acknowledged, also with an id of several digits and with several
 *        messages waiting for their acknowledgement at once
 *
 * The AM parser cut off the last digit of the id until CS-3445; the ACK was still given to the last message of the
 * send list, which hid it. Once an ACK reached only the message it names, qrsh -inherit hung in its synchronous
 * send to the execd.
 *
 * @return nothing; CHECK records the results
 */
static void
test_acknowledged() {
   unsigned long mid = 0;
   const int sent = ocs_test_send_acknowledged(50, mid);
   const bool taken = sent == CL_RETVAL_OK && ocs_test_take(1);
   CHECK(50, "a message sent with CL_MIH_MAT_ACK is acknowledged", taken && ocs_test_wait_for_ack(mid));

   unsigned long mids[3] = {0, 0, 0};
   bool all_sent = true;
   for (unsigned i = 0; i < 3; ++i) {
      all_sent = ocs_test_send_acknowledged(51 + i, mids[i]) == CL_RETVAL_OK && all_sent;
   }
   bool all_acknowledged = all_sent && ocs_test_take(3);
   for (int i = 2; i >= 0 && all_acknowledged; --i) {
      all_acknowledged = ocs_test_wait_for_ack(mids[i]);
   }
   CHECK(51, "three messages waiting at once are each acknowledged, the newest first", all_acknowledged);
   CHECK(52, "the acknowledged ids have more than one digit, so a cut digit would show", mids[0] >= 10);
}

/**
 * @brief Two application threads send acknowledged messages on one client handle at the same time while the
 *        server receives
 *
 * Each sender sends with CL_MIH_MAT_ACK, a message id and wait_for_ack, as the former manual program
 * test_multithread_io did: the message goes straight to the connection (not through the send queue of the handle),
 * and the sender blocks in the acknowledgement wait until the server has taken it. Both senders are in these paths
 * at once. Message i of sender t has the length 100 + SENDERS * i + t and the seed 300 + t * COUNT + i, so the
 * receiver can tell from the length alone which sender and which position a message comes from and check its
 * bytes. The messages of each sender must arrive in the order it sent them; how the senders interleave is not
 * fixed.
 *
 * @return nothing; CHECK records the results
 */
static void
test_concurrent_senders() {
   constexpr unsigned SENDERS = 2;
   constexpr unsigned COUNT = 100;
   std::atomic<unsigned> send_failures{0};
   std::vector<std::thread> senders;
   for (unsigned t = 0; t < SENDERS; ++t) {
      /** @brief Sender t: send COUNT acknowledged messages and wait for each acknowledgement */
      senders.emplace_back([t, &send_failures]() {
         for (unsigned i = 0; i < COUNT; ++i) {
            unsigned long mid = 0;
            if (cl_commlib_send_message(client, server->local->comp_host.c_str(), "server", SERVER_ID,
                                        CL_MIH_MAT_ACK, ocs_test_payload(100 + SENDERS * i + t, 300 + t * COUNT + i),
                                        &mid, 0, TEST_TAG, true) != CL_RETVAL_OK) {
               ++send_failures;
            }
         }
      });
   }

   unsigned next[SENDERS] = {};
   unsigned received = 0;
   bool intact = true;
   bool in_order = true;
   while (received < SENDERS * COUNT) {
      cl_com_message_t *message = ocs_test_receive();
      if (message == nullptr) {
         printf("   only %u of %u messages arrived\n", received, SENDERS * COUNT);
         break;
      }
      ++received;
      const std::size_t size = message->message_length;
      const unsigned t = size >= 100 ? static_cast<unsigned>((size - 100) % SENDERS) : 0;
      const unsigned i = size >= 100 ? static_cast<unsigned>((size - 100) / SENDERS) : COUNT;
      if (i >= COUNT || !ocs_test_payload_is(message, size, 300 + t * COUNT + i)) {
         intact = false;
      } else if (i != next[t]) {
         in_order = false;
         printf("   sender %u: message %u arrived where %u was expected\n", t, i, next[t]);
         next[t] = i + 1;
      } else {
         ++next[t];
      }
      cl_com_free_message(&message);
   }
   for (std::thread &sender : senders) {
      sender.join();
   }

   CHECK(60, "two threads sending 100 acknowledged messages each on one handle at once get every one acknowledged",
         send_failures == 0);
   CHECK(61, "all 200 messages arrive at the server, each with its own length, tag and bytes",
         received == SENDERS * COUNT && intact);
   CHECK(62, "the messages of each sender arrive in the order that sender queued them", in_order);
}

/**
 * @brief The debug client mode changes in a commlib thread while an application thread reads it (CS-3791)
 *
 * The test switches the server's debug client mode to CL_DEBUG_CLIENT_ALL. An application thread keeps calling
 * cl_com_application_debug(), which reads the mode without a lock and queues a line while it is on. The service
 * thread of the server finds the queued lines but no debug client and switches the mode back off - a write from a
 * commlib thread while the application thread reads. Before CS-3791 the mode was a plain enum and ThreadSanitizer
 * reported the race; the checks here make sure the scenario really ran (the commlib thread did switch the mode
 * off each round, the reader saw it on and off).
 *
 * @return nothing; CHECK records the results
 */
static void
test_debug_mode_race() {
   constexpr int ROUNDS = 3;
   constexpr int WAIT_SECONDS = 10;
   std::atomic<bool> stop{false};
   std::atomic<unsigned> queued{0};
   std::atomic<unsigned> refused{0};
   /** @brief Reader: call cl_com_application_debug() until told to stop, count queued and refused lines */
   std::thread reader([&stop, &queued, &refused]() {
      while (!stop.load()) {
         if (cl_com_application_debug(server, "LOOPBACK-08") == CL_RETVAL_OK) {
            ++queued;
         } else {
            ++refused;
         }
      }
   });

   int switched_off = 0;
   for (int round = 0; round < ROUNDS; ++round) {
      server->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_ALL;
      struct timeval start{};
      gettimeofday(&start, nullptr);
      while (server->debug_client_setup->dc_mode != CL_DEBUG_CLIENT_OFF) {
         struct timeval now{};
         gettimeofday(&now, nullptr);
         if (now.tv_sec - start.tv_sec > WAIT_SECONDS) {
            break;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      if (server->debug_client_setup->dc_mode == CL_DEBUG_CLIENT_OFF) {
         ++switched_off;
      } else {
         printf("   round %d: the service thread did not switch the debug mode off\n", round);
      }
   }
   stop = true;
   reader.join();
   server->debug_client_setup->dc_mode = CL_DEBUG_CLIENT_OFF;

   CHECK(70, "each time the mode is switched on, the service thread switches it off again (no debug client)",
         switched_off == ROUNDS);
   CHECK(71, "the reader queued lines while the mode was on and was refused while it was off",
         queued > 0 && refused > 0);
}

/**
 * @brief Shut the handles of the test down and clean the commlib up, if it is set up
 *
 * Without threads a handle only moves when it is triggered, and closing a connection blocks until the peer answers
 * the close message -- which the peer, living in this same thread, never does. The close timeout ends the wait, so
 * it is cut from a minute to a second here; with threads it does not matter.
 *
 * @return nothing
 */
static void
ocs_test_commlib_down() {
   if (!commlib_up) {
      return;
   }
   client->close_connection_timeout = 1;
   server->close_connection_timeout = 1;
   cl_commlib_shutdown_handle(client, false);
   if (client2 != nullptr) {
      cl_commlib_shutdown_handle(client2, false);
   }
   cl_commlib_shutdown_handle(server, false);
   cl_com_cleanup_commlib();
   client = nullptr;
   client2 = nullptr;
   server = nullptr;
   commlib_up = false;
}

/**
 * @brief Set the commlib up in a thread mode, with a server and a client handle, unless it runs in it already
 * @param mode CL_NO_THREAD or CL_RW_THREAD
 * @return true if the commlib runs in @p mode with both handles
 */
static bool
ocs_test_commlib_up(const cl_thread_mode_t mode) {
   if (commlib_up && thread_mode == mode) {
      return true;
   }
   ocs_test_commlib_down();
   rmon_set_message_hook(ocs_test_trace_hook);
   rmon_enable_layer(COMMD_LAYER, INFOPRINT);
   if (cl_com_setup_commlib(mode) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return false;
   }
   cl_com_set_error_func(ocs_test_error);
   int error = CL_RETVAL_OK;
   server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "server", SERVER_ID,
                                 0, 10000);
   int port = 0;
   if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK || port <= 0) {
      printf("no server handle: %s\n", ocs::comm::error_text(error));
      if (server != nullptr) {
         cl_commlib_shutdown_handle(server, false);
         server = nullptr;
      }
      cl_com_cleanup_commlib();
      return false;
   }
   client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT, "client", 1, 0,
                                 10000);
   if (client == nullptr) {
      printf("no client handle: %s\n", ocs::comm::error_text(error));
      cl_commlib_shutdown_handle(server, false);
      server = nullptr;
      cl_com_cleanup_commlib();
      return false;
   }
   // the blocking receive of the threaded round waits as long as the polling one of the other round
   cl_com_set_synchron_receive_timeout(server, RECEIVE_SECONDS);
   thread_mode = mode;
   commlib_up = true;
   return true;
}

/**
 * @brief The scenarios of one thread mode
 * @param mode CL_NO_THREAD or CL_RW_THREAD
 * @return the scenarios; their ids carry the mode, their bodies set the commlib up in it first
 */
static std::vector<ocs::module_test::Scenario>
ocs_test_scenarios(const cl_thread_mode_t mode) {
   const std::string suffix = mode == CL_RW_THREAD ? "/rw" : "/no";
   const std::string mode_text = mode == CL_RW_THREAD ? " (commlib threads, CL_RW_THREAD)"
                                                      : " (no commlib threads, CL_NO_THREAD)";
   std::vector<ocs::module_test::Scenario> scenarios = {
      {"LOOPBACK-01", "payload sizes",
       "a payload of any size arrives byte for byte with its length and tag, and commlib takes it over",
       {"send payloads of 1, 1000, 1 MiB and 8 MiB + 1 bytes from the client to the server",
        "receive each at the server and compare"},
       "every payload arrives exactly, the caller's moved buffer is empty after the send",
       {}, {1, 2, 3, 4}, test_sizes},
      {"LOOPBACK-02", "order",
       "many messages queued at once arrive complete and in the order they were sent",
       {"queue 200 messages of growing size", "receive them one by one"},
       "all 200 arrive, each with its own size and content, in order",
       {}, {10, 11}, test_order},
      {"LOOPBACK-03", "ownership of the payload",
       "a copy_of() send leaves its source intact; invalid arguments are refused before commlib takes the "
       "payload over; an empty payload is refused; past the argument checks the payload is taken over also on an "
       "error",
       {"send a copy_of() the payload and receive the copy", "send the moved payload without a handle and with "
        "component id 0", "send an empty ByteBuffer", "send a moved payload to a host that cannot be resolved"},
       "the source is unchanged after the copy and the buffer is not moved from by either refusal; the codes are "
       "HANDLE_NOT_FOUND, UNKNOWN_ENDPOINT and PARAMS; the payload sent to the unknown host is taken over",
       {}, {20, 21, 22, 23, 24}, test_ownership},
      {"LOOPBACK-06", "acknowledged messages (CS-3445)",
       "a message sent with CL_MIH_MAT_ACK is acknowledged by the receiving application and the acknowledgement "
       "reaches exactly that message, also with ids of several digits and several messages waiting at once",
       {"send one message with CL_MIH_MAT_ACK and trigger until cl_commlib_check_for_ack() reports it",
        "send three more without waiting, then wait for each acknowledgement, the newest first"},
       "every acknowledgement arrives within the receive time and the ids have more than one digit",
       {}, {50, 51, 52}, test_acknowledged},
      {"LOOPBACK-04", "peer-sized payload allocation fails softly",
       "a received payload whose memory cannot be had is refused with CL_RETVAL_MALLOC, its connection is closed, "
       "and the server handle receives again afterwards (debug builds only)",
       {"make one round trip", "arm the fault point comm_peer_sized_alloc and send a payload",
        "trigger until the connection is closed on both sides", "disarm and make a round trip again"},
       "the failure is logged, CL_RETVAL_MALLOC reaches the error function, the server has one connection less, "
       "the payload does not arrive, and the next payload arrives over a new connection",
       {}, {30, 31, 32, 33}, test_peer_sized_payload},
      {"LOOPBACK-05", "peer-sized connect message copy fails softly",
       "a connect message whose copy for the debug clients cannot be had closes the new connection; the server "
       "and the clients go on working (debug builds only)",
       {"create a second client handle", "switch the server's debug client mode to message traffic",
        "arm the fault point and send from the second client", "trigger until its connection is closed",
        "disarm, switch the debug mode off, make a round trip from both clients"},
       "the failure is logged, no message arrives, the server keeps its other connections, and both clients reach "
       "the server afterwards",
       {}, {40, 41, 42, 43}, test_peer_sized_connect},
   };
   if (mode == CL_RW_THREAD) {
      // application threads may share a handle only when the commlib runs its own threads, as in qmaster
      scenarios.push_back(
         {"LOOPBACK-07", "concurrent senders on one handle",
          "two application threads sending acknowledged messages on the same client handle at the same time lose "
          "no message, mix no bytes and keep the order of each sender, while the server receives concurrently",
          {"start two threads that each send 100 messages of distinct length with CL_MIH_MAT_ACK and wait_for_ack "
           "on the client handle",
           "receive at the server while they send", "join the threads"},
          "every send is acknowledged, all 200 messages arrive exactly, and each sender's messages arrive in order",
          {}, {60, 61, 62}, test_concurrent_senders});
      scenarios.push_back(
         {"LOOPBACK-08", "debug client mode changed by a commlib thread while read (CS-3791)",
          "the service thread switches the debug client mode off while an application thread reads it in "
          "cl_com_application_debug(); run under ThreadSanitizer this shows the mode is accessed atomically",
          {"start a thread that calls cl_com_application_debug() in a loop",
           "switch the server's debug client mode on three times and wait until the service thread, finding no "
           "debug client, switches it off", "stop and join the thread"},
          "the mode is switched off each round, the reader saw it on and off; no ThreadSanitizer report",
          {}, {70, 71}, test_debug_mode_race});
   }
   for (ocs::module_test::Scenario &scenario : scenarios) {
      scenario.id += suffix;
      scenario.title += mode_text;
      scenario.body = [mode, body = std::move(scenario.body)]() {
         if (!ocs_test_commlib_up(mode)) {
            ocs::module_test::error("setup", "the commlib with a server and a client handle cannot be set up");
            return;
         }
         body();
      };
   }
   return scenarios;
}

/**
 * @brief Run the scenarios over a server and a client handle, first without and then with commlib threads
 * @param argc number of arguments
 * @param argv the arguments, see ocs::module_test::run()
 * @return 0 if every check passed, else 1
 */
int main(int argc, char *argv[]) {
   // a writer whose peer went away gets EPIPE instead of being killed, as in the daemons
   signal(SIGPIPE, SIG_IGN);

   std::vector<ocs::module_test::Scenario> scenarios = ocs_test_scenarios(CL_NO_THREAD);
   std::vector<ocs::module_test::Scenario> threaded = ocs_test_scenarios(CL_RW_THREAD);
   scenarios.insert(scenarios.end(), std::make_move_iterator(threaded.begin()),
                    std::make_move_iterator(threaded.end()));
   const int ret = ocs::module_test::run(argc, argv, scenarios);

   ocs_test_commlib_down();
   return ret;
}
