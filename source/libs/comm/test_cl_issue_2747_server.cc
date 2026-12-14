
/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Manual test: server side of the CS-2747 reproducer
 *
 * @note Not registered with ctest; run it by hand.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <csignal>
#include <sys/time.h>
#include <utility>

#include "comm/cl_commlib.h"
#include "comm/lists/cl_log_list.h"
#include "comm/ocs_ConnectionList.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "test_cl_number.h"

/** @brief Note the signal so the service loop can leave
 * @param sig the signal that arrived
 */
void sighandler_server(int sig);

static int pipe_signal = 0;
static int hup_signal = 0;
static int do_shutdown = 0;

void sighandler_server(int sig) {
   if (sig == SIGPIPE) {
      pipe_signal = 1;
      return;
   }
   if (sig == SIGHUP) {
      hup_signal = 1;
      return;
   }
   do_shutdown = 1;
}

/** @brief Run the test
 * @param argc argument count
 * @param argv arguments
 * @return 0 on success, 1 on a usage error or failure
 */
extern int main(int argc, char **argv) {
   struct sigaction sa;
   static int runs = 100;
   int message_counter = 0;
   struct timeval now;
   time_t shutdown_time = 0;
   int timeout_error = 0;
   cl_thread_mode_t thread_mode = CL_RW_THREAD;

   int handle_port = 0;
   cl_com_handle_t *handle = nullptr;
   cl_com_message_t *message = nullptr;
   cl_com_endpoint_t *sender = nullptr;
   int i;

   if (getenv("CL_PORT")) {
      handle_port = ocs_test_cl_number<int>(getenv("CL_PORT"), "CL_PORT");
   }

   if (argc != 1) {
      printf("Usage: test_cl_issue_2747_server - no parameters supported!\n\n");
      printf("Use CL_PORT env to configure fixed server port.\n");
      printf("Use CL_THREADS env with value \"true\" or \"false\" to enable/disable commlib threads\n");
      printf("Use SGE_COMMLIB_DEBUG env to configure debug level.\n");
      printf("Use CL_RUNS to limit main loop runs.\n");
      exit(1);
   }

   /* setup signalhandling */
   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = sighandler_server;  /* one handler for all signals */
   sigemptyset(&sa.sa_mask);
   sigaction(SIGINT, &sa, nullptr);
   sigaction(SIGTERM, &sa, nullptr);
   sigaction(SIGHUP, &sa, nullptr);
   sigaction(SIGPIPE, &sa, nullptr);


   printf("commlib setup ...\n");
   if (pipe_signal) {
      printf("pipe\n");
   }
   if (hup_signal) {
      printf("hup\n");
   };

   if (getenv("CL_THREADS") != nullptr) {
      if (strcasecmp(getenv("CL_THREADS"), "false") == 0) {
         thread_mode = CL_NO_THREAD;
      }
   }

   if (thread_mode == CL_NO_THREAD) {
      printf("INFO: commlib threads are disabled\n");
   } else {
      printf("INFO: commlib threads are enabled\n");
   }

   cl_com_setup_commlib(thread_mode, CL_LOG_OFF, nullptr);


   handle = cl_com_create_handle(nullptr, CL_CT_TCP, CL_CM_CT_MESSAGE, true, handle_port, CL_TCP_DEFAULT, "server", 1, 1,
                                 0);
   if (handle == nullptr) {
      printf("could not get handle\n");
      cl_com_cleanup_commlib();
      exit(-1);
   }

   cl_com_get_service_port(handle, &i),
           printf("server running on host \"%s\", port %d, component name is \"%s\", id is %ld\n",
                  handle->local->comp_host.c_str(),
                  i,
                  handle->local->comp_name.c_str(),
                  handle->local->comp_id);

   if (getenv("CL_RUNS") != nullptr) {
      runs = ocs_test_cl_number<int>(getenv("CL_RUNS"), "CL_RUNS");
   }

   gettimeofday(&now, nullptr);
   shutdown_time = now.tv_sec + 90;
   while (do_shutdown != 1) {
      int ret_val;
      DPRINTF_LAYER(COMMD_LAYER, "main()");
      cl_commlib_trigger(handle, 1);

      gettimeofday(&now, nullptr);
      if (now.tv_sec >= shutdown_time) {
         do_shutdown = 1;
         timeout_error = 1;
      }

      if (message_counter > 10) {
         int test_client_connected = 0;
         {
            ocs::uti::ScopedMutex mutex_guard("connection_list_mutex", &handle->connection_list_mutex);
            const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
            for (const cl_com_connection_t *connection : handle->connection_list->connections(lock)) {
               if (connection->remote != nullptr) {
                  if (connection->remote->comp_name == "client") {
                     test_client_connected = 1;
                     break;
                  }
               }
            }
         }
         if (test_client_connected == 0) {
            do_shutdown = 1;
         }
      }

      if (runs <= 0) {
         do_shutdown = 1;
      }

      ret_val = cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
      DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_receive_message() returned %s", cl_get_error_text(ret_val));
      if (message != nullptr) {
         message_counter++;
         if (getenv("CL_RUNS")) {
            printf("runs: %d\n", runs);
            runs--;
         }

         printf("received message from \"%s/%s/%ld\"\n", sender->comp_host.c_str(), sender->comp_name.c_str(),
                sender->comp_id);
         ret_val = cl_commlib_send_message(handle,
                                           sender->comp_host.c_str(), sender->comp_name.c_str(), sender->comp_id,
                                           CL_MIH_MAT_NAK,
                                           std::move(message->payload),
                                           nullptr, message->message_id, 0,
                                           false);
         if (ret_val != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "sent message response for message id %d", (int) message->message_id);
            DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_send_message() returned: %s", cl_get_error_text(ret_val));
         } else {
            DPRINTF_LAYER(COMMD_LAYER, "sent message response for message id %d", (int) message->message_id);
         }
         cl_com_free_message(&message);
         cl_com_free_endpoint(&sender);
         message = nullptr;

         // The client sends 10 messages, waits for the first response, sends 90 more and closes
         // its connection. Pausing after the 10th message makes its close message arrive while the
         // server application has not read 90 messages yet - the case of issue 2747. Without the
         // pause, a fast server answers each message before the next one arrives.
         if (message_counter == 10) {
            printf("pausing 1 s, the client closes its connection meanwhile\n");
            fflush(stdout);
            sleep(1);
         }
      }
   }

   /* add a flush time for the qping client */
   gettimeofday(&now, nullptr);
   shutdown_time = now.tv_sec + 5;
   while (now.tv_sec < shutdown_time) {
      cl_commlib_trigger(handle, 1);
      gettimeofday(&now, nullptr);
   }

   printf("shutting down server ...\n");
   while (cl_commlib_shutdown_handle(handle, true) == CL_RETVAL_MESSAGE_IN_BUFFER) {
      message = nullptr;
      cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);

      if (message != nullptr) {
         printf("ignoring message from \"%s\"\n", sender->comp_host.c_str());
         cl_com_free_message(&message);
         cl_com_free_endpoint(&sender);
         message = nullptr;
      }
   }

   printf("commlib cleanup ...\n");
   cl_com_cleanup_commlib();
   fflush(stdout);

   printf("main done\n");
   printf("messages received in main loop: %d\n", message_counter);
   fflush(stdout);
   if (message_counter != 100) {
      printf("error: message counter is not 100\n");
      return 1;
   }
   if (timeout_error != 0) {
      printf("error: timeout error for shutdown\n");
      return 2;
   }
   return 0;
}
