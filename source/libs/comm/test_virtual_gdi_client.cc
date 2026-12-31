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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Manual test: a GDI client against `test_virtual_qmaster`
 *
 * Sends fixed size packages in a loop, so the throughput of the message path
 * can be measured without a real qmaster.
 *
 * Usage: `test_virtual_gdi_client <debug_level> <vmaster_port> <vmaster_host> <reconnect> [no_output]`
 *
 * @note Not registered with ctest; run it by hand.
 */


#include <cstdio>
#include <cstring>
#include <sys/time.h>
#include <cstdlib>
#include <csignal>
#include <utility>

#include "comm/lists/ocs_Errors.h"
#include "comm/ocs_ApplicationTypes.h"
#include "comm/cl_commlib.h"

#include "uti/sge_stdlib.h"
#include "test_cl_number.h"

/** @brief Seconds a client that got a message keeps running while no further message arrives */
constexpr time_t SGE_TEST_VIRTUAL_CLIENT_SHUTDOWN_TIMEOUT = 15 * 60;
/** @brief Seconds a client waits for the first message from the virtual qmaster before it gives up */
constexpr time_t SGE_TEST_VIRTUAL_CLIENT_CONNECT_TIMEOUT = 5 * 60;
#define DATA_SIZE 5000   ///< Size of one test package, in bytes
/** @brief Defined to make the client count the packages it sent */
#define PACKAGE_COUNTER

/* counters */
static int rcv_messages = 0;
static int snd_messages = 0;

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
 * The client waits SGE_TEST_VIRTUAL_CLIENT_CONNECT_TIMEOUT seconds (5 min) for the first answer of
 * the virtual qmaster and exits when none arrives. The testsuite starts the clients shortly before
 * the virtual qmaster, so the wait covers that start-up gap; a client left over from a failed run no
 * longer lingers for 15 min. Once an answer arrived, each further answer restarts the
 * SGE_TEST_VIRTUAL_CLIENT_SHUTDOWN_TIMEOUT period (15 min), and a lost connection ends the client.
 * With `no_output` neither the per second message count nor the per attempt
 * "Waiting for connection" line is printed.
 *
 * @param argc argument count
 * @param argv arguments: debug level, virtual qmaster port, virtual qmaster host, reconnect
 *             (1: new connection for each request), optional `no_output`
 * @return 0 on success, 1 on a usage error or failure
 */
