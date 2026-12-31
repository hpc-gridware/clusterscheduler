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
 * @brief Manual test: a stand-in for the qmaster
 *
 * Provides the service the two virtual clients connect to - a message thread
 * answering requests and an event thread pushing events - so the commlib side
 * of the qmaster can be exercised without the qmaster.
 *
 * Usage: `test_virtual_qmaster <DEBUG_LEVEL> <PORT> <INTERVAL>`
 *
 * @note Not registered with ctest; run it by hand.
 */


#include <cstdio>
#include <cstring>
#include <sys/time.h>
#include <cstdlib>
#include <csignal>
#include <unistd.h>
#include <utility>

#include "comm/lists/ocs_Errors.h"
#include "comm/ocs_ApplicationTypes.h"
#include "comm/lists/ocs_Thread.h"
#include "comm/lists/ocs_ThreadList.h"
#include "comm/cl_commlib.h"
#include "test_cl_number.h"
#include "uti/sge_rmon_macros.h"

#define DATA_SIZE 5000   ///< Size of one test package, in bytes

/** @brief Note the signal so the client loop can leave
 * @param sig the signal that arrived
 */
void sighandler_client(int sig);

static int do_shutdown = 0;

/* counters */

static int rcv_messages = 0;
static int snd_messages = 0;
static int evc_count = 0;
static int events_sent = 0;

static cl_com_handle_t *handle = nullptr;
ocs::comm::ThreadList *thread_list = nullptr;   ///< The threads this test started

#define MAX_EVENT_CLIENTS 1000   ///< Upper bound on event clients the virtual qmaster serves
cl_com_endpoint_t *event_client_array[MAX_EVENT_CLIENTS];   ///< The event clients currently registered

/** @brief Answers requests, standing in for the qmaster message path
 * @param t_conf the thread's settings
 * @return nullptr
 */
void *my_message_thread(void *t_conf);

/** @brief Placeholder callback that does nothing
 * @return nothing
 */
void do_nothing() {
}

/** @brief Pushes events, standing in for the event master
 * @param t_conf the thread's settings
 * @return nullptr
 */
void *my_event_thread(void *t_conf);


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
   return (unsigned long) 1;
}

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
   /* shutdown all sockets */
   do_shutdown = 1;
}

/** @brief Run the test
 *
 * Prints a status line with the message and event counters at most once per second and a final one when the
 * interval has passed or a signal ends the run; the commlib throughput check parses these lines. Before CS-3579
 * the loop spun without waiting (main has no commlib thread config, so Thread::wait_for_event() returned at
 * once) and printed a line per pass, over a million in 10 s, which the check could not hold in memory.
 *
 * @param argc argument count
 * @param argv arguments
 * @return 0 on success, 1 on a usage error or failure
 */
