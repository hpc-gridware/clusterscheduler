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
 * @brief Manual test: message throughput per thread mode
 *
 * Usage: `test_thread_throughput <none|rw|pool>`
 *
 * @warning **Broken.** `main()` prints *"This module test does not work!"*
 *          and exits before parsing its arguments.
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
#include "comm/lists/ocs_Thread.h"
#include "comm/lists/ocs_ThreadList.h"
#include "comm/cl_commlib.h"
#include "test_cl_number.h"
#include "uti/sge_rmon_macros.h"

/* some global things */
int test_server_port = 0;   ///< Port the throughput server listens on
/// Host the throughput server runs on; never destroyed, because main() leaves through exit() while threads use it
std::string &test_server_host = *new std::string;

/** @brief Note the signal so the client loop can leave
 * @param sig the signal that arrived
 */
void sighandler_client(int sig);

static volatile sig_atomic_t do_shutdown = 0;
static int run_seconds = 0;   ///< run time given on the command line, 0 runs until a signal

ocs::comm::ThreadList *thread_list = nullptr;   ///< The threads this test started

/** @brief Receiver thread of the throughput test
 * @param t_conf the thread's settings
 * @return nullptr
 */
void *my_receive_thread(void *t_conf);

/** @brief Sender thread of the throughput test
 * @param t_conf the thread's settings
 * @return nullptr
 */
void *my_sender_thread(void *t_conf);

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

/* TODO: This should also work */
/*   cl_com_ignore_timeouts(true); */

   do_shutdown = 1;
}

/** @brief Thread cleanup handler
 * @param thread_config the thread
 * @return nothing
 */
void my_cleanup_func(ocs::comm::Thread *thread_config) {
   cl_com_handle_t *handle = nullptr;
   printf("my thread cleanup called: thread state is: %s\n", thread_config->state_letter());
   handle = (cl_com_handle_t *) thread_config->user_data();
   if (handle != nullptr) {
      printf("shutting down handle %s/%s/%ld ...\n", handle->local->comp_host.c_str(), handle->local->comp_name.c_str(),
             handle->local->comp_id);
      cl_commlib_shutdown_handle(handle, false);
   }
}

/** @def TEST_RECEIVER_COUNT
 * @brief How many receiver threads the throughput test starts
 *
 * @note Defined inside `main()`, so the block sits at file scope - doxygen
 *       lists it as a file macro and takes no comment beside it.
 */

/** @brief Run the test
 *
 * Without a run time the test runs until a signal and prints rates every 5 seconds. With a run time
 * (`test_thread_throughput <thread mode> <seconds>`) the senders send without a pause, and after the run time the
 * test prints the total number of messages the server routed and the rate, then exits with 0; that form is the
 * benchmark of the commlib send path.
 *
 * @param argc argument count
 * @param argv arguments
 * @return 0 after a timed run, 1 on a usage error or after a run ended by a signal
 */