extern int main(int argc, char **argv) {
   struct sigaction sa;

   struct timeval now;
   time_t shutdown_time = 0;
   time_t last_time = 0;
   int no_output = 0;
   int reconnect = 0;
#ifndef PACKAGE_COUNTER
   char data[DATA_SIZE] = "gdi request";
#endif

   cl_xml_ack_type_t ack_type = CL_MIH_MAT_NAK;
   bool synchron = false;

   if (argc < 5) {
      printf("syntax: debug_level vmaster_port vmaster_host reconnect [no_output]\n");
      exit(1);
   }

   if (argc >= 6) {
      if (strcmp(argv[5], "no_output") == 0) {
         no_output = 1;
         printf("virtual gdi client: no_output option set\n");
      }
   }

   reconnect = ocs_test_cl_number<int>(argv[4], "argument 4");

   if (reconnect == 1) {
      /* do all stuff synchron */
      ack_type = CL_MIH_MAT_ACK;
      synchron = true;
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

   printf("virtual gdi client is connecting to the virtual qmaster for each request.\n");

   if (ocs_test_cl_number<int>(argv[1], "argument 1") > CL_LOG_OFF) {
      ocs_comm_enable_debug_messages();
   }
   cl_com_setup_commlib(CL_NO_THREAD);

   while (do_shutdown == 0) {
      ocs::ByteBuffer snd_data;
      gettimeofday(&now, nullptr);

      if (now.tv_sec > shutdown_time) {
         printf("shutting down test - timeout\n");
         do_shutdown = 1;
      }

      if (ocs_test_cl_number<int>(argv[1], "argument 1") > CL_LOG_OFF) {
         ocs_comm_enable_debug_messages();
      }
      cl_com_setup_commlib(CL_NO_THREAD);

      handle = cl_com_create_handle(nullptr, CL_CT_TCP, CL_CM_CT_MESSAGE, false,
                                    ocs_test_cl_number<int>(argv[2], "argument 2"), CL_TCP_DEFAULT,
                                    "virtual_gdi_client", 0, 1, 0);
      if (handle == nullptr) {
         printf("could not get handle\n");
         exit(1);
      }

      while (do_shutdown == 0) {
         int retval = 0;
         cl_com_message_t *message = nullptr;
         cl_com_endpoint_t *sender = nullptr;
         if (snd_data.empty()) {
#ifdef PACKAGE_COUNTER
            snd_data.resize(DATA_SIZE);
            snprintf(snd_data.data(), snd_data.size(), "%d\n", snd_messages);
#else
            snd_data = ocs::ByteBuffer::copy_of(data, DATA_SIZE);
#endif
         }
#ifdef PACKAGE_COUNTER
         else {
            snprintf(snd_data.data(), snd_data.size(), "%d\n", snd_messages);
         }
#endif

         gettimeofday(&now, nullptr);
         if (now.tv_sec > shutdown_time) {
            printf("shutting down test - timeout\n");
            do_shutdown = 1;
         }

         retval = cl_commlib_send_message(handle, argv[3], "virtual_master", 1,
                                          ack_type,
                                          std::move(snd_data),
                                          nullptr, 0, 0, synchron);
         if (retval == CL_RETVAL_OK) {
            snd_messages++;
            retval = cl_commlib_receive_message(handle, nullptr, nullptr, 0,  /* handle, comp_host, comp_name ,comp_id, */
                                                true, 0,                   /* syncron, response_mid */
                                                &message, &sender);
            if (retval == CL_RETVAL_OK) {
               gettimeofday(&now, nullptr);
               shutdown_time = now.tv_sec + SGE_TEST_VIRTUAL_CLIENT_SHUTDOWN_TIMEOUT;

               snd_data = std::move(message->payload);

#ifdef PACKAGE_COUNTER
               if (rcv_messages == 0) {
                  /*
                   * We don't know which message got through in this scenario because send_message
                   * might get a cannot connect error and the message is deleted. We have to take
                   * the id from the first received message and start counting with this id
                   */
                  rcv_messages = ocs_test_cl_number<int>(snd_data.data(), "message");
                  if (rcv_messages != 0) {
                     printf("virtual gdi client lost %d messages, seems to take a long time to connect to virtual qmaster ...\n",
                            rcv_messages);
                  }
               }
               if (ocs_test_cl_number<int>(snd_data.data(), "message") != rcv_messages) {
                  printf("!!!! %d. message was lost, got %s\n", rcv_messages, snd_data.data());
                  do_shutdown = 1;
               }
#endif

               if (now.tv_sec != last_time && !no_output) {
                  printf("virtual gdi client message count[received |%d| / sent |%d|]...\n", rcv_messages,
                         snd_messages);
                  last_time = now.tv_sec;
               }

               rcv_messages++;
               cl_com_free_message(&message);
               cl_com_free_endpoint(&sender);
            } else {
               /* shutdown when virtual qmaster is not running anymore */
               if (rcv_messages > 0) {
                  printf("cl_commlib_receive_message returned: %s\n", ocs::comm::error_text(retval));
                  do_shutdown = 1;
               }
            }
         } else {
            /* shutdown when virtual qmaster is not running anymore */
            if (rcv_messages > 0) {
               printf("cl_commlib_send_message returned: %s\n", ocs::comm::error_text(retval));
               do_shutdown = 1;
            } else {
               if (!no_output) {
                  printf("Waiting for connection to virtual_qmaster ...\n");
               }
               cl_commlib_trigger(handle, 1);
            }
         }
         if (reconnect == 1) {
            break;
         }
      } /* (do_shutdown == 0) */

      cl_commlib_shutdown_handle(handle, false);
   }
   cl_com_cleanup_commlib();

   printf("main done\n");
   return 0;
}

