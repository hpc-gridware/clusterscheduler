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

/** @file
 * @brief The client half of an interactive job's terminal traffic
 */

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <cctype>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <termios.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netdb.h>
#if defined(DARWIN)
#  include <sys/ttycom.h>
#  include <sys/ioctl.h>
#elif defined(FREEBSD) || defined(NETBSD)
#  include <sys/ioctl.h>
#endif

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_io.h"
#include "uti/sge_pty.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_Alloc.h"
#include "uti/ocs_strerror.h"
#include "uti/ocs_string_format.h"

#include "comm/ocs_CommTypes.h"
#include "comm/lists/ocs_Thread.h"
#include "comm/lists/ocs_ThreadList.h"

#include "sge_ijs_comm.h"
#include "sge_client_ijs.h"
#include "ijs/sge_ijs_lib.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "tom/ocs_Element.h"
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
static volatile bool g_escape_disconnect = false; ///< set by tty_to_commlib when escape+. is detected
static char g_escape_char = '~';                  ///< configurable IJS escape char; '\0' = disabled
static int g_keepalive_interval = 60;             ///< seconds between KEEPALIVE_MSGs; 0 = disabled
static int g_keepalive_count    = 3;              ///< max consecutive unanswered keepalives before disconnect
static std::atomic<int> g_keepalive_missed{0};    ///< consecutive unanswered keepalives (written from two threads)
static std::atomic<bool> g_keepalive_timeout{false}; ///< set by tty_to_commlib when the keepalive gave up (CS-3237)
/// Exit status of the client after a keepalive timeout, as ssh on a lost connection; `~.` keeps 0 (CS-3237)
static constexpr int IJS_KEEPALIVE_TIMEOUT_EXIT_STATUS = 255;

static const char *g_expected_reconnect_token = nullptr; ///< CS-2144: when non-null, commlib_to_tty
                                                          ///< expects RECONNECT_REQUEST_MSG (not REGISTER_CTRL_MSG)
                                                          ///< and validates the inbound token against this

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

/** @brief The signal a handler saw, or 0
 *
 * Read by the forwarding loop, which is the only place that may act on it.
 */
volatile sig_atomic_t received_signal = 0;

/* X11 forwarding state — set by run_ijs_server before worker threads start */
/** @brief How many X11 connections one interactive job may forward at once */
#define X11_MAX_CONNS 64
static bool             g_forward_x11 = false;         ///< true when -X was given
static std::string      g_x11_display;                 ///< client's DISPLAY (e.g. ":0.0"), set before threads start
static char             g_x11_cookie_hex[33] = "";     ///< real MIT-MAGIC-COOKIE-1, pre-fetched before threads start
static int              g_x11_fds[X11_MAX_CONNS];      ///< per-conn_id fd to real X server (-1 = unused); only
                                                       ///< tty_to_commlib closes it, it has the fd in its select()
static bool             g_x11_closing[X11_MAX_CONNS];  ///< per-conn_id: the shepherd closed its side, the fd is shut
                                                       ///< down and waits for tty_to_commlib to close it
static std::vector<int> g_x11_retired_fds;             ///< shut down fds whose conn_id was opened again, closed by
                                                       ///< tty_to_commlib before its next select()
static uint16_t         g_x11_gen[X11_MAX_CONNS];      ///< per-conn_id generation the shepherd gave the channel with
                                                       ///< X11_OPEN_MSG, see #X11_CHANNEL_HEADER_SIZE (CS-3406)
/// Most bytes from the job that the client keeps for one connection to the real X server which does not read them;
/// a connection that falls further behind is ended (CS-3432), as the shepherd does on its side (CS-3406)
static constexpr size_t X11_MAX_PENDING = 4 * 1024 * 1024;
static std::string      g_x11_pending[X11_MAX_CONNS];  ///< per-conn_id bytes not yet written to the X server;
                                                       ///< tty_to_commlib writes them when the socket can take them
static pthread_mutex_t  g_x11_mutex = PTHREAD_MUTEX_INITIALIZER;

#ifdef MSG_NOSIGNAL
/// send() flags for an X11 socket: never block, report a closed peer as EPIPE instead of SIGPIPE
static constexpr int X11_SEND_FLAGS = MSG_DONTWAIT | MSG_NOSIGNAL;
#else
/// send() flags for an X11 socket: never block; a closed peer is EPIPE as well, the client handles SIGPIPE
static constexpr int X11_SEND_FLAGS = MSG_DONTWAIT;
#endif

/**
 * @brief Write to the socket of an X server connection without blocking
 *
 * @param fd   the socket
 * @param data the bytes to write
 * @param len  number of bytes
 * @return number of bytes written, 0 if the socket takes no data now, -1 if the connection is broken
 */
static ssize_t x11_try_send(const int fd, const char *data, const size_t len) {
   ssize_t n = send(fd, data, len, X11_SEND_FLAGS);
   if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
      n = 0;
   }
   return n;
}

/**
 * @brief Hand data from the job to the real X server without blocking the receive thread
 *
 * commlib_to_tty receives the output of the job, the control messages and the X11 data of all channels. A
 * blocking write to an X server that does not read would stop all of them (CS-3432). So the data is written as
 * far as the socket takes it, the rest is queued in #g_x11_pending and written by tty_to_commlib once the socket
 * can take it. Data queued before is written first, the stream keeps its order. A connection with more than
 * #X11_MAX_PENDING bytes queued is shut down: tty_to_commlib then reads its end, closes it and tells the shepherd
 * with X11_CLOSE_MSG and the channel's generation.
 *
 * @param conn_id the channel; its connection must be open and not closing
 * @param data    the bytes for the X server
 * @param len     number of bytes
 * @return true if data was queued into an empty queue and tty_to_commlib must be woken up
 * @note MT-NOTE: to be called with #g_x11_mutex held
 */
static bool x11_queue_for_server(const int conn_id, const char *data, size_t len) {
   DENTER(TOP_LAYER);
   std::string &pending = g_x11_pending[conn_id];
   const int fd = g_x11_fds[conn_id];
   if (pending.empty()) {
      const ssize_t sent = x11_try_send(fd, data, len);
      if (sent < 0) {
         // the X server is gone; tty_to_commlib reads the end of the connection and closes it
         DRETURN(false);
      }
      data += sent;
      len -= static_cast<size_t>(sent);
   }
   if (len == 0) {
      DRETURN(false);
   }
   if (pending.size() + len > X11_MAX_PENDING) {
      DPRINTF("commlib_to_tty: X11 conn %d: the X server does not read, %zu bytes are queued, shutting the "
              "connection down\n", conn_id, pending.size());
      shutdown(fd, SHUT_RDWR);
      pending.clear();
      pending.shrink_to_fit();
      DRETURN(false);
   }
   const bool wake = pending.empty();
   pending.append(data, len);
   DRETURN(wake);
}

/**
 * @brief Write queued data to the X server as far as its socket takes it
 *
 * Called by tty_to_commlib when select() reports the socket writable, see x11_queue_for_server().
 *
 * @param conn_id the channel
 * @note MT-NOTE: to be called with #g_x11_mutex held
 */
static void x11_flush_to_server(const int conn_id) {
   std::string &pending = g_x11_pending[conn_id];
   if (pending.empty() || g_x11_fds[conn_id] < 0) {
      return;
   }
   const ssize_t sent = x11_try_send(g_x11_fds[conn_id], pending.data(), pending.size());
   if (sent < 0) {
      // broken connection, the read side ends it
      pending.clear();
   } else {
      pending.erase(0, static_cast<size_t>(sent));
   }
   if (pending.empty()) {
      pending.shrink_to_fit();
   }
}

/**
 * @brief Restore the terminal on exit()-based abnormal exits.
 *
 * Registered with atexit() after terminal_enter_raw_mode() succeeds.
 * Covers assert() failures, std::terminate(), and direct exit() calls.
 * terminal_leave_raw_mode() is idempotent, so a double-call with the normal
 * cleanup path in run_ijs_server() is harmless.
 * SIGKILL cannot be caught; this handler does not run in that case.
 */
static void atexit_leave_raw_mode() {
   terminal_leave_raw_mode();
}

/**
 * @brief Signal handler for SIGWINCH (window size changed).
 *
 * Sets a flag so the main loop in tty_to_commlib() sends the new window
 * size to the shepherd on the next iteration.
 *
 * @param sig Signal number (SIGWINCH).
 * @note MT-NOTE: not MT-safe; uses received_window_change_signal.
 */
static void window_change_handler(int sig) {
   /* Do not use DPRINTF in a signal handler! */
   received_window_change_signal = 1;
   signal(SIGWINCH, window_change_handler);
}

/**
 * @brief Signal handler for SIGPIPE (broken pipe).
 *
 * Sets a flag indicating that a broken pipe was detected.
 *
 * @param sig Signal number (SIGPIPE).
 */
static void broken_pipe_handler(int sig) {
   received_broken_pipe_signal = 1;
   signal(SIGPIPE, broken_pipe_handler);
}

/**
 * @brief Signal handler for quit signals (SIGHUP, SIGINT, SIGQUIT, SIGTERM, SIGTSTP, SIGCONT).
 *
 * Records the received signal and sets quit_pending so the worker threads
 * can detect it on the next loop iteration.  Terminal restoration is the
 * caller's responsibility — this handler deliberately does not call
 * terminal_leave_raw_mode() because tcsetattr() is not async-signal-safe.
 *
 * @param sig Signal number.
 */
