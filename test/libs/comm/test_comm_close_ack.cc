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
 * @brief Module test: closing a connection with acknowledged messages the application has not checked (CS-3458)
 *
 * A message sent with CL_MIH_MAT_ACK stays in the send message list of its connection until the application asks
 * for its acknowledge with cl_commlib_check_for_ack(), or until the acknowledge timeout drops it. The close
 * handshake waited for empty message lists: the side that closes only leaves the wait for the CCRM when its send
 * list is empty, the side that answers the CCM only sends the CCRM when its own send list is empty. An acknowledged
 * message nobody checks kept the close waiting until the close connection timeout ended it.
 *
 * A message a thread waits for is different: its acknowledge must reach the waiter, so it still holds up the
 * close (CLOSE-ACK-03).
 *
 * A server and a client handle with commlib threads run in the same process. The close connection timeout is set
 * far above the time the close may take, so a close that waits for it fails the check.
 */

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <thread>

#include "comm/cl_commlib.h"
#include "comm/ocs_Message.h"
#include "comm/ocs_Connection.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/ocs_MessageList.h"
#include "uti/ocs_ByteBuffer.h"

#include "ocs_module_test.h"

namespace {
   constexpr unsigned long SERVER_ID = 1;   ///< component id of the server handle
   constexpr unsigned long CLIENT_ID = 1;   ///< component id of the client handle
   constexpr unsigned long TEST_TAG = 4711; ///< tag of the test messages
   constexpr int WAIT_SECONDS = 10;         ///< how long one step may take
   constexpr int CLOSE_TIMEOUT = 30;        ///< close connection timeout of both handles, far above CLOSE_SECONDS
   constexpr int CLOSE_SECONDS = 5;         ///< how long the close of a connection may take
   constexpr int WAITER_ROUNDS = 20;        ///< CLOSE-ACK-03: rounds with a synchronous sender

   cl_com_handle_t *server = nullptr;       ///< the handle that provides the service
   cl_com_handle_t *client = nullptr;       ///< the handle that connects to it

   /**
    * @brief Whether a handle holds an acknowledged message nobody checked yet
    * @param handle the handle
    * @return true if a message of one of its connections is acknowledged and still in the send list
    */
   bool
   ocs_test_holds_acknowledged(cl_com_handle_t *handle) {
      const ocs::comm::ConnectionList::Lock connection_list_lock = handle->connection_list->lock();
      for (ocs::comm::Connection *connection : handle->connection_list->connections(connection_list_lock)) {
         const ocs::comm::MessageList::Lock send_list_lock = connection->send_message_list->lock();
         for (const cl_com_message_t *message : connection->send_message_list->messages(send_list_lock)) {
            if (message->message_state == CL_MS_PROTOCOL && message->message_ack_flag == 1) {
               return true;
            }
         }
      }
      return false;
   }

