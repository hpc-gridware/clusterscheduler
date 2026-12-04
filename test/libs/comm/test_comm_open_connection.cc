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
 * Module test of cl_commlib_open_connection() (CS-3342):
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
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/cl_connection_list.h"
#include "comm/lists/cl_log_list.h"

#include "ocs_module_test.h"

/** @brief The handle the closing connection is added to, set while the scenario runs */
static cl_com_handle_t *inject_handle = nullptr;

/** @brief The connection in state CL_CLOSING the flush function adds, nullptr when there is none */
static cl_com_connection_t *inject_connection = nullptr;

/** @brief Whether the flush function added the closing connection */
static bool injected = false;

/** @brief Log message of cl_commlib_open_connection() between the two searches of the connection list */
static const char *const INJECT_AFTER_MESSAGE = "open new connection";

/** @brief Flush function of the commlib log: prints errors, drops the messages and adds the closing connection
 *
 * Called with the log list mutex held, so nothing in here may log, not even a message below the log
 * level: adding a connection to the connection list does not log.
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
   });

   cl_com_cleanup_commlib();
   return ret;
}
