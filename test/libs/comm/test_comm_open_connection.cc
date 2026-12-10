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

/*
 * Module test of cl_commlib_open_connection() and the connection list of a handle (CS-3342, CS-3347, CS-3262):
 *
 * When the connection list holds a connection to the endpoint in state CL_CLOSING at the moment the
 * newly opened connection is to be added, the function returns CL_RETVAL_ENDPOINT_NOT_UNIQUE. That
 * path released the resolved host name with sge_free(unique_hostname) instead of
 * sge_free(&unique_hostname): sge_free() took the first bytes of the host name for a pointer and freed
 * it, and the host name itself leaked. The process aborted in free() or corrupted its heap.
 *
 * The path needs a connection that appears between the two searches of the connection list; in a
 * daemon that is a race with an incoming connection. The test makes it deterministic: the commlib log
 * goes to a flush function of the test, and when the function logs "open new connection" - after the
 * first search, before the connection is opened - the flush function adds a connection in state
 * CL_CLOSING to the same endpoint.
 *
 * CS-3347: when the opened connection cannot be added to the connection list (memory shortage), the
 * function must close it again and must not log it as created; it leaked the connection with its socket
 * and logged "new connection created". The callers that accept a new client connection ignored the error
 * and leaked the connection with its socket as well. Since the connection list is an
 * ocs::comm::ConnectionList (CS-3262), adding fails only for want of memory, and locking or unlocking the
 * list cannot fail at all; the tests make adding fail with the fault point `comm_connection_list_append`
 * of debug builds, armed by the flush function when the commlib logs that it is about to add the
 * connection (OPENCON-02 for an opened, OPENCON-03 for an accepted connection).
 *
 * CS-3347, index of the connection list: the key of an endpoint concatenated address, name and id without a
 * separator, so different endpoints could share it ("execd1" with id 2 and "execd" with id 12 on one host);
 * then the second connection replaced the first one's entry, and lookups returned the wrong connection
 * (OPENCON-06). Adding a second connection to an endpoint that is indexed already replaced the entry as well
 * (OPENCON-07). Removing a connection that is not indexed, but whose endpoint is, removed the other
 * connection (OPENCON-08), and cl_connection_list_destroy_connections_to_close() deleted the other
 * connection's index entry when it closed such a connection (OPENCON-09).
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/ocs_ConnectionList.h"
#include "comm/lists/cl_log_list.h"
#include "uti/ocs_FaultPoint.h"
#include "uti/sge_stdlib.h"

#include "ocs_module_test.h"

/** @brief The fault point that makes ocs::comm::ConnectionList::append() fail (debug builds) */
static constexpr const char *APPEND_FAULT = "comm_connection_list_append";

/** @brief The handle the closing connection is added to, set while the scenario runs */
static cl_com_handle_t *inject_handle = nullptr;

/** @brief The connection in state CL_CLOSING the flush function adds, nullptr when there is none */
static cl_com_connection_t *inject_connection = nullptr;

/** @brief Whether the flush function added the closing connection */
static bool injected = false;

/** @brief Log message of cl_commlib_open_connection() between the two searches of the connection list */
static const char *const INJECT_AFTER_MESSAGE = "open new connection";

/** @brief Whether the flush function arms the append fault point for an opened connection (OPENCON-02) */
static bool open_fault_wanted = false;

/** @brief Whether the flush function armed the append fault point (OPENCON-02 and OPENCON-03) */
static bool append_fault_armed = false;

/** @brief Whether "new connection created" was logged while OPENCON-02 runs */
static bool created_logged = false;

/** @brief Whether the error of a connection that could not be added was logged while OPENCON-02 runs */
static bool append_error_logged = false;

/** @brief Log message of cl_commlib_open_connection() when the new connection is in the connection list */
static const char *const CREATED_MESSAGE = "new connection created";

/** @brief Log message of cl_commlib_open_connection() when the new connection cannot be added (CS-3347) */
static const char *const APPEND_ERROR_MESSAGE = "can't add opened connection into connection list:";

