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
 * @brief Module test of the lifecycle of commlib handles, connections, threads and TLS setups (CS-3262)
 *
 * Pins what step 7 of CS-3262 (owning members and create()/destroy() for the remaining commlib structs) must keep:
 *   - HANDLE-01 a TCP server and client handle are created, exchange a message and are shut down, three times in a
 *     row, in both thread modes;
 *   - HANDLE-02 a TLS handle without an SSL configuration is refused with CL_RETVAL_NO_FRAMEWORK_INIT;
 *   - HANDLE-03 a TLS server with a certificate made on the fly (what qrsh does) and a TLS client reading that
 *     certificate from a file exchange a message, in both thread modes;
 *   - HANDLE-04 a TLS client whose client certificate cannot be read is refused when it needs it and created when
 *     it does not;
 *   - HANDLE-05 the return codes and the initial state of connections, debug client setups, thread conditions and
 *     SSL setups;
 *   - HANDLE-06 the error paths of the handle creation and a shutdown with an unread message.
 * The servers listen on free ports, so the test runs next to a cluster. HANDLE-03 needs an installed cell
 * (settings.sh sourced), because a certificate made on the fly takes its lifetime from the bootstrap file; without
 * one it is skipped. Without commlib threads a closing connection ends by its close timeout, because its peer lives
 * in the same thread and never answers the close message; the "close connection timeout" errors it logs are
 * expected.
 */

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <sys/time.h>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/lists/cl_log_list.h"
#include "comm/lists/cl_thread.h"
#include "uti/ocs_ByteBuffer.h"
#include "basis_types.h"
#include "uti/sge_dstring.h"
#if defined(OCS_WITH_OPENSSL)
#include "uti/ocs_OpenSSL.h"
#endif

#include "ocs_module_test.h"

namespace {
   constexpr unsigned long SERVER_ID = 1;   ///< component id of the server handles
   constexpr unsigned long TEST_TAG = 7;    ///< tag of the test messages
   constexpr long RECEIVE_SECONDS = 20;     ///< how long a message may take to arrive
   int commlib_errors = 0;                  ///< errors the commlib logged since the last reset

   /**
    * @brief Print and count the errors of the commlib log
    * @param entries the messages in the order they were logged
    * @return CL_RETVAL_OK
    */
   int
   ocs_test_log_flush(const std::vector<ocs::comm::LogEntry> &entries) {
      for (const ocs::comm::LogEntry &entry : entries) {
         if (entry.type == CL_LOG_ERROR && !entry.message.empty()) {
            ++commlib_errors;
            printf("   commlib error: %s %s\n", entry.message.c_str(), entry.parameter.c_str());
         }
      }
      return CL_RETVAL_OK;
   }

   /**
    * @brief Send a short message from a client to a server and wait until it arrives
    * @param mode the thread mode of the commlib: without threads both handles are triggered by this function
    * @param server the receiving handle, named "server" with id SERVER_ID
    * @param client the sending handle
    * @return true if the message arrived with its tag and its bytes
    */
   bool
   ocs_test_exchange(const cl_thread_mode_t mode, cl_com_handle_t *server, cl_com_handle_t *client) {
      const std::string text = "lifecycle";
      if (cl_commlib_send_message(client, server->local->comp_host.c_str(), "server", SERVER_ID, CL_MIH_MAT_NAK,
                                  ocs::ByteBuffer::copy_of(text.data(), text.size()), nullptr, 0, TEST_TAG,
                                  false) != CL_RETVAL_OK) {
         return false;
      }
      struct timeval start{};
      gettimeofday(&start, nullptr);
      while (true) {
         if (mode == CL_RW_THREAD) {
            cl_commlib_trigger(server, 1);
         } else {
            cl_commlib_trigger(client, 0);
            cl_commlib_trigger(server, 0);
         }
         cl_log_list_flush();
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         const int ret = cl_commlib_receive_message(server, nullptr, nullptr, 0, false, 0, &message, &sender);
         cl_com_free_endpoint(&sender);
         if (ret == CL_RETVAL_OK && message != nullptr) {
            const bool same = message->message_tag == TEST_TAG && message->payload.size() == text.size() &&
                              std::string(message->payload.data(), message->payload.size()) == text;
            cl_com_free_message(&message);
            return same;
         }
         if (message != nullptr) {
            cl_com_free_message(&message);
         }
         struct timeval now{};
         gettimeofday(&now, nullptr);
         if (now.tv_sec - start.tv_sec > RECEIVE_SECONDS) {
            return false;
         }
      }
   }

