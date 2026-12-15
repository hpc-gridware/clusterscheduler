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
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Manual test: several threads reading and writing one handle
 *
 * @warning **Broken.** `main()` prints *"This test does not work!"* and
 *          exits before it reaches any commlib call. The body below it has
 *          not run in a long time.
 *
 * @note Not registered with ctest; run it by hand.
 */

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <csignal>
#include <string>

#include "comm/lists/cl_lists.h"
#include "comm/cl_commlib.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_or_null.h"

/** @brief Note the signal so the client loop can leave
 * @param sig the signal that arrived
 */
void sighandler_client(int sig);

static int do_shutdown = 0;

static cl_com_handle_t *handle = nullptr;


ocs::comm::ThreadList *thread_list = nullptr;   ///< The threads this test started

/** @brief Writer thread of the multi-threaded I/O test
 * @param t_conf the thread's settings
 * @return nullptr
 */
void *my_multi_thread(void *t_conf);

/** @brief Reader thread of the multi-threaded I/O test
 * @param t_conf the thread's settings
 * @return nullptr
 */
void *my_multi_read_thread(void *t_conf);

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
 * @return 0 on success, 1 on failure
 */
extern int main() {
   cl_thread_settings_t *thread_p = nullptr;
   cl_thread_settings_t *dummy_thread_p = nullptr;
   struct sigaction sa;


   /* setup signalhandling */
   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = sighandler_client;  /* one handler for all signals */
   sigemptyset(&sa.sa_mask);
   sigaction(SIGINT, &sa, nullptr);
   sigaction(SIGTERM, &sa, nullptr);
   sigaction(SIGHUP, &sa, nullptr);
   sigaction(SIGPIPE, &sa, nullptr);

   /* This module test is defect */
   printf("This test does not work!\n");
   exit(1);

   ocs_comm_enable_debug_messages();
   cl_com_setup_commlib(CL_RW_THREAD);
   handle = cl_com_create_handle(nullptr, CL_CT_TCP, CL_CM_CT_MESSAGE, false, 5000, CL_TCP_DEFAULT, "client", 0, 1, 0);
   if (handle == nullptr) {
      printf("could not get handle\n");
      exit(1);
   }

   /* setup thread list */
   thread_list = new ocs::comm::ThreadList();

   /* setup first thread */
   thread_list->create_thread(&dummy_thread_p, "1st thread", 1, my_multi_thread,
                              nullptr, nullptr, CL_TT_USER1);

#if 1
   /* setup second thread */
   thread_list->create_thread(&dummy_thread_p, "2nd thread", 2, my_multi_thread,
                              nullptr, nullptr, CL_TT_USER1);

   /* setup third thread */
   thread_list->create_thread(&dummy_thread_p, "3nd thread", 3,
                              my_multi_read_thread, nullptr, nullptr, CL_TT_USER1);
#endif

   while (do_shutdown == 0) {
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;
      int retval;

      /* synchron message receive */
      retval = cl_commlib_receive_message(handle, nullptr, nullptr, 0, true, 0, &message, &sender);
      if (retval != CL_RETVAL_OK) {
         DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_receive_message: %s", cl_get_error_text(retval));
         retval = cl_commlib_open_connection(handle, "es-ergb01-01", "server", 1);
         if (retval != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_open_connection: %s", cl_get_error_text(retval));
         }

      } else {
         if (message != nullptr) {
            DPRINTF_LAYER(COMMD_LAYER, "received message: %s", ocs::uti::or_null(message->payload.data()));
            printf("received message from \"%s\": \"%s\"\n", sender->comp_host.c_str(), message->payload.data());
         }
         cl_com_free_endpoint(&sender);
         cl_com_free_message(&message);
      }
   }

   /* delete all threads */
   while ((thread_p = thread_list->first()) != nullptr) {
      int id = thread_p->thread_id;
      printf("-----------> delete thread %d ...\n", id);

      thread_list->delete_thread(thread_p);
      printf("<----------- delete thread %d done\n", id);

   }

   delete thread_list;
   thread_list = nullptr;
   while (cl_commlib_shutdown_handle(handle, true) == CL_RETVAL_MESSAGE_IN_BUFFER) {
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;

      printf("got message\n");

      cl_commlib_receive_message(handle, nullptr, nullptr, 0, false, 0, &message, &sender);
      if (message != nullptr) {
         cl_com_free_endpoint(&sender);
         cl_com_free_message(&message);
      }
   }
   cl_com_cleanup_commlib();

   printf("main done\n");
   return 0;
}

/** @brief Sender thread: sends a short text message to the test server until the thread is told to exit
 * @param t_conf the cl_thread_settings_t of the thread
 * @return nullptr
 */
