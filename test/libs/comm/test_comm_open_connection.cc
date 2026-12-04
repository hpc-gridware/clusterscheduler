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
 * Module test of cl_commlib_open_connection() (CS-3342, CS-3347):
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
 * and logged "new connection created". The test makes adding fail without a seam in the library: at
 * "open new connection" the flush function takes the connection list from the handle, so the second
 * search finds nothing and cl_connection_list_append_connection() returns CL_RETVAL_PARAMS. The flush
 * function gives the list back as soon as "new connection created" is logged (only without the fix),
 * otherwise the test gives it back after the call.
 *
 * CS-3347, cl_connection_list_append_connection() with do_lock=1: when locking the list fails, the
 * function leaked its new list element, and the callers that accept a new client connection ignored the
 * error and leaked the connection with its socket. When unlocking the list fails after the connection was
 * added, it returned the error although list and hash table reference the connection, so a caller that
 * closes the connection on an error left a dangling entry. The tests make the list mutex fail without a
 * seam in the library: OPENCON-03 replaces the list's mutex, when "adding new client" is logged, by an
 * error-checking mutex the test thread holds already, so that locking it fails with EDEADLK; OPENCON-04
 * replaces the list's hash table by one whose key copy function replaces the list's mutex, after the list
 * was locked, by an error-checking mutex nobody holds, so that unlocking it fails with EPERM. The leaked list
 * element of OPENCON-03 shows only under valgrind or LeakSanitizer.
 *
 * CS-3347, cl_connection_list_remove_connection() with do_lock=1: when unlocking the list failed after the
 * connection was taken out of the list and the hash table and its list element was freed, the function
 * returned the error, so a caller could not tell that the list no longer references the connection.
 * OPENCON-05 makes the unlock fail the way OPENCON-04 does, through the key release function of the hash
 * table, which sge_htable_delete() calls while the list is locked.
 *
 * CS-3347, hash table of the connection list: sge_htable_store() replaces an entry with the same key without
 * a word. The key of an endpoint concatenated address, name and id without a separator, so different
 * endpoints could share it ("execd1" with id 2 and "execd" with id 12 on one host); then the second
 * connection replaced the first one's entry, and lookups returned the wrong connection (OPENCON-06). Adding
 * a second connection to an endpoint that is in the hash table already replaced the entry as well
 * (OPENCON-07). Removing a connection that is not in the hash table, but whose endpoint is, removed the other
 * connection's list element and freed it (OPENCON-08), and cl_connection_list_destroy_connections_to_close()
 * deleted the other connection's hash entry when it closed such a connection (OPENCON-09). Without the fix,
 * OPENCON-06 to OPENCON-08 leave elements in their lists, which cl_connection_list_cleanup() does not free,
 * so a failing run leaks them.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/cl_connection_list.h"
#include "comm/lists/cl_log_list.h"
#include "uti/sge_htable.h"
#include "uti/sge_stdlib.h"

#include "ocs_module_test.h"

/** @brief The handle the closing connection is added to, set while the scenario runs */
static cl_com_handle_t *inject_handle = nullptr;

/** @brief The connection in state CL_CLOSING the flush function adds, nullptr when there is none */
static cl_com_connection_t *inject_connection = nullptr;

/** @brief Whether the flush function added the closing connection */
static bool injected = false;

/** @brief Log message of cl_commlib_open_connection() between the two searches of the connection list */
static const char *const INJECT_AFTER_MESSAGE = "open new connection";

/** @brief The handle whose connection list the flush function takes away, set while OPENCON-02 runs */
static cl_com_handle_t *hide_handle = nullptr;

/** @brief The connection list the flush function took from hide_handle, nullptr when it took none */
static cl_raw_list_t *hidden_list = nullptr;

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

/** @brief Log message of cl_connection_list_append_connection() when unlocking fails after the add (CS-3347) */
static const char *const UNLOCK_ERROR_MESSAGE = "added connection, but could not unlock the connection list";

/** @brief The connection list whose mutex the flush function replaces, set while OPENCON-03 runs */
static cl_raw_list_t *lock_fault_list = nullptr;

/** @brief The original mutex of lock_fault_list while the flush function replaced it, else nullptr */
static pthread_mutex_t *lock_fault_saved = nullptr;

/** @brief Error-checking mutex the test thread holds while OPENCON-03 runs, so that locking it fails */
static pthread_mutex_t lock_fault_mutex;

/** @brief Whether the error of an accepted connection that could not be added was logged in OPENCON-03 */
static bool add_client_error_logged = false;

/** @brief The connection list whose mutex the key copy function replaces, set while OPENCON-04 runs */
static cl_raw_list_t *unlock_fault_list = nullptr;

/** @brief The original mutex of unlock_fault_list while the key copy function replaced it, else nullptr */
static pthread_mutex_t *unlock_fault_saved = nullptr;

/** @brief Error-checking mutex nobody holds, so that unlocking it fails, used in OPENCON-04 */
static pthread_mutex_t unlock_fault_mutex;