   /**
    * @brief Create a server and a client handle of a framework, exchange a message and shut both down
    * @param mode the thread mode the commlib was set up in
    * @param framework CL_CT_TCP or CL_CT_SSL_TLS
    * @param before_client called between the creation of the server and of the client, may be empty; returns
    *        false to stop
    * @return true if both handles were created, the message arrived and both shutdowns returned CL_RETVAL_OK; with
    *         commlib threads also no error was logged during the shutdowns
    */
   bool
   ocs_test_handle_pair(const cl_thread_mode_t mode, const cl_framework_t framework,
                        const std::function<bool(cl_com_handle_t *)> &before_client = {}) {
      int error = CL_RETVAL_OK;
      cl_com_handle_t *server = cl_com_create_handle(&error, framework, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT,
                                                     "server", SERVER_ID, 0, 10000);
      int port = 0;
      if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK || port <= 0) {
         printf("   no server handle: %s\n", cl_get_error_text(error));
         if (server != nullptr) {
            cl_commlib_shutdown_handle(server, false);
         }
         return false;
      }
      if (before_client && !before_client(server)) {
         cl_commlib_shutdown_handle(server, false);
         return false;
      }
      cl_com_handle_t *client = cl_com_create_handle(&error, framework, CL_CM_CT_MESSAGE, false, port,
                                                     CL_TCP_DEFAULT, "client", 1, 0, 10000);
      if (client == nullptr) {
         printf("   no client handle: %s\n", cl_get_error_text(error));
         cl_commlib_shutdown_handle(server, false);
         return false;
      }
      const bool found = cl_com_get_handle("server", SERVER_ID) == server && cl_com_get_handle("client", 1) == client;
      const bool exchanged = ocs_test_exchange(mode, server, client);
      // without threads the peer of a closing connection, living in this thread, never answers the close message;
      // the close timeout ends the wait, cut from a minute to a second as in test_comm_loopback; the shutdown also
      // waits for the acknowledge timeout at most, and no message of the test asks for an acknowledgement
      client->close_connection_timeout = 1;
      server->close_connection_timeout = 1;
      client->acknowledge_timeout = 1;
      server->acknowledge_timeout = 1;
      cl_log_list_flush();
      commlib_errors = 0;
      const int client_down = cl_commlib_shutdown_handle(client, false);
      const int server_down = cl_commlib_shutdown_handle(server, false);
      cl_log_list_flush();
      // with threads the peer answers the close message, so the shutdowns log no error
      const bool clean = mode != CL_RW_THREAD || commlib_errors == 0;
      const bool gone = cl_com_get_handle("server", SERVER_ID) == nullptr && cl_com_get_handle("client", 1) == nullptr;
      if (!found || !exchanged || !gone || !clean || client_down != CL_RETVAL_OK || server_down != CL_RETVAL_OK) {
         printf("   found %d, exchanged %d, gone %d, clean %d, client shutdown %s, server shutdown %s\n", found,
                exchanged, gone, clean, cl_get_error_text(client_down), cl_get_error_text(server_down));
         return false;
      }
      return true;
   }

   /**
    * @brief HANDLE-01: TCP handles are created, used and shut down three times in a row
    * @param mode the thread mode of the commlib
    * @return nothing
    */
   void
   test_tcp_cycles(const cl_thread_mode_t mode) {
      bool cycles = true;
      for (int i = 0; i < 3 && cycles; ++i) {
         cycles = ocs_test_handle_pair(mode, CL_CT_TCP);
      }
      CHECK(1, "three times a server and a client handle are created, exchange a message and are shut down", cycles);
      CHECK(2, "shutting down no handle is refused with CL_RETVAL_PARAMS",
            cl_commlib_shutdown_handle(nullptr, false) == CL_RETVAL_PARAMS);
   }

   /**
    * @brief HANDLE-02: a TLS handle needs an SSL configuration
    * @return nothing
    */
   void
   test_tls_without_configuration() {
      int error = CL_RETVAL_OK;
      cl_com_handle_t *handle = cl_com_create_handle(&error, CL_CT_SSL_TLS, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT,
                                                     "server", SERVER_ID, 0, 10000);
      CHECK(10, "a TLS handle without SSL configuration is refused with CL_RETVAL_NO_FRAMEWORK_INIT",
            handle == nullptr && error == CL_RETVAL_NO_FRAMEWORK_INIT);
      if (handle != nullptr) {
         cl_commlib_shutdown_handle(handle, false);
      }
      CHECK(11, "no handle of that name is left", cl_com_get_handle("server", SERVER_ID) == nullptr);
   }

