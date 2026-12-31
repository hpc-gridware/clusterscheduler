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
 * @brief Manual test: reproducers that need two processes
 *
 * Usage: `test_issues <debug_level> <TCP|SSL> <server|client> ...`
 *
 * @note Not registered with ctest; run it by hand.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <csignal>
#include <sys/time.h>
#include <sys/resource.h>
#include <new>
#include <utility>

#include "comm/cl_commlib.h"
#include "comm/ocs_ConnectionList.h"

#include "uti/sge_profiling.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_rmon_macros.h"
#include "test_cl_number.h"

#define CL_DO_SLOW 0   ///< Insert sleeps between the steps, so the exchange can be followed by eye

/** @brief Note the signal so the reproducer can leave
 * @param sig the signal that arrived
 */
void sighandler_issue_tests(int sig);

static int do_shutdown = 0;

void sighandler_issue_tests(int sig) {
   if (sig == SIGPIPE) {
      return;
   }

   if (sig == SIGHUP) {
      return;
   }

   do_shutdown = 1;
}

/** @def TEST_ISSUES_READ_WRITE_TIMEOUT
 * @brief Read and write timeout the reproducers set, in seconds
 *
 * @note Defined inside `main()`, so the block sits at file scope - doxygen
 *       lists it as a file macro and takes no comment beside it.
 */

/** @brief Run the test
 * @param argc argument count
 * @param argv arguments
 * @return 0 on success, 1 on a usage error or failure
 */