extern int main(int argc, char **argv) {
   ocs::comm::Thread *thread_p = nullptr;
   ocs::comm::Thread *dummy_thread_p = nullptr;
   struct sigaction sa;
   struct timeval now;
   struct timeval last;
   double usec_last = 0.0;
   int i;
   int time_interval = 0;

   if (argc != 4) {

      printf("syntax: test_virtual_qmaster DEBUG_LEVEL PORT INTERVAL\n");
      exit(1);
   }

   time_interval = ocs_test_cl_number<int>(argv[3], "argument 3");

   /* setup signalhandling */
   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = sighandler_client;  /* one handler for all signals */
   sigemptyset(&sa.sa_mask);
   sigaction(SIGINT, &sa, nullptr);
   sigaction(SIGTERM, &sa, nullptr);
   sigaction(SIGHUP, &sa, nullptr);
   sigaction(SIGPIPE, &sa, nullptr);

   printf("startup commlib ...\n");
   if (ocs_test_cl_number<int>(argv[1], "argument 1") > CL_LOG_OFF) {
      ocs_comm_enable_debug_messages();
   }
   cl_com_setup_commlib(CL_RW_THREAD);
   cl_com_set_status_func(my_application_status);

   printf("setting up service on port %d\n", ocs_test_cl_number<int>(argv[2], "argument 2"));
   handle = cl_com_create_handle(nullptr, CL_CT_TCP, CL_CM_CT_MESSAGE, true,
                                 ocs_test_cl_number<int>(argv[2], "argument 2"), CL_TCP_DEFAULT,
                                 "virtual_master", 1, 1, 0);
   if (handle == nullptr) {
      printf("could not get handle\n");
      exit(1);
   }

   cl_com_get_service_port(handle, &i),
           printf("server running on host \"%s\", port %d, component name is \"%s\", id is %ld\n",
                  handle->local->comp_host.c_str(),
                  i,
                  handle->local->comp_name.c_str(),
                  handle->local->comp_id);

   printf("create application threads ...\n");
   thread_list = new ocs::comm::ThreadList();
   thread_list->create_thread(&dummy_thread_p, "message_thread_1", 100,
                              my_message_thread, nullptr, nullptr, ocs::comm::ThreadType::USER1);
#if 1
   thread_list->create_thread(&dummy_thread_p, "message_thread_2", 101,
                              my_message_thread, nullptr, nullptr, ocs::comm::ThreadType::USER1);
#endif
   thread_list->create_thread(&dummy_thread_p, "event_thread", 3, my_event_thread,
                              nullptr, nullptr, ocs::comm::ThreadType::USER1);

   gettimeofday(&last, nullptr);
   usec_last = (last.tv_sec * 1000000.0) + last.tv_usec;
   // the status line is printed at most once per second; the first pass prints one
   double usec_last_print = usec_last - 1000000.0;

   while (true) {
      double usec_now = 0.0;
      double interval = 0.0;
      double rcv_m_sec = 0.0;
      double snd_m_sec = 0.0;
      double nr_evc_sec = 0.0;
      double snd_ev_sec = 0.0;
      cl_com_handle_statistic_t *statistic_data = nullptr;
      int unread_msg = 0;
      int unsend_msg = 0;
      int nr_of_connections = 0;

      gettimeofday(&now, nullptr);
      usec_now = (now.tv_sec * 1000000.0) + now.tv_usec;

      interval = usec_now - usec_last;
      interval /= 1000000.0;

      if (interval > 0.0) {
         rcv_m_sec = rcv_messages / interval;
         snd_m_sec = snd_messages / interval;
         nr_evc_sec = evc_count / interval;
         snd_ev_sec = events_sent / interval;
      }

      cl_com_get_actual_statistic_data(handle, &statistic_data);
      if (statistic_data != nullptr) {
         unread_msg = (int) statistic_data->unread_message_count;
         unsend_msg = (int) statistic_data->unsend_message_count;
         nr_of_connections = (int) statistic_data->nr_of_connections;
         cl_com_free_handle_statistic(&statistic_data);
      }
      // the last pass prints in any case: its counters are the final values of the run
      const bool last_pass = do_shutdown != 0 || interval >= time_interval;
      if (last_pass || usec_now - usec_last_print >= 1000000.0) {
         usec_last_print = usec_now;
         printf("|%.5f|[s] received|%d|%.3f|[nr.|1/s] sent|%d|%.3f|[nr.|1/s] event clients|%d|%.3f|[nr.|1/s] "
                "events sent|%d|%.3f|[nr.|1/s] rcv_buf|%d|snd_buf|%d| nr_connections|%d|\n",
                interval,
                rcv_messages, rcv_m_sec,
                snd_messages, snd_m_sec,
                evc_count, nr_evc_sec,
                events_sent, snd_ev_sec,
                unread_msg,
                unsend_msg,
                nr_of_connections);
         fflush(stdout);
      }

      if (last_pass) {
         break;
      }
      // main is no commlib thread: Thread::wait_for_event() returned CL_RETVAL_PARAMS at once and the loop spun
      usleep(100 * 1000);
   }
   printf("shutdown threads ...\n");
   /* delete all threads */
   while ((thread_p = thread_list->first()) != nullptr) {
      gettimeofday(&now, nullptr);
      printf("shutting down thread %s (%ld)...", thread_p->name().c_str(), (unsigned long) now.tv_sec);
      fflush(stdout);
      thread_list->delete_thread(thread_p);
      gettimeofday(&now, nullptr);
      printf(" done (%ld)\n", (unsigned long) now.tv_sec);
   }
   delete thread_list;
   thread_list = nullptr;

   cl_com_ignore_timeouts(true);

   printf("shutdown commlib ...\n");
   cl_com_cleanup_commlib();
   fflush(stdout);
   printf("main done\n");
   return 0;
}

/** @brief Message thread: registers event clients and returns every other message to its sender
 * @param t_conf the ocs::comm::Thread of the thread
 * @return nullptr
 */
