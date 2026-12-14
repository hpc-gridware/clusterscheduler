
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
 *  Portions of this software are Copyright (c) 2024-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Manual test: a commlib service
 *
 * Brings up a service handle and answers every message it receives. Run it
 * together with `test_cl_commlib_client`.
 *
 * @note Not registered with ctest; run it by hand.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <csignal>
#include <sys/time.h>
#include <pwd.h>
#include <utility>

#include "comm/cl_commlib.h"
#include "uti/sge_profiling.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_rmon_macros.h"
#include "test_cl_number.h"

#define CL_DO_SLOW 0   ///< Insert sleeps between the steps, so the exchange can be followed by eye

/** @brief Note the signal so the service loop can leave
 * @param sig the signal that arrived
 */
void sighandler_server(int sig);

static int pipe_signal = 0;
static int hup_signal = 0;
static int do_shutdown = 0;
static int received_qping = 0;

void sighandler_server(
        int sig
) {
   if (sig == SIGPIPE) {
      pipe_signal = 1;
      return;
   }

   if (sig == SIGHUP) {
      hup_signal = 1;
      return;
   }

   /* shutdown all sockets */
   cl_com_ignore_timeouts(true);

   do_shutdown = 1;
}

/** @brief The #cl_tag_name_func_t this test registers
 * @param tag the numeric message tag
 * @return a name for it, for readable debug output
 */
const char *my_application_tag_name(unsigned long tag) {
   if (tag > 0) {
      return "TAG > 0";
   }
   return "DEFAULT_APPLICATION_TAG";
}

/** @brief The #cl_app_status_func_t this test registers
 *
 * What a SIM asking for status gets back.
 *
 * @param info_message receives the status text
 * @return the numeric status
 */
unsigned long my_application_status(std::string *info_message) {
   if (info_message != nullptr) {
      *info_message = "not specified (state 1)";
   }
#if 0
   received_qping++;
#endif
   if (received_qping > 10) {
      do_shutdown = 1;
   }
   return (unsigned long) 1;
}


/** @brief Run the test
 * @param argc argument count
 * @param argv arguments
 * @return 0 on success, 1 on a usage error or failure
 */