extern int main(int argc, char **argv) {
   struct sigaction sa;

   cl_com_handle_t *handle = nullptr;
   cl_com_handle_t *handle1 = nullptr;
   cl_com_handle_t *handle2 = nullptr;

   cl_com_message_t *message = nullptr;
   cl_com_endpoint_t *sender = nullptr;
   int i;
   cl_log_t log_level;
   cl_framework_t framework = CL_CT_TCP;
   bool server_mode = false;
   int com_port = 0;
   char *com_host = nullptr;
   int main_return = 0;
   struct rlimit test_issues_limits;

   if (argc < 4) {
      printf("param1=debug_level param2=framework(TCP/SSL) param3=server/client param4=port param5=hostname\n");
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

   if (argv[3]) {
      if (strcmp(argv[3], "server") == 0) {
         server_mode = true;
      }
   }

   if (argv[4]) {
      com_port = ocs_test_cl_number<int>(argv[4], "argument 4");
   }

   if (argv[5]) {
      com_host = argv[5];
   }

   /* setup signalhandling */
   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = sighandler_issue_tests;  /* one handler for all signals */
   sigemptyset(&sa.sa_mask);
   sigaction(SIGINT, &sa, nullptr);
   sigaction(SIGTERM, &sa, nullptr);
   sigaction(SIGHUP, &sa, nullptr);
   sigaction(SIGPIPE, &sa, nullptr);

#if defined(RLIMIT_VMEM)
   getrlimit(RLIMIT_VMEM, &test_issues_limits);
   test_issues_limits.rlim_max = RLIM_INFINITY;
   test_issues_limits.rlim_cur = RLIM_INFINITY;
   setrlimit(RLIMIT_VMEM, &test_issues_limits);

#else  /* if defined(RLIMIT_VMEM) */
#if defined(RLIMIT_AS)
   getrlimit(RLIMIT_AS, &test_issues_limits);
   test_issues_limits.rlim_max = RLIM_INFINITY;
   test_issues_limits.rlim_cur = RLIM_INFINITY;
   setrlimit(RLIMIT_AS, &test_issues_limits);
#endif /* if defined(RLIMIT_AS) */
#endif /* if defined(RLIMIT_VMEM) */

#if defined(RLIMIT_VMEM)
   getrlimit(RLIMIT_VMEM, &test_issues_limits);
   printf("vmem limit is set to %ld\n", (unsigned long) test_issues_limits.rlim_cur);
#else  /* if defined(RLIMIT_VMEM) */
#if defined(RLIMIT_AS)
   getrlimit(RLIMIT_AS, &test_issues_limits);
   printf("vmem limit is set to %ld\n", (unsigned long) test_issues_limits.rlim_cur);
#endif /* if defined(RLIMIT_AS) */
#endif /* if defined(RLIMIT_VMEM) */


   getrlimit(RLIMIT_STACK, &test_issues_limits);
   test_issues_limits.rlim_cur = test_issues_limits.rlim_max;
   setrlimit(RLIMIT_STACK, &test_issues_limits);

   getrlimit(RLIMIT_STACK, &test_issues_limits);
   printf("stacksize limit is set to %ld\n", (unsigned long) test_issues_limits.rlim_cur);

   getrlimit(RLIMIT_DATA, &test_issues_limits);
   test_issues_limits.rlim_max = RLIM_INFINITY;
   test_issues_limits.rlim_cur = RLIM_INFINITY;
   setrlimit(RLIMIT_DATA, &test_issues_limits);

   getrlimit(RLIMIT_DATA, &test_issues_limits);
   printf("data size limit is set to %ld\n", (unsigned long) test_issues_limits.rlim_cur);


#if defined(RLIMIT_RSS)
   getrlimit(RLIMIT_RSS, &test_issues_limits);
   test_issues_limits.rlim_cur = test_issues_limits.rlim_max;
   setrlimit(RLIMIT_RSS, &test_issues_limits);

   getrlimit(RLIMIT_RSS, &test_issues_limits);
   printf("residet set size limit is set to %ld\n", (unsigned long) test_issues_limits.rlim_cur);
#endif

   getrlimit(RLIMIT_FSIZE, &test_issues_limits);
   test_issues_limits.rlim_cur = test_issues_limits.rlim_max;
   setrlimit(RLIMIT_FSIZE, &test_issues_limits);

   getrlimit(RLIMIT_FSIZE, &test_issues_limits);
   printf("file size size limit is set to %ld\n", (unsigned long) test_issues_limits.rlim_cur);


   printf("commlib setup ...\n");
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

   if (server_mode) {
      handle = cl_com_create_handle(nullptr, framework, CL_CM_CT_MESSAGE, true, com_port, CL_TCP_DEFAULT, "server", 1, 1,
                                    0);
      cl_com_set_max_connection_close_mode(handle, CL_ON_MAX_COUNT_DISABLE_ACCEPT);
   } else {
      handle = cl_com_create_handle(nullptr, framework, CL_CM_CT_MESSAGE, false, com_port, CL_TCP_DEFAULT, "client", 0, 1,
                                    0);
   }

#define TEST_ISSUES_READ_WRITE_TIMEOUT 3
   if (handle == nullptr) {
      printf("could not get handle\n");
      exit(101);
   } else {
      /* This is a "hack" to set the read/write timeout to only 4 seconds */
      handle->read_timeout = TEST_ISSUES_READ_WRITE_TIMEOUT;
      handle->write_timeout = TEST_ISSUES_READ_WRITE_TIMEOUT;
   }

   cl_com_get_service_port(handle, &i),
           printf("running on host \"%s\", port %d, component name is \"%s\", id is %ld\n",
                  handle->local->comp_host.c_str(),
                  i,
                  handle->local->comp_name.c_str(),
                  handle->local->comp_id);

   if (server_mode) {
      int actual_issue = 0;
      int max_con_test_count = 2;
      unsigned long max_connection_count;

      while (do_shutdown != 1) {
         int ret_val;

         if (actual_issue == 1400) {
            const ocs::comm::ConnectionList::Lock lock = handle->connection_list->lock();
            printf("actual connection count     = %zu\n", handle->connection_list->size(lock));
            printf("actual max connection count = %lu\n", handle->max_open_connections);
            if (handle->connection_list->size(lock) > handle->max_open_connections) {
               printf("issue 1400 error found\n");
               main_return = 1;
            }
         }

         cl_commlib_trigger(handle, 1);

         ret_val = cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
         if (message != nullptr) {
            int do_reply = 1;
            DPRINTF_LAYER(COMMD_LAYER, "received message from %s", sender->comp_host.c_str());
            if (strstr(message->payload.data(), "#1400i") && actual_issue != 1400) {
               printf("switching to test #1400\n");
               do_reply = 0;
               actual_issue = 1400;
               cl_com_get_max_connections(handle, &max_connection_count);
               printf("setting max_connection_count from %lu to %lu\n", (unsigned long) max_connection_count,
                      (unsigned long) max_con_test_count);
               cl_com_set_max_connections(handle, max_con_test_count);
            }

            if (strstr(message->payload.data(), "#1400r")) {
               printf("resetting to defaults\n");
               do_reply = 0;
               actual_issue = 0;
               printf("setting max_connection_count from %lu to %lu\n", (unsigned long) max_con_test_count,
                      (unsigned long) max_connection_count);
               cl_com_set_max_connections(handle, max_connection_count);
            }


            if (do_reply == 1) {
               ret_val = cl_commlib_send_message(handle,
                                                 sender->comp_host.c_str(),
                                                 sender->comp_name.c_str(),
                                                 sender->comp_id, CL_MIH_MAT_NAK,
                                                 std::move(message->payload),
                                                 nullptr, 0, 0,
                                                 false);
               if (ret_val != CL_RETVAL_OK) {
                  DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_send_message() returned: %s", ocs::comm::error_text(ret_val));
               }
            }
            cl_com_free_message(&message);
            cl_com_free_endpoint(&sender);
         }
      }
   } else {
      int ret_val;
      unsigned long data_size = 1024 * 1024;
      struct timeval now;
      struct timeval start;
      int runtime = 0;
      char iz1400_data[7] = "#1400i";
      char test_data[5] = "test";
      int timeout_reached_count = 0;

      printf("\ntesting issue #1389 ...\n");


      while (timeout_reached_count < 5 && do_shutdown == 0 && main_return == 0) {
         if (data_size > 1024 * 1024 * 1024) {
            printf("skip malloc() more than 1GB\n");
            printf("issue #1389 failed\n");
            main_return = 1;
            break;
         }
         ocs::ByteBuffer data;
         try {
            data.resize(data_size * sizeof(char));
         } catch (const std::bad_alloc &) {
            printf("malloc() error: can't malloc(%ld)\n", data_size * sizeof(char));
            printf("issue #1389 failed\n");
            main_return = 1;
            break;
         }
         memset(data.data(), 0, data.size());
         printf("malloced %.2f MB\n", (double) (data_size * sizeof(char)) / (1024 * 1024));

         snprintf(data.data(), data.size(), "hallo du");

         cl_commlib_send_message(handle, com_host, "server", 1,
                                 CL_MIH_MAT_NAK,
                                 std::move(data),
                                 nullptr, 0, 0, false);

         printf("starting measurement...\n");
         gettimeofday(&start, nullptr);
         while (do_shutdown == 0) {
            cl_commlib_trigger(handle, 1);
            ret_val = cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
            if (ret_val != CL_RETVAL_OK && ret_val != CL_RETVAL_NO_MESSAGE) {
               printf("cl_commlib_receive_message returned: %s\n", ocs::comm::error_text(ret_val));
               printf("issue #1389 failed\n");
               main_return = 1;
               break;
            }
            if (message != nullptr) {
               printf("received response message from %s with size %lu\n", sender->comp_host.c_str(),
                      message->message_length);
               cl_com_free_message(&message);
               cl_com_free_endpoint(&sender);
               break;
            }
         }
         gettimeofday(&now, nullptr);
         runtime = now.tv_sec - start.tv_sec;
         printf("send/receive took %d seconds\n", runtime);
         /* adding 2 seconds to be on the save side */
         if (runtime < TEST_ISSUES_READ_WRITE_TIMEOUT + 2) {
            if (data_size < 64 * 1024 * 1024) {
               data_size = data_size * 2;
            } else {
               data_size = data_size + 128 * 1024 * 1024;
            }
         } else {
            timeout_reached_count++;
            printf("test timeout reached %d times!\n", timeout_reached_count);
         }
      }

      printf("\ntesting issue #1400 ...\n");
      {
         printf("setting up server for test 1400 ...\n");
         cl_commlib_send_message(handle, com_host, "server", 1,
                                 CL_MIH_MAT_ACK,
                                 ocs::ByteBuffer::copy_of(iz1400_data, sizeof(iz1400_data)),
                                 nullptr, 0, 0, true);
      }


      /* to be sure that server waits */
      printf("waiting 10 seconds for server to set max. connected client count ...\n");
      sleep(10);

      printf("creating new connections ...\n");

      handle1 = cl_com_create_handle(nullptr, framework, CL_CM_CT_MESSAGE, false, com_port, CL_TCP_DEFAULT, "client1", 0,
                                     1, 0);
      handle2 = cl_com_create_handle(nullptr, framework, CL_CM_CT_MESSAGE, false, com_port, CL_TCP_DEFAULT, "client2", 0,
                                     1, 0);

      printf("sending via connection 1 ...\n");
      cl_commlib_send_message(handle, com_host, "server", 1,
                              CL_MIH_MAT_ACK,
                              ocs::ByteBuffer::copy_of(test_data, sizeof(test_data)),
                              nullptr, 0, 0, true);

      printf("sending via connection 2 ...\n");
      cl_commlib_send_message(handle1, com_host, "server", 1,
                              CL_MIH_MAT_ACK,
                              ocs::ByteBuffer::copy_of(test_data, sizeof(test_data)),
                              nullptr, 0, 0, true);

      printf("sending via connection 3 ...\n");
      ret_val = cl_commlib_send_message(handle2, com_host, "server", 1,
                                        CL_MIH_MAT_ACK,
                                        ocs::ByteBuffer::copy_of(test_data, sizeof(test_data)),
                                        nullptr, 0, 0, true);

      if (ret_val == CL_RETVAL_OK) {
         printf("issue #1400 failed\n");
         main_return = 2;
      } else {
         printf("3. connection send returned: \"%s\" and failed - ok\n", ocs::comm::error_text(ret_val));
      }

      printf("resetting server ...\n");

      iz1400_data[5] = 'r';
      cl_commlib_send_message(handle, com_host, "server", 1,
                              CL_MIH_MAT_ACK,
                              ocs::ByteBuffer::copy_of(iz1400_data, sizeof(iz1400_data)),
                              nullptr, 0, 0, true);
   }

   printf("shutting down ...\n");
   cl_commlib_shutdown_handle(handle, false);

   printf("commlib cleanup ...\n");
   cl_com_cleanup_commlib();

   printf("main done\n");
   return main_return;
}