void *my_message_thread(void *t_conf) {
   int do_exit = 0;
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

   printf(" \"%s\" -> running ...\n", thread_config->name().c_str());
   rcv_messages = 0;
   snd_messages = 0;
   evc_count = 0;


   /* ok, thread main */
   while (do_exit == 0) {
      int ret_val = 0;
      cl_com_message_t *message = nullptr;
      cl_com_endpoint_t *sender = nullptr;

      thread_config->test_cancel();

      cl_commlib_trigger(handle, 1);
      ret_val = cl_commlib_receive_message(handle, nullptr, nullptr, 0,      /* handle, comp_host, comp_name , comp_id, */
                                           false, 0,                       /* syncron, response_mid */
                                           &message, &sender);
      if (ret_val == CL_RETVAL_OK) {
         rcv_messages++;

         if (strcmp(message->payload.data(), "event") == 0) {
            /* This is a event client */
            int i, help;
            cl_com_free_message(&message);
            help = 0;
            for (i = 0; i < MAX_EVENT_CLIENTS; i++) {
               if (event_client_array[i] == nullptr) {
                  event_client_array[i] = sender;
                  evc_count++;
                  help = 1;
                  break;
               }
            }
            if (help != 1) {
               printf(" \"%s\" -> to much connected event clients\n", thread_config->name().c_str());
               cl_com_free_endpoint(&sender);
            }
         } else {
            /* no event client, just return message to sender */
            ret_val = cl_commlib_send_message(handle, sender->comp_host.c_str(), sender->comp_name.c_str(),
                                              sender->comp_id,
                                              CL_MIH_MAT_NAK,
                                              std::move(message->payload),
                                              nullptr, 0, 0, false);
            if (ret_val == CL_RETVAL_OK) {
               snd_messages++;
            }
            cl_com_free_message(&message);
            cl_com_free_endpoint(&sender);
         }
      }
   }

   /* at least set exit state */
   thread_config->announce_exit();
   return (nullptr);
}

/** @brief Event thread: sends numbered events to the registered event clients, then sleeps up to 1 s
 * @param t_conf the ocs::comm::Thread of the thread
 * @return nullptr
 */
void *my_event_thread(void *t_conf) {
   int do_exit = 0;
   /* get pointer to ocs::comm::Thread struct */
   ocs::comm::Thread *thread_config = (ocs::comm::Thread *) t_conf;

   /* set thread config data */
   if (ocs::comm::Thread::set_current(thread_config) != CL_RETVAL_OK) {
      DPRINTF_LAYER(COMMD_LAYER, "thread setup error");
      do_exit = 1;
   }

   /* setup thread */

   /* thread init done, trigger startup conditon variable*/
   thread_config->announce_startup();
   DPRINTF_LAYER(COMMD_LAYER, "starting main loop ...");
   printf(" \"%s\" -> running ...\n", thread_config->name().c_str());


   /* ok, thread main */
   while (do_exit == 0) {
      int ret_val;
      int i, first, nr;
      static int event_nr = 0;


      thread_config->test_cancel();

      /* this should be 60 events/second per event client*/
      for (nr = 0; nr < 60; nr++) {
         first = 0;
         for (i = 0; i < MAX_EVENT_CLIENTS; i++) {
            cl_com_endpoint_t *client = event_client_array[i];
            if (client != nullptr) {
               char help[DATA_SIZE];
               memset(help, 0, DATA_SIZE);

               if (first == 0) {
                  event_nr++;
                  first = 1;
               }
               snprintf(help, sizeof(help), "event nr.: %d", event_nr);
               ret_val = cl_commlib_send_message(handle, client->comp_host.c_str(), client->comp_name.c_str(),
                                                 client->comp_id,
                                                 CL_MIH_MAT_NAK, ocs::ByteBuffer::copy_of(help, DATA_SIZE),
                                                 nullptr, 0, 0, false);

               if (ret_val != CL_RETVAL_OK) {
                  cl_com_free_endpoint(&(event_client_array[i])); /* should be locked at this point */
                  evc_count--;
               } else {
                  events_sent++;
               }
            }
         }
      }

      if ((ret_val = thread_config->wait_for_event(1, 0)) != CL_RETVAL_OK) {  /* nothing to do sleep 1 sec */
         switch (ret_val) {
            case CL_RETVAL_CONDITION_WAIT_TIMEOUT:
               DPRINTF_LAYER(COMMD_LAYER, "condition wait timeout");
               break;
            default:
               DPRINTF_LAYER(COMMD_LAYER, ">got error<: %s", ocs::comm::error_text(ret_val));
               do_exit = 1;
         }
      }
   }

   DPRINTF_LAYER(COMMD_LAYER, "exiting ...");
   /* at least set exit state */
   thread_config->announce_exit();
   return (nullptr);
}