/** @brief Log message of cl_com_trigger() right before it adds an accepted connection to the connection list */
static const char *const ADD_CLIENT_MESSAGE = "adding new client";

/** @brief Log message of cl_com_trigger() when the accepted connection cannot be added (CS-3347) */
static const char *const ADD_CLIENT_ERROR_MESSAGE = "can't add new client connection into connection list:";

/** @brief Whether the flush function arms the append fault point for an accepted connection (OPENCON-03) */
static bool accept_fault_wanted = false;

/** @brief Whether the error of an accepted connection that could not be added was logged in OPENCON-03 */
static bool add_client_error_logged = false;

/** @brief Arm the append fault point, in debug builds
 * @return nothing
 */
static void
ocs_test_arm_append_fault() {
   ocs::uti::fault_point_arm(APPEND_FAULT);
   append_fault_armed = true;
}

/** @brief Flush function of the commlib log: prints errors, drops the messages and injects the scenarios' faults
 *
 * Called right after the commlib queued a message (CL_LOG_IMMEDIATE), without the log list lock and without the
 * connection list lock; a message logged in here is only queued until the next flush. For OPENCON-01 it adds the
 * closing connection, for OPENCON-02 and OPENCON-03 it arms the append fault point right before the connection is
 * added and disarms it once the add failed or succeeded.
 *
 * @param entries the messages in the order they were logged
 * @return CL_RETVAL_OK
 */
static int
ocs_test_log_flush(const std::vector<ocs::comm::LogEntry> &entries) {
   bool inject = false;
   for (const ocs::comm::LogEntry &entry : entries) {
      if (entry.message == INJECT_AFTER_MESSAGE) {
         inject = true;
         if (open_fault_wanted && !append_fault_armed) {
            ocs_test_arm_append_fault();
         }
      }
      if (accept_fault_wanted && !append_fault_armed && entry.message == ADD_CLIENT_MESSAGE) {
         ocs_test_arm_append_fault();
      }
      if (accept_fault_wanted && entry.message == ADD_CLIENT_ERROR_MESSAGE) {
         add_client_error_logged = true;
         ocs::uti::fault_point_arm("");
      }
      if (open_fault_wanted) {
         if (entry.message == CREATED_MESSAGE) {
            created_logged = true;
            ocs::uti::fault_point_arm("");
         } else if (entry.message == APPEND_ERROR_MESSAGE) {
            append_error_logged = true;
            ocs::uti::fault_point_arm("");
         }
      }
      if (entry.type == CL_LOG_ERROR && !entry.message.empty()) {
         printf("   commlib error: %s %s\n", entry.message.c_str(), entry.parameter.c_str());
      }
   }

   if (inject && !injected && inject_handle != nullptr && inject_connection != nullptr) {
      const ocs::comm::ConnectionList::Lock lock = inject_handle->connection_list->lock();
      injected = inject_handle->connection_list->append(lock, inject_connection) == CL_RETVAL_OK;
   }
   return CL_RETVAL_OK;
}

/**
 * @brief Opening a connection while one to the same endpoint is closing returns
 *        CL_RETVAL_ENDPOINT_NOT_UNIQUE and frees the host name correctly
 * @return nothing; CHECK records the results
 */
