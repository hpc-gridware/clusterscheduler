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
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *   Copyright: 2001 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this code are Copyright 2011 Univa Inc.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

#include <cstdlib>
#include <cstdio>
#include <cerrno>
#include <csignal>
#include <cstring>

#include <termios.h>
#if defined(DARWIN)
#  include <sys/ttycom.h>
#  include <sys/ioctl.h>
#elif defined(FREEBSD) || defined(NETBSD)
#  include <sys/ioctl.h>
#endif

#include "uti/sge_io.h"
#include "uti/sge_pty.h"
#include "uti/sge_rmon_macros.h"

#include "sge_ijs_comm.h"
#include "sge_ijs_threads.h"
#include "sge_client_ijs.h"
#include "ijs/sge_ijs_lib.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/cull/sge_all_listsL.h"
#include "msg_qsh.h"

/* module variables */
static char *g_hostname  = nullptr;
static int  g_exit_status = 0; // set by worker thread, read by main thread
static bool g_exit_status_received = false; // set by worker thread, read by main thread after join
static int  g_nostdin     = 0; // set by main thread, read by worker thread
static int  g_noshell     = 0; // set by main thread, read by worker thread
static int  g_is_rsh      = 0; // set by main thread, read by worker thread
static unsigned int g_pid = 0; // set by main thread, read by worker thread
static int  g_raw_mode_state = 0; // set by main thread, read by worker thread
static int  g_suspend_remote = 0; // set by main thread, read by worker thread
static COMM_HANDLE *g_comm_handle = nullptr;
static int g_wakeup_pipe[2] = { -1, -1 }; // pipe to wake up worker thread */
static bool g_client_connected = false;  // set to true by commlib_to_tty thread once the client (sge_shepherd) connected
static bool g_do_exit = false;           // set by the run_ijs_server (the parent thread) to tell the worker threads to shutdown

/*
 * static volatile sig_atomic_t received_window_change_signal = 1;
 * Flag to indicate that we have received a window change signal which has
 * not yet been processed.  This will cause a message indicating the new
 * window size to be sent to the server a little later.  This is volatile
 * because this is updated in a signal handler.
 */
static volatile sig_atomic_t received_window_change_signal = 1;
static volatile sig_atomic_t received_broken_pipe_signal = 0;
static volatile sig_atomic_t quit_pending; /* Set non-zero to quit the loop. */

volatile sig_atomic_t received_signal = 0;

/****** window_change_handler **************************************************
*  NAME
*     window_change_handler() -- handler for the window changed signal
*
*  SYNOPSIS
*     static void window_change_handler(int sig)
*
*  FUNCTION
*     Signal handler for the window change signal (SIGWINCH).  This just sets a
*     flag indicating that the window has changed.
*
*  INPUTS
*     int sig - number of the received signal
*
*  RESULT
*     void - no result
*
*  NOTES
*    MT-NOTE: window_change_handler() is not MT safe, because it uses
*             received_window_change_signal
*
*  SEE ALSO
*******************************************************************************/
static void window_change_handler(int sig)
{
   /* Do not use DPRINTF in a signal handler! */
   received_window_change_signal = 1;
   signal(SIGWINCH, window_change_handler);
}

/****** broken_pipe_handler ****************************************************
*  NAME
*     broken_pipe_handler() -- handler for the broken pipe signal
*
*  SYNOPSIS
*     static void broken_pipe_handler(int sig)
*
*  FUNCTION
*     Handler for the SIGPIPE signal.
*
*  INPUTS
*     int sig - number of the received signal
*
*  RESULT
*     void - no result
*
*  NOTES
*
*  SEE ALSO
*******************************************************************************/
static void broken_pipe_handler(int sig)
{
   received_broken_pipe_signal = 1;
   signal(SIGPIPE, broken_pipe_handler);
}

/****** signal_handler() *******************************************************
*  NAME
*     signal_handler() -- handler for quit signals
*
*  SYNOPSIS
*     static void signal_handler(int sig)
*
*  FUNCTION
*     Handler for all signals that quit the program. These signals are trapped
*     in order to restore the terminal modes.
*
*  INPUTS
*     int sig - number of the received signal
*
*  RESULT
*     void - no result
*
*  NOTES
*
*  SEE ALSO
*******************************************************************************/
void signal_handler(int sig)
{
   received_signal = sig;
   quit_pending = 1;
}