/** @brief Whether the unlock error of cl_connection_list_append_connection() was logged in OPENCON-04 */
static bool unlock_error_logged = false;

/** @brief Log message of cl_connection_list_remove_connection() when unlocking fails after the remove (CS-3347) */
static const char *const REMOVE_UNLOCK_ERROR_MESSAGE = "removed connection, but could not unlock the connection list";

/** @brief Whether the unlock error of cl_connection_list_remove_connection() was logged in OPENCON-05 */
static bool remove_unlock_error_logged = false;

/** @brief Initialise an error-checking mutex
 * @param mutex the mutex
 * @return true on success
 */
static bool
ocs_test_init_errorcheck_mutex(pthread_mutex_t *mutex) {
   pthread_mutexattr_t attr;
   if (pthread_mutexattr_init(&attr) != 0) {
      return false;
   }
   const bool ok = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_ERRORCHECK) == 0 &&
                   pthread_mutex_init(mutex, &attr) == 0;
   pthread_mutexattr_destroy(&attr);
   return ok;
}

/** @brief Give the connection list of OPENCON-03 its own mutex back
 * @return nothing
 */
static void
ocs_test_restore_lock_fault() {
   if (lock_fault_list != nullptr && lock_fault_saved != nullptr) {
      lock_fault_list->list_mutex = lock_fault_saved;
      lock_fault_saved = nullptr;
   }
}

/** @brief Key copy function of the hash table of OPENCON-04: copies the key and replaces the list's mutex
 *
 * sge_htable_store() calls it while cl_connection_list_append_connection() holds the list lock, so the
 * following unlock goes to a mutex nobody holds and fails.
 *
 * @param key the key, a string
 * @return the copy of the key
 */
static const void *
ocs_test_dup_and_replace_mutex(const void *key) {
   if (unlock_fault_list != nullptr && unlock_fault_saved == nullptr) {
      unlock_fault_saved = unlock_fault_list->list_mutex;
      unlock_fault_list->list_mutex = &unlock_fault_mutex;
   }
   return dup_func_string(key);
}

/** @brief Key release function of the hash table of OPENCON-05: replaces the list's mutex and releases the key
 *
 * sge_htable_delete() calls it while cl_connection_list_remove_connection() holds the list lock, so the
 * following unlock goes to a mutex nobody holds and fails.
 *
 * @param key the table's copy of the key, a string
 * @return nothing
 */
static void
ocs_test_replace_mutex_and_release(const void *key) {
   if (unlock_fault_list != nullptr && unlock_fault_saved == nullptr) {
      unlock_fault_saved = unlock_fault_list->list_mutex;
      unlock_fault_list->list_mutex = &unlock_fault_mutex;
   }
   ocs_htable_release_string(key);
}

/** @brief Give the connection list the flush function took back to its handle
 * @return nothing
 */
static void
ocs_test_restore_list() {
   if (hide_handle != nullptr && hidden_list != nullptr) {
      hide_handle->connection_list = hidden_list;
      hidden_list = nullptr;
   }
}

/** @brief Flush function of the commlib log: prints errors, drops the messages and injects the scenarios' faults
 *
 * Called with the log list mutex held, so nothing in here may log, not even a message below the log
 * level: adding a connection to the connection list does not log. For OPENCON-01 it adds the closing
 * connection, for OPENCON-02 it takes the connection list from the handle and gives it back, for OPENCON-03 it
 * replaces the mutex of the server's connection list.
 *
 * @param list_p the log list to empty
 * @return CL_RETVAL_OK
 */