#if defined(OCS_WITH_OPENSSL)
   /**
    * @brief Make a TLS setup the process wide SSL configuration
    * @param client_cert the client certificate file, "" for none
    * @param needs_client_cert whether a handle fails when the client certificate cannot be read
    * @return the result of cl_com_specify_ssl_configuration(), or of cl_com_create_ssl_setup() if that failed
    */
   int
   ocs_test_specify_tls(const std::string &client_cert, const bool needs_client_cert) {
      cl_ssl_setup_t *setup = nullptr;
      int ret = cl_com_create_ssl_setup(&setup, CL_SSL_PEM_FILE, CL_SSL_TLS, client_cert.c_str(), "", "", false,
                                        needs_client_cert);
      if (ret == CL_RETVAL_OK) {
         ret = cl_com_specify_ssl_configuration(setup);
         cl_com_free_ssl_setup(&setup);
      }
      return ret;
   }

   /**
    * @brief Load OpenSSL, or end the scenario as unsupported
    *
    * A certificate made on the fly takes its lifetime from the bootstrap file of a cell, and reading a bootstrap
    * file that is not there or not readable ends the process. A scenario with such a certificate therefore needs an
    * installed cell: SGE_ROOT and SGE_CELL (default "default") set, as after sourcing settings.sh, with a readable
    * bootstrap file. Without one it is skipped.
    *
    * @param need_cell whether the scenario needs an installed cell
    * @return true if OpenSSL is usable and, if needed, a cell is there
    */
   bool
   ocs_test_openssl(const bool need_cell) {
      if (need_cell) {
         const char *root = getenv("SGE_ROOT");
         const char *cell = getenv("SGE_CELL");
         const std::filesystem::path bootstrap = root == nullptr ? std::filesystem::path{} :
            std::filesystem::path(root) / (cell != nullptr ? cell : "default") / "common" / "bootstrap";
         if (root == nullptr || access(bootstrap.c_str(), R_OK) != 0) {
            ocs::module_test::unsupported("no installed cell (SGE_ROOT/SGE_CELL), a certificate made on the fly needs "
                                          "its bootstrap file");
            return false;
         }
      }
      DSTRING_STATIC(error, MAX_STRING_SIZE);
      if (ocs::uti::OpenSSL::is_openssl_available() || ocs::uti::OpenSSL::initialize(&error)) {
         return true;
      }
      ocs::module_test::unsupported(std::string("OpenSSL cannot be loaded: ") + sge_dstring_get_string(&error));
      return false;
   }

   /**
    * @brief HANDLE-03: a TLS server with a certificate made on the fly and a TLS client exchange a message
    * @param mode the thread mode of the commlib
    * @return nothing
    */
   void
   test_tls_pair(const cl_thread_mode_t mode) {
      if (!ocs_test_openssl(true)) {
         return;
      }
      std::string cert_file = (std::filesystem::temp_directory_path() / "test_comm_handle_lifecycle_XXXXXX").string();
      const int fd = mkstemp(cert_file.data());
      if (fd < 0) {
         ocs::module_test::error("setup", "no temporary file for the server certificate");
         return;
      }
      close(fd);
      CHECK(20, "a configuration without any file is accepted", ocs_test_specify_tls("", true) == CL_RETVAL_OK);
      /**
       * @brief Write the certificate the server made on the fly to the file and name it as client certificate, as
       *        execd and the shepherd do for qrsh
       * @param server the TLS server handle
       * @return true if the certificate was written and the configuration accepted
       */
      const auto write_cert = [&cert_file](cl_com_handle_t *server) {
         const auto cert = server->ssl_server_context != nullptr ? server->ssl_server_context->get_cert()
                                                                 : std::optional<std::string>{};
         if (!cert) {
            return false;
         }
         std::ofstream out(cert_file);
         out << *cert;
         if (!out.flush()) {
            return false;
         }
         return ocs_test_specify_tls(cert_file, true) == CL_RETVAL_OK;
      };
      bool cycles = true;
      for (int i = 0; i < 2 && cycles; ++i) {
         // both rounds start without a client certificate, so their servers are made alike
         cycles = ocs_test_specify_tls("", true) == CL_RETVAL_OK &&
                  ocs_test_handle_pair(mode, CL_CT_SSL_TLS, write_cert);
      }
      CHECK(21, "twice a TLS server and client are created, exchange a message and are shut down", cycles);
      std::filesystem::remove(cert_file);
   }

   /**
    * @brief HANDLE-04: a client certificate that cannot be read
    * @return nothing
    */
   void
   test_tls_missing_client_cert() {
      if (!ocs_test_openssl(false)) {
         return;
      }
      const std::string missing = "/nonexistent/test_comm_handle_lifecycle/cert.pem";
      int error = CL_RETVAL_OK;
      CHECK(30, "a configuration naming a missing client certificate is accepted",
            ocs_test_specify_tls(missing, true) == CL_RETVAL_OK);
      cl_com_handle_t *handle = cl_com_create_handle(&error, CL_CT_SSL_TLS, CL_CM_CT_MESSAGE, false, 1,
                                                     CL_TCP_DEFAULT, "client", 1, 0, 10000);
      CHECK(31, "a client that needs it is refused with CL_RETVAL_SSL_COULD_NOT_CREATE_CONTEXT",
            handle == nullptr && error == CL_RETVAL_SSL_COULD_NOT_CREATE_CONTEXT);
      if (handle != nullptr) {
         cl_commlib_shutdown_handle(handle, false);
      }
      ocs_test_specify_tls(missing, false);
      handle = cl_com_create_handle(&error, CL_CT_SSL_TLS, CL_CM_CT_MESSAGE, false, 1, CL_TCP_DEFAULT, "client", 1, 0,
                                    10000);
      CHECK(32, "a client that does not need it is created without a client context",
            handle != nullptr && error == CL_RETVAL_OK && handle->ssl_client_context == nullptr);
      CHECK(33, "and is shut down", handle != nullptr && cl_commlib_shutdown_handle(handle, false) == CL_RETVAL_OK);
      cl_log_list_flush();
   }
