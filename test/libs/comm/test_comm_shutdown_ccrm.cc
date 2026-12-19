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
 * @brief Module test: the last message of a client survives the shutdown after SIGINT or SIGTERM (CS-3158)
 *
 * A client that ends after SIGINT or SIGTERM ignores the commlib timeouts. Its handle shutdown then closes the
 * connection once the connection close message (CCM) is written, without waiting for the close response (CCRM).
 * The peer deletes the messages of a closed connection which its application has not taken yet, so a message sent
 * last, e.g. the exit message of an event client, could get lost. The peer answers the CCM only once its application
 * has taken every message of the connection; a handle that waits for the CCRM also when timeouts are ignored
 * (cl_com_set_wait_for_ccrm_ignored_timeouts()) keeps the connection until then. The wait is bounded
 * (CL_DEFINE_CCM_WRITE_IGNORED_TIMEOUTS), so a peer that does not answer delays the end of the client by a few
 * seconds at most; a peer that takes the message only later than that still loses it.
 *
 * Every scenario runs with both thread modes of the client side: CL_NO_THREAD, which most clients use, and
 * CL_RW_THREAD, which DRMAA uses.
 *
 * The flag that makes the commlib ignore timeouts belongs to the process, so the server runs in a child process,
 * like sge_qmaster, which does not ignore timeouts while its clients end. The parent tells it through a pipe when to
 * take the message and learns through a second pipe whether it got it. Every scenario creates its own client
 * handle, because the scenario shuts it down.
 */

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/lists/cl_log_list.h"
#include "uti/sge_stdlib.h"

#include "ocs_module_test.h"

namespace {
   constexpr unsigned long SERVER_ID = 1;    ///< component id of the server handle
   constexpr unsigned long CLIENT_ID = 1;    ///< component id of the client handles
   constexpr unsigned long TEST_TAG = 4713;  ///< tag of the test messages
   constexpr int TIMEOUT = 30;               ///< acknowledge and close timeout of the handles, far above the bounds
   constexpr int TAKE_DELAY_MS = 500;        ///< CCRM-01: how long the server application waits before it receives
   constexpr int RECEIVE_MS = 3000;          ///< how long the server application tries to receive
   constexpr int NO_TAKE_MS = 6000;          ///< CCRM-02: how long the server application does not receive
   constexpr double SHUTDOWN_BOUND = 5.0;    ///< the longest a shutdown may take, in seconds

   /** @brief What the parent asks the server process to do with the next message */
   struct ServerCommand {
      char what;          ///< 'T' take the message after delay_ms, 'N' do not take it for delay_ms, 'Q' quit
      int delay_ms;       ///< see what
   };

   int server_port = 0;  ///< the service port of the server process
   int to_server = -1;   ///< write end of the command pipe
   int from_server = -1; ///< read end of the answer pipe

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
    * @brief Receive one message on a handle, trying for a while
    * @param handle the receiving handle
    * @param milliseconds how long to try
    * @return true if one was received (and freed)
    */
   bool
   ocs_test_receive(cl_com_handle_t *handle, const int milliseconds) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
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
    * @brief The server process: provide the service and handle the commands of the parent until 'Q'
    * @param commands read end of the command pipe
    * @param answers write end of the answer pipe; gets the port first, then one result byte per command
    * @return the exit status of the child
    */
   int
   ocs_test_server_process(const int commands, const int answers) {
      signal(SIGPIPE, SIG_IGN);
      int port = 0;
      cl_com_handle_t *server = nullptr;
      if (cl_com_setup_commlib(CL_RW_THREAD, CL_LOG_WARNING, ocs_test_log_flush) == CL_RETVAL_OK) {
         int error = CL_RETVAL_OK;
         server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT, "server",
                                       SERVER_ID, 0, 100000);
         if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK) {
            port = 0;
         } else {
            server->close_connection_timeout = TIMEOUT;
            server->acknowledge_timeout = TIMEOUT;
         }
      }
      if (!ocs_test_write_all(answers, &port, sizeof(port)) || port <= 0) {
         return 1;
      }
      ServerCommand command{};
      while (ocs_test_read_all(commands, &command, sizeof(command)) && command.what != 'Q') {
         std::this_thread::sleep_for(std::chrono::milliseconds(command.delay_ms));
         // 'N': the connection is gone by now, a late receive must not find the message any more
         const char received = ocs_test_receive(server, command.what == 'T' ? RECEIVE_MS : 100) ? '1' : '0';
         ocs_test_write_all(answers, &received, 1);
      }
      cl_commlib_shutdown_handle(server, false);
      cl_com_cleanup_commlib();
      return 0;
   }

   /**
    * @brief Send a message, then shut the client down with ignored timeouts while the server takes it late or never
    *
    * The commlib of the client side is set up for the scenario and cleaned up after it.
    *
    * @param mode the thread mode of the client side
    * @param command what the server does with the message
    * @param[out] received whether the server application got the message
    * @param[out] shutdown_seconds how long the shutdown of the client took
    * @return true if the client handle could be set up, the message was sent and the server answered
    */
   bool
   ocs_test_send_and_shut_down(const cl_thread_mode_t mode, const ServerCommand command, bool *received,
                               double *shutdown_seconds) {
      *received = false;
      *shutdown_seconds = -1.0;
      if (cl_com_setup_commlib(mode, CL_LOG_WARNING, ocs_test_log_flush) != CL_RETVAL_OK) {
         printf("   cl_com_setup_commlib() failed\n");
         return false;
      }
      // the select timeout of a GDI client handle: 1 s
      int error = CL_RETVAL_OK;
      cl_com_handle_t *client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, server_port,
                                                     CL_TCP_DEFAULT, "client", CLIENT_ID, 1, 0);
      if (client == nullptr) {
         printf("   no client handle: %s\n", cl_get_error_text(error));
         cl_com_cleanup_commlib();
         return false;
      }
      client->close_connection_timeout = TIMEOUT;
      client->acknowledge_timeout = TIMEOUT;
      cl_com_set_wait_for_ccrm_ignored_timeouts(client, true);

      auto *payload = reinterpret_cast<cl_byte_t *>(sge_malloc(64));
      memset(payload, 0, 64);
      // the commlib takes the buffer over (copy_data false) and frees it
      const int ret = cl_commlib_send_message(client, client->local->comp_host, "server", SERVER_ID, CL_MIH_MAT_NAK,
                                              &payload, 64, nullptr, 0, TEST_TAG, false, false);
      if (ret != CL_RETVAL_OK) {
         printf("   send returned %s\n", cl_get_error_text(ret));
         cl_commlib_shutdown_handle(client, false);
         cl_com_cleanup_commlib();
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
      if (!ocs_test_write_all(to_server, &command, sizeof(command))) {
         cl_commlib_shutdown_handle(client, false);
         cl_com_cleanup_commlib();
         return false;
      }

      cl_com_ignore_timeouts(true);
      const auto start = std::chrono::steady_clock::now();
      cl_commlib_shutdown_handle(client, false);
      const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;
      cl_com_ignore_timeouts(false);
      cl_com_cleanup_commlib();

      char answer = '0';
      const bool answered = ocs_test_read_all(from_server, &answer, 1);
      *received = answer == '1';
      *shutdown_seconds = took.count();
      printf("   the shutdown of the client took %.2f s, the server %s the message\n", *shutdown_seconds,
             *received ? "received" : "did not receive");
      return answered;
   }
} // namespace

