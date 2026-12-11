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
 * @brief Module test: closing a connection while another thread receives on the same handle (CS-3425, CS-3439)
 *
 * cl_commlib_close_connection() took the received message list of the connection before the messages ready mutex
 * and the received message queue, cl_commlib_receive_message() takes them the other way round. Two application
 * threads on one handle - one receiving, one closing a connection that has unread messages - could deadlock.
 *
 * The test runs the commlib with its own threads (CL_RW_THREAD). A client handle sends bursts of messages to a
 * server handle in the same process. One thread calls cl_commlib_receive_message() on the server in a loop, the
 * main thread closes the server's connection to the client while messages of it are still unread, and the next
 * burst opens a new connection. A watchdog ends the process with exit code 2 if no round finishes for
 * WATCHDOG_SECONDS, so a deadlock fails the test instead of hanging it.
 *
 * cl_commlib_receive_message() sent the acknowledge and ran the connection close processing of the connection a
 * message came in on without the connection list lock, while the commlib threads change the same connection state
 * under it (CS-3439). The work now runs after the receive side locks are released, under the connection list, and
 * only if the connection is still the one the message came in on. CLOSE-RECV-02 stops the receiving thread exactly
 * in that window with the debug test hook of cl_commlib_receive_message(), lets the peer close the connection and
 * open a new one, and shows that the acknowledge is skipped for the old connection and still arrives on the new
 * one. CLOSE-RECV-03 repeats the close of CLOSE-RECV-01 with messages that want an acknowledge, so the
 * acknowledge path runs concurrently with the close; with ThreadSanitizer it is the race detector's workload.
 */

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <csignal>
#include <mutex>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/lists/cl_log_list.h"
#include "uti/ocs_ByteBuffer.h"

#include "ocs_module_test.h"

#ifndef __has_feature
/** @brief Stand-in for the clang feature test on compilers that lack it
 * @param x the feature being asked about; the answer is always "no"
 */
#  define __has_feature(x) 0
#endif

#if defined(__SANITIZE_ADDRESS__) || __has_feature(address_sanitizer)
/// AddressSanitizer keeps freed memory in quarantine, so a new connection practically never takes the address of a
/// closed one; CLOSE-RECV-02 then neither requires such a round nor adds rounds to find one
#  define OCS_TEST_ADDRESS_REUSE_EXPECTED 0
#else
/// The allocator hands out the address of a closed connection again, CLOSE-RECV-02 waits for such a round
#  define OCS_TEST_ADDRESS_REUSE_EXPECTED 1
#endif

namespace {
   constexpr unsigned long SERVER_ID = 1;    ///< component id of the server handle
   constexpr unsigned long CLIENT_ID = 1;    ///< component id of the client handle
   constexpr unsigned long TEST_TAG = 4711;  ///< tag of the test messages
   constexpr int ROUNDS = 50;                ///< how often a connection with unread messages is closed
   constexpr int ACK_ROUNDS = 20;            ///< CLOSE-RECV-03: rounds; each one waits for the close timeout
   constexpr int BURST = 50;                 ///< messages sent per round
   constexpr int READY_SECONDS = 10;         ///< how long the first message of a burst may take to arrive
   constexpr int CLOSE_SECONDS = 5;          ///< close timeout of both handles
   constexpr int WATCHDOG_SECONDS = 60;      ///< a round that takes longer counts as a deadlock
   constexpr int GAP_ROUNDS = 10;            ///< CLOSE-RECV-02: rounds with a close inside the acknowledge window
   /// CLOSE-RECV-02: more rounds while no address was reused yet
   constexpr int GAP_ROUNDS_MAX = OCS_TEST_ADDRESS_REUSE_EXPECTED ? 40 : GAP_ROUNDS;
   constexpr int WAIT_SECONDS = 10;          ///< how long one step of a round or a quiesce may take

