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
 * cl_com_connection_complete_request() read the host name and the component id of the missing element: a service,
 * or anything listening on the port a client connects to, could make the client crash with one message.
 *
 * The test plays the service with a plain socket in a thread of its own: it reads the GMSH and the CM of the
 * client and answers with a GMSH and a CRM without `<rdata>`. The client, a commlib handle without threads, sends
 * a message to it and is triggered until the commlib reports the refusal. The client must report
 * CL_RETVAL_CONNECT_ERROR and must not keep the connection.
 *
 * CRMRDATA-03/04 (CS-3462): a CRM with `<rdata>` and parameters hands over the service's component id and the
 * parameters only when it admits the client; a refusing one leaves both as they were.
 *
 * CRMRDATA-05 (CS-3462, CS-3470): a CRM whose `<rdata>` names another host than the client's is refused like the
 * others, with CL_RETVAL_LOCAL_HOSTNAME_ERROR and both host names in the text of the application error.
 *
 * CRMRDATA-06/07 (CS-3743): the escaped value of a parameter and the escaped status text of a CRM reach the
 * parameter list and the application error unescaped.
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
#include "uti/ocs_ByteBuffer.h"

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
   /// the component id of the client handle after the CRM was handled
   unsigned long client_comp_id = 0;
   /// the first error the commlib reported up to that point; the shutdown may report more when the service is gone
   int client_error = 0;
   /// the parameter a CRM of CRMRDATA-03/04 hands over
   constexpr const char *TEST_PARAMETER = "ocs_test_crm_parameter";
}

/** @brief Error function of the commlib: remembers the first error that refuses a connection
 * @param commlib_error the error
 */