/**
 * @brief The server takes the last message after the client started its shutdown
 * @param mode the thread mode of the client side
 * @param first_check the id of the first of the two CHECKs this run records
 * @return nothing; CHECK records the results
 */
static void
ocs_test_last_message_survives(const cl_thread_mode_t mode, const int first_check) {
   bool received = false;
   double took = -1.0;
   const bool ok = ocs_test_send_and_shut_down(mode, {'T', TAKE_DELAY_MS}, &received, &took);
   CHECK(first_check, "the server application receives the message the client sent right before its shutdown",
         ok && received);
   CHECK(first_check + 1, "the shutdown of the client waited for the server to take the message, within the bound",
         ok && took >= (TAKE_DELAY_MS - 100) / 1000.0 && took < SHUTDOWN_BOUND);
}

/**
 * @brief A server that does not take the message delays the shutdown only for a bounded time
 * @param mode the thread mode of the client side
 * @param check the id of the CHECK this run records
 * @return nothing; CHECK records the results
 */
static void
ocs_test_shutdown_is_bounded(const cl_thread_mode_t mode, const int check) {
   bool received = false;
   double took = -1.0;
   const bool ok = ocs_test_send_and_shut_down(mode, {'N', NO_TAKE_MS}, &received, &took);
   CHECK(check, "the shutdown of the client ends within a few seconds although the server does not take the message",
         ok && took >= 0.0 && took < SHUTDOWN_BOUND);
}

/**
 * @brief Start the server process, set up the commlib of the client side and run the scenarios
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
         "send a message from a client handle that waits for the CCRM, the server does not take it yet",
         "ignore timeouts and shut the client handle down",
         "the server application, in its own process, receives after 0.5 s"};
      const std::vector<std::string> bounded_steps{
         "send a message from a client handle that waits for the CCRM, the server does not take it",
         "ignore timeouts and shut the client handle down"};
      ret = ocs::module_test::run(argc, argv, {
         {"CCRM-01", "the last message of a client survives its shutdown with ignored timeouts (CS-3158)",
          "a client handle without commlib threads that waits for the CCRM also with ignored timeouts closes its "
          "connection only after the server application took the message sent last",
          survives_steps, "the server receives the message, the shutdown waited for it and ended within 5 s",
          {}, {1, 2}, [] { ocs_test_last_message_survives(CL_NO_THREAD, 1); }},
         {"CCRM-02", "the wait for the CCRM is bounded (CS-3158)",
          "a server that does not take the message delays the shutdown of a client without commlib threads only "
          "for a bounded time",
          bounded_steps, "the shutdown ends within 5 s",
          {}, {3}, [] { ocs_test_shutdown_is_bounded(CL_NO_THREAD, 3); }},
         {"CCRM-03", "as CCRM-01, with commlib threads (CS-3158)",
          "the same for a client side with commlib threads, as DRMAA has",
          survives_steps, "as CCRM-01",
          {}, {4, 5}, [] { ocs_test_last_message_survives(CL_RW_THREAD, 4); }},
         {"CCRM-04", "as CCRM-02, with commlib threads (CS-3158)",
          "the same for a client side with commlib threads, as DRMAA has",
          bounded_steps, "as CCRM-02",
          {}, {6}, [] { ocs_test_shutdown_is_bounded(CL_RW_THREAD, 6); }},
      });
   }

   const ServerCommand quit{'Q', 0};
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