#endif

   /**
    * @brief HANDLE-05: the codes of the create and free functions
    * @return nothing
    */
   void
   test_create_free_codes() {
      cl_com_connection_t *connection = nullptr;
      CHECK(40, "creating a connection without a target is refused",
            cl_com_create_connection(nullptr) == CL_RETVAL_PARAMS);
      CHECK(41, "a connection is created, disconnected, without a framework and with the default buffer size",
            cl_com_create_connection(&connection) == CL_RETVAL_OK && connection != nullptr &&
            connection->connection_state == CL_DISCONNECTED && connection->framework_type == CL_CT_UNDEFINED &&
            connection->data_buffer_size == CL_DEFINE_DATA_BUFFER_SIZE && connection->last_send_message_id == 0 &&
            connection->com_private == nullptr);
      cl_com_connection_t *kept = connection;
      CHECK(42, "creating into a set pointer is refused and leaves it",
            cl_com_create_connection(&connection) == CL_RETVAL_PARAMS && connection == kept);
      CHECK(43, "closing a connection without a framework reports CL_RETVAL_UNDEFINED_FRAMEWORK and frees it",
            cl_com_close_connection(&connection) == CL_RETVAL_UNDEFINED_FRAMEWORK && connection == nullptr);
      CHECK(44, "closing no connection is refused", cl_com_close_connection(&connection) == CL_RETVAL_PARAMS &&
                                                     cl_com_close_connection(nullptr) == CL_RETVAL_PARAMS);

      cl_debug_client_setup_t *dc_setup = nullptr;
      CHECK(50, "a debug client setup is created",
            cl_com_create_debug_client_setup(&dc_setup, CL_DEBUG_CLIENT_ALL, true, 2) == CL_RETVAL_OK &&
            dc_setup != nullptr && dc_setup->dc_mode == CL_DEBUG_CLIENT_ALL && dc_setup->dc_dump_flag &&
            dc_setup->dc_app_log_level == 2 && dc_setup->dc_debug_list.empty());
      cl_debug_client_setup_t *dc_kept = dc_setup;
      CHECK(51, "creating into a set pointer or without a target is refused",
            cl_com_create_debug_client_setup(&dc_setup, CL_DEBUG_CLIENT_OFF, false, 0) == CL_RETVAL_PARAMS &&
            dc_setup == dc_kept &&
            cl_com_create_debug_client_setup(nullptr, CL_DEBUG_CLIENT_OFF, false, 0) == CL_RETVAL_PARAMS);
      CHECK(52, "it is freed and the pointer reset",
            cl_com_free_debug_client_setup(&dc_setup) == CL_RETVAL_OK && dc_setup == nullptr);
      CHECK(53, "freeing none is refused", cl_com_free_debug_client_setup(&dc_setup) == CL_RETVAL_PARAMS &&
                                           cl_com_free_debug_client_setup(nullptr) == CL_RETVAL_PARAMS);

      cl_thread_condition_t *condition = nullptr;
      CHECK(60, "a thread condition is created",
            cl_thread_create_thread_condition(&condition) == CL_RETVAL_OK && condition != nullptr);
      cl_thread_condition_t *cond_kept = condition;
      CHECK(61, "creating into a set pointer or without a target is refused",
            cl_thread_create_thread_condition(&condition) == CL_RETVAL_PARAMS && condition == cond_kept &&
            cl_thread_create_thread_condition(nullptr) == CL_RETVAL_PARAMS);
      CHECK(62, "it is deleted and the pointer reset",
            cl_thread_delete_thread_condition(&condition) == CL_RETVAL_OK && condition == nullptr);
      CHECK(63, "deleting none is refused", cl_thread_delete_thread_condition(&condition) == CL_RETVAL_PARAMS &&
                                            cl_thread_delete_thread_condition(nullptr) == CL_RETVAL_PARAMS);

      cl_ssl_setup_t *ssl_setup = nullptr;
      CHECK(70, "freeing no SSL setup is refused", cl_com_free_ssl_setup(&ssl_setup) == CL_RETVAL_PARAMS &&
                                                   cl_com_free_ssl_setup(nullptr) == CL_RETVAL_PARAMS);
#if defined(OCS_WITH_OPENSSL)
      CHECK(71, "an SSL setup is created with its names",
            cl_com_create_ssl_setup(&ssl_setup, CL_SSL_PEM_FILE, CL_SSL_TLS, "c.pem", "s.pem", "s.key", false, true) ==
            CL_RETVAL_OK && ssl_setup != nullptr && ssl_setup->ssl_client_cert_file == "c.pem" &&
            ssl_setup->ssl_server_cert_file == "s.pem" && ssl_setup->ssl_server_key_file == "s.key" &&
            ssl_setup->needs_client_cert);
      cl_ssl_setup_t *ssl_kept = ssl_setup;
      CHECK(72, "creating into a set pointer is refused and leaves it",
            cl_com_create_ssl_setup(&ssl_setup, CL_SSL_PEM_FILE, CL_SSL_TLS, "c.pem", "", "", false, true) ==
            CL_RETVAL_PARAMS && ssl_setup == ssl_kept);
      CHECK(73, "it is freed and the pointer reset",
            cl_com_free_ssl_setup(&ssl_setup) == CL_RETVAL_OK && ssl_setup == nullptr);
#endif
   }

   /**
    * @brief HANDLE-06: error paths of the handle creation and a shutdown with an unread message
    * @return nothing
    */
   void
   test_handle_errors() {
      int error = CL_RETVAL_OK;
      cl_com_handle_t *server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT,
                                                     "server", SERVER_ID, 0, 10000);
      int port = 0;
      if (server == nullptr || cl_com_get_service_port(server, &port) != CL_RETVAL_OK || port <= 0) {
         ocs::module_test::error("setup", "no server handle");
         if (server != nullptr) {
            cl_commlib_shutdown_handle(server, false);
         }
         return;
      }
      // the bind of the second server fails after its lists, endpoint, mutexes and statistics were made: the
      // partial teardown of cl_com_create_handle() releases them
      cl_com_handle_t *second = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, port, CL_TCP_DEFAULT,
                                                     "second", 2, 0, 10000);
      CHECK(80, "a second server on the port in use is refused and not listed",
            second == nullptr && error != CL_RETVAL_OK && cl_com_get_handle("second", 2) == nullptr);
      if (second != nullptr) {
         cl_commlib_shutdown_handle(second, false);
      }
      second = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT, "server",
                                    SERVER_ID, 0, 10000);
      CHECK(81, "a handle with the name and id of an existing one is refused with "
                "CL_RETVAL_LOCAL_ENDPOINT_NOT_UNIQUE",
            second == nullptr && error == CL_RETVAL_LOCAL_ENDPOINT_NOT_UNIQUE &&
            cl_com_get_handle("server", SERVER_ID) == server);
      if (second != nullptr) {
         cl_commlib_shutdown_handle(second, false);
      }

      cl_com_handle_t *client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port,
                                                     CL_TCP_DEFAULT, "client", 1, 0, 10000);
      const bool exchanged = client != nullptr && ocs_test_exchange(CL_NO_THREAD, server, client);
      const std::string text = "unread";
      bool queued = exchanged &&
                    cl_commlib_send_message(client, server->local->comp_host.c_str(), "server", SERVER_ID,
                                            CL_MIH_MAT_NAK, ocs::ByteBuffer::copy_of(text.data(), text.size()),
                                            nullptr, 0, TEST_TAG, false) == CL_RETVAL_OK;
      // trigger until the message waits at the server, without receiving it
      for (int i = 0; i < 1000 && queued; ++i) {
         cl_commlib_trigger(client, 0);
         cl_commlib_trigger(server, 0);
         if (server->messages_ready_for_read > 0) {
            break;
         }
      }
      queued = queued && server->messages_ready_for_read > 0;
      CHECK(82, "an unread message waits at the server", queued);
      CHECK(83, "a shutdown that returns for messages reports CL_RETVAL_MESSAGE_IN_BUFFER and keeps the handle",
            queued && cl_commlib_shutdown_handle(server, true) == CL_RETVAL_MESSAGE_IN_BUFFER &&
            cl_com_get_handle("server", SERVER_ID) == server);
      for (cl_com_handle_t *handle : {client, server}) {
         if (handle != nullptr) {
            handle->close_connection_timeout = 1;
            handle->acknowledge_timeout = 1;
         }
      }
      if (client != nullptr) {
         cl_commlib_shutdown_handle(client, false);
      }
      CHECK(84, "a shutdown that does not return for messages frees the handle with its unread message",
            cl_commlib_shutdown_handle(server, false) == CL_RETVAL_OK &&
            cl_com_get_handle("server", SERVER_ID) == nullptr);
      cl_log_list_flush();
   }