void signal_handler(int sig) {
   received_signal = sig;
   quit_pending = 1;
}

/**
 * @brief Install all signal handlers for the IJS client.
 *
 * Installs signal_handler() for SIGHUP, SIGINT, SIGCONT, SIGQUIT, SIGTERM,
 * and SIGTSTP; window_change_handler() for SIGWINCH; and broken_pipe_handler()
 * for SIGPIPE.  Existing SIG_IGN dispositions are never overwritten, matching
 * the behaviour of rsh.
 */
void set_signal_handlers() {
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

   // SIGTSTP: handled in tty_to_commlib to suspend the client and restore the terminal.
   // Covers external "kill -TSTP"; Ctrl+Z in raw mode is detected as 0x1a in the data stream.
   sigaction(SIGTSTP, nullptr, &old_handler);
   if (old_handler.sa_handler != SIG_IGN) {
      new_handler.sa_handler = signal_handler;
      sigaddset(&new_handler.sa_mask, SIGTSTP);
      new_handler.sa_flags = SA_RESTART;
      sigaction(SIGTSTP, &new_handler, nullptr);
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

/**
 * @brief Send the new window size to the shepherd when SIGWINCH was received.
 *
 * Checks received_window_change_signal; if set, reads the current terminal
 * dimensions via TIOCGWINSZ and forwards them to the shepherd as a
 * WINDOW_SIZE_CTRL_MSG.  A dummy 60×80 message is sent when ioctl fails so
 * the protocol exchange is always completed.
 *
 * @param handle Commlib handle used to send the WINDOW_SIZE_CTRL_MSG.
 * @note MT-NOTE: MT-safe under a minor race — in the worst case the new
 *       window size is sent twice.
 * @see window_change_handler()
 */
static void client_check_window_change(COMM_HANDLE *handle) {
   DENTER(TOP_LAYER);

   struct winsize ws;
   char           buf[200];
   std::string    err_msg;

   if (received_window_change_signal) {
      /*
       * here we can have a race condition between the two working threads,
       * but it doesn't matter - in the worst case, the new window size gets
       * submitted two times.
       */
      received_window_change_signal = 0;
      // CS-2150: also fall back to the sane default when ioctl(TIOCGWINSZ) *succeeds* with
      // ws_row==0 || ws_col==0. Linux openpty() initialises winsize to {0,0,0,0}, so headless
      // invocations (Ansible, cron, CI runners) end up here with a zero-size pty even though
      // ioctl returned 0. Propagating those zeros lands a 0x0 pty on the job side via
      // TIOCSWINSZ, breaking any TUI app inside the session.
      if (ioctl(fileno(stdin), TIOCGWINSZ, &ws) >= 0 && ws.ws_row > 0 && ws.ws_col > 0) {
         DPRINTF("sending WINDOW_SIZE_CTRL_MSG with new window size: %d, %d, %d, %d to shepherd\n",
                 ws.ws_row, ws.ws_col, ws.ws_xpixel, ws.ws_ypixel);

         snprintf(buf, sizeof(buf), "WS %d %d %d %d", ws.ws_row, ws.ws_col, ws.ws_xpixel, ws.ws_ypixel);
         comm_write_message(handle, g_hostname, COMM_CLIENT, 1, (unsigned char*)buf, strlen(buf),
                            WINDOW_SIZE_CTRL_MSG, err_msg);
      } else {
         DPRINTF("client_check_windows_change: no usable winsize from ioctl (row=%d col=%d); "
                 "sending dummy WINDOW_SIZE_CTRL_MSG to fullfill protocol.\n",
                 ws.ws_row, ws.ws_col);
         snprintf(buf, sizeof(buf), "WS 60 80 480 640");
         comm_write_message(handle, g_hostname, COMM_CLIENT, 1, (unsigned char*)buf, strlen(buf),
                            WINDOW_SIZE_CTRL_MSG, err_msg);
      }
   }
   DRETURN_VOID;
}

/**
 * @brief Retrieve the MIT-MAGIC-COOKIE-1 for a DISPLAY.
 *
 * Runs "xauth list <display>" and parses the output to extract the
 * MIT-MAGIC-COOKIE-1.  The 32-character hex string is written into
 * @p cookie_hex.  Must be called in the main thread before worker threads
 * start to avoid popen()/waitpid() races with different SIGCHLD masks.
 *
 * @param display         X11 display string (e.g. ":0" or "host:10.0").
 * @param cookie_hex      Caller-supplied buffer; must be at least 33 bytes.
 * @param cookie_hex_size Size of @p cookie_hex in bytes.
 * @return true if a 32-character MIT-MAGIC-COOKIE-1 was found and written;
 *         false otherwise (xauth not installed, display not listed, or buffer
 *         too small).
 * @note MT-NOTE: not MT-safe (calls popen()).
 */
static bool x11_get_cookie(const char *display, char *cookie_hex, size_t cookie_hex_size) {
   DENTER(TOP_LAYER);

   std::string cmd;
   ocs::uti::sprintf_assign(cmd, "xauth list %s 2>/dev/null", display);
   FILE *fp = popen(cmd.c_str(), "r");
   if (!fp) {
      DRETURN(false);
   }

   // any line length (CS-3409): with the former 512 byte buffer a long display name split a line in two
   bool found = false;
   std::string line;
   while (ocs_read_raw_line(fp, line)) {
      const char *p = strstr(line.c_str(), "MIT-MAGIC-COOKIE-1");
      if (p != nullptr) {
         p += strlen("MIT-MAGIC-COOKIE-1");
         while (*p == ' ' || *p == '\t') {
            p++;
         }
         size_t n = 0;
         while (n < cookie_hex_size - 1 && isxdigit((unsigned char)p[n])) {
            cookie_hex[n] = p[n];
            n++;
         }
         cookie_hex[n] = '\0';
         if (n == 32) {
            found = true;
            break;
         }
      }
   }
   pclose(fp);
   DRETURN(found);
}

/**
 * @brief The display number of an X11 display string, after the colon
 *
 * The number is followed by an optional `.screen`. Strict since CS-3438: atoi() took "1x" as 1 and "x" as
 * display 0; the number is read as a prefix up to the dot and must be a whole number now.
 *
 * @param text the text after the colon, e.g. "0", "10.0"
 * @return the display number, -1 if there is none
 */
static int x11_display_number(const char *const text) {
   const std::string_view display{text};
   int number = -1;
   if (!ocs::uti::parse_number(display.substr(0, display.find('.')), number) || number < 0) {
      return -1;
   }
   return number;
}

/**
 * @brief Connect to the real X server identified by a display string.
 *
 * Supports both Unix-domain displays (":N[.S]" → /tmp/.X11-unix/XN) and
 * TCP displays ("host:N[.S]" → port 6000+N).  Called by the tty_to_commlib
 * thread when a new X11 connection arrives on the proxy socket (X11_OPEN_MSG
 * from the shepherd).
 *
 * @param display X11 display string, e.g. ":0", ":0.0", or "myhost:1.0".
 * @return Connected socket file descriptor, or -1 on failure.
 * @note MT-NOTE: MT-safe.
 */
static int x11_connect_to_server(const char *display) {
   DENTER(TOP_LAYER);

   int fd = -1;
   if (display[0] == ':') {
      // Unix domain socket: /tmp/.X11-unix/XN
      const int display_num = x11_display_number(display + 1);
      if (display_num < 0) {
         DRETURN(-1);
      }
      struct sockaddr_un addr{};
      memset(&addr, 0, sizeof(addr));
      addr.sun_family = AF_UNIX;
      snprintf(addr.sun_path, sizeof(addr.sun_path), "/tmp/.X11-unix/X%d", display_num);
      fd = socket(AF_UNIX, SOCK_STREAM, 0);
      if (fd >= 0 && connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
         close(fd);
         fd = -1;
      }
   } else {
      // TCP: host:N[.S] → port 6000+N
      const char *colon = strrchr(display, ':');
      if (colon != nullptr) {
         const auto host_len = static_cast<std::size_t>(colon - display);
         // an empty host part or one of 256 bytes and more means the local host, as with the fixed buffer before
         const std::string host = host_len > 0 && host_len < 256 ? std::string(display, host_len)
                                                                 : std::string("localhost");
         const int display_num = x11_display_number(colon + 1);
         if (display_num < 0) {
            DRETURN(-1);
         }
         char port_str[16];
         snprintf(port_str, sizeof(port_str), "%d", 6000 + display_num);
         struct addrinfo hints, *res = nullptr;
         memset(&hints, 0, sizeof(hints));
         hints.ai_family   = AF_UNSPEC;
         hints.ai_socktype = SOCK_STREAM;
         if (getaddrinfo(host.c_str(), port_str, &hints, &res) == 0 && res != nullptr) {
            fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
            if (fd >= 0 && connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
               close(fd);
               fd = -1;
            }
            freeaddrinfo(res);
         }
      }
   }
   DRETURN(fd);
}

/**
 * @brief Write a byte to the wakeup pipe to unblock tty_to_commlib's select().
 *
 * Used in two situations: once to signal that the shepherd has connected and
 * the thread may start reading stdin (REGISTER_CTRL_MSG path), and again when
 * g_do_exit is set by run_ijs_server() to trigger clean shutdown.
 *
 * @param source Caller name used in DPRINTF messages.
 */
static void
wakeup_tty_to_commlib_thread(const char *source) {
   DENTER(TOP_LAYER);

   // write a byte into the wakeup pipe to wake up the tty_to_commlib thread
   if (g_wakeup_pipe[1] != -1) {
      DPRINTF("%s: writing wakeup byte to pipe\n", source);
      if (write(g_wakeup_pipe[1], "x", 1) < 0) {
         DPRINTF("%s: write() to wakeup pipe failed: %s\n", source, ocs_strerror(errno));
      }
   } else {
      DPRINTF("%s: g_wakeup_pipe[1] is -1, not writing wakeup byte\n", source);
   }

   DRETURN_VOID;
}

// Action codes returned by tty_escape_process() via *p_action.
static constexpr int ESC_NONE          = 0; ///< no escape action; forward normally
static constexpr int ESC_DISCONNECT    = 1; ///< E.  — disconnect and end job
static constexpr int ESC_LOCAL_SUSPEND = 2; ///< E^Z — suspend client only (job keeps running)
static constexpr int ESC_HELP          = 3; ///< E?  — print escape help to local terminal

/**
 * @brief Filter SSH-style escape sequences from a TTY input buffer.
 *
 * Scans buf[0..len-1] byte by byte. escape_char is only treated as the escape
 * character when it immediately follows a newline/CR or at session start.
 * Recognised sequences (E = escape_char):
 *   E.   disconnect (ESC_DISCONNECT)
 *   E^Z  local suspend only — no commlib messages (ESC_LOCAL_SUSPEND)
 *   E?   print escape help to local terminal (ESC_HELP)
 *   EE   send literal E (forwarded, no action)
 *   EX   unrecognised: forward E and X unchanged (no action)
 *
 * When escape_char == '\0', all bytes are forwarded unmodified (disabled).
 * Modifies buf in-place; returns the number of bytes to forward.
 * *p_at_line_start and *p_pending_escape must be preserved across calls.
 *
 * @param buf              Input/output buffer (modified in-place).
 * @param len              Number of valid bytes in buf.
 * @param escape_char      Configured escape character; '\0' disables processing.
 * @param p_at_line_start  In/out: true when prev forwarded byte was '\n'/'\r' or session start.
 * @param p_pending_escape In/out: true when escape_char is pending at line start.
 * @param p_action         Out: ESC_* constant; ESC_NONE if no escape action was taken.
 * @return                 Number of bytes to forward from buf.
 */
static int tty_escape_process(unsigned char *buf, int len, unsigned char escape_char,
                              bool *p_at_line_start, bool *p_pending_escape,
                              int *p_action) {
   *p_action = ESC_NONE;
   if (escape_char == '\0') {
      return len;
   }
   int out = 0;
   for (int i = 0; i < len; i++) {
      unsigned char c = buf[i];
      if (*p_pending_escape) {
         *p_pending_escape = false;
         if (c == '.') {
            *p_action = ESC_DISCONNECT;
            return out;
         } else if (c == '\x1a') {
            *p_action = ESC_LOCAL_SUSPEND;
            return out;
         } else if (c == '?') {
            *p_action = ESC_HELP;
            return out;
         } else if (c == escape_char) {
            buf[out++] = escape_char;        // EE -> forward single escape char
            *p_at_line_start = false;
         } else {
            buf[out++] = escape_char;        // unrecognised EX -> forward both bytes
            buf[out++] = c;
            *p_at_line_start = (c == '\n' || c == '\r');
         }
      } else if (*p_at_line_start && c == escape_char) {
         *p_pending_escape = true;           // hold escape char; next byte decides
         *p_at_line_start = false;
      } else {
         buf[out++] = c;
         *p_at_line_start = (c == '\n' || c == '\r');
      }
   }
   return out;
}

/**
 * @brief Suspend the IJS client and optionally the remote job.
 *
 * Restores the local terminal to cooked mode, stops the client process with
 * SIGTSTP (using the default action so the process is actually stopped), and
 * re-enters raw mode when the user types fg.
 *
 * SUSPEND_CTRL_MSG is sent to the shepherd only when g_suspend_remote is set
 * (explicit SIGSTOP on the remote job, in addition to any PTY SIGTSTP already
 * delivered).  UNSUSPEND_CTRL_MSG is always sent on resume so the remote job
 * receives SIGCONT regardless of how it was stopped — SIGCONT to a running
 * process is a no-op, so sending it unconditionally is safe.
 *
 * @param err_msg    receives the commlib error text, if any.
 * @return           true if raw mode was re-entered successfully on resume;
 *                   false if the I/O loop should exit.
 */
static bool tty_suspend_client(std::string &err_msg) {
   DENTER(TOP_LAYER);
   // optionally request explicit SIGSTOP on the remote job via shepherd
   if (g_suspend_remote) {
      comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                         (unsigned char *)" ", 1, SUSPEND_CTRL_MSG, err_msg);
      comm_wait_for_all_messages_sent(g_comm_handle, err_msg);
   }
   terminal_leave_raw_mode();
   // Temporarily reset SIGTSTP to SIG_DFL so raise() actually stops the process.
   // Save the current handler so we can restore it after resuming.
   struct sigaction old_tstp{}, def_tstp{};
   def_tstp.sa_handler = SIG_DFL;
   sigaction(SIGTSTP, &def_tstp, &old_tstp);
   raise(SIGTSTP);
   // Execution resumes here after fg / SIGCONT.
   // Clear the SIGCONT that woke us; handled here, not by the SIGCONT check.
   received_signal = 0;
   sigaction(SIGTSTP, &old_tstp, nullptr);
   // always send UNSUSPEND_CTRL_MSG to resume the remote job
   comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                      (unsigned char *)" ", 1, UNSUSPEND_CTRL_MSG, err_msg);
   comm_wait_for_all_messages_sent(g_comm_handle, err_msg);
   if (terminal_enter_raw_mode() != 0) {
      DPRINTF("tty_suspend_client: couldn't re-enter raw mode after resume\n");
      DRETURN(false);
   }
   DRETURN(true);
}