static void
test_open_while_closing() {
   printf("\n--- OPENCON: open a connection while one to the endpoint is closing ---\n");

   int error = CL_RETVAL_OK;
   cl_com_handle_t *server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT,
                                                  "server", 1, 1, 0);
   int port = 0;
   const bool have_server = server != nullptr && cl_com_get_service_port(server, &port) == CL_RETVAL_OK && port > 0;
   CHECK(1, "OPENCON: a server handle listens on a free port", have_server);
   if (!have_server) {
      if (server != nullptr) {
         cl_commlib_shutdown_handle(server, false);
      }
      return;
   }

   cl_com_handle_t *client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT,
                                                  "client", 1, 1, 0);
   CHECK(2, "OPENCON: a client handle is created", client != nullptr);
   if (client == nullptr) {
      cl_commlib_shutdown_handle(server, false);
      return;
   }

   // the connection that is going down: same endpoint as the one the client opens below
   cl_com_connection_t *closing = nullptr;
   bool prepared = cl_com_setup_connection(client, &closing) == CL_RETVAL_OK;
   if (prepared) {
      closing->remote = cl_com_create_endpoint(server->local->comp_host.c_str(), "server", 1, &server->local->addr);
      closing->connection_state = CL_CLOSING;
      prepared = closing->remote != nullptr;
   }
   CHECK(3, "OPENCON: a connection in state CL_CLOSING is prepared", prepared);
   if (prepared) {
      inject_handle = client;
      inject_connection = closing;
      injected = false;

      const int ret = cl_commlib_open_connection(client, server->local->comp_host.c_str(), "server", 1);

      CHECK(4, "OPENCON: the closing connection was added after the first search of the connection list", injected);
      CHECK(5, "OPENCON: the open returns CL_RETVAL_ENDPOINT_NOT_UNIQUE", ret == CL_RETVAL_ENDPOINT_NOT_UNIQUE);
      if (ret != CL_RETVAL_ENDPOINT_NOT_UNIQUE) {
         printf("   cl_commlib_open_connection() returned %s\n", cl_get_error_text(ret));
      }

      inject_handle = nullptr;
      inject_connection = nullptr;
      if (injected && ret == CL_RETVAL_OK) {
         // a wrong result: the open triggered the handle, which may have freed the closing connection
         // already; leaking it in this failing case is better than freeing it twice
         closing = nullptr;
      } else if (injected) {
         const ocs::comm::ConnectionList::Lock lock = client->connection_list->lock();
         client->connection_list->remove(lock, closing);
      }
   }
   if (closing != nullptr) {
      cl_com_close_connection(&closing);
   }

   CHECK(6, "OPENCON: the client handle shuts down", cl_commlib_shutdown_handle(client, false) == CL_RETVAL_OK);
   CHECK(7, "OPENCON: the server handle shuts down", cl_commlib_shutdown_handle(server, false) == CL_RETVAL_OK);
}

#if defined(ENABLE_DEBUG_CHECKS)
/** @brief Count the open file descriptors of the process
 *
 * Used only by the scenarios that need the fault points of a debug build.
 *
 * @return the number of open descriptors below 1024
 */
static int
ocs_test_count_fds() {
   int count = 0;
   for (int fd = 0; fd < 1024; fd++) {
      if (fcntl(fd, F_GETFD) != -1) {
         count++;
      }
   }
   return count;
}
#endif