/****** set_signal_handlers() **************************************************
*  NAME
*     set_signal_handlers() -- set all signal handlers
*
*  SYNOPSIS
*     static void set_signal_handlers()
*
*  FUNCTION
*     Sets all signal handlers. Doesn't overwrite SIG_IGN and therefore
*     matches the behaviour of rsh.
*
*  RESULT
*     void - no result
*
*  NOTES
*
*  SEE ALSO
*******************************************************************************/
void set_signal_handlers()
{
   struct sigaction old_handler, new_handler;
   memset(&old_handler, 0, sizeof(old_handler));
   memset(&new_handler, 0, sizeof(new_handler));

   /* Is SIGHUP necessary?
    * Yes: termio(7I) says:
    * "When a modem disconnect is detected, a SIGHUP signal is sent
    *  to the terminal's controlling process.
    *  Unless other arrangements have  been  made,  these  signals
    *  cause  the  process  to  terminate. If  SIGHUP is ignored or
    *  caught, any subsequent  read  returns  with  an  end-of-file
    *  indication until the terminal is closed."
    */
   sigaction(SIGHUP, nullptr, &old_handler);
   if (old_handler.sa_handler != SIG_IGN) {
      new_handler.sa_handler = signal_handler;
      sigaddset(&new_handler.sa_mask, SIGHUP);
      new_handler.sa_flags = SA_RESTART;
      sigaction(SIGHUP, &new_handler, nullptr);
   }

   sigaction(SIGINT, nullptr, &old_handler);
   if (old_handler.sa_handler != SIG_IGN) {
      new_handler.sa_handler = signal_handler;
      sigaddset(&new_handler.sa_mask, SIGINT);
      new_handler.sa_flags = SA_RESTART;
      sigaction(SIGINT, &new_handler, nullptr);
   }

   sigaction(SIGCONT, nullptr, &old_handler);
   if (old_handler.sa_handler != SIG_IGN) {
      new_handler.sa_handler = signal_handler;
      sigaddset(&new_handler.sa_mask, SIGCONT);
      new_handler.sa_flags = SA_RESTART;
      sigaction(SIGCONT, &new_handler, nullptr);
   }

   sigaction(SIGQUIT, nullptr, &old_handler);
   if (old_handler.sa_handler != SIG_IGN) {
      new_handler.sa_handler = signal_handler;
      sigaddset(&new_handler.sa_mask, SIGQUIT);
      new_handler.sa_flags = SA_RESTART;
      sigaction(SIGQUIT, &new_handler, nullptr);
   }

   sigaction(SIGTERM, nullptr, &old_handler);
   if (old_handler.sa_handler != SIG_IGN) {
      new_handler.sa_handler = signal_handler;
      sigaddset(&new_handler.sa_mask, SIGTERM);
      new_handler.sa_flags = SA_RESTART;
      sigaction(SIGTERM, &new_handler, nullptr);
   }

   new_handler.sa_handler = window_change_handler;
   sigaddset(&new_handler.sa_mask, SIGWINCH);
   new_handler.sa_flags = SA_RESTART;
   sigaction(SIGWINCH, &new_handler, nullptr);

   new_handler.sa_handler = broken_pipe_handler;
   sigaddset(&new_handler.sa_mask, SIGPIPE);
   new_handler.sa_flags = SA_RESTART;
   sigaction(SIGPIPE, &new_handler, nullptr);
}

/****** client_check_window_change() *******************************************
*  NAME
*     client_check_window_change() -- check if window size was change and
*                                     submit changes to pty
*
*  SYNOPSIS
*     static void client_check_window_change(COMM_HANDLE *handle)
*
*  FUNCTION
*     Checks if the window size of the terminal window was changed.
*     If the size was changed, submits the new window size to the
*     pty.
*     The actual change is detected by a signal (on Unix), this function
*     just checks the according flag.
*
*  INPUTS
*     COMM_HANDLE *handle - pointer to the commlib handle
*
*  RESULT
*     void - no result
*
*  NOTES
*     MT-NOTE: client_check_window_change() is MT-safe (see comment in code)
*
*  SEE ALSO
*     window_change_handler()
*******************************************************************************/
static void client_check_window_change(COMM_HANDLE *handle)
{
   struct winsize ws;
   char           buf[200];
   dstring        err_msg = DSTRING_INIT;

   DENTER(TOP_LAYER);

   if (received_window_change_signal) {
      /*
       * here we can have a race condition between the two working threads,
       * but it doesn't matter - in the worst case, the new window size gets
       * submitted two times.
       */
      received_window_change_signal = 0;
      if (ioctl(fileno(stdin), TIOCGWINSZ, &ws) >= 0) {
         DPRINTF("sending WINDOW_SIZE_CTRL_MSG with new window size: %d, %d, %d, %d to shepherd\n",
                 ws.ws_row, ws.ws_col, ws.ws_xpixel, ws.ws_ypixel);

         snprintf(buf, sizeof(buf), "WS %d %d %d %d", ws.ws_row, ws.ws_col, ws.ws_xpixel, ws.ws_ypixel);
         comm_write_message(handle, g_hostname, COMM_CLIENT, 1, (unsigned char*)buf, strlen(buf),
                            WINDOW_SIZE_CTRL_MSG, &err_msg);
      } else {
         DPRINTF("client_check_windows_change: ioctl() failed! sending dummy WINDOW_SIZE_CTRL_MSG to fullfill protocol.\n");
         snprintf(buf, sizeof(buf), "WS 60 80 480 640");
         comm_write_message(handle, g_hostname, COMM_CLIENT, 1, (unsigned char*)buf, strlen(buf), WINDOW_SIZE_CTRL_MSG, &err_msg);
      }
   }
   sge_dstring_free(&err_msg);
   DRETURN_VOID;
}

static void
wakeup_tty_to_commlib_thread(const char *source) {
   DENTER(TOP_LAYER);

   // write a byte into the wakeup pipe to wake up the tty_to_commlib thread
   if (g_wakeup_pipe[1] != -1) {
      DPRINTF("%s: writing wakeup byte to pipe\n", source);
      if (write(g_wakeup_pipe[1], "x", 1) < 0) {
         DPRINTF("%s: write() to wakeup pipe failed: %s\n", source, strerror(errno));
      }
   } else {
      DPRINTF("%s: g_wakeup_pipe[1] is -1, not writing wakeup byte\n", source);
   }

   DRETURN_VOID;
}

