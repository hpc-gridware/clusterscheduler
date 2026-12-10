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
 * @brief Module test: a client refuses a connect response (CRM) without `<rdata>` (CS-3461)
 *
 * The CRM names the service in its `<rdata>` element. The parser accepts a CRM without it, and
 * cl_com_connection_complete_request() read the host name and the component id through the nullptr it left: a
 * service, or anything listening on the port a client connects to, could make the client crash with one message.
 *
 * The test plays the service with a plain socket in a thread of its own: it reads the GMSH and the CM of the
 * client and answers with a GMSH and a CRM without `<rdata>`. The client, a commlib handle without threads, sends
 * a message to it and is triggered until the commlib reports the refusal. The client must report
 * CL_RETVAL_CONNECT_ERROR and must not keep the connection.
 */

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"

#include "ocs_module_test.h"

namespace {
   constexpr unsigned long SERVER_ID = 1;   ///< component id the client sends to
   constexpr int WAIT_SECONDS = 10;         ///< how long the client may take to refuse the CRM

   /// the error the commlib reported for the connection, 0 while none was reported
   std::atomic<int> reported_error{0};
   /// how many errors the commlib reported
   std::atomic<int> reported_count{0};
   /// the text that came with it
   std::string reported_info;
   /// whether the service thread has sent its answer
   std::atomic<bool> answered{false};
   /// set by the test when the service thread may close its socket
   std::atomic<bool> may_close{false};
}

/** @brief Error function of the commlib: remembers the first error that refuses a connection
 * @param commlib_error the error
 */
static void
ocs_test_error(const cl_application_error_list_elem_t *commlib_error) {
   if (commlib_error == nullptr) {
      return;
   }
   const char *const info = commlib_error->cl_info != nullptr ? commlib_error->cl_info : "";
   printf("   commlib error: %s (%s)\n", cl_get_error_text(commlib_error->cl_error), info);
   ++reported_count;
   if (reported_error == 0) {
      reported_info = info;
      reported_error = commlib_error->cl_error;
   }
}

/** @brief Play the service: read the client's GMSH and CM, answer with a CRM
 * @param listener the listening socket
 * @param crm      the CRM to answer with
 */
static void
ocs_test_service(const int listener, const std::string crm) {
   // the client may never connect, e.g. if its handle cannot be made: wait for it no longer than the test waits
   pollfd pending{listener, POLLIN, 0};
   if (poll(&pending, 1, WAIT_SECONDS * 1000) != 1) {
      return;
   }
   const int fd = accept(listener, nullptr, nullptr);
   if (fd < 0) {
      return;
   }
   std::string received;
   char buffer[4096];
   while (received.find("</cm>") == std::string::npos) {
      const ssize_t got = read(fd, buffer, sizeof(buffer));
      if (got <= 0) {
         close(fd);
         return;
      }
      received.append(buffer, got);
   }
   char gmsh[64];
   snprintf(gmsh, sizeof(gmsh), CL_GMSH_MESSAGE, static_cast<long>(crm.size()));
   const std::string answer = std::string(gmsh) + crm;
   if (write(fd, answer.data(), answer.size()) == static_cast<ssize_t>(answer.size())) {
      answered = true;
   }
   for (int i = 0; i < WAIT_SECONDS * 10 && !may_close; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
   }
   close(fd);
}

/** @brief Connect a client to a service that answers with the given CRM and wait for the refusal
 * @param crm the CRM the service answers with
 * @return true if the test could run: a socket was set up and the service answered
 */
