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
 * Both handles live in this process without threads (CL_NO_THREAD); the test drives them with
 * cl_commlib_trigger(). The server listens on a free port, so the test runs next to a cluster.
 */

#include <cstddef>
#include <cstdio>
#include <csignal>
#include <cstring>
#include <utility>
#include <vector>

#include <sys/time.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/lists/cl_log_list.h"
#include "uti/ocs_ByteBuffer.h"

#include "ocs_module_test.h"

namespace {
   constexpr unsigned long SERVER_ID = 1;       ///< component id of the server handle
   constexpr unsigned long TEST_TAG = 4711;     ///< tag of the test messages
   constexpr int RECEIVE_SECONDS = 20;          ///< how long a message may take to arrive
   constexpr std::size_t MiB = 1024 * 1024;     ///< one mebibyte

   cl_com_handle_t *server = nullptr; ///< the receiving handle, listening on a free port
   cl_com_handle_t *client = nullptr; ///< the sending handle

   /**
    * @brief Drop the commlib log, printing errors
    * @param list_p the log list
    * @return CL_RETVAL_OK
    */
   int
   ocs_test_log_flush(cl_raw_list_t *list_p) {
      cl_raw_list_lock(list_p);
      cl_log_list_elem_t *elem;
      while ((elem = cl_log_list_get_first_elem(list_p)) != nullptr) {
         if (elem->log_type == CL_LOG_ERROR && elem->log_message != nullptr) {
            printf("   commlib error: %s %s\n", elem->log_message,
                   elem->log_parameter != nullptr ? elem->log_parameter : "");
         }
         cl_log_list_del_log(list_p);
      }
      cl_raw_list_unlock(list_p);
      return CL_RETVAL_OK;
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
    * @brief Send a payload from the client to the server
    * @param payload the payload; taken over (empty afterwards) once the arguments have been checked
    * @return what cl_commlib_send_message() returns
    */
   int
   ocs_test_send(ocs::ByteBuffer &&payload) {
      return cl_commlib_send_message(client, server->local->comp_host, "server", SERVER_ID, CL_MIH_MAT_NAK,
                                     std::move(payload), nullptr, 0, TEST_TAG, false);
   }

   /**
    * @brief Receive the next message at the server, triggering both handles until it is there
    * @return the message, nullptr if none arrived within RECEIVE_SECONDS; free it with cl_com_free_message()
    */
   cl_com_message_t *
   ocs_test_receive() {
      struct timeval start{};
      gettimeofday(&start, nullptr);
      while (true) {
         cl_commlib_trigger(client, 0);
         cl_commlib_trigger(server, 0);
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
    * @return true if commlib took the payload over (the caller's buffer is empty) and it arrived exactly
    */
   bool
   ocs_test_round_trip(const std::size_t size, const unsigned seed) {
      auto data = ocs_test_payload(size, seed);
      const int ret = ocs_test_send(std::move(data));
      const bool taken = data.empty() && data.data() == nullptr; // NOLINT(bugprone-use-after-move)
      cl_com_message_t *message = ret == CL_RETVAL_OK ? ocs_test_receive() : nullptr;
      const bool arrived = ocs_test_payload_is(message, size, seed);
      if (message != nullptr) {
         cl_com_free_message(&message);
      }
      if (ret != CL_RETVAL_OK) {
         printf("   send of %zu bytes returned %s\n", size, cl_get_error_text(ret));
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
   const int no_handle = cl_commlib_send_message(nullptr, server->local->comp_host, "server", SERVER_ID,
                                                 CL_MIH_MAT_NAK, std::move(data), nullptr, 0, TEST_TAG, false);
   // NOLINTNEXTLINE(bugprone-use-after-move)
   const bool kept_no_handle = data.data() == original && data.size() == 64 && ocs_test_bytes_are(data.data(), 64, 7);
   const int no_id = cl_commlib_send_message(client, server->local->comp_host, "server", 0, CL_MIH_MAT_NAK,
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

/**
 * @brief Set up a server and a client handle without threads and run the scenarios over them
 * @param argc number of arguments
 * @param argv the arguments, see ocs::module_test::run()
 * @return 0 if every check passed and the connection closed cleanly, else 1
 */
int main(int argc, char *argv[]) {
   // a writer whose peer went away gets EPIPE instead of being killed, as in the daemons
   signal(SIGPIPE, SIG_IGN);
   if (cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_WARNING, ocs_test_log_flush) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }
   int error = CL_RETVAL_OK;
   server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "server", SERVER_ID,
                                 0, 10000);
   int port = 0;
   if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK || port <= 0) {
      printf("no server handle: %s\n", cl_get_error_text(error));
      cl_com_cleanup_commlib();
      return 1;
   }
   client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT, "client", 1, 0,
                                 10000);
   if (client == nullptr) {
      printf("no client handle: %s\n", cl_get_error_text(error));
      cl_commlib_shutdown_handle(server, false);
      cl_com_cleanup_commlib();
      return 1;
   }

   const int ret = ocs::module_test::run(argc, argv, {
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
   });

   // Without threads a handle only moves when it is triggered, and closing a connection blocks
   // until the peer answers the close message -- which the peer, living in this same thread,
   // never does. The close timeout ends the wait, so it is cut from a minute to a second here.
   client->close_connection_timeout = 1;
   server->close_connection_timeout = 1;
   cl_commlib_shutdown_handle(client, false);
   cl_commlib_shutdown_handle(server, false);
   cl_com_cleanup_commlib();
   return ret;
}