   /**
    * @brief Wait until a handle holds an acknowledged message
    * @param handle the handle
    * @return true if it did within WAIT_SECONDS
    */
   bool
   ocs_test_wait_acknowledged(cl_com_handle_t *handle) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(WAIT_SECONDS);
      while (std::chrono::steady_clock::now() < end) {
         if (ocs_test_holds_acknowledged(handle)) {
            return true;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      return false;
   }

   /**
    * @brief Send one message
    * @param from the sending handle
    * @param to the receiving handle
    * @param ack_type whether the message wants an acknowledge
    * @return true if the send was accepted
    */
   bool
   ocs_test_send(cl_com_handle_t *from, cl_com_handle_t *to, const cl_xml_ack_type_t ack_type) {
      ocs::ByteBuffer payload;
      payload.resize(64);
      const int ret = cl_commlib_send_message(from, to->local->comp_host.c_str(), to->local->comp_name.c_str(),
                                              to->local->comp_id, ack_type, std::move(payload), nullptr, 0, TEST_TAG,
                                              false);
      if (ret != CL_RETVAL_OK) {
         printf("   send returned %s\n", ocs::comm::error_text(ret));
      }
      return ret == CL_RETVAL_OK;
   }

   /**
    * @brief Receive one message on a handle, waiting up to WAIT_SECONDS; receiving sends its acknowledge
    * @param handle the receiving handle
    * @return true if one was received (and freed)
    */
   bool
   ocs_test_receive_one(cl_com_handle_t *handle) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(WAIT_SECONDS);
      while (std::chrono::steady_clock::now() < end) {
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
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
    * @brief Wait until both handles have no connection left
    * @param seconds how long to wait
    * @return true if both connection lists became empty in time
    */
   bool
   ocs_test_wait_no_connection(const int seconds) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
      while (std::chrono::steady_clock::now() < end) {
         if (client->connection_list->size() == 0 && server->connection_list->size() == 0) {
            return true;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      return false;
   }

   /**
    * @brief Close the client's connection to the server and measure how long until both sides dropped it
    * @return the seconds the close took, or -1 if the connection was still there after CLOSE_TIMEOUT + WAIT_SECONDS
    */
   double
   ocs_test_close_and_measure() {
      const auto start = std::chrono::steady_clock::now();
      cl_commlib_close_connection(client, server->local->comp_host.c_str(), "server", SERVER_ID, false);
      if (!ocs_test_wait_no_connection(CLOSE_TIMEOUT + WAIT_SECONDS)) {
         return -1.0;
      }
      const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
      printf("   the close took %.2f s\n", took.count());
      return took.count();
   }
} // namespace

/**
 * @brief The closing side holds an acknowledged message [T01-T03]
 * @return nothing; CHECK records the results
 */
static void
test_closer_holds_acknowledged() {
   const bool sent = ocs_test_send(client, server, CL_MIH_MAT_ACK) && ocs_test_receive_one(server);
   CHECK(1, "the client sent a message that wants an acknowledge and the server received it", sent);
   CHECK(2, "the acknowledge reached the client, the message waits there for cl_commlib_check_for_ack()",
         sent && ocs_test_wait_acknowledged(client));
   const double took = ocs_test_close_and_measure();
   CHECK(3, "the client closes the connection without waiting for the close connection timeout",
         took >= 0.0 && took < CLOSE_SECONDS);
   ocs_test_wait_no_connection(CLOSE_TIMEOUT + WAIT_SECONDS);
}

/**
 * @brief The side that answers the CCM holds an acknowledged message [T04-T06]
 * @return nothing; CHECK records the results
 */
static void
test_answerer_holds_acknowledged() {
   // the client opens the connection, the server answers on it with a message that wants an acknowledge
   const bool sent = ocs_test_send(client, server, CL_MIH_MAT_NAK) && ocs_test_receive_one(server) &&
                     ocs_test_send(server, client, CL_MIH_MAT_ACK) && ocs_test_receive_one(client);
   CHECK(4, "the server sent a message that wants an acknowledge to the client and the client received it", sent);
   CHECK(5, "the acknowledge reached the server, the message waits there for cl_commlib_check_for_ack()",
         sent && ocs_test_wait_acknowledged(server));
   const double took = ocs_test_close_and_measure();
   CHECK(6, "the server answers the client's close and the connection is gone without waiting for the close "
            "connection timeout",
         took >= 0.0 && took < CLOSE_SECONDS);
   ocs_test_wait_no_connection(CLOSE_TIMEOUT + WAIT_SECONDS);
}

/**
 * @brief A thread waiting in a synchronous send gets its acknowledge although the peer closes at once [T07-T08]
 *
 * The acknowledgement of a message a thread waits for must not be dropped with the connection: the waiter would
 * get CL_RETVAL_CONNECTION_NOT_FOUND for a message that was delivered, and a caller such as qrsh's task start
 * sends it again. The window is narrow, the waiter usually checks its acknowledge before the close completes; the
 * rounds pin the outcome, they cannot force the race.
 *
 * @return nothing; CHECK records the results
 */
static void
test_waiter_keeps_acknowledge() {
   int received = 0;
   int acknowledged = 0;
   for (int round = 0; round < WAITER_ROUNDS; ++round) {
      std::atomic<int> send_result{CL_RETVAL_UNKNOWN};
      std::thread waiter([&send_result]() {
         ocs::ByteBuffer payload;
         payload.resize(64);
         send_result = cl_commlib_send_message(client, server->local->comp_host.c_str(), "server", SERVER_ID,
                                               CL_MIH_MAT_ACK, std::move(payload), nullptr, 0, TEST_TAG, true);
      });
      // receiving sends the acknowledge, the server closes right after it
      if (ocs_test_receive_one(server)) {
         ++received;
         cl_commlib_close_connection(server, client->local->comp_host.c_str(), "client", CLIENT_ID, false);
      }
      waiter.join();
      if (send_result == CL_RETVAL_OK) {
         ++acknowledged;
      } else {
         printf("   round %d: the synchronous send returned %s\n", round, ocs::comm::error_text(send_result));
      }
      ocs_test_wait_no_connection(CLOSE_TIMEOUT + WAIT_SECONDS);
   }
   printf("   %d rounds: %d messages received, %d synchronous sends acknowledged\n", WAITER_ROUNDS, received,
          acknowledged);
   CHECK(7, "the server received the message of every round", received == WAITER_ROUNDS);
   CHECK(8, "every synchronous send returns CL_RETVAL_OK although the server closes the connection right after "
            "receiving",
         acknowledged == WAITER_ROUNDS);
}

/**
 * @brief Set up a server and a client handle with commlib threads and run the scenarios
 * @param argc number of arguments
 * @param argv the arguments, see ocs::module_test::run()
 * @return 0 if every check passed, 1 if one failed
 */
int main(int argc, char *argv[]) {
   // a writer whose peer went away gets EPIPE instead of being killed, as in the daemons
   signal(SIGPIPE, SIG_IGN);
   if (cl_com_setup_commlib(CL_RW_THREAD) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }
   int error = CL_RETVAL_OK;
   server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "server", SERVER_ID,
                                 0, 100000);
   int port = 0;
   if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK || port <= 0) {
      printf("no server handle: %s\n", ocs::comm::error_text(error));
      cl_com_cleanup_commlib();
      return 1;
   }
   client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT, "client",
                                 CLIENT_ID, 0, 100000);
   if (client == nullptr) {
      printf("no client handle: %s\n", ocs::comm::error_text(error));
      cl_commlib_shutdown_handle(server, false);
      cl_com_cleanup_commlib();
      return 1;
   }
   // neither timeout may end a waiting close within CLOSE_SECONDS
   client->close_connection_timeout = CLOSE_TIMEOUT;
   server->close_connection_timeout = CLOSE_TIMEOUT;
   client->acknowledge_timeout = CLOSE_TIMEOUT;
   server->acknowledge_timeout = CLOSE_TIMEOUT;