/**
 * @brief Suspend the IJS client locally without touching the remote job.
 *
 * Implements the ~^Z escape: restores the local terminal to cooked mode and
 * stops the client process with SIGTSTP so the user gets their local shell back.
 * On fg/SIGCONT the client re-enters raw mode and the session continues.
 * Unlike tty_suspend_client(), no SUSPEND_CTRL_MSG or UNSUSPEND_CTRL_MSG is sent
 * to the shepherd — the remote job keeps running throughout.
 *
 * @return true if raw mode was re-entered successfully; false if the loop should exit.
 */
static bool tty_local_suspend_client() {
   DENTER(TOP_LAYER);
   terminal_leave_raw_mode();
   struct sigaction old_tstp{}, def_tstp{};
   def_tstp.sa_handler = SIG_DFL;
   sigaction(SIGTSTP, &def_tstp, &old_tstp);
   raise(SIGTSTP);
   // Execution resumes here after fg / SIGCONT.
   received_signal = 0;
   sigaction(SIGTSTP, &old_tstp, nullptr);
   if (terminal_enter_raw_mode() != 0) {
      DPRINTF("tty_local_suspend_client: couldn't re-enter raw mode after resume\n");
      DRETURN(false);
   }
   DRETURN(true);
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
 * @brief Entry point and main loop of the tty_to_commlib thread.
 *
 * Reads data from the local terminal (stdin) and forwards it to the commlib
 * connection to the shepherd.  Escape sequences are filtered via
 * tty_escape_process() before forwarding: ESC_DISCONNECT exits immediately,
 * ESC_LOCAL_SUSPEND suspends the client without touching the remote job, and
 * ESC_HELP prints the escape reference to stdout.  Also relays data from local
 * X11 connections back to the shepherd when X11 forwarding is active, and
 * writes the data that commlib_to_tty queued for an X server once its socket
 * can take it (CS-3432). This thread alone closes the X11 connections, because
 * it has them in its select() (CS-3404); commlib_to_tty only shuts one down.
 * When the keepalive gives up, it restores the terminal, sets g_keepalive_timeout
 * and ends the session like a `~.` disconnect (CS-3237).
 *
 * @param t_conf Pointer to ocs::comm::Thread struct of the thread.
 * @return Always nullptr.
 * @note MT-NOTE: MT-safe.
 */
void *tty_to_commlib(void *t_conf) {
   DENTER(TOP_LAYER);

   char pbuf[BUFSIZE];
   // @todo err_msg is passed into / filled into in several functions, but it is never output anywhere
   std::string err_msg;
   // the terminal input of one round for suspend_handler(); kept across rounds so its capacity is reused
   std::string dbuf;

   static_cast<ocs::comm::Thread *>(t_conf)->announce_startup();

   /*
    * allocate working buffer
    */
   bool do_exit = false;
   bool at_line_start = true;   // true at session start; reset after each '\n' or '\r'
   bool pending_escape = false; // true when escape_char at line start is pending next char
   time_t last_data_time = time(nullptr);  // idle timer for keepalive probes
   while (!do_exit) {
      // This thread should only start its processing once the commlib_to_tty thread received a
      // REGISTER_CTRL_MSG from the sge_shepherd and replied to it
      // We wait on the wakeup_pipe for a byte sent from the commlib_to_tty thread.
      fd_set read_fds;
      fd_set write_fds;
      FD_ZERO(&read_fds);
      FD_ZERO(&write_fds);
      if (g_nostdin == 0 && g_client_connected && client_may_read_stdin()) {
         /* wait for input on tty - but only while we own the terminal, otherwise
          * a background read() would raise SIGTTIN and stop the whole client */
         FD_SET(STDIN_FILENO, &read_fds);
      }
      if (g_wakeup_pipe[0] != -1) {
         /* wait for input on wakeup pipe */
         FD_SET(g_wakeup_pipe[0], &read_fds);
      }

      // Snapshot X11 fds and add them to the fd_set so data from X clients reaches the job.
      int local_x11_fds[X11_MAX_CONNS];
      bool local_x11_pending[X11_MAX_CONNS] = {};
      int fd_max = std::max(STDIN_FILENO, g_wakeup_pipe[0]);
      if (g_forward_x11) {
         {
            ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
            // CS-3404: no select() of this thread has them any more
            for (const int retired_fd : g_x11_retired_fds) {
               close(retired_fd);
            }
            g_x11_retired_fds.clear();
            memcpy(local_x11_fds, g_x11_fds, sizeof(local_x11_fds));
            for (int xi = 0; xi < X11_MAX_CONNS; xi++) {
               local_x11_pending[xi] = !g_x11_pending[xi].empty();
            }
         }
         for (int xi = 0; xi < X11_MAX_CONNS; xi++) {
            if (local_x11_fds[xi] >= 0) {
               FD_SET(local_x11_fds[xi], &read_fds);
               // CS-3432: queued data for the X server is written once the socket can take it
               if (local_x11_pending[xi]) {
                  FD_SET(local_x11_fds[xi], &write_fds);
               }
               if (local_x11_fds[xi] > fd_max) {
                  fd_max = local_x11_fds[xi];
               }
            }
         }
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

      // External SIGTSTP (e.g. kill -TSTP): suspend the client and resume when fg is typed.
      // Ctrl+Z from the keyboard is detected as 0x1a in the data stream (see below).
      if (received_signal == SIGTSTP) {
         received_signal = 0;
         if (!tty_suspend_client(err_msg)) {
            do_exit = true;
            continue;
         }
      }

      DPRINTF("tty_to_commlib: Waiting in select() for data\n");
      int ret = select(fd_max + 1, &read_fds, &write_fds, nullptr, &timeout);
      DPRINTF("tty_to_commlib: select returned %d\n", ret);

      static_cast<ocs::comm::Thread *>(t_conf)->test_cancel();

      // Check for window changed events and send them to the client - but only if a client is connected.
      if (g_client_connected) {
         client_check_window_change(g_comm_handle);
      }

      if (received_signal == SIGHUP ||
          received_signal == SIGINT ||
          received_signal == SIGQUIT ||
          received_signal == SIGTERM) {
         // Restore terminal immediately so the user is not left in raw mode
         // while run_ijs_server waits for a blocked commlib_to_tty thread (CS-982).
         // terminal_leave_raw_mode() is idempotent; the cleanup block in
         // run_ijs_server calls it again, which becomes a no-op.
         terminal_leave_raw_mode();
         do_exit = true;
         continue;
      }

      // Send a keepalive probe when the session has been idle for g_keepalive_interval seconds.
      if (g_keepalive_interval > 0 && g_client_connected) {
         time_t now = time(nullptr);
         if (now - last_data_time >= g_keepalive_interval) {
            unsigned char kbuf[1] = {0};
            comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                               kbuf, 1, KEEPALIVE_MSG, err_msg);
            // no comm_wait_for_all_messages_sent — do not block the probe loop
            last_data_time = now;
            if (++g_keepalive_missed > g_keepalive_count) {
               constexpr char dead_msg[] =
                  "\r\n[session timed out: no keepalive response from remote host]\r\n";
               sge_writenbytes(STDOUT_FILENO, dead_msg, sizeof(dead_msg) - 1);
               terminal_leave_raw_mode();
               // the client then exits with IJS_KEEPALIVE_TIMEOUT_EXIT_STATUS, a ~. with 0 (CS-3237)
               g_keepalive_timeout = true;
               // Signal commlib_to_tty to exit so run_ijs_server can unblock its join.
               g_escape_disconnect = true;
               do_exit = true;
               continue;
            }
         }
      }

      if (ret > 0) {
         dbuf.clear();

         if (g_nostdin == 1) {
            /* We should never get here if STDIN is closed */
            DPRINTF("tty_to_commlib: STDIN ready to read while it should be closed!!!\n");
         }
         if (FD_ISSET(STDIN_FILENO, &read_fds)) {
            DPRINTF("tty_to_commlib: trying to read() from stdin\n");
            int nread = read(STDIN_FILENO, pbuf, BUFSIZE - 1);
            // read() returns -1 on an error, terminating at pbuf[nread] then wrote in front of the buffer
            if (nread >= 0) {
               pbuf[nread] = '\0';
               dbuf.append(pbuf);
            }
            DPRINTF("tty_to_commlib: nread = %d\n", nread);

            if (nread < 0 && (errno == EINTR || errno == EAGAIN)) {
               DPRINTF("tty_to_commlib: EINTR or EAGAIN\n");
               /* do nothing */
            } else if (nread <= 0) {
               do_exit = true;
            } else {
               // filter escape sequences before forwarding to the remote shell
               int escape_action = ESC_NONE;
               int nforward = tty_escape_process(
                  (unsigned char *)pbuf, nread, (unsigned char)g_escape_char,
                  &at_line_start, &pending_escape, &escape_action);
               if (escape_action == ESC_DISCONNECT) {
                  // E. detected: restore terminal immediately so the user gets their shell back
                  constexpr char disconnect_msg[] = "\r\n~.\r\n";
                  sge_writenbytes(STDOUT_FILENO, disconnect_msg, sizeof(disconnect_msg) - 1);
                  terminal_leave_raw_mode();
                  g_escape_disconnect = true;
                  do_exit = true;
               } else if (escape_action == ESC_LOCAL_SUSPEND) {
                  // E^Z: suspend client locally; remote job keeps running (no commlib messages)
                  if (!tty_local_suspend_client()) {
                     do_exit = true;
                  }
               } else if (escape_action == ESC_HELP) {
                  // E?: print escape help to the local terminal; do not forward anything
                  char e = g_escape_char;
                  std::string help_msg;
                  ocs::uti::sprintf_assign(help_msg,
                     "\r\n%c. - terminate session\r\n"
                     "%c^Z - suspend client locally (job keeps running)\r\n"
                     "%c?  - this message\r\n"
                     "%c%c  - send literal %c\r\n",
                     e, e, e, e, e, e);
                  sge_writenbytes(STDOUT_FILENO, help_msg.c_str(), static_cast<int>(help_msg.size()));
               } else if (nforward > 0) {
                  DPRINTF("tty_to_commlib: writing to commlib: %d bytes\n", nforward);
                  if (suspend_handler(g_comm_handle, g_hostname, g_is_rsh, g_suspend_remote, g_pid, dbuf) == 1) {
                     if (comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1, (unsigned char *)pbuf,
                                            static_cast<unsigned long>(nforward), STDIN_DATA_MSG, err_msg) !=
                         static_cast<unsigned long>(nforward)) {
                        DPRINTF("tty_to_commlib: couldn't write all data\n");
                     } else {
                        DPRINTF("tty_to_commlib: data successfully written\n");
                     }
                  }
                  comm_wait_for_all_messages_sent(g_comm_handle, err_msg);
                  // Data flowing means the connection is alive; reset keepalive state.
                  last_data_time = time(nullptr);
                  g_keepalive_missed = 0;
                  // Ctrl+Z (0x1a) was forwarded to the remote PTY; the remote PTY's ISIG
                  // delivers SIGTSTP to the remote job. Now also suspend the client so the
                  // user gets their local shell back. On fg, UNSUSPEND_CTRL_MSG resumes the job.
                  if (memchr(pbuf, '\x1a', static_cast<size_t>(nforward)) != nullptr) {
                     if (!tty_suspend_client(err_msg)) {
                        do_exit = true;
                     }
                  }
               }
            }
         } else if (FD_ISSET(g_wakeup_pipe[0], &read_fds)) {
            // Drain the byte written by wakeup_tty_to_commlib_thread() so that select()
            // does not keep returning immediately. Two callers write to this pipe:
            //   1. commlib_to_tty (~line 625) when shepherd completes the REGISTER handshake
            //      — g_client_connected is set but g_do_exit is still false at that point
            //   2. run_ijs_server (~line 821) when it sets g_do_exit = true for shutdown
            //   3. commlib_to_tty when a new X11 connection was opened (X11_OPEN_MSG)
            //   4. commlib_to_tty when it queued data for an X server (CS-3432)
            // all bytes there are are read, the pipe is ready, so read() does not block
            char wakeup_bytes[64];
            if (read(g_wakeup_pipe[0], wakeup_bytes, sizeof(wakeup_bytes)) < 0) {
               DPRINTF("tty_to_commlib: read() from wakeup pipe failed: %s\n", ocs_strerror(errno));
            }
            DPRINTF("tty_to_commlib: wakeup pipe was triggered\n");
            if (g_do_exit) {
               DPRINTF("tty_to_commlib: exit was requested\n");
               do_exit = true;
            }
         }

         // CS-3432: write queued data to the X servers that can take it
         if (g_forward_x11) {
            for (int xi = 0; xi < X11_MAX_CONNS; xi++) {
               if (local_x11_fds[xi] >= 0 && FD_ISSET(local_x11_fds[xi], &write_fds)) {
                  ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                  if (g_x11_fds[xi] == local_x11_fds[xi]) {
                     x11_flush_to_server(xi);
                  }
               }
            }
         }

         // relay data from X11 connections (real X server) back to shepherd
         if (g_forward_x11) {
            static char x11_buf[X11_CHANNEL_HEADER_SIZE + BUFSIZE];
            for (int xi = 0; xi < X11_MAX_CONNS && !do_exit; xi++) {
               if (local_x11_fds[xi] >= 0 && FD_ISSET(local_x11_fds[xi], &read_fds)) {
                  int nread = read(local_x11_fds[xi], x11_buf + X11_CHANNEL_HEADER_SIZE, BUFSIZE - 1);
                  if (nread <= 0) {
                     // CS-3404: this thread alone closes the fd, it has it in its select(); commlib_to_tty only
                     // shuts it down when the shepherd closed its side, and then the shepherd needs no X11_CLOSE_MSG
                     bool closed_by_shepherd = true;
                     uint16_t generation = 0;
                     {
                        ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                        if (g_x11_fds[xi] == local_x11_fds[xi]) {
                           closed_by_shepherd = g_x11_closing[xi];
                           generation = g_x11_gen[xi];
                           close(g_x11_fds[xi]);
                           g_x11_fds[xi] = -1;
                           g_x11_closing[xi] = false;
                           g_x11_pending[xi].clear();
                           g_x11_pending[xi].shrink_to_fit();
                        }
                     }
                     if (!closed_by_shepherd) {
                        // X server closed this connection
                        DPRINTF("tty_to_commlib: X11 conn %d closed by X server\n", xi);
                        ocs_ijs_x11_put_channel(x11_buf, xi, generation);
                        comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                                           (unsigned char *)x11_buf, X11_CHANNEL_HEADER_SIZE, X11_CLOSE_MSG,
                                           err_msg);
                     }
                  } else {
                     // CS-3404: data still buffered after the shepherd closed its side is dropped, the shepherd
                     // no longer knows the conn_id and may give it to a new connection; so is data of a retired fd
                     bool closing;
                     uint16_t generation;
                     {
                        ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                        closing = g_x11_closing[xi] || g_x11_fds[xi] != local_x11_fds[xi];
                        generation = g_x11_gen[xi];
                     }
                     if (closing) {
                        continue;
                     }
                     // relay X11 data to shepherd
                     ocs_ijs_x11_put_channel(x11_buf, xi, generation);
                     DPRINTF("tty_to_commlib: relaying %d bytes from X11 conn %d\n", nread, xi);
                     comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                                        (unsigned char *)x11_buf,
                                        static_cast<unsigned long>(nread) + X11_CHANNEL_HEADER_SIZE,
                                        X11_DATA_MSG, err_msg);
                  }
               }
            }
         }
      } else {
         /*
          * We got either a select timeout or a select error. In both cases,
          * it's a good chance to check if our client is still alive.
          */
         DPRINTF("tty_to_commlib: Checking if client is still alive\n");
         if (comm_get_connection_count(g_comm_handle) == 0) {
            DPRINTF("tty_to_commlib: Client is not alive! -> exiting.\n");
            do_exit = true;
         } else {
            DPRINTF("tty_to_commlib: Client is still alive\n");
         }
      }
   } /* while (!do_exit) */

   /* Send STDIN_CLOSE_MSG to the shepherd. That causes the shepherd to close its filedescriptor, also. */
   //
   // CS-2155: when ~. was used, skip the clean STDIN_CLOSE_MSG so the shepherd sees an
   // abnormal disconnect (send_buf failure) and falls into the reconnect grace period
   // when ijs_reconnect_timeout > 0. Without this gate, ~. is indistinguishable from
   // typing `exit` at the shell — both deliver a clean EOF to the job, the login shell
   // exits, and the job ends, defeating the reconnect feature for its most natural
   // entry point. With ijs_reconnect_timeout=0 the historical behaviour is preserved:
   // the shepherd still kills the job when the connection drops (just via SIGKILL after
   // the connection loss instead of via shell-EOF — invisible to the user).
   if (!g_escape_disconnect) {
      if (comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1, (unsigned char *) " ",
                         1, STDIN_CLOSE_MSG, err_msg) != 1) {
         DPRINTF("tty_to_commlib: couldn't write STDIN_CLOSE_MSG\n");
      } else {
         DPRINTF("tty_to_commlib: STDIN_CLOSE_MSG successfully written\n");
      }
   } else {
      DPRINTF("tty_to_commlib: ~. detected — skipping STDIN_CLOSE_MSG so the shepherd "
              "treats this as an abnormal disconnect (reconnect grace path)\n");
   }

   /* clean up */
   static_cast<ocs::comm::Thread *>(t_conf)->announce_exit();

   DPRINTF("tty_to_commlib: exiting tty_to_commlib thread!\n");
   DRETURN(nullptr);
}