/**
 * @brief A connection that cannot be added to the connection list is closed and not logged as created (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_open_append_fails() {
#if !defined(ENABLE_DEBUG_CHECKS)
   ocs::module_test::unsupported("debug only: the fault point comm_connection_list_append exists in debug builds only");
#else
   printf("\n--- OPENCON: the opened connection cannot be added to the connection list ---\n");

   int error = CL_RETVAL_OK;
   cl_com_handle_t *server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT,
                                                  "server", 1, 1, 0);
   int port = 0;
   const bool have_server = server != nullptr && cl_com_get_service_port(server, &port) == CL_RETVAL_OK && port > 0;
   CHECK(11, "OPENCON: a server handle listens on a free port", have_server);
   if (!have_server) {
      if (server != nullptr) {
         cl_commlib_shutdown_handle(server, false);
      }
      return;
   }

   cl_com_handle_t *client = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, false, port, CL_TCP_DEFAULT,
                                                  "client", 1, 1, 0);
   CHECK(12, "OPENCON: a client handle is created", client != nullptr);
   if (client == nullptr) {
      cl_commlib_shutdown_handle(server, false);
      return;
   }

   // resolve the host once, so that the descriptor count below sees only the connection's socket
   char *resolved = nullptr;
   if (cl_com_cached_gethostbyname(server->local->comp_host.c_str(), &resolved, nullptr, nullptr,
                                   nullptr) == CL_RETVAL_OK) {
      sge_free(&resolved);
   }

   const unsigned long created_before = client->statistic->new_connections;
   const int fds_before = ocs_test_count_fds();
   open_fault_wanted = true;
   append_fault_armed = false;
   created_logged = false;
   append_error_logged = false;

   const int ret = cl_commlib_open_connection(client, server->local->comp_host.c_str(), "server", 1);

   ocs::uti::fault_point_arm("");
   open_fault_wanted = false;
   const bool armed = append_fault_armed;
   append_fault_armed = false;
   const int fds_after = ocs_test_count_fds();
   const unsigned long created_after = client->statistic->new_connections;
   printf("   cl_commlib_open_connection() returned %s, descriptors %d before and %d after, "
          "\"%s\" %slogged\n", cl_get_error_text(ret), fds_before, fds_after, CREATED_MESSAGE,
          created_logged ? "" : "not ");

   CHECK(13, "OPENCON: the append fault point was armed after the first search", armed);
   CHECK(14, "OPENCON: the open returns the error of adding the connection", ret == CL_RETVAL_MALLOC);
   CHECK(15, "OPENCON: the error is logged", append_error_logged);
   CHECK(16, "OPENCON: the connection is not logged as created", !created_logged);
   CHECK(17, "OPENCON: the connection is not counted as created", created_after == created_before);
   CHECK(18, "OPENCON: the socket of the connection is closed", fds_after == fds_before);

   CHECK(19, "OPENCON: the client handle shuts down", cl_commlib_shutdown_handle(client, false) == CL_RETVAL_OK);
   CHECK(20, "OPENCON: the server handle shuts down", cl_commlib_shutdown_handle(server, false) == CL_RETVAL_OK);
#endif
}

/**
 * @brief An accepted connection that cannot be added to the connection list is closed (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_accept_append_fails() {
#if !defined(ENABLE_DEBUG_CHECKS)
   ocs::module_test::unsupported("debug only: the fault point comm_connection_list_append exists in debug builds only");
#else
   printf("\n--- OPENCON: an accepted connection cannot be added to the connection list ---\n");

   int error = CL_RETVAL_OK;
   cl_com_handle_t *server = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT,
                                                  "server", 1, 1, 0);
   int port = 0;
   const bool have_server = server != nullptr && cl_com_get_service_port(server, &port) == CL_RETVAL_OK && port > 0;
   CHECK(21, "OPENCON: a server handle listens on a free port", have_server);
   if (!have_server) {
      if (server != nullptr) {
         cl_commlib_shutdown_handle(server, false);
      }
      return;
   }

   // a plain client socket: the kernel completes the connection, the server accepts it in cl_commlib_trigger()
   const int client_fd = socket(AF_INET, SOCK_STREAM, 0);
   struct sockaddr_in addr{};
   addr.sin_family = AF_INET;
   addr.sin_port = htons(static_cast<uint16_t>(port));
   addr.sin_addr = server->local->addr;
   const bool connected = client_fd >= 0 && connect(client_fd, reinterpret_cast<struct sockaddr *>(&addr),
                                                    sizeof(addr)) == 0;
   CHECK(23, "OPENCON: a client socket connects to the server", connected);

   if (connected) {
      const unsigned long accepted_before = server->statistic->new_connections;
      const int fds_before = ocs_test_count_fds();
      accept_fault_wanted = true;
      append_fault_armed = false;
      add_client_error_logged = false;

      for (int i = 0; i < 50 && server->statistic->new_connections == accepted_before; i++) {
         cl_commlib_trigger(server, 0);
         if (server->statistic->new_connections == accepted_before) {
            usleep(100000);
         }
      }
      ocs::uti::fault_point_arm("");
      accept_fault_wanted = false;
      const bool armed = append_fault_armed;
      append_fault_armed = false;

      const int fds_after = ocs_test_count_fds();
      const std::size_t in_list = server->connection_list->size();
      printf("   descriptors %d before and %d after, %zu connections in the list, error %slogged\n",
             fds_before, fds_after, in_list, add_client_error_logged ? "" : "not ");

      CHECK(24, "OPENCON: the server accepted the connection", server->statistic->new_connections != accepted_before);
      CHECK(25, "OPENCON: the append fault point was armed before the connection was added", armed);
      CHECK(26, "OPENCON: the error of adding the accepted connection is logged", add_client_error_logged);
      CHECK(27, "OPENCON: the accepted connection is not in the connection list", in_list == 0);
      CHECK(28, "OPENCON: the socket of the accepted connection is closed", fds_after == fds_before);
   }

   if (client_fd >= 0) {
      close(client_fd);
   }
   CHECK(29, "OPENCON: the server handle shuts down", cl_commlib_shutdown_handle(server, false) == CL_RETVAL_OK);
#endif
}

/** @brief Create a connection object that holds only a remote endpoint, which is all the list functions read
 * @param name component name of the remote endpoint
 * @param id component id of the remote endpoint
 * @param s_addr address of the remote endpoint in network byte order
 * @return the connection, released with ocs_test_free_bare_connection(), or nullptr
 */