#if defined(ENABLE_DEBUG_CHECKS)
   /// HANDLE-07: the suffix of the name of the handle thread whose start fails
   const char *failing_thread_suffix = nullptr;

   /**
    * @brief Start hook of cl_thread_setup(): fails the start of the thread whose name ends with the chosen suffix
    * @param thread_name the name of the thread about to be started
    * @return true to fail its start
    */
   bool
   ocs_test_fail_thread_start(const char *thread_name) {
      const std::size_t length = std::strlen(thread_name);
      const std::size_t suffix_length = std::strlen(failing_thread_suffix);
      return length >= suffix_length && std::strcmp(thread_name + length - suffix_length, failing_thread_suffix) == 0;
   }

   /**
    * @brief The number of threads of this process
    * @return the entries of /proc/self/task, -1 if it cannot be read
    */
   int
   ocs_test_thread_count() {
      std::error_code error;
      int count = 0;
      for (std::filesystem::directory_iterator it("/proc/self/task", error), end; !error && it != end;
           it.increment(error)) {
         ++count;
      }
      return error ? -1 : count;
   }
#endif

   /**
    * @brief HANDLE-07: the start of a handle thread fails after others were started (CS-3467)
    *
    * The threads that were started before the failing one use the new handle; the error path must stop and join
    * them before it frees the handle.
    *
    * @return nothing
    */
   void
   test_thread_start_failure() {
#if defined(ENABLE_DEBUG_CHECKS)
      int check = 90;
      for (const char *const suffix : {"_service", "_read", "_write"}) {
         const int threads_before = ocs_test_thread_count();
         failing_thread_suffix = suffix;
         ocs_thread_set_start_hook(ocs_test_fail_thread_start);
         int error = CL_RETVAL_OK;
         cl_com_handle_t *handle = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0,
                                                        CL_TCP_DEFAULT, "server", SERVER_ID, 0, 10000);
         ocs_thread_set_start_hook(nullptr);
         // a joined thread leaves /proc/self/task a moment after pthread_join() returned
         int threads_after = ocs_test_thread_count();
         for (int wait = 0; wait < 200 && threads_after != threads_before; ++wait) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            threads_after = ocs_test_thread_count();
         }
         printf("   start of the %s thread fails: %s, %d threads before, %d after\n", suffix + 1,
                cl_get_error_text(error), threads_before, threads_after);
         const std::string label = std::string("a failing start of the ") + (suffix + 1) +
                                   " thread refuses the handle with CL_RETVAL_THREAD_CREATE_ERROR, lists nothing and "
                                   "leaves no handle thread running";
         CHECK(check, label.c_str(),
               handle == nullptr && error == CL_RETVAL_THREAD_CREATE_ERROR &&
               cl_com_get_handle("server", SERVER_ID) == nullptr && threads_before > 0 &&
               threads_after == threads_before);
         if (handle != nullptr) {
            cl_commlib_shutdown_handle(handle, false);
         }
         ++check;
      }
      int error = CL_RETVAL_OK;
      cl_com_handle_t *handle = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT,
                                                     "server", SERVER_ID, 0, 10000);
      CHECK(93, "afterwards a handle of the same name is created and shut down",
            handle != nullptr && cl_commlib_shutdown_handle(handle, false) == CL_RETVAL_OK);