/**
 * @brief Entry point and main loop of the commlib_to_tty thread.
 *
 * Reads data from the commlib and writes it to the tty (stdout/stderr of the
 * job).  Also handles X11 forwarding: on REGISTER_CTRL_MSG it sends the
 * pre-fetched MIT-MAGIC-COOKIE-1 to the shepherd (X11_AUTH_MSG); on
 * X11_OPEN_MSG it connects to the real X server and registers the channel; on
 * X11_DATA_MSG it forwards X protocol bytes to the appropriate channel without
 * blocking, see x11_queue_for_server() (CS-3432); on
 * X11_CLOSE_MSG it shuts the corresponding X11 connection down, tty_to_commlib
 * then closes it (CS-3404).
 *
 * @param t_conf Pointer to ocs::comm::Thread struct of the thread.
 * @return Always nullptr.
 * @note MT-NOTE: MT-safe.
 */
void *commlib_to_tty(void *t_conf) {
   DENTER(TOP_LAYER);

   recv_message_t       recv_mess;
   std::string          err_msg;
   int                  ret = 0, do_exit = 0;

   static_cast<ocs::comm::Thread *>(t_conf)->announce_startup();

   while (do_exit == 0) {
      // Wait for a message. The wait is not unbounded: comm_open_connection() sets the synchronous receive
      // timeout of the handle to 1 s, so the call returns at least once per second and the checks below -
      // g_escape_disconnect after ~. or a keepalive timeout of tty_to_commlib, a terminating signal - are reached
      // also while the peer is silent with the connection open (CS-3237).
      recv_mess.cl_message = nullptr;
      recv_mess.data = nullptr;

      DPRINTF("commlib_to_tty: recv_message()\n");
      ret = comm_recv_message(g_comm_handle, &recv_mess, err_msg);
      if (ret != COMM_RETVAL_OK) {
         /* check if we are still connected to anybody. */
         /* if not - exit. */
         DPRINTF("commlib_to_tty: error receiving message: %s\n", err_msg.c_str());
         if (comm_get_connection_count(g_comm_handle) == 0) {
            DPRINTF("commlib_to_tty: no endpoint found\n");
            do_exit = 1;
            continue;
         }
      }
      DPRINTF("commlib_to_tty: received a message\n");

      static_cast<ocs::comm::Thread *>(t_conf)->test_cancel();

      // exit if tty_to_commlib triggered an escape disconnect
      if (g_escape_disconnect) {
         DPRINTF("commlib_to_tty: escape disconnect requested, exiting\n");
         do_exit = 1;
         continue;
      }

      if (received_signal == SIGHUP ||
          received_signal == SIGINT ||
          received_signal == SIGQUIT ||
          received_signal == SIGTERM) {
         /* If we receive one of these signals, we must terminate */
         DPRINTF("commlib_to_tty: shutting down because of signal %d\n", static_cast<int>(received_signal));
         // a message received together with the signal is not processed any more, but freed
         comm_free_message(&recv_mess, err_msg);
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
                  memcpy(buf, recv_mess.data, std::min(99ul, recv_mess.cl_message->message_length - 1));
                  buf[std::min(99ul, recv_mess.cl_message->message_length - 1)] = 0;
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
               // Before sending SETTINGS_CTRL_MSG, send X11_AUTH_MSG if X11 forwarding is
               // requested. TCP ordering guarantees that the shepherd receives X11_AUTH_MSG
               // first and sets up the X11 proxy display before processing SETTINGS_CTRL_MSG.
               // The cookie was pre-fetched in run_ijs_server() before threads started.
               if (g_forward_x11 && g_x11_cookie_hex[0] != '\0') {
                  DPRINTF("commlib_to_tty: sending X11_AUTH_MSG\n");
                  comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                                     (unsigned char *)g_x11_cookie_hex, strlen(g_x11_cookie_hex) + 1,
                                     X11_AUTH_MSG, err_msg);
               }
               // CS-1759: When our local stdin is not a tty (e.g. file redirect or pipe),
               // the slave PTY's default ECHO would loop the shepherd's forwarded input back
               // into the job's output stream — every input byte appears twice in the job's
               // stdout (once as the line-discipline echo, once as the job's actual write).
               // Tell the shepherd to disable ECHO on the slave before SETTINGS_CTRL_MSG
               // triggers the child to start.  No-op on the shepherd side in pipe mode.
               if (!isatty(STDIN_FILENO)) {
                  DPRINTF("commlib_to_tty: stdin not a tty — sending NOECHO_CTRL_MSG\n");
                  comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                                     (unsigned char *)" ", 1, NOECHO_CTRL_MSG, err_msg);
               }
               /* Send the settings in response */
               snprintf(buf, sizeof(buf), "noshell = %d", g_noshell);
               ret = (int)comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                  (unsigned char*)buf, strlen(buf)+1, SETTINGS_CTRL_MSG, err_msg);
               DPRINTF("commlib_to_tty: sent SETTINGS_CTRL_MSG, ret = %d\n", ret);
               // Wait for the messages to really have left commlib.
               comm_wait_for_all_messages_sent(g_comm_handle, err_msg);
               // Now we can wake up the tty_to_commlib thread, and it can start reading from stdin.
               g_client_connected = true;
               wakeup_tty_to_commlib_thread("commlib_to_tty");
               break;
            case X11_OPEN_MSG: {
               // Shepherd accepted a new X11 connection from the job; open a matching
               // connection to the real X server and record it under the given conn_id.
               int conn_id;
               uint16_t generation;
               size_t payload_len;
               if (!ocs_ijs_x11_get_channel(&recv_mess, &conn_id, &generation, &payload_len)) {
                  DPRINTF("commlib_to_tty: X11_OPEN_MSG too short\n");
                  break;
               }
               if (conn_id >= X11_MAX_CONNS) {
                  DPRINTF("commlib_to_tty: X11_OPEN_MSG conn_id %d out of range\n", conn_id);
                  break;
               }
               int x11_fd = x11_connect_to_server(g_x11_display.c_str());
               DPRINTF("commlib_to_tty: X11_OPEN_MSG conn_id %d -> fd %d\n", conn_id, x11_fd);
               if (x11_fd < 0) {
                  // Cannot reach real X server — tell shepherd to close xterm's connection.
                  DPRINTF("commlib_to_tty: X11_OPEN_MSG: cannot connect to X server, sending CLOSE\n");
                  char close_buf[X11_CHANNEL_HEADER_SIZE];
                  ocs_ijs_x11_put_channel(close_buf, conn_id, generation);
                  comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                                     (unsigned char *)close_buf, X11_CHANNEL_HEADER_SIZE, X11_CLOSE_MSG, err_msg);
                  break;
               }
               {
                  ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                  if (g_x11_fds[conn_id] >= 0) {
                     // CS-3404: tty_to_commlib may have the old fd in its select(), it closes it
                     shutdown(g_x11_fds[conn_id], SHUT_RDWR);
                     g_x11_retired_fds.push_back(g_x11_fds[conn_id]);
                  }
                  // CS-3432: what was queued for the old connection does not belong to the new one
                  g_x11_pending[conn_id].clear();
                  g_x11_fds[conn_id] = x11_fd;
                  g_x11_closing[conn_id] = false;
                  g_x11_gen[conn_id] = generation;
               }
               // Wake up tty_to_commlib so it picks up the new fd in its select loop.
               wakeup_tty_to_commlib_thread("commlib_to_tty X11_OPEN");
               break;
            }
            case X11_DATA_MSG: {
               // Data from shepherd's X11 relay (job → real X server direction).
               int conn_id;
               uint16_t generation;
               size_t payload_len;
               if (!ocs_ijs_x11_get_channel(&recv_mess, &conn_id, &generation, &payload_len)) {
                  DPRINTF("commlib_to_tty: X11_DATA_MSG too short\n");
                  break;
               }
               if (conn_id >= X11_MAX_CONNS) {
                  DPRINTF("commlib_to_tty: X11_DATA_MSG conn_id %d out of range\n", conn_id);
                  break;
               }
               // CS-3432: written without blocking under the mutex, the rest is queued for tty_to_commlib; an X
               // server that does not read must not stop the output and the control messages of the job
               bool wake = false;
               {
                  ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                  // CS-3406: data of an earlier connection with this id is dropped
                  if (g_x11_fds[conn_id] >= 0 && !g_x11_closing[conn_id] && g_x11_gen[conn_id] == generation) {
                     DPRINTF("commlib_to_tty: X11_DATA_MSG conn_id %d, %zu bytes\n", conn_id, payload_len);
                     wake = x11_queue_for_server(conn_id, recv_mess.data + X11_CHANNEL_HEADER_SIZE, payload_len);
                  }
               }
               if (wake) {
                  wakeup_tty_to_commlib_thread("commlib_to_tty X11_DATA");
               }
               break;
            }
            case X11_CLOSE_MSG: {
               // Shepherd closed an X11 connection (job side closed).
               int conn_id;
               uint16_t generation;
               size_t payload_len;
               if (!ocs_ijs_x11_get_channel(&recv_mess, &conn_id, &generation, &payload_len)) {
                  DPRINTF("commlib_to_tty: X11_CLOSE_MSG too short\n");
                  break;
               }
               if (conn_id >= X11_MAX_CONNS) {
                  DPRINTF("commlib_to_tty: X11_CLOSE_MSG conn_id %d out of range\n", conn_id);
                  break;
               }
               DPRINTF("commlib_to_tty: X11_CLOSE_MSG conn_id %d\n", conn_id);
               {
                  // CS-3404: tty_to_commlib has the fd in its select(); shut it down, select() reports it readable
                  // and tty_to_commlib reads the end of file and closes it
                  // CS-3406: a close of an earlier connection with this id is ignored
                  ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                  if (g_x11_fds[conn_id] >= 0 && !g_x11_closing[conn_id] && g_x11_gen[conn_id] == generation) {
                     shutdown(g_x11_fds[conn_id], SHUT_RDWR);
                     g_x11_closing[conn_id] = true;
                  }
               }
               break;
            }
            case KEEPALIVE_ACK_MSG:
               DPRINTF("commlib_to_tty: received KEEPALIVE_ACK\n");
               g_keepalive_missed = 0;
               break;
            case RECONNECT_REQUEST_MSG: {
               // CS-2144: shepherd's first message after a reconnect attempt is
               // RECONNECT_REQUEST_MSG carrying the one-time token that qmaster handed
               // to both sides.  Validate it, then either accept (the shell is already
               // running on the shepherd side — we just take over the PTY bridge) or
               // reject (shepherd will give up and let the grace period expire).
               const char *token = recv_mess.data;
               DPRINTF("commlib_to_tty: received RECONNECT_REQUEST_MSG\n");
               if (g_expected_reconnect_token == nullptr) {
                  DPRINTF("commlib_to_tty: RECONNECT_REQUEST_MSG outside reconnect mode -> reject\n");
                  comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                                     (unsigned char *) " ", 1,
                                     RECONNECT_REJECT_MSG, err_msg);
                  do_exit = 1;
                  continue;
               }
               if (token == nullptr || strcmp(token, g_expected_reconnect_token) != 0) {
                  DPRINTF("commlib_to_tty: RECONNECT token mismatch -> reject\n");
                  comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                                     (unsigned char *) " ", 1,
                                     RECONNECT_REJECT_MSG, err_msg);
                  do_exit = 1;
                  continue;
               }
               DPRINTF("commlib_to_tty: RECONNECT token matched -> accept\n");
               // CS-2145: embed current PTY winsize in the ACCEPT payload so the shepherd
               // applies TIOCSWINSZ before SIGCONT'ing the job. The new client almost always
               // has different geometry than the original; without this, the job briefly resumes
               // at the old size and any "fancy" output in that window is misformatted.
               // Format mirrors the WINDOW_SIZE_CTRL_MSG body so the shepherd can reuse its parser.
               struct winsize ws_reconnect;
               char accept_buf[200];
               int accept_len;
               if (ioctl(fileno(stdin), TIOCGWINSZ, &ws_reconnect) >= 0
                   && ws_reconnect.ws_row > 0 && ws_reconnect.ws_col > 0) {
                  accept_len = snprintf(accept_buf, sizeof(accept_buf), "WS %d %d %d %d",
                                        ws_reconnect.ws_row, ws_reconnect.ws_col,
                                        ws_reconnect.ws_xpixel, ws_reconnect.ws_ypixel);
                  DPRINTF("commlib_to_tty: sending RECONNECT_ACCEPT_MSG with winsize %d x %d\n",
                          ws_reconnect.ws_row, ws_reconnect.ws_col);
               } else {
                  // Same fallback as client_check_window_change() in the no-tty case.
                  accept_len = snprintf(accept_buf, sizeof(accept_buf), "WS 60 80 480 640");
                  DPRINTF("commlib_to_tty: ioctl(TIOCGWINSZ) returned no usable size; "
                          "sending RECONNECT_ACCEPT_MSG with fallback 60 x 80\n");
               }
               comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                                  (unsigned char *) accept_buf, accept_len,
                                  RECONNECT_ACCEPT_MSG, err_msg);
               comm_wait_for_all_messages_sent(g_comm_handle, err_msg);
               // Take over the session.  Unlike REGISTER_CTRL_MSG we do NOT send
               // X11_AUTH_MSG (X11 forwarding already set up at job start) or
               // SETTINGS_CTRL_MSG (shell already running with its noshell setting).
               // tty_to_commlib's window-change check will fire again on the next SIGWINCH;
               // the winsize already shipped in ACCEPT covers the initial geometry.
               g_client_connected = true;
               wakeup_tty_to_commlib_thread("commlib_to_tty/reconnect");
               break;
            }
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
               memcpy(buf, recv_mess.data, std::min(99ul, recv_mess.cl_message->message_length - 1));
               buf[std::min(99ul, recv_mess.cl_message->message_length - 1)] = 0;

               /* the UNREGISTER_CTRL_MSG contains the exit status of the
                * qrsh_starter in case of qrsh <command> and the exit status
                * of the shell for qlogin/qrsh <no command>.
                * If the job was signalled, the exit code is 128+signal.
                */
               // strict (CS-3423): the shepherd sends the exit status as one number; a message that does not
               // parse leaves the exit status unchanged, as before
               if (!ocs::uti::parse_number(buf, g_exit_status)) {
                  DPRINTF("commlib_to_tty: exit status \"%s\" is no number\n", buf);
               }
               g_exit_status_received = true;
               comm_write_message(g_comm_handle, g_hostname, COMM_CLIENT, 1,
                  (unsigned char*)" ", 1, UNREGISTER_RESPONSE_CTRL_MSG, err_msg);

               DPRINTF("commlib_to_tty: received exit_status from shepherd: %d\n", g_exit_status);
               comm_wait_for_all_messages_sent(g_comm_handle, err_msg);
               do_exit = 1;
               break;
         }
      }
      comm_free_message(&recv_mess, err_msg);
   }

   static_cast<ocs::comm::Thread *>(t_conf)->announce_exit();
   DPRINTF("commlib_to_tty: exiting commlib_to_tty thread!\n");
   DRETURN(nullptr);
}

