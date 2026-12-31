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
 * @brief Manual test: an event client against `test_virtual_qmaster`
 *
 * Usage: `test_virtual_event_client <debug_level> <vmaster_port> <vmaster_host> [no_output]`
 *
 * @note Not registered with ctest; run it by hand.
 */


#include <cstdio>
#include <cstring>
#include <sys/time.h>
#include <cstdlib>
#include <csignal>
#include <unistd.h>

#include "comm/lists/ocs_Errors.h"
#include "comm/ocs_ApplicationTypes.h"
#include "comm/cl_commlib.h"

#include "basis_types.h"
#include "test_cl_number.h"

/** @brief Seconds a client that got a message keeps running while no further message arrives */
constexpr time_t SGE_TEST_VIRTUAL_CLIENT_SHUTDOWN_TIMEOUT = 15 * 60;
/** @brief Seconds a client waits for the first message from the virtual qmaster before it gives up */
constexpr time_t SGE_TEST_VIRTUAL_CLIENT_CONNECT_TIMEOUT = 5 * 60;

/* counters */
static int snd_messages = 0;
static int events_received = 0;

/** @brief Note the signal so the client loop can leave
 * @param sig the signal that arrived
 */
void sighandler_client(int sig);

static int do_shutdown = 0;

static cl_com_handle_t *handle = nullptr;

void sighandler_client(
        int sig
) {
/*   thread_signal_receiver = pthread_self(); */
   if (sig == SIGPIPE) {
      return;
   }

   if (sig == SIGHUP) {
      return;
   }
   printf("do_shutdown\n");
   /* shutdown all sockets */
   do_shutdown = 1;
}

/** @brief Run the test
 *
 * The client waits SGE_TEST_VIRTUAL_CLIENT_CONNECT_TIMEOUT seconds (5 min) for the first message of
 * the virtual qmaster and exits when none arrives. The testsuite starts the client shortly before
 * the virtual qmaster, so the wait covers that start-up gap; a client left over from a failed run no
 * longer lingers for 15 min. Once a message arrived, each further message restarts the
 * SGE_TEST_VIRTUAL_CLIENT_SHUTDOWN_TIMEOUT period (15 min), and a lost connection ends the client.
 * With `no_output` the per second status line is not printed.
 *
 * @param argc argument count
 * @param argv arguments: debug level, virtual qmaster port, virtual qmaster host, optional `no_output`
 * @return 0 on success, 1 on a usage error or failure
 */
extern int main(int argc, char **argv) {
   struct sigaction sa;
   struct timeval now;
   time_t last_time = 0;
   time_t shutdown_time = 0;
   int i, first_message_sent = 0;
   int no_output = 0;

   if (argc < 4) {
      printf("syntax: debug_level vmaster_port vmaster_host [no_output]\n");
      exit(1);
   }

   if (argc >= 5) {
      if (strcmp(argv[4], "no_output") == 0) {
         printf("virtual event client: no_output option set\n");
         no_output = 1;
      }
   }


   /* setup signalhandling */
   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = sighandler_client;  /* one handler for all signals */
   sigemptyset(&sa.sa_mask);
   sigaction(SIGINT, &sa, nullptr);
   sigaction(SIGTERM, &sa, nullptr);
   sigaction(SIGHUP, &sa, nullptr);
   sigaction(SIGPIPE, &sa, nullptr);

   gettimeofday(&now, nullptr);
   shutdown_time = now.tv_sec + SGE_TEST_VIRTUAL_CLIENT_CONNECT_TIMEOUT;


   printf("startup commlib ...\n");
   if (ocs_test_cl_number<int>(argv[1], "argument 1") > CL_LOG_OFF) {
      ocs_comm_enable_debug_messages();
   }
   cl_com_setup_commlib(CL_NO_THREAD);

   printf("setting up handle for connect port %d\n", ocs_test_cl_number<int>(argv[2], "argument 2"));
   handle = cl_com_create_handle(nullptr, CL_CT_TCP, CL_CM_CT_MESSAGE, false,
                                 ocs_test_cl_number<int>(argv[2], "argument 2"), CL_TCP_DEFAULT,
                                 "virtual_event_client", 0, 1, 0);
   if (handle == nullptr) {
      printf("could not get handle\n");
      exit(1);
   }

   printf("local hostname is \"%s\"\n", handle->local->comp_host.c_str());
   printf("local component is \"%s\"\n", handle->local->comp_name.c_str());
   printf("local component id is \"%ld\"\n", handle->local->comp_id);

   cl_com_get_connect_port(handle, &i);
   printf("connecting to port \"%d\" on host \"%s\"\n", i, argv[3]);

   printf("virtual event client is running ...\n");
   while (do_shutdown == 0) {
      int retval = 0;
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;

      gettimeofday(&now, nullptr);
      if (now.tv_sec != last_time && !no_output) {
         printf("virtual event client[" pid_t_fmt "] message count[sent |%d|] events[received |%d|]...\n",
                getpid(), snd_messages, events_received);
         last_time = now.tv_sec;
      }

      if (now.tv_sec > shutdown_time) {
         printf("shutting down test - timeout\n");
         do_shutdown = 1;
      }

      retval = cl_commlib_receive_message(handle, nullptr, nullptr, 0,      /* handle, comp_host, comp_name , comp_id, */
                                          true, 0,                 /* syncron, response_mid */
                                          &message, &sender);
      if (retval != CL_RETVAL_OK) {
         if (retval == CL_RETVAL_CONNECTION_NOT_FOUND) {


            /* shutdown when virtual qmaster is not running anymore */
            if (events_received > 0) {
               do_shutdown = 1;
               printf("lost connection to  %s/%s/%d\n", argv[3], "virtual_master", 1);
            }
            retval = cl_commlib_open_connection(handle, argv[3], "virtual_master", 1);
            if (retval == CL_RETVAL_OK) {
               first_message_sent = 0;
            }
         }
      } else {
         gettimeofday(&now, nullptr);
         shutdown_time = now.tv_sec + SGE_TEST_VIRTUAL_CLIENT_SHUTDOWN_TIMEOUT;
         events_received++;
         cl_com_free_message(&message);
         cl_com_free_endpoint(&sender);
      }

      if (first_message_sent == 0) {
         const char data[6] = "event";
         first_message_sent = 1;
         retval = cl_commlib_send_message(handle, argv[3], "virtual_master", 1,
                                          CL_MIH_MAT_ACK,
                                          ocs::ByteBuffer::copy_of(data, sizeof(data)),
                                          nullptr, 0, 0, true);
         if (retval == CL_RETVAL_OK) {
            snd_messages++;
         }
      }
   }

   printf("shutdown commlib ...\n");
   cl_com_cleanup_commlib();

   printf("main done\n");
   return 0;
}