/**
 * @brief Decide whether the stdin-forwarding thread may read STDIN right now.
 *
 * Reading the controlling terminal from a background process group raises
 * SIGTTIN, which stops the whole qrsh/qlogin client ("Stopped (tty input)").
 * We may only read STDIN when either it is not a terminal (a pipe/file redirect,
 * which carries no SIGTTIN risk) or the client currently owns the terminal, i.e.
 * it is the terminal's foreground process group. When backgrounded we skip the
 * read; forwarding resumes automatically once the client is in the foreground
 * again, because the select loop re-evaluates this on every iteration.
 *
 * @return true if STDIN may be read without risking SIGTTIN, false otherwise
 */
static bool client_may_read_stdin() {
   if (!isatty(STDIN_FILENO)) {
      return true;
   }
   return tcgetpgrp(STDIN_FILENO) == getpgrp();
}

/**
 * @brief tty_to_commlib thread entry point and main loop.
 *
 * Reads data from the tty and forwards it to the commlib (to the shepherd of the
 * interactive job). Only reads STDIN while the client owns the terminal (see
 * client_may_read_stdin()), so a backgrounded client is not stopped by SIGTTIN.
 *
 * @param t_conf pointer to the cl_thread_settings_t struct of the thread
 * @return always nullptr
 */
void *tty_to_commlib(void *t_conf) {
   DENTER(TOP_LAYER);

   char pbuf[BUFSIZE];
   // @todo err_msg is passed into / filled into in several functions, but it is never output anywhere
   DSTRING_STATIC(err_msg, MAX_STRING_SIZE);

   thread_func_startup(t_conf);

   /*
    * allocate working buffer
    */
   bool do_exit = false;
   while (!do_exit) {
      // This thread should only start its processing once the commlib_to_tty thread received a
      // REGISTER_CTRL_MSG from the sge_shepherd and replied to it
      // We wait on the wakeup_pipe for a byte sent from the commlib_to_tty thread.
      fd_set read_fds;
      FD_ZERO(&read_fds);
      if (g_nostdin == 0 && g_client_connected && client_may_read_stdin()) {
         /* wait for input on tty - but only while we own the terminal, otherwise
          * a background read() would raise SIGTTIN and stop the whole client */
         FD_SET(STDIN_FILENO, &read_fds);
      }
      if (g_wakeup_pipe[0] != -1) {
         /* wait for input on wakeup pipe */
         FD_SET(g_wakeup_pipe[0], &read_fds);
      }
      struct timeval       timeout;
      timeout.tv_sec  = 1;
      timeout.tv_usec = 0;

      if (received_signal == SIGCONT) {
         received_signal = 0;
         if (continue_handler (g_comm_handle, g_hostname) == 1) {
            do_exit = true;
            continue;
         }
         if (g_raw_mode_state == 1) {
            /* restore raw-mode after SIGCONT */
            if (terminal_enter_raw_mode () != 0) {
               DPRINTF("tty_to_commlib: couldn't enter raw mode for pty\n");
               do_exit = true;
               continue;
            }
         }
      }

      DPRINTF("tty_to_commlib: Waiting in select() for data\n");
      int ret = select(MAX(STDIN_FILENO, g_wakeup_pipe[0]) + 1, &read_fds, nullptr, nullptr, &timeout);
      DPRINTF("tty_to_commlib: select returned %d\n", ret);

      thread_testcancel(t_conf);

      // Check for window changed events and send them to the client - but only if a client is connected.
      if (g_client_connected) {
         client_check_window_change(g_comm_handle);
      }

      if (received_signal == SIGHUP ||
          received_signal == SIGINT ||
          received_signal == SIGQUIT ||
          received_signal == SIGTERM) {
         /* If we receive one of these signals, we must terminate */
         do_exit = true;
         continue;
      }

      if (ret > 0) {
         dstring dbuf = DSTRING_INIT;

         if (g_nostdin == 1) {
            /* We should never get here if STDIN is closed */
            DPRINTF("tty_to_commlib: STDIN ready to read while it should be closed!!!\n");
         }
         if (FD_ISSET(STDIN_FILENO, &read_fds)) {
            DPRINTF("tty_to_commlib: trying to read() from stdin\n");
            int nread = read(STDIN_FILENO, pbuf, BUFSIZE - 1);
            pbuf[nread] = '\0';
            sge_dstring_append(&dbuf, pbuf);
            DPRINTF("tty_to_commlib: nread = %d\n", nread);

            if (nread < 0 && (errno == EINTR || errno == EAGAIN)) {
               DPRINTF("tty_to_commlib: EINTR or EAGAIN\n");
               /* do nothing */
            } else if (nread <= 0) {
               do_exit = true;
            } else {
               DPRINTF("tty_to_commlib: writing to commlib: %d bytes\n", nread);
               if (suspend_handler(g_comm_handle, g_hostname, g_is_rsh, g_suspend_remote, g_pid, &dbuf) == 1) {
                  if (comm_write_message(g_comm_handle, g_hostname,
                                         COMM_CLIENT, 1, (unsigned char *) pbuf,
                                         (unsigned long) nread, STDIN_DATA_MSG, &err_msg) != (unsigned long) nread) {
                     DPRINTF("tty_to_commlib: couldn't write all data\n");
                  } else {
                     DPRINTF("tty_to_commlib: data successfully written\n");
                  }
               }
               comm_wait_for_all_messages_sent(g_comm_handle, &err_msg);
            }
         } else if (FD_ISSET(g_wakeup_pipe[0], &read_fds)) {
            // Drain the wakeup byte(s) that select() flagged.  Without this read
            // the byte stays in the pipe, every subsequent select() returns
            // immediately, and the thread spins at 100 % CPU — followup to the
            // CS-1759 cleanup that added the REGISTER-time wakeup write but no
            // matching drain on the read end.
            char drain[16];
            ssize_t n = read(g_wakeup_pipe[0], drain, sizeof drain);
            DPRINTF("tty_to_commlib: wakeup pipe was triggered (drained %d bytes)\n", (int)n);
            if (g_do_exit) {
               DPRINTF("tty_to_commlib: exit was requested\n");
               do_exit = true;
            }
         }
         sge_dstring_free(&dbuf);
      } else {
         /*
          * We got either a select timeout or a select error. In both cases,
          * it's a good chance to check if our client is still alive.
          */
         DPRINTF("tty_to_commlib: Checking if client is still alive\n");
         if (comm_get_connection_count(g_comm_handle, &err_msg) == 0) {
            DPRINTF("tty_to_commlib: Client is not alive! -> exiting.\n");
            do_exit = true;
         } else {
            DPRINTF("tty_to_commlib: Client is still alive\n");
         }
      }
   } /* while (!do_exit) */

   /* Send STDIN_CLOSE_MSG to the shepherd. That causes the shepherd to close its filedescriptor, also. */
   if (comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1, (unsigned char *) " ",
                      1, STDIN_CLOSE_MSG, &err_msg) != 1) {
      DPRINTF("tty_to_commlib: couldn't write STDIN_CLOSE_MSG\n");
   } else {
      DPRINTF("tty_to_commlib: STDIN_CLOSE_MSG successfully written\n");
   }

   /* clean up */
   thread_func_cleanup(t_conf);

   DPRINTF("tty_to_commlib: exiting tty_to_commlib thread!\n");
   DRETURN(nullptr);
}