/**
 * @brief Main loop of the commlib IJS server.
 *
 * Handles data transfer between the qrsh/qlogin client and the shepherd of
 * the interactive job.  Starts the tty_to_commlib and commlib_to_tty worker
 * threads and waits for them to finish.  When @p forward_x11 is true, the
 * MIT-MAGIC-COOKIE-1 is fetched in the main thread before the workers start
 * and the threads handle the X11 forwarding protocol between the client's X
 * server and the job's proxy display on the execution host.
 *
 * @param handle         Handle of the COMM server.
 * @param remote_host    Hostname of the execution host.
 * @param nostdin        Non-zero when the "-nostdin" flag was passed.
 * @param noshell        Non-zero when the "-noshell" flag was passed.
 * @param is_rsh         Non-zero for qrsh with a command line argument.
 * @param is_qlogin      Non-zero for qlogin or qrsh without a command.
 * @param force_pty      Ternary::Yes when the user forced pty via "-pty yes".
 * @param suspend_remote Ternary::Yes to suspend the remote process on Ctrl-Z.
 * @param forward_x11    If true, fetch the MIT-MAGIC-COOKIE-1 for $DISPLAY
 *                       and enable X11 forwarding to the job.
 * @param escape_char    The character that introduces an escape sequence,
 *                       `~` by default, so that `~.` disconnects the session
 *                       without ending the job.
 * @param[out] p_exit_status Exit status of the remote command (128+signal if
 *                           killed by a signal); 255 when the session ended on
 *                           a keepalive timeout, 0 after a `~.` disconnect (CS-3237).
 * @param[out] err_msg       Error description on failure.
 * @return 0 on success; non-zero error code otherwise:
 *         1 invalid parameter, 2 commlib not set up,
 *         3 terminal mode error, 4 tty_to_commlib thread error,
 *         5 commlib_to_tty thread error, 6 commlib shutdown error,
 *         7 terminal mode reset error,
 *         8 connection to the shepherd lost before the exit status was received,
 *           *p_exit_status is set to 1 then (CS-3817).
 * @note MT-NOTE: not MT-safe.
 */