static bool
ocs_test_connect(const std::string &crm) {
   reported_error = 0;
   reported_count = 0;
   reported_info.clear();
   answered = false;
   may_close = false;

   const int listener = socket(AF_INET, SOCK_STREAM, 0);
   sockaddr_in address{};
   address.sin_family = AF_INET;
   address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
   socklen_t length = sizeof(address);
   if (listener < 0 || bind(listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
       listen(listener, 1) != 0 || getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length) != 0) {
      printf("   cannot set up the service socket\n");
      if (listener >= 0) {
         close(listener);
      }
      return false;
   }
   std::thread service(ocs_test_service, listener, crm);

   int error = CL_RETVAL_OK;
   cl_com_handle_t *client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false,
                                                  ntohs(address.sin_port), CL_TCP_DEFAULT, "client", 1, 0, 100000);
   if (client != nullptr) {
      char ping[] = "ping";
      cl_byte_t *data = reinterpret_cast<cl_byte_t *>(ping);
      cl_commlib_send_message(client, "localhost", "server", SERVER_ID, CL_MIH_MAT_NAK, &data, sizeof(ping), nullptr,
                              0, 0, true, false);
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(WAIT_SECONDS);
      while (reported_error == 0 && std::chrono::steady_clock::now() < end) {
         cl_commlib_trigger(client, 1);
      }
      // a few more rounds, so that the client also acts on the closing connection
      for (int i = 0; i < 10; ++i) {
         cl_commlib_trigger(client, 1);
      }
      cl_commlib_shutdown_handle(client, false);
   } else {
      printf("   no client handle: %s\n", cl_get_error_text(error));
   }
   may_close = true;
   shutdown(listener, SHUT_RDWR);
   close(listener);
   service.join();
   return client != nullptr && answered;
}

/**
 * @brief A CRM that admits the client but carries no rdata is refused [T01-T02]
 * @return nothing; CHECK records the results
 */
static void
test_connected_without_rdata() {
   const bool ran = ocs_test_connect("<crm version=\"" CL_CONNECT_RESPONSE_MESSAGE_VERSION "\"><cs condition=\""
                                     CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK "\">ok</cs>"
                                     "<params></params></crm>");
   CHECK(1, "the service answered the client with a CRM without rdata", ran);
   CHECK(2, "the client refuses the CRM with CL_RETVAL_CONNECT_ERROR, once, and stays alive",
         reported_error == CL_RETVAL_CONNECT_ERROR && reported_count == 1);
}

/**
 * @brief A CRM that denies the client and carries no rdata keeps reporting the denial [T03-T04]
 * @return nothing; CHECK records the results
 */
static void
test_denied_without_rdata() {
   const bool ran = ocs_test_connect("<crm version=\"" CL_CONNECT_RESPONSE_MESSAGE_VERSION "\"><cs condition=\""
                                     CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED "\">denied</cs>"
                                     "<params></params></crm>");
   CHECK(3, "the service answered the client with a denying CRM without rdata", ran);
   CHECK(4, "the client reports the denial (CL_RETVAL_ACCESS_DENIED), nothing else, and stays alive",
         reported_error == CL_RETVAL_ACCESS_DENIED && reported_count == 1);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   if (cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }
   cl_com_set_error_func(ocs_test_error);

   int ret = ocs::module_test::run(argc, argv, {
      {"CRMRDATA-01", "a connect response without rdata is refused (CS-3461)",
       "cl_com_connection_complete_request() refuses a CRM without <rdata> instead of reading the service's name "
       "and id from the missing element",
       {"listen on a free port of the loopback interface", "send a message from a client handle to it",
        "answer the client's CM with a CRM that admits it but carries no <rdata>"},
       "the client reports CL_RETVAL_CONNECT_ERROR and does not crash",
       {}, {1, 2}, test_connected_without_rdata},
      {"CRMRDATA-02", "a denying connect response without rdata (CS-3461)",
       "a CRM that denies the connection and carries no <rdata> is reported as the denial it is",
       {"as CRMRDATA-01, the CRM denies the connection"},
       "the client reports CL_RETVAL_ACCESS_DENIED and does not crash",
       {}, {3, 4}, test_denied_without_rdata},
   });

   cl_com_cleanup_commlib();
   return ret;
}