extern int main(int argc, char **argv) {
   ocs::comm::Thread *thread_p = nullptr;
   ocs::comm::Thread *dummy_thread_p = nullptr;
   ocs::comm::Thread *sender_thread = nullptr;

   struct sigaction sa;
   cl_com_handle_t *handle = nullptr;
#define TEST_RECEIVER_COUNT 32
   cl_com_endpoint_t *receiver_list[TEST_RECEIVER_COUNT];
   int i;
   int endpoint_index = 0;
   int port = 0;
   struct timeval now;
   struct timeval last_now;
   int next_calc = 0;
   unsigned long message_counter = 0;
   cl_thread_mode_t tmode = CL_NO_THREAD;
   int arg_found = 0;
   unsigned long total_routed = 0;
   struct timeval start_time;

   if (argc != 2 && argc != 3) {
      printf("usage: test_thread_throughput <thread mode> [<seconds>]\n");
      printf("<thread mode> = none|rw|pool\n");
      exit(1);
   }

   if (strcmp(argv[1], "none") == 0) {
      tmode = CL_NO_THREAD;
      arg_found = 1;
   }
   if (strcmp(argv[1], "rw") == 0) {
      tmode = CL_RW_THREAD;
      arg_found = 1;
   }
   if (argc == 3) {
      run_seconds = ocs_test_cl_number<int>(argv[2], "argument 2");
      if (run_seconds <= 0) {
         arg_found = 0;
      }
   }
   if (arg_found == 0) {
      printf("usage: test_thread_throughput <thread mode> [<seconds>]\n");
      printf("<thread mode> = none|rw|pool\n");
      exit(1);
   }


   /* setup signalhandling */
   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = sighandler_client;  /* one handler for all signals */
   sigemptyset(&sa.sa_mask);
   sigaction(SIGINT, &sa, nullptr);
   sigaction(SIGTERM, &sa, nullptr);
   sigaction(SIGHUP, &sa, nullptr);
   sigaction(SIGPIPE, &sa, nullptr);
   sigaction(SIGALRM, &sa, nullptr);


   cl_com_setup_commlib(tmode);

   if (getenv("CL_PORT") != nullptr) {
      port = ocs_test_cl_number<int>(getenv("CL_PORT"), "CL_PORT");
   }

   handle = cl_com_create_handle(nullptr, CL_CT_TCP, CL_CM_CT_MESSAGE, true, port, CL_TCP_DEFAULT, "server", 1, 1, 0);
   if (handle == nullptr) {
      printf("could not get handle\n");
      exit(1);
   }

   /* setup global data before starting any other thread */
   cl_com_get_service_port(handle, &test_server_port);
   printf("application running on port %d\n", test_server_port);

   ocs::comm::HostResolve::gethostname(&test_server_host, nullptr, nullptr, nullptr);
   printf("application running on host %s\n", test_server_host.c_str());

   /* setup thread list */
   thread_list = new ocs::comm::ThreadList();

   for (i = 1; i <= TEST_RECEIVER_COUNT; i++) {
      printf("starting receiver thread %i\n", i);
      thread_list->create_thread(&dummy_thread_p, "receiver", i,
                                 my_receive_thread, my_cleanup_func, nullptr, ocs::comm::ThreadType::USER1);
   }
   thread_list->create_thread(&sender_thread, "sender1", 1, my_sender_thread,
                              my_cleanup_func, nullptr, ocs::comm::ThreadType::USER1);
   thread_list->create_thread(&sender_thread, "sender2", 2, my_sender_thread,
                              my_cleanup_func, nullptr, ocs::comm::ThreadType::USER1);



   gettimeofday(&start_time, nullptr);
   if (run_seconds > 0) {
      alarm(run_seconds);
   }

   /* main thread = application thread */
   while (do_shutdown == 0) {
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;

      gettimeofday(&now, nullptr);
      if (now.tv_sec >= next_calc) {
         double now_time = 0.0;
         double last_time = 0.0;
         double time_range = 0.0;
         double messages_per_second = 0.0;
         now_time = now.tv_sec * 1000000.0 + now.tv_usec;
         last_time = last_now.tv_sec * 1000000.0 + last_now.tv_usec;

         time_range = (now_time - last_time) / 1000000.0;
         if (time_range > 0.0) {
            messages_per_second = message_counter / time_range;
         }
         message_counter = 0;

         printf("\nmaster thread: %.3f [messages/s]\n", messages_per_second);

         gettimeofday(&last_now, nullptr);
         next_calc = now.tv_sec + 5;
      }

      /* synchron message receive */
      cl_commlib_receive_message(handle, nullptr, nullptr, 0, true, 0, &message, &sender);

      if (message != nullptr) {
         int is_route_message = 1;
         cl_com_endpoint_t *client = nullptr;

         if (strcmp(message->payload.data(), "announce") == 0) {
            printf("server: received announce message from %s/%s/%ld\n", sender->comp_host.c_str(),
                   sender->comp_name.c_str(),
                   sender->comp_id);
            receiver_list[endpoint_index] = sender;
            sender = nullptr;
            endpoint_index++;
            is_route_message = 0;
         }
         if ((sender != nullptr) && sender->comp_name == "client") {
            client = sender;
            cl_commlib_send_message(handle, client->comp_host.c_str(), client->comp_name.c_str(), client->comp_id,
                                    CL_MIH_MAT_NAK,
                                    ocs::ByteBuffer::copy_of(message->payload.data(), message->payload.size()),
                                    nullptr, message->message_id, 0,
                                    false);
            is_route_message = 0;
         }

         if (is_route_message) {

            for (i = 0; i < endpoint_index; i++) {
               client = receiver_list[i];
               message_counter++;
               total_routed += 4;

               cl_commlib_send_message(handle, client->comp_host.c_str(), client->comp_name.c_str(), client->comp_id,
                                       CL_MIH_MAT_NAK,
                                       ocs::ByteBuffer::copy_of(message->payload.data(), message->payload.size()),
                                       nullptr, 0, 0,
                                       false);
               cl_commlib_send_message(handle, client->comp_host.c_str(), client->comp_name.c_str(), client->comp_id,
                                       CL_MIH_MAT_NAK,
                                       ocs::ByteBuffer::copy_of(message->payload.data(), message->payload.size()),
                                       nullptr, 0, 0,
                                       false);
               cl_commlib_send_message(handle, client->comp_host.c_str(), client->comp_name.c_str(), client->comp_id,
                                       CL_MIH_MAT_NAK,
                                       ocs::ByteBuffer::copy_of(message->payload.data(), message->payload.size()),
                                       nullptr, 0, 0,
                                       false);
               cl_commlib_send_message(handle, client->comp_host.c_str(), client->comp_name.c_str(), client->comp_id,
                                       CL_MIH_MAT_NAK,
                                       ocs::ByteBuffer::copy_of(message->payload.data(), message->payload.size()),
                                       nullptr, 0, 0,
                                       false);
            }

         }
      }
      cl_com_free_endpoint(&sender);
      cl_com_free_message(&message);
   }

   if (run_seconds > 0) {
      gettimeofday(&now, nullptr);
      const double elapsed = (now.tv_sec - start_time.tv_sec) + (now.tv_usec - start_time.tv_usec) / 1000000.0;
      printf("RESULT: %lu messages routed in %.3f s: %.1f [messages/s]\n", total_routed, elapsed,
             elapsed > 0.0 ? total_routed / elapsed : 0.0);
      fflush(stdout);
      _exit(0);
   }

/* TODO: Fix this shutdown problem */
   exit(1);

   thread_list->delete_thread(sender_thread);

   for (i = 1; i <= TEST_RECEIVER_COUNT; i++) {
      thread_p = thread_list->find_by_id(i);
      if (thread_p != nullptr) {
         thread_p->cancel();
      }
   }

   /* delete all threads */
   while ((thread_p = thread_list->first()) != nullptr) {
      thread_list->delete_thread(thread_p);
   }

   delete thread_list;
   thread_list = nullptr;

   sleep(2); /* flushing debug clients */
   cl_com_cleanup_commlib();

   printf("main done\n");
   return 0;
}