/****** commlib_to_tty() *******************************************************
*  NAME
*     commlib_to_tty() -- commlib_to_tty thread entry point and main loop
*
*  SYNOPSIS
*     void* commlib_to_tty(void *t_conf)
*
*  FUNCTION
*     Entry point and main loop of the commlib_to_tty thread.
*     Reads data from the commlib and writes it to the tty.
*
*  INPUTS
*     void *t_conf - pointer to cl_thread_settings_t struct of the thread
*
*  RESULT
*     void* - always nullptr
*
*  NOTES
*     MT-NOTE: commlib_to_tty is MT-safe ?
*
*  SEE ALSO
*******************************************************************************/
void* commlib_to_tty(void *t_conf)
{
   recv_message_t       recv_mess;
   dstring              err_msg = DSTRING_INIT;
   int                  ret = 0, do_exit = 0;

   DENTER(TOP_LAYER);
   thread_func_startup(t_conf);

   while (do_exit == 0) {
      /*
       * wait blocking for a message from commlib
       */
      recv_mess.cl_message = nullptr;
      recv_mess.data = nullptr;

      DPRINTF("commlib_to_tty: recv_message()\n");
      ret = comm_recv_message(g_comm_handle, &recv_mess, &err_msg);
      if (ret != COMM_RETVAL_OK) {
         /* check if we are still connected to anybody. */
         /* if not - exit. */
         DPRINTF("commlib_to_tty: error receiving message: %s\n", sge_dstring_get_string(&err_msg));
         if (comm_get_connection_count(g_comm_handle, &err_msg) == 0) {
            DPRINTF("commlib_to_tty: no endpoint found\n");
            do_exit = 1;
            continue;
         }
      }
      DPRINTF("commlib_to_tty: received a message\n");

      thread_testcancel(t_conf);

      if (received_signal == SIGHUP ||
          received_signal == SIGINT ||
          received_signal == SIGQUIT ||
          received_signal == SIGTERM) {
         /* If we receive one of these signals, we must terminate */
         DPRINTF("commlib_to_tty: shutting down because of signal %d\n", received_signal);
         // a message received together with the signal is not processed any more, but freed
         comm_free_message(&recv_mess, &err_msg);
         do_exit = 1;
         continue;
      }

      DPRINTF("'parsing' message\n");
      /*
       * 'parse' message
       * A 1 byte prefix tells us what kind of message it is.
       * See sge_ijs_comm.h for message types.
       */
      if (recv_mess.cl_message != nullptr) {
         char buf[100];
         switch (recv_mess.type) {
            case STDOUT_DATA_MSG:
               /* copy recv_mess.data to buf to append '\0' */
               if (DPRINTF_IS_ACTIVE) {
                  memcpy(buf, recv_mess.data, MIN(99, recv_mess.cl_message->message_length - 1));
                  buf[MIN(99, recv_mess.cl_message->message_length - 1)] = 0;
                  DPRINTF("commlib_to_tty: received stdout message, writing to tty.\n");
                  DPRINTF("commlib_to_tty: message is: %s\n", buf);
               }
/* TODO: If it's not possible to write all data to the tty, retry blocking
 *       until all data was written. The commlib must block then, too.
 */
               if (sge_writenbytes(STDOUT_FILENO, recv_mess.data,
                          (int)(recv_mess.cl_message->message_length-1))
                       != (int)(recv_mess.cl_message->message_length-1)) {
                  DPRINTF("commlib_to_tty: sge_writenbytes() error\n");
               }
               break;
            case STDERR_DATA_MSG:
               DPRINTF("commlib_to_tty: received stderr message, writing to tty.\n");
/* TODO: If it's not possible to write all data to the tty, retry blocking
 *       until all data was written. The commlib must block then, too.
 */
               if (sge_writenbytes(STDERR_FILENO, recv_mess.data,
                          (int)(recv_mess.cl_message->message_length-1))
                       != (int)(recv_mess.cl_message->message_length-1)) {
                  DPRINTF("commlib_to_tty: sge_writenbytes() error\n");
               }
               break;
            case WINDOW_SIZE_CTRL_MSG:
               /* control message */
               /* we don't expect a control message */
               DPRINTF(("commlib_to_tty: received window size message! "
                        "This was unexpected!\n"));
               break;
            case REGISTER_CTRL_MSG:
               /* control message */
               /* A client registered with us. The commlib write thread
                * will send the WINDOW_SIZE_CTRL_MSG
                * (and perhaps some data messages),  which is already in the
                * send_messages list of the connection, to the client.
                */
               DPRINTF("commlib_to_tty: received register message!\n");
               // CS-1759: When our local stdin is not a tty (e.g. file redirect or pipe),
               // the slave PTY's default ECHO would loop the shepherd's forwarded input back
               // into the job's output stream — every input byte appears twice in the job's
               // stdout (once as the line-discipline echo, once as the job's actual write).
               // Tell the shepherd to disable ECHO on the slave before SETTINGS_CTRL_MSG
               // triggers the child to start.  No-op on the shepherd side in pipe mode.
               // Backport of master commit 67fbbe5e7 (CS-1759 BF), scoped to V91.
               if (!isatty(STDIN_FILENO)) {
                  DPRINTF("commlib_to_tty: stdin not a tty — sending NOECHO_CTRL_MSG\n");
                  comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                                     (unsigned char *)" ", 1, NOECHO_CTRL_MSG, &err_msg);
               }
               /* Send the settings in response */
               snprintf(buf, sizeof(buf), "noshell = %d", g_noshell);
               ret = (int)comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                  (unsigned char*)buf, strlen(buf)+1, SETTINGS_CTRL_MSG, &err_msg);
               DPRINTF("commlib_to_tty: sent SETTINGS_CTRL_MSG, ret = %d\n", ret);
               // Wait for the messages to really have left commlib.
               comm_wait_for_all_messages_sent(g_comm_handle, &err_msg);
               // Now we can wake up the tty_to_commlib thread, and it can start reading from stdin.
               g_client_connected = true;
               wakeup_tty_to_commlib_thread("commlib_to_tty");
               break;
            case UNREGISTER_CTRL_MSG:
               /* control message */
               /* the client wants to quit, as this is the last message the client
                * sends, we can be sure to have received all messages from the
                * client. We answer with a UNREGISTER_RESPONSE_CTRL_MSG so
                * the client knows that it can quit now. We can quit, also.
                */
               DPRINTF("commlib_to_tty: received unregister message!\n");
               DPRINTF("commlib_to_tty: writing UNREGISTER_RESPONSE_CTRL_MSG\n");

               /* copy recv_mess.data to buf to append '\0' */
               memcpy(buf, recv_mess.data, MIN(99, recv_mess.cl_message->message_length - 1));
               buf[MIN(99, recv_mess.cl_message->message_length - 1)] = 0;

               /* the UNREGISTER_CTRL_MSG contains the exit status of the
                * qrsh_starter in case of qrsh <command> and the exit status
                * of the shell for qlogin/qrsh <no command>.
                * If the job was signalled, the exit code is 128+signal.
                */
               sscanf(buf, "%d", &g_exit_status);
               g_exit_status_received = true;
               comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                  (unsigned char*)" ", 1, UNREGISTER_RESPONSE_CTRL_MSG, &err_msg);

               DPRINTF("commlib_to_tty: received exit_status from shepherd: %d\n", g_exit_status);
               comm_wait_for_all_messages_sent(g_comm_handle, &err_msg);
               do_exit = 1;
#if 0
               cl_log_list_set_log_level(cl_com_get_log_list(), CL_LOG_OFF);
               cl_com_set_error_func(nullptr);
#endif
               break;
         }
      }
      comm_free_message(&recv_mess, &err_msg);
   }

   thread_func_cleanup(t_conf);
   DPRINTF("commlib_to_tty: exiting commlib_to_tty thread!\n");
   sge_dstring_free(&err_msg);
   DRETURN(nullptr);
}