static void
ocs_test_error(const cl_application_error_list_elem_t *commlib_error) {
   if (commlib_error == nullptr) {
      return;
   }
   printf("   commlib error: %s (%s)\n", cl_get_error_text(commlib_error->cl_error), commlib_error->cl_info.c_str());
   ++reported_count;
   if (reported_error == 0) {
      reported_info = commlib_error->cl_info;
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
   snprintf(gmsh, sizeof(gmsh), CL_GMSH_MESSAGE, static_cast<unsigned long>(crm.size()));
   const std::string answer = std::string(gmsh) + crm;
   if (write(fd, answer.data(), answer.size()) == static_cast<ssize_t>(answer.size())) {
      answered = true;
   }
   for (int i = 0; i < WAIT_SECONDS * 10 && !may_close; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
   }
   close(fd);
}

/**
 * @brief Whether the commlib parameter list holds the parameter a CRM handed over
 * @return true if TEST_PARAMETER is set
 */
static bool
ocs_test_parameter_set() {
   std::string value;
   return cl_com_get_parameter_list_value(TEST_PARAMETER, &value) == CL_RETVAL_OK;
}

/**
 * @brief The value of the parameter a CRM handed over
 * @return the value of TEST_PARAMETER, the empty string if it is not set
 */
static std::string
ocs_test_parameter_value() {
   std::string value;
   if (cl_com_get_parameter_list_value(TEST_PARAMETER, &value) != CL_RETVAL_OK) {
      value.clear();
   }
   return value;
}

/** @brief Connect a client to a service that answers with the given CRM and wait for the outcome
 *
 * The client waits until the commlib reports an error, or, with @p comp_id 0, until it took over a component id.
 *
 * @param crm     the CRM the service answers with
 * @param comp_id the component id of the client handle; 0 asks the service for one
 * @return true if the test could run: a socket was set up and the service answered
 */
static bool
ocs_test_connect(const std::string &crm, const unsigned long comp_id = 1) {
   reported_error = 0;
   reported_count = 0;
   reported_info.clear();
   answered = false;
   may_close = false;
   client_comp_id = 0;
   client_error = 0;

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
                                                  ntohs(address.sin_port), CL_TCP_DEFAULT, "client", comp_id, 0,
                                                  100000);
   if (client != nullptr) {
      cl_commlib_send_message(client, "localhost", "server", SERVER_ID, CL_MIH_MAT_NAK,
                              ocs::ByteBuffer::copy_of("ping", 4), nullptr, 0, 0, false);
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(WAIT_SECONDS);
      while (reported_error == 0 && (comp_id != 0 || client->local->comp_id == 0) &&
             std::chrono::steady_clock::now() < end) {
         cl_commlib_trigger(client, 1);
      }
      // a few more rounds, so that the client also acts on the closing connection
      for (int i = 0; i < 10; ++i) {
         cl_commlib_trigger(client, 1);
      }
      client_comp_id = client->local->comp_id;
      client_error = reported_error;
      // the service may go now: a connected client then sees the end of the connection instead of waiting for a
      // close handshake the service does not answer
      may_close = true;
      printf("   client component id %lu, parameter %s, first error %s\n", client_comp_id,
             ocs_test_parameter_set() ? "set" : "not set", cl_get_error_text(client_error));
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
 * @brief The CRM of CRMRDATA-03 to 07: carries rdata with a component id and a parameter
 * @param condition the connection status of the CRM
 * @param rdata_host the host rdata names; nullptr names the host the client resolved for itself
 * @param text the status text as it is on the wire, escaped
 * @param value the value of TEST_PARAMETER as it is on the wire, escaped
 * @return the CRM
 */
static std::string
ocs_test_crm_with_rdata(const char *const condition, const char *const rdata_host = nullptr,
                        const char *const text = "text", const char *const value = "17") {
   // the client compares the host in rdata with its own, so it names the host the client resolved for itself
   std::string host = rdata_host != nullptr ? rdata_host : "";
   if (rdata_host == nullptr && cl_com_gethostname(&host, nullptr, nullptr, nullptr) != CL_RETVAL_OK) {
      printf("   cannot resolve the own host name, rdata names localhost\n");
      host = "localhost";
   }
   return std::string("<crm version=\"" CL_CONNECT_RESPONSE_MESSAGE_VERSION "\"><cs condition=\"") + condition +
          "\">" + text + "</cs><rdata host=\"" + host + "\" comp=\"server\" id=\"7\"></rdata><params>" +
          TEST_PARAMETER + "=" + value + "</params></crm>";
}

/**
 * @brief A CRM that denies the client takes over neither its component id nor its parameters [T05-T07]
 * @return nothing; CHECK records the results
 */
static void
test_denied_with_rdata_and_params() {
   cl_com_remove_parameter_list_value(TEST_PARAMETER);
   const bool ran = ocs_test_connect(ocs_test_crm_with_rdata(CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED),
                                     0);
   CHECK(5, "the service answered the client with a denying CRM with rdata and parameters", ran);
   CHECK(6, "the client reports the denial (CL_RETVAL_ACCESS_DENIED)", reported_error == CL_RETVAL_ACCESS_DENIED);
   CHECK(7, "the client keeps component id 0 and does not take over the parameters of the refusing CRM (CS-3462)",
         client_comp_id == 0 && !ocs_test_parameter_set());
}

/**
 * @brief A CRM that admits the client hands over its component id and its parameters [T08-T09]
 * @return nothing; CHECK records the results
 */
static void
test_connected_with_rdata_and_params() {
   cl_com_remove_parameter_list_value(TEST_PARAMETER);
   const bool ran = ocs_test_connect(ocs_test_crm_with_rdata(CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK), 0);
   CHECK(8, "the service answered the client with an admitting CRM with rdata and parameters", ran);
   CHECK(9, "the client takes over component id 7 and the parameter, and reports no error",
         client_comp_id == 7 && ocs_test_parameter_set() && client_error == 0);
   cl_com_remove_parameter_list_value(TEST_PARAMETER);
}

/**
 * @brief An admitting CRM that names another host than the client's takes over nothing [T10-T12]
 * @return nothing; CHECK records the results
 */
static void
test_connected_with_other_host() {
   cl_com_remove_parameter_list_value(TEST_PARAMETER);
   const bool ran = ocs_test_connect(
           ocs_test_crm_with_rdata(CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK, "crm-rdata.invalid"), 0);
   CHECK(10, "the service answered the client with an admitting CRM that names another host", ran);
   CHECK(11, "the client closes the connection, keeps component id 0 and does not take over the parameter",
         client_comp_id == 0 && !ocs_test_parameter_set());
   std::string own_host;
   const bool own_resolved = cl_com_gethostname(&own_host, nullptr, nullptr, nullptr) == CL_RETVAL_OK;
   CHECK(12, "the client reports CL_RETVAL_LOCAL_HOSTNAME_ERROR naming both hosts (CS-3470)",
         client_error == CL_RETVAL_LOCAL_HOSTNAME_ERROR &&
         reported_info.find("crm-rdata.invalid") != std::string::npos && own_resolved &&
         reported_info.find(own_host) != std::string::npos);
   cl_com_remove_parameter_list_value(TEST_PARAMETER);
}

/**
 * @brief An admitting CRM hands over a parameter value with XML escapes unescaped [T13-T14]
 *
 * The CRM is written by hand, every escape of the table in its value (`&#x0D;` is `\n`, `&#x0A;` is `\r`, the
 * table swaps them on purpose).
 *
 * @return nothing; CHECK records the results
 */
static void
test_connected_with_escaped_param() {
   cl_com_remove_parameter_list_value(TEST_PARAMETER);
   const bool ran = ocs_test_connect(ocs_test_crm_with_rdata(CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_OK, nullptr,
                                                             "ok", "a&amp;b&lt;c&gt;d&quot;e&apos;f&#x0D;g&#x0A;h"
                                                             "&#x09;i"),
                                     0);
   const std::string value = ocs_test_parameter_value();
   CHECK(13, "the service answered the client with an admitting CRM with an escaped parameter value", ran);
   CHECK(14, "the client takes over the parameter value unescaped (CS-3743)",
         client_comp_id == 7 && client_error == 0 && value == "a&b<c>d\"e'f\ng\rh\ti");
   cl_com_remove_parameter_list_value(TEST_PARAMETER);
}

/**
 * @brief A denying CRM reports its status text unescaped [T15-T16]
 * @return nothing; CHECK records the results
 */
static void
test_denied_with_escaped_text() {
   cl_com_remove_parameter_list_value(TEST_PARAMETER);
   const bool ran = ocs_test_connect(ocs_test_crm_with_rdata(CL_CONNECT_RESPONSE_MESSAGE_CONNECTION_STATUS_DENIED,
                                                             nullptr, "not &lt;allowed&gt; &amp; &quot;denied&quot;"),
                                     0);
   CHECK(15, "the service answered the client with a denying CRM with an escaped status text", ran);
   CHECK(16, "the client reports CL_RETVAL_ACCESS_DENIED with the status text unescaped (CS-3743)",
         reported_error == CL_RETVAL_ACCESS_DENIED &&
         reported_info.find("not <allowed> & \"denied\"") != std::string::npos);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   if (cl_com_setup_commlib(CL_NO_THREAD) != CL_RETVAL_OK) {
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
      {"CRMRDATA-03", "a denying connect response takes over nothing (CS-3462)",
       "a client asking for a component id takes over neither the id nor the parameters of a CRM that refuses it",
       {"as CRMRDATA-01, with a client handle of component id 0",
        "the CRM denies the connection and carries <rdata> with id 7 and a parameter"},
       "the client reports CL_RETVAL_ACCESS_DENIED, keeps component id 0, the parameter is not set",
       {}, {5, 6, 7}, test_denied_with_rdata_and_params},
      {"CRMRDATA-04", "an admitting connect response hands over id and parameters (CS-3462)",
       "the counterpart of CRMRDATA-03: a CRM that admits the client still hands over its id and parameters",
       {"as CRMRDATA-03, the CRM admits the connection"},
       "the client takes over component id 7 and the parameter",
       {}, {8, 9}, test_connected_with_rdata_and_params},
      {"CRMRDATA-05", "a connect response naming another host is refused and takes over nothing (CS-3462, CS-3470)",
       "the client's host check refuses a CRM whose <rdata> names another host and reports it as application "
       "error; the id and the parameters of that CRM are not taken over either",
       {"as CRMRDATA-04, the <rdata> names a host that does not resolve"},
       "the client reports CL_RETVAL_LOCAL_HOSTNAME_ERROR with both host names, keeps component id 0, the parameter "
       "is not set",
       {}, {10, 11, 12}, test_connected_with_other_host},
      {"CRMRDATA-06", "an escaped parameter value of a connect response is unescaped (CS-3743)",
       "the service escapes its parameters, the client resolves the escapes before it sets the parameter",
       {"as CRMRDATA-04, the parameter value is written with every XML escape"},
       "the client takes over component id 7 and the parameter with its value unescaped",
       {}, {13, 14}, test_connected_with_escaped_param},
      {"CRMRDATA-07", "an escaped status text of a connect response is unescaped (CS-3743)",
       "the service escapes its status text, the client reports it unescaped",
       {"as CRMRDATA-03, the status text is written with XML escapes"},
       "the client reports CL_RETVAL_ACCESS_DENIED with the unescaped status text",
       {}, {15, 16}, test_denied_with_escaped_text},
   });

   cl_com_cleanup_commlib();
   return ret;
}