   const int ret = ocs::module_test::run(argc, argv, {
      {"CLOSE-ACK-01", "close with an acknowledged message on the closing side (CS-3458)",
       "a message whose acknowledge arrived but was not checked by the application does not hold up the close of "
       "its connection",
       {"send a message that wants an acknowledge from the client, receive it on the server",
        "wait until the acknowledge reached the client, do not check for it",
        "close the client's connection to the server"},
       "both handles dropped the connection well within the close connection timeout",
       {}, {1, 2, 3}, test_closer_holds_acknowledged},
      {"CLOSE-ACK-02", "close with an acknowledged message on the answering side (CS-3458)",
       "the side that gets the CCM answers it with the CCRM although it holds an acknowledged message nobody "
       "checked",
       {"open a connection from the client, send a message that wants an acknowledge from the server to the client, "
        "receive it on the client",
        "wait until the acknowledge reached the server, do not check for it",
        "close the client's connection to the server"},
       "both handles dropped the connection well within the close connection timeout",
       {}, {4, 5, 6}, test_answerer_holds_acknowledged},
      {"CLOSE-ACK-03", "a synchronous sender keeps its acknowledge when the peer closes (CS-3458)",
       "an acknowledged message a thread waits for still holds up the close, so the waiter finds its acknowledge "
       "instead of a vanished connection",
       {"a thread sends a message from the client and waits for its acknowledge",
        "the server receives it, which sends the acknowledge, and closes the connection to the client at once",
        "repeat"},
       "every synchronous send returns CL_RETVAL_OK",
       {}, {7, 8}, test_waiter_keeps_acknowledge},
   });

   cl_commlib_shutdown_handle(client, false);
   cl_commlib_shutdown_handle(server, false);
   cl_com_cleanup_commlib();
   return ret;
}