static cl_com_connection_t *
ocs_test_create_bare_connection(const char *name, unsigned long id, in_addr_t s_addr) {
   auto *connection = static_cast<cl_com_connection_t *>(calloc(1, sizeof(cl_com_connection_t)));
   if (connection == nullptr) {
      return nullptr;
   }
   struct in_addr in_addr{};
   in_addr.s_addr = s_addr;
   connection->remote = cl_com_create_endpoint("localhost", name, id, &in_addr);
   if (connection->remote == nullptr) {
      free(connection);
      return nullptr;
   }
   return connection;
}

/** @brief Release a connection made by ocs_test_create_bare_connection()
 * @param connection the connection, set to nullptr
 * @return nothing
 */
static void
ocs_test_free_bare_connection(cl_com_connection_t **connection) {
   if (*connection != nullptr) {
      cl_com_free_endpoint(&(*connection)->remote);
      free(*connection);
      *connection = nullptr;
   }
}

/**
 * @brief Different endpoints get different keys, and the connection list finds each connection (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_hash_key_unique() {
   printf("\n--- OPENCON: different endpoints whose parts concatenate to the same text ---\n");

   // without a separator both pairs gave the same key: "<addr>execd12" and "123x4"
   const in_addr_t loopback = htonl(INADDR_LOOPBACK);
   cl_com_connection_t *first = ocs_test_create_bare_connection("execd1", 2, loopback);
   cl_com_connection_t *second = ocs_test_create_bare_connection("execd", 12, loopback);
   cl_com_connection_t *third = ocs_test_create_bare_connection("3x", 4, 12);
   cl_com_connection_t *fourth = ocs_test_create_bare_connection("23x", 4, 1);
   const bool prepared = first != nullptr && second != nullptr && third != nullptr && fourth != nullptr;
   CHECK(51, "OPENCON: four connections are prepared", prepared);

   if (prepared) {
      printf("   keys: \"%s\" \"%s\" \"%s\" \"%s\"\n", first->remote->hash_id.c_str(),
             second->remote->hash_id.c_str(), third->remote->hash_id.c_str(), fourth->remote->hash_id.c_str());
      CHECK(52, "OPENCON: execd1/2 and execd/12 on one host get different keys",
            first->remote->hash_id != second->remote->hash_id);
      CHECK(53, "OPENCON: 3x/4 on address 12 and 23x/4 on address 1 get different keys",
            third->remote->hash_id != fourth->remote->hash_id);

      ocs::comm::ConnectionList list;
      const ocs::comm::ConnectionList::Lock lock = list.lock();
      const int ret_first = list.append(lock, first);
      const int ret_second = list.append(lock, second);
      const cl_com_connection_t *found_first = list.find(lock, *first->remote);
      const cl_com_connection_t *found_second = list.find(lock, *second->remote);
      printf("   adds returned %s and %s\n", cl_get_error_text(ret_first), cl_get_error_text(ret_second));

      CHECK(54, "OPENCON: both connections are added", ret_first == CL_RETVAL_OK && ret_second == CL_RETVAL_OK);
      CHECK(55, "OPENCON: the lookup of execd1/2 finds its own connection", found_first == first);
      CHECK(56, "OPENCON: the lookup of execd/12 finds its own connection", found_second == second);
   }

   ocs_test_free_bare_connection(&first);
   ocs_test_free_bare_connection(&second);
   ocs_test_free_bare_connection(&third);
   ocs_test_free_bare_connection(&fourth);
}

/**
 * @brief A second connection to an indexed endpoint is not added, the first stays found (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_hash_store_duplicate() {
   printf("\n--- OPENCON: a second connection to an endpoint that is indexed already ---\n");

   const in_addr_t loopback = htonl(INADDR_LOOPBACK);
   cl_com_connection_t *first = ocs_test_create_bare_connection("server", 1, loopback);
   cl_com_connection_t *second = ocs_test_create_bare_connection("server", 1, loopback);
   ocs::comm::ConnectionList list;
   const ocs::comm::ConnectionList::Lock lock = list.lock();
   const bool prepared = first != nullptr && second != nullptr && list.append(lock, first) == CL_RETVAL_OK;
   CHECK(61, "OPENCON: a connection is in a connection list", prepared);

   if (prepared) {
      const int ret = list.append(lock, second);
      printf("   the second add returned %s, %zu connections in the list\n", cl_get_error_text(ret), list.size(lock));

      CHECK(62, "OPENCON: the second add returns CL_RETVAL_ENDPOINT_NOT_UNIQUE", ret == CL_RETVAL_ENDPOINT_NOT_UNIQUE);
      CHECK(63, "OPENCON: the second connection is not in the list", !list.contains(lock, second));
      CHECK(64, "OPENCON: the list holds one connection", list.size(lock) == 1);
      CHECK(65, "OPENCON: the index still finds the first connection", list.find(lock, *first->remote) == first);
   }

   ocs_test_free_bare_connection(&first);
   ocs_test_free_bare_connection(&second);
}

/**
 * @brief Removing a connection that is not indexed leaves the connection that is (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_remove_unhashed() {
   printf("\n--- OPENCON: remove a connection whose endpoint the index holds for another connection ---\n");

   const in_addr_t loopback = htonl(INADDR_LOOPBACK);
   cl_com_connection_t *hashed_con = ocs_test_create_bare_connection("server", 1, loopback);
   cl_com_connection_t *unhashed_con = ocs_test_create_bare_connection("server", 1, loopback);
   ocs::comm::ConnectionList list;
   const ocs::comm::ConnectionList::Lock lock = list.lock();
   bool prepared = hashed_con != nullptr && unhashed_con != nullptr && list.append(lock, hashed_con) == CL_RETVAL_OK;
   if (prepared) {
      // an accepted connection is added before its endpoint is known; this one stays out of the index
      cl_com_endpoint_t *remote = unhashed_con->remote;
      unhashed_con->remote = nullptr;
      prepared = list.append(lock, unhashed_con) == CL_RETVAL_OK;
      unhashed_con->remote = remote;
   }
   CHECK(71, "OPENCON: an indexed and an unindexed connection to one endpoint are in a connection list", prepared);

   if (prepared) {
      const bool removed = list.remove(lock, unhashed_con);
      const bool hashed_in_list = list.contains(lock, hashed_con);
      const bool unhashed_in_list = list.contains(lock, unhashed_con);
      printf("   the remove returned %s, indexed connection in list: %s, unindexed connection in list: %s\n",
             removed ? "true" : "false", hashed_in_list ? "yes" : "no", unhashed_in_list ? "yes" : "no");

      CHECK(72, "OPENCON: the remove succeeds", removed);
      CHECK(73, "OPENCON: the unindexed connection is no longer in the list", !unhashed_in_list);
      CHECK(74, "OPENCON: the indexed connection stays in the list", hashed_in_list);
      CHECK(75, "OPENCON: the index still finds the indexed connection",
            list.find(lock, *hashed_con->remote) == hashed_con);
   }

   ocs_test_free_bare_connection(&hashed_con);
   ocs_test_free_bare_connection(&unhashed_con);
}

/**
 * @brief Destroying a closed connection that is not indexed keeps the other connection's index entry (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_destroy_unhashed() {
   printf("\n--- OPENCON: destroy a closed connection whose endpoint the index holds for another one ---\n");

   int error = CL_RETVAL_OK;
   cl_com_handle_t *handle = cl_com_create_handle(&error, CL_CT_TCP, CL_CM_CT_MESSAGE, true, 0, CL_TCP_DEFAULT,
                                                  "server", 1, 1, 0);
   CHECK(81, "OPENCON: a handle is created", handle != nullptr);
   if (handle == nullptr) {
      return;
   }

   struct in_addr in_addr{};
   in_addr.s_addr = htonl(INADDR_LOOPBACK);
   cl_com_connection_t *alive = nullptr;
   cl_com_connection_t *closed = nullptr;
   bool prepared = cl_com_setup_connection(handle, &alive) == CL_RETVAL_OK &&
                   cl_com_setup_connection(handle, &closed) == CL_RETVAL_OK;
   if (prepared) {
      // a working connection, far from any timeout
      alive->remote = cl_com_create_endpoint("localhost", "client", 1, &in_addr);
      alive->connection_state = CL_CONNECTED;
      alive->connection_sub_state = CL_COM_WORK;
      gettimeofday(&alive->last_transfer_time, nullptr);
      alive->handler = handle;
      const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
      prepared = alive->remote != nullptr && handle->connection_list->append(lock, alive) == CL_RETVAL_OK;
   }
   if (prepared) {
      // an accepted connection that was refused before it got into the index, its shutdown done
      const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
      prepared = handle->connection_list->append(lock, closed) == CL_RETVAL_OK;
      if (prepared) {
         closed->remote = cl_com_create_endpoint("localhost", "client", 1, &in_addr);
         closed->connection_state = CL_CLOSING;
         closed->connection_sub_state = CL_COM_SHUTDOWN_DONE;
         closed->handler = handle;
         closed = nullptr; // the list owns it now
      }
   }
   CHECK(82, "OPENCON: a working indexed and a closed unindexed connection to one endpoint are in the list",
         prepared);

   if (prepared) {
      cl_connection_list_destroy_connections_to_close(handle);

      bool alive_in_list = false;
      std::size_t in_list = 0;
      const cl_com_connection_t *found = nullptr;
      {
         const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
         in_list = handle->connection_list->size(lock);
         alive_in_list = handle->connection_list->contains(lock, alive);
         found = handle->connection_list->find(lock, *alive->remote);
      }
      printf("   %zu connections in the list, index entry of the endpoint: %s\n", in_list,
             found == nullptr ? "none" : (found == alive ? "the working connection" : "another connection"));

      CHECK(83, "OPENCON: the closed connection was destroyed, the working one is left", in_list == 1 &&
            alive_in_list);
      CHECK(84, "OPENCON: the lookup of the endpoint finds the working connection", found == alive);

      bool removed = false;
      if (alive_in_list) {
         const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
         removed = handle->connection_list->remove(lock, alive);
      }
      if (removed) {
         cl_com_close_connection(&alive);
      }
      alive = nullptr; // else the handle shutdown closes it
   }
   if (alive != nullptr) {
      cl_com_close_connection(&alive);
   }
   if (closed != nullptr) {
      cl_com_close_connection(&closed);
   }
   CHECK(86, "OPENCON: the handle shuts down", cl_commlib_shutdown_handle(handle, false) == CL_RETVAL_OK);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   if (cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_INFO, ocs_test_log_flush) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }

   int ret = ocs::module_test::run(argc, argv, {
      {"OPENCON-01", "open a connection while one to the endpoint is closing (CS-3342)",
       "cl_commlib_open_connection() returns CL_RETVAL_ENDPOINT_NOT_UNIQUE when a connection to the endpoint "
       "in state CL_CLOSING appears while the new one is opened, and releases the resolved host name "
       "correctly on that path",
       {"start a server and a client handle on the local host",
        "open a connection from the client to the server; while it is opened, add a connection in state "
        "CL_CLOSING to the same endpoint"},
       "the open returns CL_RETVAL_ENDPOINT_NOT_UNIQUE, the process neither aborts nor corrupts its heap",
       {}, {1, 2, 3, 4, 5, 6, 7}, test_open_while_closing},
      {"OPENCON-02", "the opened connection cannot be added to the connection list (CS-3347)",
       "cl_commlib_open_connection() closes a new connection it cannot add to the connection list, returns "
       "the error and does not log or count the connection as created",
       {"start a server and a client handle on the local host",
        "open a connection from the client to the server; after the first search of the connection list, arm "
        "the fault point comm_connection_list_append, so that adding the connection fails"},
       "the open returns CL_RETVAL_MALLOC and logs the error, the connection is neither logged nor counted as "
       "created, and its socket is closed; debug builds only",
       {}, {11, 12, 13, 14, 15, 16, 17, 18, 19, 20}, test_open_append_fails},
      {"OPENCON-03", "an accepted connection cannot be added to the connection list (CS-3347)",
       "cl_com_trigger() closes an accepted connection it cannot add to the connection list",
       {"start a server handle and connect a plain socket to it",
        "trigger the server; when it logs \"adding new client\", arm the fault point comm_connection_list_append, "
        "so that adding the connection fails"},
       "the error is logged, the connection list is empty and the socket of the accepted connection is closed; "
       "debug builds only",
       {}, {21, 23, 24, 25, 26, 27, 28, 29}, test_accept_append_fails},
      {"OPENCON-06", "different endpoints get different keys (CS-3347)",
       "cl_create_endpoint_string() separates address, name and id, so that endpoints whose parts concatenate to "
       "the same text do not share a key of the connection list's index",
       {"create endpoints execd1/2 and execd/12 on one host, and 3x/4 on address 12 and 23x/4 on address 1",
        "add the first pair to a connection list and look both up"},
       "the keys differ, both adds succeed and each lookup finds its own connection",
       {}, {51, 52, 53, 54, 55, 56}, test_hash_key_unique},
      {"OPENCON-07", "a second connection to an indexed endpoint is not added (CS-3347)",
       "ocs::comm::ConnectionList::append() refuses a connection whose endpoint key the index holds for "
       "another connection instead of replacing that entry",
       {"add a connection to a connection list", "add a second connection to the same endpoint"},
       "the second add returns CL_RETVAL_ENDPOINT_NOT_UNIQUE and changes nothing, the index finds the first",
       {}, {61, 62, 63, 64, 65}, test_hash_store_duplicate},
      {"OPENCON-08", "removing a connection that is not indexed (CS-3347)",
       "ocs::comm::ConnectionList::remove() removes the given connection, also when the index holds its "
       "endpoint for another connection, and leaves that connection and its index entry alone",
       {"add a connection with an indexed endpoint and a second one to the same endpoint that is not indexed",
        "remove the second connection"},
       "the remove succeeds, the second connection is gone, the first is in list and index",
       {}, {71, 72, 73, 74, 75}, test_remove_unhashed},
      {"OPENCON-09", "destroying a closed connection that is not indexed (CS-3347)",
       "cl_connection_list_destroy_connections_to_close() deletes the index entry of a destroyed connection only "
       "if the entry is that connection's",
       {"put a working indexed connection and a closed unindexed connection to the same endpoint into the "
        "connection list of a handle", "destroy the connections to close"},
       "the closed connection is gone, the lookup still finds the working connection",
       {}, {81, 82, 83, 84, 86}, test_destroy_unhashed},
   });

   cl_com_cleanup_commlib();
   return ret;
}