void *my_multi_thread(void *t_conf) {
   int do_exit = 0;
   /* get pointer to cl_thread_settings_t struct */
   cl_thread_settings_t *thread_config = (cl_thread_settings_t *) t_conf;

   /* set thread config data */
   if (cl_thread_set_thread_config(thread_config) != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "thread setup error");
      do_exit = 1;
   }

   /* setup thread */
   DPRINTF_LAYER(COMMD_LAYER, "starting initialization ...");

   /* thread init done, trigger startup conditon variable*/
   cl_thread_func_startup(thread_config);
   DPRINTF_LAYER(COMMD_LAYER, "starting main loop ...");

   /* ok, thread main */
   while (do_exit == 0) {
      unsigned long message_length = 0;
      unsigned long mid = 0;
      int ret_val = 0;
      DPRINTF_LAYER(COMMD_LAYER, "test cancel ...");
      cl_thread_func_testcancel(thread_config);

      DPRINTF_LAYER(COMMD_LAYER, "thread running: %d", thread_config->thread_id);

      const std::string message = "This message is from " + thread_config->thread_name;
      message_length = message.size() + 1;  // with the terminating NUL
      ret_val = cl_commlib_send_message(handle, "es-ergb01-01", "server", 1, CL_MIH_MAT_ACK,
                                        ocs::ByteBuffer::copy_of(message.c_str(), message_length), &mid, 0, 0, true);
      if (ret_val != CL_RETVAL_OK) {
         DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_send_message() returned %s", cl_get_error_text(ret_val));
      }
      DPRINTF_LAYER(COMMD_LAYER, "message has mid %d", (int) mid);
   }

   DPRINTF_LAYER(COMMD_LAYER, "exiting ...");
   /* at least set exit state */
   cl_thread_func_cleanup(thread_config);
   return (nullptr);
}

void *my_multi_read_thread(void *t_conf) {
   int do_exit = 0;
   /* get pointer to cl_thread_settings_t struct */
   cl_thread_settings_t *thread_config = (cl_thread_settings_t *) t_conf;

   /* set thread config data */
   if (cl_thread_set_thread_config(thread_config) != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "thread setup error");
      do_exit = 1;
   }

   /* setup thread */
   DPRINTF_LAYER(COMMD_LAYER, "starting initialization ...");

   /* thread init done, trigger startup conditon variable*/
   cl_thread_func_startup(thread_config);
   DPRINTF_LAYER(COMMD_LAYER, "starting main loop ...");

   /* ok, thread main */
   while (do_exit == 0) {
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;
      int retval;

      DPRINTF_LAYER(COMMD_LAYER, "test cancel ...");
      cl_thread_func_testcancel(thread_config);

      DPRINTF_LAYER(COMMD_LAYER, "thread running: %d", thread_config->thread_id);


      /* synchron message receive */
/* TODO For an application which more than one thread for cl_commlib_receive_message() calls it is
        a better solution to exactly trigger the thread which want's to receive a message.

        The implemented thread handling will always do a broadcast when a new message arives. The application
        should only use one thread for cl_commlib_receive_message() calls for a better performance. 
*/
      retval = cl_commlib_receive_message(handle, nullptr, nullptr, 0, true, 0, &message, &sender);
      if (retval != CL_RETVAL_OK) {
         DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_receive_message: %s", cl_get_error_text(retval));
         retval = cl_commlib_open_connection(handle, "es-ergb01-01", "server", 1);
         if (retval != CL_RETVAL_OK) {
            DPRINTF_LAYER(COMMD_LAYER, "cl_commlib_open_connection: %s", cl_get_error_text(retval));
         }

      } else {
         if (message != nullptr) {
            DPRINTF_LAYER(COMMD_LAYER, "received message: %s", ocs::uti::or_null(message->payload.data()));
/*
           printf("received message from \"%s\": \"%s\"\n", sender->comp_host.c_str(), message->payload.data());
*/
         }
         cl_com_free_endpoint(&sender);
         cl_com_free_message(&message);
      }

#if 0
      DPRINTF_LAYER(COMMD_LAYER, "wait for event ...");
      if ((ret_val = cl_thread_wait_for_event(thread_config,0,thread_config->thread_id*1000*1000 )) != CL_RETVAL_OK) {  /* nothing to do sleep 1 sec */
         switch(ret_val) {
            case CL_RETVAL_CONDITION_WAIT_TIMEOUT:
               DPRINTF_LAYER(COMMD_LAYER, "condition wait timeout");
               break;
            default:
               DPRINTF_LAYER(COMMD_LAYER, ">got error<: %s", cl_get_error_text(ret_val));
               do_exit = 1;
         }
      }
#endif
   }

   DPRINTF_LAYER(COMMD_LAYER, "exiting ...");
   /* at least set exit state */
   cl_thread_func_cleanup(thread_config);
   return (nullptr);
}