/** @brief Receiver thread: announces itself to the test server, then receives messages and prints the rate
 * @param t_conf the ocs::comm::Thread of the thread
 * @return nullptr
 */
void *my_receive_thread(void *t_conf) {
   int do_exit = 0;
   const char *message = "announce";
   cl_com_handle_t *handle = nullptr;
   struct timeval now;
   struct timeval last_now;
   int next_calc = 0;
   unsigned long message_counter = 0;


   /* get pointer to ocs::comm::Thread struct */
   ocs::comm::Thread *thread_config = (ocs::comm::Thread *) t_conf;

   /* set thread config data */
   if (ocs::comm::Thread::set_current(thread_config) != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "thread setup error");
      do_exit = 1;
   }

   /* setup thread */
   DPRINTF_LAYER(COMMD_LAYER, "starting initialization ...");

   /* thread init done, trigger startup conditon variable*/
   thread_config->announce_startup();
   DPRINTF_LAYER(COMMD_LAYER, "starting main loop ...");

   handle = cl_com_create_handle(nullptr, CL_CT_TCP, CL_CM_CT_MESSAGE, false, test_server_port, CL_TCP_DEFAULT, "receiver",
                                 thread_config->id(), 1, 0);
   if (handle == nullptr) {
      printf("receiver: could not get handle\n");
      do_exit = 1;
   }

   cl_com_set_synchron_receive_timeout(handle, 1);

   thread_config->set_user_data((void *) handle);

   cl_commlib_send_message(handle, test_server_host.c_str(), "server", 1,
                           CL_MIH_MAT_NAK, ocs::ByteBuffer::copy_of(message, strlen(message) + 1),
                           nullptr, 0, 0,
                           false);


   /* ok, thread main */
   while (do_exit == 0) {
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;

      thread_config->test_cancel();

      gettimeofday(&now, nullptr);
      if (now.tv_sec >= next_calc) {
         double now_time = 0.0;
         double last_time = 0.0;
         double time_range = 0.0;
         double messages_per_second = 0.0;
         now_time = now.tv_sec * 1000000.0 + now.tv_usec;
         last_time = last_now.tv_sec * 1000000.0 + last_now.tv_usec;

         time_range = (now_time - last_time) / 1000000.0;
         if (time_range > 0.0) {
            messages_per_second = message_counter / time_range;
         }
         message_counter = 0;

         if (thread_config->id() == 1) {
            printf("receiver thread (%d): %.3f [messages/s]\n", thread_config->id(), messages_per_second);
         }

         gettimeofday(&last_now, nullptr);
         next_calc = now.tv_sec + 5;
      }

      cl_commlib_receive_message(handle,
                                 nullptr, nullptr, 0,
                                 true,
                                 0,
                                 &message, &sender);
      if (message != nullptr) {
         /* printf("receiver: received message: \"%s\"\n", message->payload.data()); */
         message_counter++;
      }
      cl_com_free_endpoint(&sender);
      cl_com_free_message(&message);
   }

   DPRINTF_LAYER(COMMD_LAYER, "exiting ...");
   /* at least set exit state */
   thread_config->announce_exit();
   return (nullptr);
}