static int
ocs_test_log_flush(cl_raw_list_t *list_p) {
   bool inject = false;
   cl_raw_list_lock(list_p);
   cl_log_list_elem_t *elem;
   while ((elem = cl_log_list_get_first_elem(list_p)) != nullptr) {
      if (elem->log_message != nullptr && strcmp(elem->log_message, INJECT_AFTER_MESSAGE) == 0) {
         inject = true;
         if (hide_handle != nullptr && hidden_list == nullptr && hide_handle->connection_list != nullptr) {
            hidden_list = hide_handle->connection_list;
            hide_handle->connection_list = nullptr;
         }
      }
      if (lock_fault_list != nullptr && lock_fault_saved == nullptr && elem->log_message != nullptr &&
          strcmp(elem->log_message, ADD_CLIENT_MESSAGE) == 0) {
         lock_fault_saved = lock_fault_list->list_mutex;
         lock_fault_list->list_mutex = &lock_fault_mutex;
      }
      if (lock_fault_list != nullptr && elem->log_message != nullptr &&
          strcmp(elem->log_message, ADD_CLIENT_ERROR_MESSAGE) == 0) {
         add_client_error_logged = true;
      }
      if (unlock_fault_list != nullptr && elem->log_message != nullptr &&
          strcmp(elem->log_message, UNLOCK_ERROR_MESSAGE) == 0) {
         unlock_error_logged = true;
      }
      if (unlock_fault_list != nullptr && elem->log_message != nullptr &&
          strcmp(elem->log_message, REMOVE_UNLOCK_ERROR_MESSAGE) == 0) {
         remove_unlock_error_logged = true;
      }
      if (hide_handle != nullptr && elem->log_message != nullptr) {
         if (strcmp(elem->log_message, CREATED_MESSAGE) == 0) {
            // without the fix the function goes on to trigger the handle, which needs its list
            created_logged = true;
            ocs_test_restore_list();
         } else if (strcmp(elem->log_message, APPEND_ERROR_MESSAGE) == 0) {
            append_error_logged = true;
         }
      }
      if (elem->log_type == CL_LOG_ERROR && elem->log_message != nullptr) {
         printf("   commlib error: %s %s\n", elem->log_message,
                elem->log_parameter != nullptr ? elem->log_parameter : "");
      }
      cl_log_list_del_log(list_p);
   }
   cl_raw_list_unlock(list_p);

   if (inject && !injected && inject_handle != nullptr && inject_connection != nullptr) {
      injected = cl_connection_list_append_connection(inject_handle->connection_list, inject_connection, 1) ==
                 CL_RETVAL_OK;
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
      closing->remote = cl_com_create_endpoint(server->local->comp_host, "server", 1, &server->local->addr);
      closing->connection_state = CL_CLOSING;
      prepared = closing->remote != nullptr;
   }
   CHECK(3, "OPENCON: a connection in state CL_CLOSING is prepared", prepared);
   if (prepared) {
      inject_handle = client;
      inject_connection = closing;
      injected = false;

      const int ret = cl_commlib_open_connection(client, server->local->comp_host, "server", 1);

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
         cl_connection_list_remove_connection(client->connection_list, closing, 1);
      }
   }
   if (closing != nullptr) {
      cl_com_close_connection(&closing);
   }

   CHECK(6, "OPENCON: the client handle shuts down", cl_commlib_shutdown_handle(client, false) == CL_RETVAL_OK);
   CHECK(7, "OPENCON: the server handle shuts down", cl_commlib_shutdown_handle(server, false) == CL_RETVAL_OK);
}