/****** run_ijs_server() *******************************************************
*  NAME
*     run_ijs_server() -- The servers main loop
*
*  SYNOPSIS
*     int run_ijs_server(u_long32 job_id, int nostdin, int noshell,
*                        int is_rsh, int is_qlogin, int force_pty,
*                        int *p_exit_status)
*
*  FUNCTION
*     The main loop of the commlib server, handling the data transfer from
*     and to the client.
*
*  INPUTS
*     COMM_HANDLE *handle - Handle of the COMM server
*     u_long32 job_id    - SGE job id of this job
*     int nostdin        - The "-nostdin" switch
*     int noshell        - The "-noshell" switch
*     int is_rsh         - Is it a qrsh with commandline?
*     int is_qlogin      - Is it a qlogin or qrsh without commandline?
*     int suspend_remote - suspend_remote switch of qrsh
*     int force_pty      - The user forced use of pty by the "-pty yes" switch
*
*  OUTPUTS
*     int *p_exit_status - The exit status of qrsh_starter in case of
*                          "qrsh <command>" or the exit status of the shell in
*                          case of "qrsh <no command>"/"qlogin".
*                          If the job was signalled, the exit code is 128+signal.
*
*  RESULT
*     int - 0: Ok.
*           1: Invalid parameter
*           2: Log list not initialized
*           3: Error setting terminal mode
*           4: Can't create tty_to_commlib thread
*           5: Can't create commlib_to_tty thread
*           6: Error shutting down commlib connection
*           7: Error resetting terminal mode
*           8: Connection to the shepherd lost before the exit status was
*              received, *p_exit_status is set to 1
*
*  NOTES
*     MT-NOTE: run_ijs_server is not MT-safe
*******************************************************************************/
int run_ijs_server(COMM_HANDLE *handle, const char *remote_host,
                   u_long32 job_id,
                   int nostdin, int noshell,
                   int is_rsh, int is_qlogin, ternary_t force_pty,
                   ternary_t suspend_remote,
                   int *p_exit_status, dstring *p_err_msg)
{
   int               ret = 0, ret_val = 0;
   THREAD_HANDLE     *pthread_tty_to_commlib = nullptr;
   THREAD_HANDLE     *pthread_commlib_to_tty = nullptr;
   THREAD_LIB_HANDLE *thread_lib_handle = nullptr;
   cl_raw_list_t     *cl_com_log_list = nullptr;

   DENTER(TOP_LAYER);

   if (handle == nullptr || p_err_msg == nullptr || p_exit_status == nullptr || remote_host == nullptr) {
      return 1;
   }
   g_comm_handle = handle;
   g_hostname    = strdup(remote_host);
   g_exit_status = 0;
   g_exit_status_received = false;

   cl_com_log_list = cl_com_get_log_list();
   if (cl_com_log_list == nullptr) {
      return 2;
   }

   g_nostdin = nostdin;
   g_noshell = noshell;
   g_pid = getpid();
   g_is_rsh = is_rsh;

   if (suspend_remote == UNSET || suspend_remote == NO) {
      g_suspend_remote = 0;
   } else {
      g_suspend_remote = 1;
   }

   /*
    * qrsh without command and qlogin both have is_rsh == 0 and is_qlogin == 1
    * qrsh with command and qsh don't need to set terminal mode.
    * If the user requested a pty we also have to set terminal mode.
    * But only if stdout is still connected to a tty and not redirected
    * to a file or a pipe.
    */
   if (isatty(STDOUT_FILENO) == 1 &&
      ((force_pty == UNSET && is_rsh == 0 && is_qlogin == 1) || force_pty == YES)) {
      /*
       * Set this terminal to raw mode, just output everything, don't interpret
       * it. Let the pty on the client side interpret the characters.
       */
      ret = terminal_enter_raw_mode();
      if (ret != 0) {
         sge_dstring_sprintf(p_err_msg, "can't set terminal to raw mode: %s (%d)",
            strerror(ret), ret);
         return 3;
      } else {
        g_raw_mode_state = 1;
      }
   }

   // Create a pipe to wake up the tty_to_commlib thread we start below.
   // It needs to be woken up in two situations:
   // 1. It shall only start reading from stdin and sending this data once a client (sge_shepherd)
   //    connected and did the first protocol steps. It waits for this state by reading from the wakeup pipe.
   // 2. Once the client is connected the tty_to_commlib thread waits for data from stdin and on the wakeup pipe.
   //    This allows us to wake it up (for termination) when the client disconnected.
   if (pipe(g_wakeup_pipe) < 0) {
      DPRINTF("tty_to_commlib: pipe() failed: %s\n", strerror(errno));
      // @todo we should return here, no use to continue
   }

   /*
    * Setup thread list and create two worker threads
    */
   thread_init_lib(&thread_lib_handle);
   /*
    * From here on, we have to clean up the list in case of errors, this is
    * why we "goto cleanup" in case of error.
    */

   DPRINTF("creating worker threads\n");
   DPRINTF("creating tty_to_commlib thread\n");
   ret = create_thread(thread_lib_handle, &pthread_tty_to_commlib, cl_com_log_list,
      "tty_to_commlib thread", 1, tty_to_commlib);
   if (ret != CL_RETVAL_OK) {
      sge_dstring_sprintf(p_err_msg, "can't create tty_to_commlib thread: %s",
         cl_get_error_text(ret));
      ret_val = 4;
      goto cleanup;
   }

   DPRINTF("creating commlib_to_tty thread\n");
   ret = create_thread(thread_lib_handle, &pthread_commlib_to_tty, cl_com_log_list,
      "commlib_to_tty thread", 1, commlib_to_tty);
   if (ret != CL_RETVAL_OK) {
      sge_dstring_sprintf(p_err_msg, "can't create commlib_to_tty thread: %s",
         cl_get_error_text(ret));
      ret_val = 5;
      goto cleanup;
   }

   /*
    * From here on, the two worker threads are doing all the work.
    * This main thread is just waiting until the client closes the
    * connection to us, which causes the commlib_to_tty thread to
    * exit. Then it closes the tty_to_commlib thread, too, and
    * cleans up everything.
    */
   DPRINTF("waiting for end of commlib_to_tty thread\n");
   thread_join(pthread_commlib_to_tty);

   DPRINTF("shutting down tty_to_commlib thread\n");
   g_do_exit = true;
   thread_shutdown(pthread_tty_to_commlib);

   wakeup_tty_to_commlib_thread("run_ijs_server");

   DPRINTF("waiting for end of tty_to_commlib thread\n");
   thread_join(pthread_tty_to_commlib);
   DPRINTF("tty_to_commlib thread terminated\n");

   // remove both threads from the list, thread_cleanup_lib() frees only an empty list
   thread_delete_joined(thread_lib_handle, &pthread_commlib_to_tty);
   thread_delete_joined(thread_lib_handle, &pthread_tty_to_commlib);
cleanup:
   /*
    * Set our terminal back to 'unraw' mode. Should be done automatically
    * by OS on process end, but we want to be sure.
    */
   ret = terminal_leave_raw_mode();
   DPRINTF("terminal_leave_raw_mode() returned %s (%d)\n", strerror(ret), ret);
   if (ret != 0) {
      sge_dstring_sprintf(p_err_msg, "error resetting terminal mode: %s (%d)", strerror(ret), ret);
      ret_val = 7;
   }

   *p_exit_status = g_exit_status;
   // CS-3817: without the UNREGISTER_CTRL_MSG the exit status of the job is unknown, the
   // connection was lost before; this must not be reported as success
   if (!g_exit_status_received && ret_val == 0) {
      // first the important part, the caller prints the message with SFQ (100 characters)
      sge_dstring_sprintf(p_err_msg, MSG_QSH_EXITSTATUSUNKNOWN_S, g_hostname);
      *p_exit_status = 1;
      ret_val = 8;
   }

   thread_cleanup_lib(&thread_lib_handle);
   DRETURN(ret_val);
}