int run_ijs_server(COMM_HANDLE *handle, const char *remote_host, int nostdin, int noshell,
                   int is_rsh, int is_qlogin, const ocs::Ternary force_pty,
                   const ocs::Ternary suspend_remote, int *p_exit_status, std::string &err_msg,
                   bool forward_x11, char escape_char) {
   DENTER(TOP_LAYER);

   int               ret = 0, ret_val = 0;
   ocs::comm::Thread *pthread_tty_to_commlib = nullptr;
   ocs::comm::Thread *pthread_commlib_to_tty = nullptr;
   std::unique_ptr<ocs::comm::ThreadList> thread_lib_handle;

   if (handle == nullptr || p_exit_status == nullptr || remote_host == nullptr) {
      return 1;
   }
   g_comm_handle = handle;
   g_hostname    = strdup(remote_host);

   if (!cl_com_setup_commlib_complete()) {
      return 2;
   }

   g_nostdin = nostdin;
   g_noshell = noshell;
   g_pid = getpid();
   g_is_rsh = is_rsh;
   g_escape_char        = escape_char;
   g_escape_disconnect  = false;
   g_keepalive_timeout  = false;
   g_exit_status        = 0;
   g_exit_status_received = false;
   g_keepalive_interval = mconf_get_ijs_keepalive_interval();
   g_keepalive_count    = mconf_get_ijs_keepalive_count();
   g_keepalive_missed   = 0;

   // Initialize X11 forwarding state before starting threads.
   g_forward_x11 = forward_x11;
   g_x11_cookie_hex[0] = '\0';
   for (int i = 0; i < X11_MAX_CONNS; i++) {
      g_x11_fds[i] = -1;
      g_x11_closing[i] = false;
      g_x11_gen[i] = 0;
      g_x11_pending[i].clear();
   }
   g_x11_retired_fds.clear();
   if (forward_x11) {
      const char *display = getenv("DISPLAY");
      if (display != nullptr) {
         g_x11_display = display;
         // Fetch the cookie now, in the main thread, before worker threads start.
         // This avoids popen() being called from a worker thread where SIGCHLD
         // masks inherited from the parent may differ.
         if (!x11_get_cookie(g_x11_display.c_str(), g_x11_cookie_hex, sizeof(g_x11_cookie_hex))) {
            g_x11_cookie_hex[0] = '\0';
            fprintf(stderr, "Warning: X11 forwarding requested but xauth failed for DISPLAY=%s; forwarding disabled\n",
                    g_x11_display.c_str());
         }
      } else {
         g_x11_display.clear();
         fprintf(stderr, "Warning: X11 forwarding requested (-X) but DISPLAY is not set in the client environment; forwarding disabled.\n");
      }
   } else {
      g_x11_display.clear();
   }

   if (suspend_remote == ocs::Ternary::Unset || suspend_remote == ocs::Ternary::No) {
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
      ((force_pty == ocs::Ternary::Unset && is_rsh == 0 && is_qlogin == 1) || force_pty == ocs::Ternary::No)) {
      /*
       * Set this terminal to raw mode, just output everything, don't interpret
       * it. Let the pty on the client side interpret the characters.
       */
      ret = terminal_enter_raw_mode();
      if (ret != 0) {
         err_msg.clear();
         ocs::uti::sprintf_append(err_msg, "can't set terminal to raw mode: %s (%d)",
            ocs_strerror(ret), ret);
         return 3;
      } else {
        g_raw_mode_state = 1;
        atexit(atexit_leave_raw_mode);
      }
   }

   // Create a pipe to wake up the tty_to_commlib thread we start below.
   // It needs to be woken up in two situations:
   // 1. It shall only start reading from stdin and sending this data once a client (sge_shepherd)
   //    connected and did the first protocol steps. It waits for this state by reading from the wakeup pipe.
   // 2. Once the client is connected the tty_to_commlib thread waits for data from stdin and on the wakeup pipe.
   //    This allows us to wake it up (for termination) when the client disconnected.
   if (pipe(g_wakeup_pipe) < 0) {
      DPRINTF("tty_to_commlib: pipe() failed: %s\n", ocs_strerror(errno));
      // @todo we should return here, no use to continue
   }

   /*
    * Setup thread list and create two worker threads
    */
   thread_lib_handle = std::make_unique<ocs::comm::ThreadList>();
   /*
    * From here on, we have to clean up the list in case of errors, this is
    * why we "goto cleanup" in case of error.
    */

   DPRINTF("creating worker threads\n");
   DPRINTF("creating tty_to_commlib thread\n");
   ret = thread_lib_handle->create_thread(&pthread_tty_to_commlib, "tty_to_commlib thread", 1, tty_to_commlib,
                                          nullptr, nullptr, ocs::comm::ThreadType::IJS);
   if (ret != CL_RETVAL_OK) {
      err_msg.clear();
      ocs::uti::sprintf_append(err_msg, "can't create tty_to_commlib thread: %s",
         ocs::comm::error_text(ret));
      ret_val = 4;
      goto cleanup;
   }

   DPRINTF("creating commlib_to_tty thread\n");
   ret = thread_lib_handle->create_thread(&pthread_commlib_to_tty, "commlib_to_tty thread", 1, commlib_to_tty,
                                          nullptr, nullptr, ocs::comm::ThreadType::IJS);
   if (ret != CL_RETVAL_OK) {
      err_msg.clear();
      ocs::uti::sprintf_append(err_msg, "can't create commlib_to_tty thread: %s",
         ocs::comm::error_text(ret));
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
   pthread_commlib_to_tty->join();

   DPRINTF("shutting down tty_to_commlib thread\n");
   g_do_exit = true;
   pthread_tty_to_commlib->cancel();

   wakeup_tty_to_commlib_thread("run_ijs_server");

   DPRINTF("waiting for end of tty_to_commlib thread\n");
   pthread_tty_to_commlib->join();
   DPRINTF("tty_to_commlib thread terminated\n");

   // remove and free both threads without joining them again; destroying the list leaves threads still in it alone
   thread_lib_handle->delete_thread_without_join(pthread_commlib_to_tty);
   pthread_commlib_to_tty = nullptr;
   thread_lib_handle->delete_thread_without_join(pthread_tty_to_commlib);
   pthread_tty_to_commlib = nullptr;
cleanup:
   /*
    * Set our terminal back to 'unraw' mode. Should be done automatically
    * by OS on process end, but we want to be sure.
    */
   ret = terminal_leave_raw_mode();
   DPRINTF("terminal_leave_raw_mode() returned %s (%d)\n", ocs_strerror(ret), ret);
   if (ret != 0) {
      err_msg.clear();
      ocs::uti::sprintf_append(err_msg, "error resetting terminal mode: %s (%d)", ocs_strerror(ret), ret);
      ret_val = 7;
   }

   // a session lost to the keepalive has no exit status of the remote command (CS-3237)
   *p_exit_status = g_keepalive_timeout ? IJS_KEEPALIVE_TIMEOUT_EXIT_STATUS : g_exit_status;
   // CS-3817: without the UNREGISTER_CTRL_MSG the exit status of the job is unknown, the
   // connection was lost before; this must not be reported as success. A `~.` disconnect and a
   // keepalive timeout end the session on purpose and keep their exit status (CS-3237).
   if (!g_exit_status_received && !g_escape_disconnect && !g_keepalive_timeout && ret_val == 0) {
      // first the important part, the caller prints the message with SFQ (100 characters)
      err_msg.clear();
      ocs::uti::sprintf_append(err_msg, MSG_QSH_EXITSTATUSUNKNOWN_S, g_hostname);
      *p_exit_status = 1;
      ret_val = 8;
   }

   // Close any still-open X11 server connections.
   if (g_forward_x11) {
      ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
      for (int i = 0; i < X11_MAX_CONNS; i++) {
         if (g_x11_fds[i] >= 0) {
            close(g_x11_fds[i]);
            g_x11_fds[i] = -1;
         }
         g_x11_closing[i] = false;
         g_x11_pending[i].clear();
         g_x11_pending[i].shrink_to_fit();
      }
      for (const int retired_fd : g_x11_retired_fds) {
         close(retired_fd);
      }
      g_x11_retired_fds.clear();
   }

   thread_lib_handle.reset();
   DRETURN(ret_val);
}
/**
 * @brief Switch run_ijs_server into reconnect mode (CS-2144).
 *
 * When set to a non-null token, commlib_to_tty expects the first inbound message
 * from the shepherd to be RECONNECT_REQUEST_MSG carrying this exact token.  A match
 * causes RECONNECT_ACCEPT_MSG to be sent and the session to be marked connected
 * without re-issuing X11_AUTH_MSG/SETTINGS_CTRL_MSG (the shell is already running).
 * A mismatch causes RECONNECT_REJECT_MSG to be sent and the session to be torn down.
 *
 * Pass nullptr to clear (default — normal qsub/qrsh fresh-session mode).
 * The pointer must outlive run_ijs_server's invocation.
 *
 * @param token the token the shepherd must present, or `nullptr` to clear
 */

void set_expected_reconnect_token(const char *token) {
   g_expected_reconnect_token = token;
}
/**
 * @brief Did run_ijs_server exit because the user pressed the ~. escape?
 *
 * Set during tty_to_commlib's processing of the ~. escape sequence (and also
 * on keepalive-detected dead connections, which take the same disconnect-not-
 * stdin-close path). Cleared at the start of each run_ijs_server invocation.
 *
 * Used by ocs_qsh.cc after run_ijs_server returns: when this returns true
 * the user explicitly disconnected, so qrsh must NOT tell qmaster to delete
 * the job — the shepherd's reconnect grace period (CS-2118 / CS-2155) keeps
 * the job alive for `ijs_reconnect_timeout` seconds so the user can reattach.
 *
 * @return true when the last run ended in a disconnect rather than a job end
 */

bool ijs_was_escape_disconnect() {
   return g_escape_disconnect;
}

/**
 * @brief Start the commlib server for builtin interactive job support (IJS).
 *
 * Opens the commlib server endpoint used for the connection between the
 * qrsh/qlogin client and the shepherd of the interactive job.  Over this
 * connection stdin/stdout/stderr and X11 forwarding data are transferred.
 *
 * When @p port_range is nullptr or empty the OS assigns an ephemeral port.
 * Otherwise the function iterates through the RN range list (which may
 * contain multiple min-max[:step] sub-ranges from the mconf @c port_range
 * setting) and binds to the first available port, allowing administrators to
 * restrict qrsh to a firewall-friendly port range.
 *
 * @param communication_framework Communication framework; controls whether
 *                                 TLS is used.
 * @param hostname                 Hostname of the execution host the shepherd
 *                                 will connect back to.
 * @param username                 Owner of the TLS certificates; used only
 *                                 when TLS is active, otherwise ignored.
 * @param port_range               RN range list of ports to try, or
 *                                 an empty handle/empty list for an OS-assigned
 *                                 ephemeral port.  Supports N-M and N-M:S (step) syntax.
 * @param[out] phandle             Receives the initialized COMM server handle.
 * @param[out] err_msg             Error description on failure.
 * @return 0 on success;
 *         1 if no connection could be opened (no port available in range);
 *         2 if connection parameters could not be set.
 * @note MT-NOTE: not MT-safe.
 */
int start_ijs_server(cl_framework_t communication_framework, const char *hostname,
                     const char *username, const ocs::tom::ConstList<ocs::tom::RN> port_range,
                     COMM_HANDLE **phandle, std::string &err_msg) {
   DENTER(TOP_LAYER);

   int  ret;
   int  ret_val   = 0;
   bool use_range = !port_range.empty();

   DPRINTF("starting commlib server\n");

   if (!use_range) {
      // OS-assigned port
      ret = comm_open_connection(true, communication_framework, COMM_SERVER, 0, COMM_CLIENT,
                                 hostname, username, phandle, err_msg);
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
      for (auto rep = port_range.front(); rep && !found; rep = rep.next()) {
         const uint32_t min  = rep.get<RN_min>();
         const uint32_t max  = rep.get<RN_max>();
         uint32_t step = rep.get<RN_step>();
         if (step == 0) {
            step = 1;
         }
         for (uint32_t candidate = min; candidate <= max && !found; candidate += step) {
            *phandle = nullptr;
            ret = comm_open_connection(true, communication_framework, COMM_SERVER,
                                       static_cast<int>(candidate), COMM_CLIENT,
                                       hostname, username, phandle, err_msg);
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
         err_msg = "no free port found in configured port_range";
         ret_val = 1;
      }
   }

   if (ret_val == 0) {
      ret = comm_set_connection_param(*phandle, HEARD_FROM_TIMEOUT, 0, err_msg);
      if (ret != 0) {
         ret_val = 2;
      }
   }

   DRETURN(ret_val);
}

/**
 * @brief Stops the commlib server for the builtin
 *
 * Stops the commlib server for the commlib connection between the shepherd
 * of the interactive job (qrsh/qlogin) and the qrsh/qlogin command.
 * Over this connectin the stdin/stdout/stderr input/output is transferred.
 *
 * @param phandle Pointer to the COMM server handle. Gets set to nullptr in this function.
 * @param err_msg Contains the error reason in case of error.
 *
 * @return 0: OK 1: Invalid Parameter: phandle = nullptr 2: General error shutting down the COMM server, see err_msg for details
 *
 * @note MT-NOTE: stop_ijs_server() is not MT safe
 *
 * @see #start_ijs_server, #run_ijs_server, #force_ijs_server_shutdown
 */
int stop_ijs_server(COMM_HANDLE **phandle, std::string &err_msg) {
   DENTER(TOP_LAYER);

   int ret = 0;

   if (phandle == nullptr) {
      ret = 1;
   } else if (*phandle != nullptr) {
      cl_com_set_error_func(nullptr);
      cl_com_ignore_timeouts(true);
      DPRINTF("shut down the connection from our side\n");
      ret = cl_commlib_shutdown_handle(*phandle, false);
      if (ret != CL_RETVAL_OK) {
         err_msg.clear();
         ocs::uti::sprintf_append(err_msg, "error shutting down the connection: %s",
            ocs::comm::error_text(ret));
         ret = 2;
      }
      *phandle = nullptr;
   }
   DRETURN(ret);
}

/**
 * @brief Forces the commlib server for the builtin
 *
 * Forces the commlib server for the builtin interactive job support to shut
 * down immediately and ensures it is shut down.
 *
 * @param phandle Handle of the COMM connection, gets set to nullptr in this function.
 * @param this_component Name of this component.
 * @param err_msg Contains the error reason in case of error.
 *
 * @return 0: OK 1: Invalid parameter: phandle == nullptr or *phandle == nullptr 2: Can't shut down connection, see err_msg for details
 *
 * @note MT-NOTE: force_ijs_server_shutdown() is not MT safe
 *
 * @see #start_ijs_server, #run_ijs_server, `stop_ijs_server_shutdown()`
 */
int force_ijs_server_shutdown(COMM_HANDLE **phandle,
                              const char *this_component,
                              std::string &err_msg) {
   DENTER(TOP_LAYER);

   int     ret;

   if (phandle == nullptr || *phandle == nullptr) {
      err_msg = "invalid connection handle";
      DPRINTF("invalid connection handle - nothing to shut down\n");
      DRETURN(1);
   }

   DPRINTF("connection is still alive\n");

   /* This will remove the handle */
   ret = comm_shutdown_connection(*phandle, COMM_CLIENT, g_hostname, err_msg);
   ocs::uti::c_free(g_hostname);
   if (ret != COMM_RETVAL_OK) {
      DPRINTF("comm_shutdown_connection() failed: %s (%d)\n", err_msg.c_str(), ret);
      ret = 2;
   } else {
      DPRINTF("successfully shut down the connection\n");
   }
   *phandle = nullptr;

   DRETURN(ret);
}