/** @brief Count the open file descriptors of the process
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

/**
 * @brief A connection that cannot be added to the connection list is closed and not logged as created (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_open_append_fails() {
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
   if (cl_com_cached_gethostbyname(server->local->comp_host, &resolved, nullptr, nullptr, nullptr) == CL_RETVAL_OK) {
      sge_free(&resolved);
   }

   const unsigned long created_before = client->statistic->new_connections;
   const int fds_before = ocs_test_count_fds();
   hide_handle = client;
   hidden_list = nullptr;
   created_logged = false;
   append_error_logged = false;

   const int ret = cl_commlib_open_connection(client, server->local->comp_host, "server", 1);

   const bool list_taken = hidden_list != nullptr || created_logged;
   ocs_test_restore_list();
   hide_handle = nullptr;
   const int fds_after = ocs_test_count_fds();
   const unsigned long created_after = client->statistic->new_connections;
   printf("   cl_commlib_open_connection() returned %s, descriptors %d before and %d after, "
          "\"%s\" %slogged\n", cl_get_error_text(ret), fds_before, fds_after, CREATED_MESSAGE,
          created_logged ? "" : "not ");

   CHECK(13, "OPENCON: the connection list was taken from the handle after the first search", list_taken);
   CHECK(14, "OPENCON: the open returns the error of adding the connection", ret == CL_RETVAL_PARAMS);
   CHECK(15, "OPENCON: the error is logged", append_error_logged);
   CHECK(16, "OPENCON: the connection is not logged as created", !created_logged);
   CHECK(17, "OPENCON: the connection is not counted as created", created_after == created_before);
   CHECK(18, "OPENCON: the socket of the connection is closed", fds_after == fds_before);

   CHECK(19, "OPENCON: the client handle shuts down", cl_commlib_shutdown_handle(client, false) == CL_RETVAL_OK);
   CHECK(20, "OPENCON: the server handle shuts down", cl_commlib_shutdown_handle(server, false) == CL_RETVAL_OK);
}

/**
 * @brief An accepted connection that cannot be added because locking the connection list fails is closed
 *        (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_accept_lock_fails() {
   printf("\n--- OPENCON: locking the connection list fails while an accepted connection is added ---\n");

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

   const bool mutex_initialized = ocs_test_init_errorcheck_mutex(&lock_fault_mutex);
   const bool have_mutex = mutex_initialized && pthread_mutex_lock(&lock_fault_mutex) == 0;
   CHECK(22, "OPENCON: an error-checking mutex held by the test thread is prepared", have_mutex);

   // a plain client socket: the kernel completes the connection, the server accepts it in cl_commlib_trigger()
   const int client_fd = socket(AF_INET, SOCK_STREAM, 0);
   struct sockaddr_in addr{};
   addr.sin_family = AF_INET;
   addr.sin_port = htons(static_cast<uint16_t>(port));
   addr.sin_addr = server->local->addr;
   const bool connected = client_fd >= 0 && connect(client_fd, reinterpret_cast<struct sockaddr *>(&addr),
                                                    sizeof(addr)) == 0;
   CHECK(23, "OPENCON: a client socket connects to the server", connected);

   if (have_mutex && connected) {
      const unsigned long accepted_before = server->statistic->new_connections;
      const int fds_before = ocs_test_count_fds();
      lock_fault_list = server->connection_list;
      lock_fault_saved = nullptr;
      add_client_error_logged = false;

      bool replaced = false;
      for (int i = 0; i < 50 && server->statistic->new_connections == accepted_before; i++) {
         cl_commlib_trigger(server, 0);
         replaced = replaced || lock_fault_saved != nullptr;
         if (server->statistic->new_connections == accepted_before) {
            usleep(100000);
         }
      }
      replaced = replaced || lock_fault_saved != nullptr;
      ocs_test_restore_lock_fault();
      lock_fault_list = nullptr;

      const int fds_after = ocs_test_count_fds();
      const unsigned long in_list = cl_raw_list_get_elem_count(server->connection_list);
      printf("   descriptors %d before and %d after, %lu connections in the list, error %slogged\n",
             fds_before, fds_after, in_list, add_client_error_logged ? "" : "not ");

      CHECK(24, "OPENCON: the server accepted the connection", server->statistic->new_connections != accepted_before);
      CHECK(25, "OPENCON: the mutex of the connection list was replaced before the connection was added", replaced);
      CHECK(26, "OPENCON: the error of adding the accepted connection is logged", add_client_error_logged);
      CHECK(27, "OPENCON: the accepted connection is not in the connection list", in_list == 0);
      CHECK(28, "OPENCON: the socket of the accepted connection is closed", fds_after == fds_before);
   }

   if (client_fd >= 0) {
      close(client_fd);
   }
   if (have_mutex) {
      pthread_mutex_unlock(&lock_fault_mutex);
   }
   if (mutex_initialized) {
      pthread_mutex_destroy(&lock_fault_mutex);
   }
   CHECK(29, "OPENCON: the server handle shuts down", cl_commlib_shutdown_handle(server, false) == CL_RETVAL_OK);
}

/**
 * @brief A connection that was added although unlocking the connection list failed is reported as added
 *        (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_append_unlock_fails() {
   printf("\n--- OPENCON: unlocking the connection list fails after a connection was added ---\n");

   cl_raw_list_t *list = nullptr;
   bool prepared = cl_connection_list_setup(&list, "test connection list", 1, true) == CL_RETVAL_OK;
   if (prepared) {
      // a hash table whose key copy function replaces the list's mutex while the list is locked
      auto *ldata = static_cast<cl_connection_list_data_t *>(list->list_data);
      sge_htable_destroy(ldata->r_ht);
      ldata->r_ht = sge_htable_create(4, ocs_test_dup_and_replace_mutex, ocs_htable_release_string,
                                      hash_func_string, hash_compare_string);
      prepared = ldata->r_ht != nullptr;
   }
   const bool mutex_initialized = ocs_test_init_errorcheck_mutex(&unlock_fault_mutex);
   prepared = prepared && mutex_initialized;

   // append reads only the remote endpoint of the connection
   auto *connection = static_cast<cl_com_connection_t *>(calloc(1, sizeof(cl_com_connection_t)));
   struct in_addr in_addr{};
   in_addr.s_addr = htonl(INADDR_LOOPBACK);
   if (connection != nullptr) {
      connection->remote = cl_com_create_endpoint("localhost", "server", 1, &in_addr);
   }
   prepared = prepared && connection != nullptr && connection->remote != nullptr;
   CHECK(31, "OPENCON: a connection list with a mutex replacing hash table and a connection are prepared",
         prepared);

   if (prepared) {
      unlock_fault_list = list;
      unlock_fault_saved = nullptr;
      unlock_error_logged = false;

      const int ret = cl_connection_list_append_connection(list, connection, 1);

      pthread_mutex_t *saved = unlock_fault_saved;
      unlock_fault_list = nullptr;
      unlock_fault_saved = nullptr;
      if (saved != nullptr) {
         // the failed unlock left the list's own mutex locked
         list->list_mutex = saved;
         pthread_mutex_unlock(saved);
      }

      const cl_connection_list_elem_t *first = cl_connection_list_get_first_elem(list);
      const bool in_list = first != nullptr && first->connection == connection;
      const void *found = nullptr;
      const auto *ldata = static_cast<cl_connection_list_data_t *>(list->list_data);
      const bool in_hash = sge_htable_lookup(ldata->r_ht, connection->remote->hash_id, &found) == True &&
                           found == first;
      printf("   cl_connection_list_append_connection() returned %s, in list: %s, in hash: %s\n",
             cl_get_error_text(ret), in_list ? "yes" : "no", in_hash ? "yes" : "no");

      CHECK(32, "OPENCON: the mutex of the list was replaced while the list was locked", saved != nullptr);
      CHECK(33, "OPENCON: the connection is in the list", in_list);
      CHECK(34, "OPENCON: the connection is in the hash table", in_hash);
      CHECK(35, "OPENCON: the add returns CL_RETVAL_OK, so that the caller does not free the connection",
            ret == CL_RETVAL_OK);
      CHECK(36, "OPENCON: the failed unlock is logged", unlock_error_logged);

      if (in_list) {
         cl_connection_list_remove_connection(list, connection, 1);
      }
   }

   if (mutex_initialized) {
      pthread_mutex_destroy(&unlock_fault_mutex);
   }
   if (connection != nullptr) {
      cl_com_free_endpoint(&connection->remote);
      free(connection);
   }
   if (list != nullptr) {
      cl_connection_list_cleanup(&list);
   }
}

/**
 * @brief A connection that was removed although unlocking the connection list failed is reported as removed
 *        (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_remove_unlock_fails() {
   printf("\n--- OPENCON: unlocking the connection list fails after a connection was removed ---\n");

   cl_raw_list_t *list = nullptr;
   bool prepared = cl_connection_list_setup(&list, "test connection list", 1, true) == CL_RETVAL_OK;
   if (prepared) {
      // a hash table whose key release function replaces the list's mutex while the list is locked
      auto *ldata = static_cast<cl_connection_list_data_t *>(list->list_data);
      sge_htable_destroy(ldata->r_ht);
      ldata->r_ht = sge_htable_create(4, dup_func_string, ocs_test_replace_mutex_and_release, hash_func_string,
                                      hash_compare_string);
      prepared = ldata->r_ht != nullptr;
   }
   const bool mutex_initialized = ocs_test_init_errorcheck_mutex(&unlock_fault_mutex);
   prepared = prepared && mutex_initialized;

   // the list functions read only the remote endpoint of the connection
   auto *connection = static_cast<cl_com_connection_t *>(calloc(1, sizeof(cl_com_connection_t)));
   struct in_addr in_addr{};
   in_addr.s_addr = htonl(INADDR_LOOPBACK);
   if (connection != nullptr) {
      connection->remote = cl_com_create_endpoint("localhost", "server", 1, &in_addr);
   }
   prepared = prepared && connection != nullptr && connection->remote != nullptr &&
              cl_connection_list_append_connection(list, connection, 1) == CL_RETVAL_OK;
   CHECK(41, "OPENCON: a connection is in a connection list with a mutex replacing hash table", prepared);

   if (prepared) {
      unlock_fault_list = list;
      unlock_fault_saved = nullptr;
      remove_unlock_error_logged = false;

      const int ret = cl_connection_list_remove_connection(list, connection, 1);

      pthread_mutex_t *saved = unlock_fault_saved;
      unlock_fault_list = nullptr;
      unlock_fault_saved = nullptr;
      if (saved != nullptr) {
         // the failed unlock left the list's own mutex locked
         list->list_mutex = saved;
         pthread_mutex_unlock(saved);
      }

      const unsigned long in_list = cl_raw_list_get_elem_count(list);
      const void *found = nullptr;
      const auto *ldata = static_cast<cl_connection_list_data_t *>(list->list_data);
      const bool in_hash = sge_htable_lookup(ldata->r_ht, connection->remote->hash_id, &found) == True;
      printf("   cl_connection_list_remove_connection() returned %s, %lu connections in the list, in hash: %s\n",
             cl_get_error_text(ret), in_list, in_hash ? "yes" : "no");

      CHECK(42, "OPENCON: the mutex of the list was replaced while the list was locked", saved != nullptr);
      CHECK(43, "OPENCON: the connection is no longer in the list", in_list == 0);
      CHECK(44, "OPENCON: the connection is no longer in the hash table", !in_hash);
      CHECK(45, "OPENCON: the remove returns CL_RETVAL_OK, so that the caller knows the list released the connection",
            ret == CL_RETVAL_OK);
      CHECK(46, "OPENCON: the failed unlock is logged", remove_unlock_error_logged);
   }

   if (mutex_initialized) {
      pthread_mutex_destroy(&unlock_fault_mutex);
   }
   if (connection != nullptr) {
      cl_com_free_endpoint(&connection->remote);
      free(connection);
   }
   if (list != nullptr) {
      cl_connection_list_cleanup(&list);
   }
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

/** @brief The list element the hash table of a connection list holds for an endpoint
 * @param list the connection list
 * @param endpoint the endpoint
 * @return the element, or nullptr if the hash table has no entry for the endpoint's key
 */