/**
 * @brief Start the commlib server for builtin interactive job support (qrsh/qlogin).
 *
 * Opens the commlib server endpoint used for the connection between the
 * interactive job's shepherd and the qrsh/qlogin command (stdin/stdout/stderr
 * forwarding). If @p port_range is non-empty the server binds to the first free
 * port found by scanning the range; while scanning, a busy candidate port is
 * expected and is not reported to the user as an error (see
 * comm_set_suppress_bind_errors()). If @p port_range is empty the OS assigns an
 * ephemeral port. On a successful scan the transient bind-error state is
 * cleared; if the whole range is exhausted a single clear error is reported via
 * @p p_err_msg.
 *
 * @param[in]  communication_framework commlib framework to use (e.g. TCP/TLS)
 * @param[in]  hostname  local hostname to bind/advertise
 * @param[in]  username  owner used for secured (CSP) communication; ignored otherwise
 * @param[in]  port_range optional RN_Type list of ports to bind to; nullptr/empty selects an OS-assigned port
 * @param[out] phandle   receives the initialized COMM server handle
 * @param[out] p_err_msg receives the error reason on failure
 * @return 0 on success, 1 if no connection could be opened, 2 if connection parameters could not be set
 *
 * @note MT-NOTE: start_ijs_server() is not MT safe.
 * @see run_ijs_server(), stop_ijs_server(), force_ijs_server_shutdown()
 */