extern int main(int argc, char **argv) {
   struct sigaction sa;
   static int runs = 100;
   int handle_port = 0;
   cl_com_handle_t *handle = nullptr;
   cl_com_message_t *message = nullptr;
   cl_com_endpoint_t *sender = nullptr;
   int i;
   unsigned long max_connections;
   cl_log_t log_level;
   cl_framework_t framework = CL_CT_TCP;


   if (getenv("CL_PORT")) {
      handle_port = ocs_test_cl_number<int>(getenv("CL_PORT"), "CL_PORT");
   }

   if (argc < 2) {
      printf("param1=debug_level [param2=framework(TCP/SSL)]\n");
      exit(1);
   }

   if (argv[2]) {
      framework = CL_CT_UNDEFINED;
      if (strcmp(argv[2], "TCP") == 0) {
         framework = CL_CT_TCP;
         printf("using TCP framework\n");
      }
      if (framework == CL_CT_UNDEFINED) {
         printf("unexpected framework type\n");
         exit(1);
      }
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

   switch (ocs_test_cl_number<int>(argv[1], "argument 1")) {
      case 0:
         log_level = CL_LOG_OFF;
         break;
      case 1:
         log_level = CL_LOG_ERROR;
         break;
      case 2:
         log_level = CL_LOG_WARNING;
         break;
      case 3:
         log_level = CL_LOG_INFO;
         break;
      case 4:
         log_level = CL_LOG_DEBUG;
         break;
      default:
         log_level = CL_LOG_OFF;
         break;
   }
   if (log_level > CL_LOG_OFF) {
      ocs_comm_enable_debug_messages();
   }
   cl_com_setup_commlib(CL_RW_THREAD);


   cl_com_set_parameter_list_value("parameter1", "value1");
   cl_com_set_parameter_list_value("parameter2", "value2");
   cl_com_set_parameter_list_value("parameter3", "value3");
   cl_com_set_parameter_list_value("parameter4", "value4");

   cl_com_set_alias_file("./alias_file");

   cl_com_set_status_func(my_application_status);

   cl_com_set_tag_name_func(my_application_tag_name);


   handle = cl_com_create_handle(nullptr, framework, CL_CM_CT_MESSAGE, true, handle_port, CL_TCP_DEFAULT, "server", 1, 1,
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

   cl_com_add_allowed_host(handle, handle->local->comp_host.c_str());

   cl_com_get_max_connections(handle, &max_connections);
   printf("max open connections is set to %lu\n", max_connections);
   cl_com_set_max_connection_close_mode(handle, CL_ON_MAX_COUNT_CLOSE_AUTOCLOSE_CLIENTS);


   cl_com_append_known_endpoint_from_name(handle->local->comp_host.c_str(), "server", 1, 5000, CL_CM_AC_ENABLED, false);

   if (getenv("CL_RUNS")) {
      runs = ocs_test_cl_number<int>(getenv("CL_RUNS"), "CL_RUNS");
   }
   while (do_shutdown != 1) {
      int ret_val;

      if (getenv("CL_FORK_SLEEP_CHILD")) {
         int sleep_child = ocs_test_cl_number<int>(getenv("CL_FORK_SLEEP_CHILD"), "CL_FORK_SLEEP_CHILD");
         int sleep_parent = 1;
         pid_t child_pid = 0;
         if (getenv("CL_FORK_SLEEP_PARENT")) {
            sleep_parent = ocs_test_cl_number<int>(getenv("CL_FORK_SLEEP_PARENT"), "CL_FORK_SLEEP_PARENT");
         }
         if ((child_pid = fork()) == 0) {
            printf("fork() - child - mypid=(%d)!\n", (int) getpid());
            printf("fork() - child - sleep %d ...\n", (int) sleep_child);
            fflush(stdout);
            sleep(sleep_child);
            printf("fork() - child - sleep %d done\n", (int) sleep_child);
            fflush(stdout);
            exit(0);
         } else {
            printf("fork() - parent - mypid=(%d)!\n", (int) getpid());
            printf("fork() - parent - childpid=(%d)!\n", (int) child_pid);
            printf("fork() - parent - sleep %d ...\n", (int) sleep_parent);
            fflush(stdout);
            sleep(sleep_parent);
            printf("fork() - parent - sleep %d done\n", (int) sleep_parent);
            printf("fork() - parent - killing child pid %d ...\n", (int) child_pid);
            fflush(stdout);
            kill(child_pid, SIGKILL);
            printf("fork() - parent - killing child pid %d done\n", (int) child_pid);
            fflush(stdout);
         }
      }

      DPRINTF_LAYER(COMMD_LAYER, "main()");
      cl_commlib_trigger(handle, 1);

      if (getenv("CL_RUNS")) {
         printf("runs: %d\n", runs);
         runs--;
      }

      if (runs <= 0) {
         do_shutdown = 1;
      }
#if 0
      {
         std::vector<ocs::comm::EndpointEntry> matches;
         const struct {
            char *component_name;
            unsigned long component_id;
            bool only_connected;
            const char *title;
         } searches[] = {
            {nullptr, 1, true, "connected endpoints with id=1:"},
            {nullptr, 1, false, "connected and known endpoints with id=1:"},
            {(char *) "client", 0, false, "connected and known endpoints with comp_name=client:"},
         };
         for (const auto &search : searches) {
            cl_commlib_search_endpoint(handle, nullptr, search.component_name, search.component_id,
                                       search.only_connected, matches);
            printf("\n%s\n", search.title);
            printf("=====================================================\n");
            for (const ocs::comm::EndpointEntry &match : matches) {
               printf("%s/%s/%lu\n", match.comp_host.c_str(), match.comp_name.c_str(), match.comp_id);
            }
         }
      }
#endif

#if 0
      /* TODO: check behaviour for unknown host and for a host which is down */
      cl_commlib_send_message(handle, "down_host", "nocomp", 1, CL_MIH_MAT_ACK, ocs::ByteBuffer::copy_of("blub", 5),
                              nullptr, 1, 1, true); /* check wait for ack / ack_types  TODO*/
#endif

      ret_val = cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
      DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_receive_message() returned %s", cl_get_error_text(ret_val));

      if (message != nullptr) {
         DPRINTF_LAYER(COMMD_LAYER, "received message from %s", sender->comp_host.c_str());

/*        printf("received message from \"%s/%s/%ld\"\n", sender->comp_host.c_str(), sender->comp_name.c_str(),
                 sender->comp_id); */



         if (strstr(message->payload.data(), "exit") != nullptr) {
            printf("received \"exit\" message from host %s, component %s, id %ld\n",
                   sender->comp_host.c_str(), sender->comp_name.c_str(), sender->comp_id);
            cl_commlib_close_connection(handle, sender->comp_host.c_str(), sender->comp_name.c_str(), sender->comp_id,
                                        false);

         } else {
            ret_val = cl_commlib_send_message(handle,
                                              sender->comp_host.c_str(),
                                              sender->comp_name.c_str(),
                                              sender->comp_id, CL_MIH_MAT_NAK,
                                              std::move(message->payload),
                                              nullptr, message->message_id, 0,
                                              false);
            if (ret_val != CL_RETVAL_OK) {
               DPRINTF_LAYER(COMMD_LAYER, "sent message response for message id %d", (int) message->message_id);
               DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_send_message() returned: %s", cl_get_error_text(ret_val));
            } else {
               DPRINTF_LAYER(COMMD_LAYER, "sent message response for message id %d", (int) message->message_id);
            }
            cl_com_application_debug(handle, "message sent (1)");
            cl_com_application_debug(handle, "message sent (2)");
         }

         cl_com_free_message(&message);
         cl_com_free_endpoint(&sender);
         message = nullptr;
      }
#if CL_DO_SLOW
      sleep(1);
#endif
   }

   printf("shutting down server ...\n");
   handle = cl_com_get_handle("server", 1);
   if (handle == nullptr) {
      printf("could not find handle\n");
      exit(1);
   } else {
      printf("found handle\n");
   }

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
   fflush(stdout);
   return 0;
}