static const cl_connection_list_elem_t *
ocs_test_hashed_elem(cl_raw_list_t *list, const cl_com_endpoint_t *endpoint) {
   const auto *ldata = static_cast<cl_connection_list_data_t *>(list->list_data);
   const void *found = nullptr;
   if (sge_htable_lookup(ldata->r_ht, endpoint->hash_id, &found) != True) {
      return nullptr;
   }
   return static_cast<const cl_connection_list_elem_t *>(found);
}

/** @brief The list element of a connection, searched without the hash table
 * @param list the connection list
 * @param connection the connection
 * @return the element, or nullptr if the connection is not in the list
 */
static cl_connection_list_elem_t *
ocs_test_list_elem(cl_raw_list_t *list, const cl_com_connection_t *connection) {
   for (auto *elem = cl_connection_list_get_first_elem(list); elem != nullptr;
        elem = cl_connection_list_get_next_elem(elem)) {
      if (elem->connection == connection) {
         return elem;
      }
   }
   return nullptr;
}

/**
 * @brief Different endpoints get different hash keys, and the connection list finds each connection (CS-3347)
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
   cl_raw_list_t *list = nullptr;
   const bool prepared = first != nullptr && second != nullptr && third != nullptr && fourth != nullptr &&
                         cl_connection_list_setup(&list, "test connection list", 1, true) == CL_RETVAL_OK;
   CHECK(51, "OPENCON: four connections and a connection list with a hash table are prepared", prepared);

   if (prepared) {
      printf("   keys: \"%s\" \"%s\" \"%s\" \"%s\"\n", first->remote->hash_id, second->remote->hash_id,
             third->remote->hash_id, fourth->remote->hash_id);
      CHECK(52, "OPENCON: execd1/2 and execd/12 on one host get different keys",
            strcmp(first->remote->hash_id, second->remote->hash_id) != 0);
      CHECK(53, "OPENCON: 3x/4 on address 12 and 23x/4 on address 1 get different keys",
            strcmp(third->remote->hash_id, fourth->remote->hash_id) != 0);

      const int ret_first = cl_connection_list_append_connection(list, first, 1);
      const int ret_second = cl_connection_list_append_connection(list, second, 1);
      const cl_connection_list_elem_t *found_first = cl_connection_list_get_elem_endpoint(list, first->remote);
      const cl_connection_list_elem_t *found_second = cl_connection_list_get_elem_endpoint(list, second->remote);
      printf("   adds returned %s and %s\n", cl_get_error_text(ret_first), cl_get_error_text(ret_second));

      CHECK(54, "OPENCON: both connections are added", ret_first == CL_RETVAL_OK && ret_second == CL_RETVAL_OK);
      CHECK(55, "OPENCON: the lookup of execd1/2 finds its own connection",
            found_first != nullptr && found_first->connection == first);
      CHECK(56, "OPENCON: the lookup of execd/12 finds its own connection",
            found_second != nullptr && found_second->connection == second);

      // remove by pointer: an element the list still holds after the remove is released by the list cleanup
      if (ret_first == CL_RETVAL_OK) {
         cl_connection_list_remove_connection(list, first, 1);
      }
      if (ret_second == CL_RETVAL_OK) {
         cl_connection_list_remove_connection(list, second, 1);
      }
   }

   if (list != nullptr) {
      cl_connection_list_cleanup(&list);
   }
   ocs_test_free_bare_connection(&first);
   ocs_test_free_bare_connection(&second);
   ocs_test_free_bare_connection(&third);
   ocs_test_free_bare_connection(&fourth);
}

/**
 * @brief A second connection to an endpoint in the hash table is not added, the first stays found (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_hash_store_duplicate() {
   printf("\n--- OPENCON: a second connection to an endpoint that is in the hash table already ---\n");

   const in_addr_t loopback = htonl(INADDR_LOOPBACK);
   cl_com_connection_t *first = ocs_test_create_bare_connection("server", 1, loopback);
   cl_com_connection_t *second = ocs_test_create_bare_connection("server", 1, loopback);
   cl_raw_list_t *list = nullptr;
   bool prepared = first != nullptr && second != nullptr &&
                   cl_connection_list_setup(&list, "test connection list", 1, true) == CL_RETVAL_OK;
   prepared = prepared && cl_connection_list_append_connection(list, first, 1) == CL_RETVAL_OK;
   CHECK(61, "OPENCON: a connection is in a connection list with a hash table", prepared);

   if (prepared) {
      const int ret = cl_connection_list_append_connection(list, second, 1);
      const unsigned long in_list = cl_raw_list_get_elem_count(list);
      const cl_connection_list_elem_t *hashed = ocs_test_hashed_elem(list, first->remote);
      printf("   the second add returned %s, %lu connections in the list\n", cl_get_error_text(ret), in_list);

      CHECK(62, "OPENCON: the second add returns CL_RETVAL_ENDPOINT_NOT_UNIQUE", ret == CL_RETVAL_ENDPOINT_NOT_UNIQUE);
      CHECK(63, "OPENCON: the second connection is not in the list", ocs_test_list_elem(list, second) == nullptr);
      CHECK(64, "OPENCON: the list holds one connection", in_list == 1);
      CHECK(65, "OPENCON: the hash table still finds the first connection",
            hashed != nullptr && hashed->connection == first);

      cl_connection_list_remove_connection(list, first, 1);
      if (ret == CL_RETVAL_OK) {
         cl_connection_list_remove_connection(list, second, 1);
      }
   }

   if (list != nullptr) {
      cl_connection_list_cleanup(&list);
   }
   ocs_test_free_bare_connection(&first);
   ocs_test_free_bare_connection(&second);
}

/**
 * @brief Removing a connection that is not in the hash table leaves the connection that is (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_remove_unhashed() {
   printf("\n--- OPENCON: remove a connection whose endpoint the hash table holds for another connection ---\n");

   const in_addr_t loopback = htonl(INADDR_LOOPBACK);
   cl_com_connection_t *hashed_con = ocs_test_create_bare_connection("server", 1, loopback);
   cl_com_connection_t *unhashed_con = ocs_test_create_bare_connection("server", 1, loopback);
   cl_raw_list_t *list = nullptr;
   bool prepared = hashed_con != nullptr && unhashed_con != nullptr &&
                   cl_connection_list_setup(&list, "test connection list", 1, true) == CL_RETVAL_OK;
   prepared = prepared && cl_connection_list_append_connection(list, hashed_con, 1) == CL_RETVAL_OK;
   if (prepared) {
      // an accepted connection is added before its endpoint is known; this one stays out of the hash table
      cl_com_endpoint_t *remote = unhashed_con->remote;
      unhashed_con->remote = nullptr;
      prepared = cl_connection_list_append_connection(list, unhashed_con, 1) == CL_RETVAL_OK;
      unhashed_con->remote = remote;
   }
   CHECK(71, "OPENCON: a hashed and an unhashed connection to one endpoint are in a connection list", prepared);

   if (prepared) {
      const cl_connection_list_elem_t *hashed_elem = ocs_test_list_elem(list, hashed_con);
      const int ret = cl_connection_list_remove_connection(list, unhashed_con, 1);
      const cl_connection_list_elem_t *hashed = ocs_test_hashed_elem(list, hashed_con->remote);
      const bool hashed_in_list = ocs_test_list_elem(list, hashed_con) == hashed_elem && hashed_elem != nullptr;
      const bool unhashed_in_list = ocs_test_list_elem(list, unhashed_con) != nullptr;
      printf("   the remove returned %s, hashed connection in list: %s, unhashed connection in list: %s\n",
             cl_get_error_text(ret), hashed_in_list ? "yes" : "no", unhashed_in_list ? "yes" : "no");

      CHECK(72, "OPENCON: the remove returns CL_RETVAL_OK", ret == CL_RETVAL_OK);
      CHECK(73, "OPENCON: the unhashed connection is no longer in the list", !unhashed_in_list);
      CHECK(74, "OPENCON: the hashed connection keeps its list element", hashed_in_list);
      CHECK(75, "OPENCON: the hash table still finds the hashed connection",
            hashed != nullptr && hashed == hashed_elem);

      if (hashed_in_list) {
         cl_connection_list_remove_connection(list, hashed_con, 1);
      }
      if (unhashed_in_list) {
         cl_connection_list_remove_connection(list, unhashed_con, 1);
      }
   }

   if (list != nullptr) {
      cl_connection_list_cleanup(&list);
   }
   ocs_test_free_bare_connection(&hashed_con);
   ocs_test_free_bare_connection(&unhashed_con);
}

/**
 * @brief Destroying a closed connection that is not in the hash table keeps the other connection's hash entry
 *        (CS-3347)
 * @return nothing; CHECK records the results
 */