int start_ijs_server(cl_framework_t communication_framework, const char *hostname,
                     const char* username, const lList *port_range,
                     COMM_HANDLE **phandle, dstring *p_err_msg)
{
   int  ret;
   int  ret_val   = 0;
   bool use_range = (port_range != nullptr && lGetNumberOfElem(port_range) > 0);

   DENTER(TOP_LAYER);
   DPRINTF("starting commlib server\n");

   if (!use_range) {
      // OS-assigned port
      ret = comm_open_connection(true, communication_framework, COMM_SERVER, 0, COMM_CLIENT,
                                 hostname, username, phandle, p_err_msg);
      if (ret != 0 || *phandle == nullptr) {
         ret_val = 1;
      }
   } else {
      // iterate through port_range; bind to first available port. A busy
      // candidate port is expected while scanning, so suppress the commlib's
      // per-attempt "can't bind socket" error (it is logged at DEBUG instead of
      // reaching the user). Only an exhausted range is a real error (CS-2358).
      bool found = false;
      comm_set_suppress_bind_errors(true);
      for (const lListElem *rep = lFirst(port_range); rep && !found; rep = lNext(rep)) {
         const uint32_t min  = lGetUlong(rep, RN_min);
         const uint32_t max  = lGetUlong(rep, RN_max);
         uint32_t step = lGetUlong(rep, RN_step);
         if (step == 0) {
            step = 1;
         }
         for (uint32_t candidate = min; candidate <= max && !found; candidate += step) {
            *phandle = nullptr;
            ret = comm_open_connection(true, communication_framework, COMM_SERVER,
                                       static_cast<int>(candidate), COMM_CLIENT,
                                       hostname, username, phandle, p_err_msg);
            if (ret == 0 && *phandle != nullptr) {
               found = true;
            }
         }
      }
      comm_set_suppress_bind_errors(false);
      if (found) {
         // a busy port was retried away; drop the transient bind-failure state
         comm_reset_application_error();
      } else {
         sge_dstring_sprintf(p_err_msg, "no free port found in configured port_range");
         ret_val = 1;
      }
   }

   if (ret_val == 0) {
      ret = comm_set_connection_param(*phandle, HEARD_FROM_TIMEOUT, 0, p_err_msg);
      if (ret != 0) {
         ret_val = 2;
      }
   }

   DRETURN(ret_val);
}