#else
      ocs::module_test::unsupported("debug only: the start hook of cl_thread_setup() exists in debug builds only");
#endif
   }

   /**
    * @brief Wrap a scenario body in a cl_com_setup_commlib() / cl_com_cleanup_commlib() cycle
    * @param mode the thread mode
    * @param body the body
    * @return the wrapped body
    */
   std::function<void()>
   ocs_test_in_commlib(const cl_thread_mode_t mode, std::function<void(cl_thread_mode_t)> body) {
      return [mode, body = std::move(body)]() {
         if (cl_com_setup_commlib(mode, CL_LOG_WARNING, ocs_test_log_flush) != CL_RETVAL_OK) {
            ocs::module_test::error("setup", "cl_com_setup_commlib() failed");
            return;
         }
         body(mode);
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
   // HANDLE-02 runs first: no SSL configuration has been specified in this process yet
   scenarios.push_back({"HANDLE-02", "TLS handle without SSL configuration (CS-3262)",
                        "a TLS handle cannot be created before an SSL configuration is specified",
                        {"create a TLS server handle"}, "it is refused, no handle is left", {}, {10, 11},
                        ocs_test_in_commlib(CL_NO_THREAD, [](cl_thread_mode_t) { test_tls_without_configuration(); })});
   for (const cl_thread_mode_t mode : {CL_NO_THREAD, CL_RW_THREAD}) {
      const std::string suffix = mode == CL_RW_THREAD ? "/rw" : "/no";
      scenarios.push_back({"HANDLE-01" + suffix, "TCP handle lifecycle (CS-3262)",
                           "handles and their connections are created and released again and again",
                           {"create a server and a client handle", "send a message and receive it",
                            "shut both down; three times", "shut down no handle"},
                           "every round passes, both handles are gone afterwards", {}, {1, 2},
                           ocs_test_in_commlib(mode, test_tcp_cycles)});
#if defined(OCS_WITH_OPENSSL)
      scenarios.push_back({"HANDLE-03" + suffix, "TLS handle lifecycle (CS-3262)",
                           "a TLS connection is set up and released with the handles, with a server certificate made "
                           "on the fly",
                           {"specify a configuration without files", "create a TLS server",
                            "write its certificate to a file and name it as client certificate",
                            "create a TLS client, exchange a message, shut both down; twice"},
                           "the message arrives in both rounds", {}, {20, 21},
                           ocs_test_in_commlib(mode, test_tls_pair)});
#endif
   }
#if defined(OCS_WITH_OPENSSL)
   scenarios.push_back({"HANDLE-04", "TLS client certificate that cannot be read (CS-3262)",
                        "needs_client_cert decides whether a missing client certificate fails the handle",
                        {"name a missing client certificate", "create a client that needs it",
                         "create a client that does not need it"},
                        "the first is refused, the second created without a client context", {}, {30, 31, 32, 33},
                        ocs_test_in_commlib(CL_NO_THREAD, [](cl_thread_mode_t) { test_tls_missing_client_cert(); })});
#endif
   scenarios.push_back({"HANDLE-05", "create and free codes (CS-3262)",
                        "the create and free functions of connections, debug client setups, thread conditions and "
                        "SSL setups keep their return codes",
                        {"create, create again and close a connection", "the same for a debug client setup",
                         "the same for a thread condition", "free no SSL setup, create, create again and free one"},
                        "every code and initial state is as before", {},
                        {40, 41, 42, 43, 44, 50, 51, 52, 53, 60, 61, 62, 63, 70, 71, 72, 73},
                        ocs_test_in_commlib(CL_NO_THREAD, [](cl_thread_mode_t) { test_create_free_codes(); })});
   scenarios.push_back({"HANDLE-06", "handle creation errors and unread messages (CS-3262)",
                        "a failed handle creation releases what it made and lists nothing; a shutdown with an unread "
                        "message either returns for it or frees it",
                        {"create a server", "create a second server on its port", "create a client with the "
                         "server's name and id", "send a message the server does not receive",
                         "shut the server down returning for messages, then for good"},
                        "both creations are refused, the first shutdown keeps the handle, the second frees it", {},
                        {80, 81, 82, 83, 84},
                        ocs_test_in_commlib(CL_NO_THREAD, [](cl_thread_mode_t) { test_handle_errors(); })});
   scenarios.push_back({"HANDLE-07", "a handle thread that cannot be started (CS-3467)",
                        "when the start of a handle thread fails, the threads started before it are stopped and "
                        "joined before the handle is freed",
                        {"force the start of the service thread to fail (debug start hook), create a server handle",
                         "the same for the read and for the write thread", "create a handle without the hook"},
                        "each creation is refused with CL_RETVAL_THREAD_CREATE_ERROR and leaves no thread behind; "
                        "the last one succeeds", {}, {90, 91, 92, 93},
                        ocs_test_in_commlib(CL_RW_THREAD, [](cl_thread_mode_t) { test_thread_start_failure(); })});
   return ocs::module_test::run(argc, argv, scenarios);
}