   cl_com_handle_t *server = nullptr;        ///< the handle that receives and closes
   cl_com_handle_t *client = nullptr;        ///< the handle that sends

   std::atomic<int> rounds_done{0};          ///< rounds finished by the closing thread
   std::atomic<long> messages_received{0};   ///< messages fetched by the receiving thread
   std::atomic<bool> stop_receiver{false};   ///< tells the receiving thread to end
   std::atomic<bool> stop_watchdog{false};   ///< tells the watchdog to end

   /**
    * @brief Drop the commlib log, printing errors
    * @param entries the messages in the order they were logged
    * @return CL_RETVAL_OK
    */
   int
   ocs_test_log_flush(const std::vector<ocs::comm::LogEntry> &entries) {
      for (const ocs::comm::LogEntry &entry : entries) {
         if (entry.type == CL_LOG_ERROR && !entry.message.empty()) {
            printf("   commlib error: %s %s\n", entry.message.c_str(), entry.parameter.c_str());
         }
      }
      return CL_RETVAL_OK;
   }

   /**
    * @brief The number of messages the server has ready for the application
    * @return the counter, read under the messages ready mutex
    */
   unsigned long
   ocs_test_messages_ready() {
      pthread_mutex_lock(&server->messages_ready_mutex);
      const unsigned long ready = server->messages_ready_for_read;
      pthread_mutex_unlock(&server->messages_ready_mutex);
      return ready;
   }