/****** sge_client_ijs/stop_ijs_server() ***************************************
*  NAME
*     stop_ijs_server() -- stops the commlib server for the builtin
*                          interactive job support
*
*  SYNOPSIS
*     int stop_ijs_server(COMM_HANDLE **phandle, dstring *p_err_msg)
*
*  FUNCTION
*     Stops the commlib server for the commlib connection between the shepherd
*     of the interactive job (qrsh/qlogin) and the qrsh/qlogin command.
*     Over this connectin the stdin/stdout/stderr input/output is transferred.
*
*  INPUTS
*     COMM_HANDLE **phandle - Pointer to the COMM server handle. Gets set to
*                             nullptr in this function.
*     dstring *p_err_msg    - Contains the error reason in case of error.
*
*  RESULT
*     int - 0: OK
*           1: Invalid Parameter: phandle = nullptr
*           2: General error shutting down the COMM server,
*              see p_err_msg for details
*
*  NOTES
*     MT-NOTE: stop_ijs_server() is not MT safe
*
*  SEE ALSO
*     sge_client_ijs/start_ijs_server()
*     sge_client_ijs/run_ijs_server()
*     sge_client_ijs/force_ijs_server_shutdown()
*******************************************************************************/
int stop_ijs_server(COMM_HANDLE **phandle, dstring *p_err_msg)
{
   int ret = 0;

   DENTER(TOP_LAYER);

   if (phandle == nullptr) {
      ret = 1;
   } else if (*phandle != nullptr) {
      cl_com_set_error_func(nullptr);
#if 0
      cl_log_list_set_log_level(cl_com_get_log_list(), CL_LOG_OFF);
#endif
      cl_com_ignore_timeouts(true);
      DPRINTF("shut down the connection from our side\n");
      ret = cl_commlib_shutdown_handle(*phandle, false);
      if (ret != CL_RETVAL_OK) {
         sge_dstring_sprintf(p_err_msg, "error shutting down the connection: %s",
            cl_get_error_text(ret));
         ret = 2;
      }
      *phandle = nullptr;
   }
   DRETURN(ret);
}

/****** sge_client_ijs/force_ijs_server_shutdown() *****************************
*  NAME
*     force_ijs_server_shutdown() -- forces the commlib server for the builtin
*                                    interactive job support to shut down
*
*  SYNOPSIS
*     int force_ijs_server_shutdown(COMM_HANDLE **phandle, const char
*     *this_component, dstring *p_err_msg)
*
*  FUNCTION
*     Forces the commlib server for the builtin interactive job support to shut
*     down immediately and ensures it is shut down.
*
*  INPUTS
*     COMM_HANDLE **phandle      - Handle of the COMM connection, gets set to
*                                  nullptr in this function.
*     const char *this_component - Name of this component.
*     dstring *p_err_msg         - Contains the error reason in case of error.
*
*  RESULT
*     int - 0: OK
*           1: Invalid parameter: phandle == nullptr or *phandle == nullptr
*           2: Can't shut down connection, see p_err_msg for details
*
*  NOTES
*     MT-NOTE: force_ijs_server_shutdown() is not MT safe
*
*  SEE ALSO
*     sge_client_ijs/start_ijs_server()
*     sge_client_ijs/run_ijs_server()
*     sge_client_ijs/stop_ijs_server_shutdown()
*******************************************************************************/
int force_ijs_server_shutdown(COMM_HANDLE **phandle,
                              const char *this_component,
                              dstring *p_err_msg)
{
   int     ret;

   DENTER(TOP_LAYER);

   if (phandle == nullptr || *phandle == nullptr) {
      sge_dstring_sprintf(p_err_msg, "invalid connection handle");
      DPRINTF("invalid connection handle - nothing to shut down\n");
      DRETURN(1);
   }

   DPRINTF("connection is still alive\n");

   /* This will remove the handle */
   ret = comm_shutdown_connection(*phandle, COMM_CLIENT, g_hostname, p_err_msg);
   sge_free(&g_hostname);
   if (ret != COMM_RETVAL_OK) {
      DPRINTF("comm_shutdown_connection() failed: %s (%d)\n", sge_dstring_get_string(p_err_msg), ret);
      ret = 2;
   } else {
      DPRINTF("successfully shut down the connection\n");
   }
   *phandle = nullptr;

   DRETURN(ret);
}