/** @brief Sender thread: sends messages to the test server as fast as it can and prints the rate
 * @param t_conf the ocs::comm::Thread of the thread
 * @return nullptr
 */
void *my_sender_thread(void *t_conf) {
   int do_exit = 0;
   cl_com_handle_t *handle = nullptr;
   struct timeval now;
   struct timeval last_now;
   int next_calc = 0;
   unsigned long message_counter = 0;


   /* get pointer to ocs::comm::Thread struct */
   ocs::comm::Thread *thread_config = (ocs::comm::Thread *) t_conf;

   /* set thread config data */
   if (ocs::comm::Thread::set_current(thread_config) != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "thread setup error");
      do_exit = 1;
   }

   /* setup thread */
   DPRINTF_LAYER(COMMD_LAYER, "starting initialization ...");

   /* thread init done, trigger startup conditon variable*/
   thread_config->announce_startup();


   handle = cl_com_create_handle(nullptr, CL_CT_TCP, CL_CM_CT_MESSAGE, false, test_server_port, CL_TCP_DEFAULT, "sender",
                                 thread_config->id(), 1, 0);
   if (handle == nullptr) {
      printf("sender: could not get handle\n");
      do_exit = 1;
   }

   cl_com_set_synchron_receive_timeout(handle, 1);

   thread_config->set_user_data((void *) handle);

   DPRINTF_LAYER(COMMD_LAYER, "starting main loop ...");
   /* ok, thread main */
   while (do_exit == 0) {
      char message[12048];
      int i;


      message[0] = 0;
      thread_config->test_cancel();

      gettimeofday(&now, nullptr);
      if (now.tv_sec >= next_calc) {
         double now_time = 0.0;
         double last_time = 0.0;
         double time_range = 0.0;
         double messages_per_second = 0.0;
         now_time = now.tv_sec * 1000000.0 + now.tv_usec;
         last_time = last_now.tv_sec * 1000000.0 + last_now.tv_usec;

         time_range = (now_time - last_time) / 1000000.0;
         if (time_range > 0.0) {
            messages_per_second = message_counter / time_range;
         }
         message_counter = 0;

         printf("send thread: %.3f [messages/s]\n", messages_per_second);

         gettimeofday(&last_now, nullptr);
         next_calc = now.tv_sec + 5;
      }

      for (i = 0; i < 24; i++) {
         cl_commlib_send_message(handle, test_server_host.c_str(), "server", 1,
                                 CL_MIH_MAT_ACK, ocs::ByteBuffer::copy_of(message, sizeof(message)),
                                 nullptr, 0, 0,
                                 true);
         message_counter++;
      }

      if (run_seconds == 0) {
         thread_config->wait_for_event(2, 0);
      }
   }
   DPRINTF_LAYER(COMMD_LAYER, "exiting ...");
   /* call my cleanup func */
   my_cleanup_func(thread_config);
   /* at least set exit state */
   thread_config->announce_exit();
   return (nullptr);
}