static void
test_destroy_unhashed() {
   printf("\n--- OPENCON: destroy a closed connection whose endpoint the hash table holds for another one ---\n");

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
      prepared = alive->remote != nullptr &&
                 cl_connection_list_append_connection(handle->connection_list, alive, 1) == CL_RETVAL_OK;
   }
   if (prepared) {
      // an accepted connection that was refused before it got into the hash table, its shutdown done
      prepared = cl_connection_list_append_connection(handle->connection_list, closed, 1) == CL_RETVAL_OK;
      if (prepared) {
         closed->remote = cl_com_create_endpoint("localhost", "client", 1, &in_addr);
         closed->connection_state = CL_CLOSING;
         closed->connection_sub_state = CL_COM_SHUTDOWN_DONE;
         closed->handler = handle;
         closed = nullptr; // the list owns it now
      }
   }
   CHECK(82, "OPENCON: a working hashed and a closed unhashed connection to one endpoint are in the list", prepared);

   if (prepared) {
      cl_connection_list_destroy_connections_to_close(handle);

      const unsigned long in_list = cl_raw_list_get_elem_count(handle->connection_list);
      const cl_connection_list_elem_t *alive_elem = ocs_test_list_elem(handle->connection_list, alive);
      const cl_connection_list_elem_t *hashed = ocs_test_hashed_elem(handle->connection_list, alive->remote);
      printf("   %lu connections in the list, hash entry of the endpoint: %s\n", in_list,
             hashed == nullptr ? "none" : (hashed == alive_elem ? "the working connection" : "another element"));

      CHECK(83, "OPENCON: the closed connection was destroyed, the working one is left", in_list == 1 &&
            alive_elem != nullptr);
      CHECK(84, "OPENCON: the hash table still finds the working connection",
            hashed != nullptr && hashed == alive_elem);
      CHECK(85, "OPENCON: the lookup of the endpoint finds the working connection",
            cl_connection_list_get_elem_endpoint(handle->connection_list, alive->remote) == alive_elem);

      if (alive_elem != nullptr && cl_connection_list_remove_connection(handle->connection_list, alive, 1) ==
                                   CL_RETVAL_OK) {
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
        "open a connection from the client to the server; while it is opened, take the connection list "
        "from the client handle, so that adding the connection fails"},
       "the open returns CL_RETVAL_PARAMS and logs the error, the connection is neither logged nor counted as "
       "created, and its socket is closed",
       {}, {11, 12, 13, 14, 15, 16, 17, 18, 19, 20}, test_open_append_fails},
      {"OPENCON-03", "locking the connection list fails while an accepted connection is added (CS-3347)",
       "cl_connection_list_append_connection() frees its list element when locking the list fails, and "
       "cl_com_trigger() closes an accepted connection it cannot add to the connection list",
       {"start a server handle and connect a plain socket to it",
        "trigger the server; when it logs \"adding new client\", replace the mutex of its connection list by "
        "an error-checking mutex the test thread holds, so that locking the list fails"},
       "the error is logged, the connection list is empty and the socket of the accepted connection is closed; "
       "under valgrind or LeakSanitizer no list element is lost",
       {}, {21, 22, 23, 24, 25, 26, 27, 28, 29}, test_accept_lock_fails},
      {"OPENCON-04", "unlocking the connection list fails after a connection was added (CS-3347)",
       "cl_connection_list_append_connection() returns CL_RETVAL_OK and logs the error when unlocking the list "
       "fails after the connection is in the list and the hash table, so that no caller frees a connection "
       "the list references",
       {"create a connection list whose hash table key copy function replaces the list's mutex by an "
        "error-checking mutex nobody holds",
        "add a connection with a remote endpoint with do_lock=1"},
       "the add returns CL_RETVAL_OK, logs the unlock error, and the connection is in the list and the hash table",
       {}, {31, 32, 33, 34, 35, 36}, test_append_unlock_fails},
      {"OPENCON-05", "unlocking the connection list fails after a connection was removed (CS-3347)",
       "cl_connection_list_remove_connection() returns CL_RETVAL_OK and logs the error when unlocking the list "
       "fails after the connection was taken out of the list and the hash table, so that the caller knows the "
       "list no longer references it",
       {"create a connection list whose hash table key release function replaces the list's mutex by an "
        "error-checking mutex nobody holds, and add a connection with a remote endpoint",
        "remove the connection with do_lock=1"},
       "the remove returns CL_RETVAL_OK, logs the unlock error, and the connection is neither in the list nor in "
       "the hash table",
       {}, {41, 42, 43, 44, 45, 46}, test_remove_unlock_fails},
      {"OPENCON-06", "different endpoints get different hash keys (CS-3347)",
       "cl_create_endpoint_string() separates address, name and id, so that endpoints whose parts concatenate to "
       "the same text do not share a key of the connection list's hash table",
       {"create endpoints execd1/2 and execd/12 on one host, and 3x/4 on address 12 and 23x/4 on address 1",
        "add the first pair to a connection list with a hash table and look both up"},
       "the keys differ, both adds succeed and each lookup finds its own connection",
       {}, {51, 52, 53, 54, 55, 56}, test_hash_key_unique},
      {"OPENCON-07", "a second connection to an endpoint in the hash table is not added (CS-3347)",
       "cl_connection_list_append_connection() refuses a connection whose endpoint key the hash table holds for "
       "another connection instead of replacing that entry",
       {"add a connection to a connection list with a hash table", "add a second connection to the same endpoint"},
       "the second add returns CL_RETVAL_ENDPOINT_NOT_UNIQUE and changes nothing, the hash table finds the first",
       {}, {61, 62, 63, 64, 65}, test_hash_store_duplicate},
      {"OPENCON-08", "removing a connection that is not in the hash table (CS-3347)",
       "cl_connection_list_remove_connection() removes the given connection, also when the hash table holds its "
       "endpoint for another connection, and leaves that connection and its hash entry alone",
       {"add a connection with a hashed endpoint and a second one to the same endpoint that is not hashed",
        "remove the second connection"},
       "the remove returns CL_RETVAL_OK, the second connection is gone, the first is in list and hash table",
       {}, {71, 72, 73, 74, 75}, test_remove_unhashed},
      {"OPENCON-09", "destroying a closed connection that is not in the hash table (CS-3347)",
       "cl_connection_list_destroy_connections_to_close() deletes the hash entry of a destroyed connection only "
       "if the entry is that connection's",
       {"put a working hashed connection and a closed unhashed connection to the same endpoint into the "
        "connection list of a handle", "destroy the connections to close"},
       "the closed connection is gone, the hash table and the lookup still find the working connection",
       {}, {81, 82, 83, 84, 85, 86}, test_destroy_unhashed},
   });

   cl_com_cleanup_commlib();
   return ret;
}