   /**
    * @brief Receive on the server handle until told to stop, freeing what arrives
    * @return nothing
    */
   void
   ocs_test_receiver() {
      while (!stop_receiver.load()) {
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         cl_commlib_receive_message(server, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         if (message != nullptr) {
            cl_com_free_message(&message);
            ++messages_received;
         }
      }
   }

   /**
    * @brief End the process if the closing thread makes no progress for WATCHDOG_SECONDS
    * @return nothing; does not return if a deadlock is detected
    */
   void
   ocs_test_watchdog() {
      int last = -1;
      int still = 0;
      while (!stop_watchdog.load()) {
         std::this_thread::sleep_for(std::chrono::seconds(1));
         const int now = rounds_done.load();
         still = now == last ? still + 1 : 0;
         last = now;
         if (still >= WATCHDOG_SECONDS) {
            printf("DEADLOCK: no round finished for %d seconds after %d rounds (%ld messages received)\n",
                   WATCHDOG_SECONDS, now, messages_received.load());
            fflush(stdout);
            _exit(2);
         }
      }
   }

   /**
    * @brief Send a burst of messages from the client to the server
    * @param ack_type whether the messages want an acknowledge from the receiving application
    * @return true if every send was accepted
    */
   bool
   ocs_test_send_burst(const cl_xml_ack_type_t ack_type) {
      bool ok = true;
      for (int i = 0; i < BURST && ok; ++i) {
         ocs::ByteBuffer payload;
         payload.resize(64);
         const int ret = cl_commlib_send_message(client, server->local->comp_host.c_str(), "server", SERVER_ID,
                                                 ack_type, std::move(payload), nullptr, 0, TEST_TAG, false);
         if (ret != CL_RETVAL_OK) {
            printf("   send returned %s\n", cl_get_error_text(ret));
            ok = false;
         }
      }
      return ok;
   }

   /**
    * @brief Wait until the server has at least one unread message
    * @return true if one arrived within READY_SECONDS
    */
   bool
   ocs_test_wait_ready() {
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(READY_SECONDS);
      while (std::chrono::steady_clock::now() < end) {
         if (ocs_test_messages_ready() > 0) {
            return true;
         }
         std::this_thread::sleep_for(std::chrono::microseconds(200));
      }
      return false;
   }

   /**
    * @brief Take every message the server has ready, without waiting, and free it
    * @return nothing
    */
   void
   ocs_test_drain_server() {
      for (;;) {
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         cl_commlib_receive_message(server, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         if (message == nullptr) {
            return;
         }
         cl_com_free_message(&message);
      }
   }

   /**
    * @brief Bring both handles to rest: no connection between them and no unread message at the server
    *
    * Used at scenario and round boundaries, so that a scenario never sees a message or a connection that an
    * earlier one left behind. Must not run while another thread receives on the server.
    *
    * @return true if both connection lists became empty and no message is left within WAIT_SECONDS
    */
   bool
   ocs_test_quiesce() {
      ocs_test_drain_server();
      cl_commlib_close_connection(client, server->local->comp_host.c_str(), "server", SERVER_ID, false);
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(WAIT_SECONDS);
      while (std::chrono::steady_clock::now() < end) {
         ocs_test_drain_server();
         if (client->connection_list->size() == 0 && server->connection_list->size() == 0 &&
             ocs_test_messages_ready() == 0) {
            return true;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      printf("   quiesce: %zu client and %zu server connections, %lu messages ready left\n",
             client->connection_list->size(), server->connection_list->size(), ocs_test_messages_ready());
      return false;
   }
} // namespace

/**
 * @brief Close the connection with unread messages a number of times while another thread receives
 *
 * @param rounds how often
 * @param ack_type whether the messages want an acknowledge from the receiving application
 * @param close_at_client close from the client side (the server's receiving thread then drains the connection
 *                        while it closes) instead of from the server side
 * @param first_check the id of the first of the four CHECKs of the scenario
 * @return nothing; CHECK records the results
 */
static void
ocs_test_close_rounds(const int rounds, const cl_xml_ack_type_t ack_type, const bool close_at_client,
                      const int first_check) {
   if (!ocs_test_quiesce()) {
      printf("   the handles did not come to rest before the scenario\n");
   }
   rounds_done = 0;
   messages_received = 0;
   stop_receiver = false;
   stop_watchdog = false;
   std::thread watchdog(ocs_test_watchdog);
   std::thread receiver(ocs_test_receiver);

   bool sent = true;
   int closed_with_unread = 0;
   bool close_codes_ok = true;
   for (int round = 0; round < rounds && sent; ++round) {
      sent = ocs_test_send_burst(ack_type);
      if (sent && ocs_test_wait_ready()) {
         ++closed_with_unread;
      }
      const int ret = close_at_client
                         ? cl_commlib_close_connection(client, server->local->comp_host.c_str(), "server", SERVER_ID,
                                                       false)
                         : cl_commlib_close_connection(server, client->local->comp_host.c_str(), "client", CLIENT_ID,
                                                       false);
      if (ret != CL_RETVAL_OK && ret != CL_RETVAL_CONNECTION_NOT_FOUND) {
         printf("   round %d: close returned %s\n", round, cl_get_error_text(ret));
         close_codes_ok = false;
      }
      ++rounds_done;
      cl_log_list_flush();
   }

   stop_receiver = true;
   receiver.join();
   stop_watchdog = true;
   watchdog.join();

   printf("   %d rounds, %d closed with unread messages, %ld messages received\n", rounds_done.load(),
          closed_with_unread, messages_received.load());
   CHECK(first_check, "every burst is accepted for sending", sent);
   CHECK(first_check + 1, "all rounds finish, closing and receiving on one handle do not deadlock",
         rounds_done.load() == rounds);
   CHECK(first_check + 2, "most rounds close a connection that still has unread messages",
         closed_with_unread >= rounds / 2);
   CHECK(first_check + 3, "every close returns OK or CONNECTION_NOT_FOUND", close_codes_ok);
}

/**
 * @brief CLOSE-RECV-01: the server closes the connection while another thread receives (CS-3425)
 * @return nothing; CHECK records the results
 */
static void
test_close_while_receiving() {
   ocs_test_close_rounds(ROUNDS, CL_MIH_MAT_NAK, false, 1);
}

/**
 * @brief CLOSE-RECV-03: the client closes while the server receives messages that want an acknowledge (CS-3439)
 *
 * The client's close handshake does not finish while its messages wait for their acknowledge, so every round ends
 * with the client's close timeout (the same before CS-3439); the timeout is lowered to keep the run short.
 *
 * @return nothing; CHECK records the results
 */
static void
test_close_while_acknowledging() {
   client->close_connection_timeout = 1;
   ocs_test_close_rounds(ACK_ROUNDS, CL_MIH_MAT_ACK, true, 20);
   client->close_connection_timeout = CLOSE_SECONDS;
}

#if defined(ENABLE_DEBUG_CHECKS)
namespace {
   /** @brief What the test hook of cl_commlib_receive_message() shares with the main thread (CLOSE-RECV-02) */
   struct GapState {
      std::mutex mutex;                                   ///< guards the members below
      std::condition_variable changed;                    ///< notified on every change
      bool armed = false;                                 ///< the next `released` call stops in the window
      bool in_gap = false;                                ///< the receiving thread waits in the window
      bool open = false;                                  ///< lets the receiving thread go on
      bool pending = false;                               ///< the next `checked` belongs to the stopped receive
      const cl_com_connection_t *gap_connection = nullptr;   ///< the connection of the stopped receive
      int gap_result = -1;                                ///< `checked` for gap_connection: -1 not yet, 0/1 valid
      int last_result = -1;                               ///< `checked` of the latest receive: -1 not yet, 0/1
   };
   GapState gap;   ///< the state of CLOSE-RECV-02

   /**
    * @brief The test hook: stop in the acknowledge window when armed, record the validity check
    * @param point where cl_commlib_receive_message() calls the hook
    * @param connection the connection the message came in on; only compared
    * @param valid the result of the validity check at `checked`
    * @return nothing
    */
   void
   ocs_test_receive_hook(const ocs_commlib_receive_hook_point point, const cl_com_connection_t *connection,
                         const bool valid) {
      std::unique_lock lock(gap.mutex);
      if (point == ocs_commlib_receive_hook_point::released) {
         if (gap.armed) {
            gap.armed = false;
            gap.gap_connection = connection;
            gap.in_gap = true;
            gap.changed.notify_all();
            gap.changed.wait_for(lock, std::chrono::seconds(3 * WAIT_SECONDS), [] { return gap.open; });
            gap.in_gap = false;
            gap.pending = true;
         }
      } else {
         if (gap.pending) {
            gap.pending = false;
            gap.gap_result = valid ? 1 : 0;
         }
         gap.last_result = valid ? 1 : 0;
         gap.changed.notify_all();
      }
   }

   /**
    * @brief Wait for a condition on the gap state
    * @param lock the held lock of gap.mutex
    * @param predicate the condition
    * @return true if it became true within WAIT_SECONDS
    */
   template<typename Predicate>
   bool
   ocs_test_gap_wait(std::unique_lock<std::mutex> &lock, Predicate predicate) {
      return gap.changed.wait_for(lock, std::chrono::seconds(WAIT_SECONDS), predicate);
   }

   /**
    * @brief Wait until a condition on the server's connection list holds
    * @param predicate called with the list and its held lock
    * @return true if it held within WAIT_SECONDS
    */
   template<typename Predicate>
   bool
   ocs_test_wait_connection_list(Predicate predicate) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(WAIT_SECONDS);
      while (std::chrono::steady_clock::now() < end) {
         {
            const ocs::comm::ConnectionList::Lock lock = server->connection_list->lock();
            if (predicate(*server->connection_list, lock)) {
               return true;
            }
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return false;
   }

   /**
    * @brief Send one message from the client to the server that wants an acknowledge
    * @param mid receives the message id
    * @return true if the send was accepted
    */
   bool
   ocs_test_send_ack_message(unsigned long *mid) {
      ocs::ByteBuffer payload;
      payload.resize(64);
      const int ret = cl_commlib_send_message(client, server->local->comp_host.c_str(), "server", SERVER_ID,
                                              CL_MIH_MAT_ACK,
                                              std::move(payload), mid, 0, TEST_TAG, false);
      if (ret != CL_RETVAL_OK) {
         printf("   send returned %s\n", cl_get_error_text(ret));
      }
      return ret == CL_RETVAL_OK;
   }

   /**
    * @brief Receive one message on the server, waiting up to WAIT_SECONDS
    * @return true if one was received (and freed)
    */
   bool
   ocs_test_receive_one() {
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(WAIT_SECONDS);
      while (std::chrono::steady_clock::now() < end) {
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         cl_commlib_receive_message(server, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         if (message != nullptr) {
            cl_com_free_message(&message);
            return true;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return false;
   }

   /**
    * @brief Wait until the client got the acknowledge of a message
    * @param mid the message id
    * @return true if cl_commlib_check_for_ack() reported it within WAIT_SECONDS
    */
   bool
   ocs_test_wait_ack(const unsigned long mid) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(WAIT_SECONDS);
      while (std::chrono::steady_clock::now() < end) {
         if (cl_commlib_check_for_ack(client, server->local->comp_host.c_str(), "server", SERVER_ID, mid, false) ==
             CL_RETVAL_OK) {
            return true;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return false;
   }
} // namespace
#endif

/**
 * @brief CLOSE-RECV-02: the connection is closed and replaced inside the acknowledge window (CS-3439)
 * @return nothing; CHECK records the results
 */
static void
test_close_in_acknowledge_window() {
#if !defined(ENABLE_DEBUG_CHECKS)
   ocs::module_test::unsupported("debug only: the test hook of cl_commlib_receive_message() exists in debug builds "
                                 "only");
#else
   // a stalled close handshake ends soon, the rounds wait for the removal anyway
   client->close_connection_timeout = 2;
   ocs_commlib_set_receive_hook(ocs_test_receive_hook);

   bool at_rest = ocs_test_quiesce();   // nothing CLOSE-RECV-01 left behind may be taken for the first message
   int rounds = 0;
   int stopped = 0;           // the receiving thread stopped in the window
   int removed = 0;           // the old connection left the server's list while it waited
   int replaced = 0;          // a new connection came up meanwhile
   int same_address = 0;      // ... at the address of the old one
   int skipped = 0;           // the check rejected the old connection, no acknowledge was sent on it
   int reused_skipped = 0;    // ... and that connection's address was taken by the new one
   int acknowledged = 0;      // the message on the new connection was received and acknowledged
   // the mark is only proven by a round in which the new connection took the address of the old one, where a plain
   // membership test would wrongly accept it; such a round is the rule, but rounds are added until one happened
   for (int round = 0; round < GAP_ROUNDS || (same_address == 0 && round < GAP_ROUNDS_MAX); ++round, ++rounds) {
      if (!ocs_test_send_ack_message(nullptr) || !ocs_test_wait_ready()) {
         printf("   round %d: first message did not arrive\n", round);
         break;
      }
      {
         std::unique_lock lock(gap.mutex);
         gap.armed = true;
         gap.in_gap = false;
         gap.open = false;
         gap.pending = false;
         gap.gap_connection = nullptr;
         gap.gap_result = -1;
         gap.last_result = -1;
      }
      std::thread receiver([] { ocs_test_receive_one(); });
      bool round_ok = false;
      const cl_com_connection_t *old_connection = nullptr;
      {
         std::unique_lock lock(gap.mutex);
         if (ocs_test_gap_wait(lock, [] { return gap.in_gap; })) {
            ++stopped;
            old_connection = gap.gap_connection;
            round_ok = true;
         }
      }
      if (round_ok) {
         // the peer closes while the receiving thread is in the window; wait until the server dropped the connection
         cl_commlib_close_connection(client, server->local->comp_host.c_str(), "server", SERVER_ID, false);
         round_ok = ocs_test_wait_connection_list([old_connection](const ocs::comm::ConnectionList &list,
                                                                   const ocs::comm::ConnectionList::Lock &lock) {
            return !list.contains(lock, old_connection);
         });
         removed += round_ok ? 1 : 0;
      }
      unsigned long second_mid = 0;
      bool reused = false;
      if (round_ok) {
         // a new connection, often at the address of the freed one
         round_ok = ocs_test_send_ack_message(&second_mid) && ocs_test_wait_ready();
         replaced += round_ok ? 1 : 0;
         if (round_ok) {
            const ocs::comm::ConnectionList::Lock lock = server->connection_list->lock();
            reused = server->connection_list->contains(lock, old_connection);
            same_address += reused ? 1 : 0;
         }
      }
      {
         std::unique_lock lock(gap.mutex);
         gap.open = true;
         gap.changed.notify_all();
         if (ocs_test_gap_wait(lock, [] { return gap.gap_result != -1; }) && gap.gap_result == 0) {
            ++skipped;
            reused_skipped += reused ? 1 : 0;
         }
      }
      receiver.join();
      if (round_ok && ocs_test_receive_one()) {
         bool passed = false;
         {
            std::unique_lock lock(gap.mutex);
            passed = gap.last_result == 1;
         }
         if (passed && ocs_test_wait_ack(second_mid)) {
            ++acknowledged;
         }
      }
      at_rest = ocs_test_quiesce() && at_rest;
      cl_log_list_flush();
   }
   ocs_commlib_set_receive_hook(nullptr);
   client->close_connection_timeout = CLOSE_SECONDS;

   printf("   %d rounds: %d stopped in the window, %d removed, %d replaced (%d at the same address), %d acknowledges "
          "skipped (%d at a reused address), %d acknowledged on the new connection\n", rounds, stopped, removed,
          replaced, same_address, skipped, reused_skipped, acknowledged);
   if (same_address == 0) {
      printf("   no round reused the address of the closed connection within %d rounds: the mark is not proven\n",
             GAP_ROUNDS_MAX);
   }
   CHECK(10, "every round stops the receiving thread between the release of the receive locks and the check",
         stopped == rounds);
   CHECK(11, "the closed connection leaves the server's list while the receiving thread waits in the window",
         removed == rounds);
   CHECK(12, "a new connection comes up while the receiving thread waits", replaced == rounds);
   CHECK(13, "the check rejects the closed connection every time: no acknowledge and no close processing on a "
             "removed connection", skipped == rounds);
   CHECK(14, "the message on the new connection passes the check and its acknowledge reaches the client",
         acknowledged == rounds);
#if OCS_TEST_ADDRESS_REUSE_EXPECTED
   CHECK(15, "at least one round replaces the closed connection by a new one at the same address, and the check "
             "rejects the old one there too: the mark, not list membership, makes the decision",
         same_address > 0 && reused_skipped == same_address);
#else
   CHECK(15, "every round that replaces the closed connection by a new one at the same address rejects the old one "
             "(AddressSanitizer: such a round is not required)",
         reused_skipped == same_address);
#endif
   CHECK(16, "the handles come to rest before the scenario and after every round: no connection, no unread message",
         at_rest);
#endif
}


/**
 * @brief Set up a server and a client handle with commlib threads and run the scenario
 * @param argc number of arguments
 * @param argv the arguments, see ocs::module_test::run()
 * @return 0 if every check passed, 1 if one failed, 2 if the watchdog detected a deadlock
 */
int main(int argc, char *argv[]) {
   // a writer whose peer went away gets EPIPE instead of being killed, as in the daemons
   signal(SIGPIPE, SIG_IGN);
   if (cl_com_setup_commlib(CL_RW_THREAD, CL_LOG_WARNING, ocs_test_log_flush) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }
   int error = CL_RETVAL_OK;
   server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "server", SERVER_ID,
                                 0, 100000);
   int port = 0;
   if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK || port <= 0) {
      printf("no server handle: %s\n", cl_get_error_text(error));
      cl_com_cleanup_commlib();
      return 1;
   }
   client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT, "client",
                                 CLIENT_ID, 0, 100000);
   if (client == nullptr) {
      printf("no client handle: %s\n", cl_get_error_text(error));
      cl_commlib_shutdown_handle(server, false);
      cl_com_cleanup_commlib();
      return 1;
   }

   // a close handshake that stalls ends after CLOSE_SECONDS, well inside the watchdog time, so only a deadlock
   // trips the watchdog
   client->close_connection_timeout = CLOSE_SECONDS;
   server->close_connection_timeout = CLOSE_SECONDS;

   const int ret = ocs::module_test::run(argc, argv, {
      {"CLOSE-RECV-01", "close a connection while another thread receives (CS-3425)",
       "cl_commlib_close_connection() and cl_commlib_receive_message() on the same handle from two threads take "
       "the receive side locks in the same order and cannot deadlock",
       {"start a thread that receives on the server handle in a loop",
        "send a burst of messages from the client, wait until one is ready at the server",
        "close the server's connection to the client with return_for_messages false",
        "repeat; a watchdog ends the process with exit code 2 if a round does not finish in time"},
       "all rounds finish, most of them close a connection with unread messages, every close returns OK or "
       "CONNECTION_NOT_FOUND",
       {}, {1, 2, 3, 4}, test_close_while_receiving},
      {"CLOSE-RECV-02", "close and replace the connection inside the acknowledge window (CS-3439)",
       "cl_commlib_receive_message() acknowledges a message and runs the close processing only on the connection it "
       "came in on, checked under the connection list after the receive side locks are released; a connection that "
       "was closed meanwhile, also one replaced by a new connection at the same address, gets neither",
       {"install the test hook of cl_commlib_receive_message() (debug builds only)",
        "send a message that wants an acknowledge, let a thread receive it and stop it in the hook after the receive "
        "side locks are released",
        "close the connection from the client and wait until the server dropped it",
        "send a second message, which opens a new connection, often at the address of the old one",
        "let the receiving thread go on: the check must reject the old connection",
        "receive the second message: it passes the check and the client gets its acknowledge",
        "bring both handles to rest (drain, close, wait for the removal) before the scenario and after each round; "
        "add rounds (at most GAP_ROUNDS_MAX) until one reused the address of the closed connection"},
       "every round stops in the window, the old connection is gone and replaced, the check rejects it every time, "
       "at least one round does so at a reused address, and the acknowledge of the second message arrives",
       {}, {10, 11, 12, 13, 14, 15, 16}, test_close_in_acknowledge_window},
      {"CLOSE-RECV-03", "close a connection while the receiving thread acknowledges (CS-3439)",
       "acknowledges and close processing of received messages run concurrently with the close of the same "
       "connection without a deadlock; under ThreadSanitizer the run shows no data race on the connection",
       {"start a thread that receives on the server handle in a loop",
        "send a burst of messages that want an acknowledge, wait until one is ready at the server",
        "close the client's connection to the server: the server drains and acknowledges while it closes",
        "repeat; a watchdog ends the process with exit code 2 if a round does not finish in time"},
       "all rounds finish, most of them close a connection with unread messages, every close returns OK or "
       "CONNECTION_NOT_FOUND",
       {}, {20, 21, 22, 23}, test_close_while_acknowledging},
   });

   client->close_connection_timeout = 1;
   server->close_connection_timeout = 1;
   cl_commlib_shutdown_handle(client, false);
   cl_commlib_shutdown_handle(server, false);
   cl_com_cleanup_commlib();
   return ret;
}
