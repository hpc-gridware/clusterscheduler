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
 * @brief Module test: closing a connection while another thread receives on the same handle (CS-3425)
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
 */

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <csignal>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/lists/cl_log_list.h"
#include "uti/sge_stdlib.h"

#include "ocs_module_test.h"

namespace {
   constexpr unsigned long SERVER_ID = 1;    ///< component id of the server handle
   constexpr unsigned long CLIENT_ID = 1;    ///< component id of the client handle
   constexpr unsigned long TEST_TAG = 4711;  ///< tag of the test messages
   constexpr int ROUNDS = 50;                ///< how often a connection with unread messages is closed
   constexpr int BURST = 50;                 ///< messages sent per round
   constexpr int READY_SECONDS = 10;         ///< how long the first message of a burst may take to arrive
   constexpr int CLOSE_SECONDS = 5;          ///< close timeout of both handles
   constexpr int WATCHDOG_SECONDS = 60;      ///< a round that takes longer counts as a deadlock

   cl_com_handle_t *server = nullptr;        ///< the handle that receives and closes
   cl_com_handle_t *client = nullptr;        ///< the handle that sends

   std::atomic<int> rounds_done{0};          ///< rounds finished by the closing thread
   std::atomic<long> messages_received{0};   ///< messages fetched by the receiving thread
   std::atomic<bool> stop_receiver{false};   ///< tells the receiving thread to end
   std::atomic<bool> stop_watchdog{false};   ///< tells the watchdog to end

   /**
    * @brief Drop the commlib log, printing errors
    * @param list_p the log list to empty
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
    * @brief The number of messages the server has ready for the application
    * @return the counter, read under the messages ready mutex
    */
   unsigned long
   ocs_test_messages_ready() {
      pthread_mutex_lock(server->messages_ready_mutex);
      const unsigned long ready = server->messages_ready_for_read;
      pthread_mutex_unlock(server->messages_ready_mutex);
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
    * @return true if every send was accepted
    */
   bool
   ocs_test_send_burst() {
      bool ok = true;
      for (int i = 0; i < BURST && ok; ++i) {
         auto *payload = reinterpret_cast<cl_byte_t *>(sge_malloc(64));
         memset(payload, 0, 64);
         // the commlib takes the buffer over (copy_data false) and frees it
         const int ret = cl_commlib_send_message(client, server->local->comp_host, "server", SERVER_ID,
                                                 CL_MIH_MAT_NAK, &payload, 64, nullptr, 0, TEST_TAG, false, false);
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
} // namespace

/**
 * @brief Close the connection with unread messages ROUNDS times while another thread receives
 * @return nothing; CHECK records the results
 */
static void
test_close_while_receiving() {
   std::thread watchdog(ocs_test_watchdog);
   std::thread receiver(ocs_test_receiver);

   bool sent = true;
   int closed_with_unread = 0;
   bool close_codes_ok = true;
   for (int round = 0; round < ROUNDS && sent; ++round) {
      sent = ocs_test_send_burst();
      if (sent && ocs_test_wait_ready()) {
         ++closed_with_unread;
      }
      const int ret = cl_commlib_close_connection(server, client->local->comp_host, "client", CLIENT_ID, false);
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
   CHECK(1, "every burst is accepted for sending", sent);
   CHECK(2, "all rounds finish, closing and receiving on one handle do not deadlock", rounds_done.load() == ROUNDS);
   CHECK(3, "most rounds close a connection that still has unread messages", closed_with_unread >= ROUNDS / 2);
   CHECK(4, "every close returns OK or CONNECTION_NOT_FOUND", close_codes_ok);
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
   });

   client->close_connection_timeout = 1;
   server->close_connection_timeout = 1;
   cl_commlib_shutdown_handle(client, false);
   cl_commlib_shutdown_handle(server, false);
   cl_com_cleanup_commlib();
   return ret;
}
