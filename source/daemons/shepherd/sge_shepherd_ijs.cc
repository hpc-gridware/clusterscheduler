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
 *  Portions of this code are Copyright 2011 Univa Inc.
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The interactive job loop: relaying a job's terminal traffic to its client
 */

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>

#include <vector>

#include <sys/time.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/file.h>
#include <fcntl.h>
#include <pwd.h>

#include <termios.h>
#if defined(DARWIN)
#  include <sys/ttycom.h>
#  include <sys/ioctl.h>
#elif defined(FREEBSD) || defined(NETBSD)
#  include <sys/ioctl.h>
#endif

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_dstring.h"
#include "uti/sge_pty.h"
#include "uti/sge_io.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/sge_signal.h"
#include "uti/config_file.h"
#include "uti/ocs_strerror.h"


#include "sge_ijs_comm.h"
#include "sge_ijs_threads.h"
#include <cinttypes>
#include "err_trace.h"
#include "shepherd.h"

/** @brief Seconds to wait for the client to answer before giving up on it */
#define RESPONSE_MSG_TIMEOUT 120

/** @brief Commlib endpoint name of the `qrsh` side */
#define COMM_SERVER "qrsh_ijs"
/** @brief Commlib endpoint name of the shepherd side */
#define COMM_CLIENT "shepherd_ijs"

/*
 * Compile with EXTENSIVE_TRACING defined to get lots of trace messages from
 * the two worker threads.
 * @note Some tests will fail when compiled with extensive tracing, e.g.,
 * the qrsh_terminate and qrsh_suspend check_functions of the qrsh test.
 */
#undef EXTENSIVE_TRACING
#if 0
#define EXTENSIVE_TRACING
#endif

static ijs_fds_t     *g_p_ijs_fds         = nullptr;
static COMM_HANDLE   *g_comm_handle       = nullptr; ///< connection to the qrsh client, see #g_comm_mutex
/// The settings the main thread registers itself with; never destroyed, so that an I/O thread still triggering it
/// while the process exits finds its conditions (CS-3468); they are released at the end of the parent loop
static THREAD_HANDLE &g_thread_main = *new THREAD_HANDLE();
/// Set by an I/O thread when it ends (2: pty_to_commlib, 3: commlib_to_pty); the other threads poll it
static std::atomic_int g_raised_event{0};
static int           g_job_pid             = 0;
static int           g_ijs_reconnect_timeout = 0;   ///< grace period seconds before SIGKILL on unexpected disconnect; 0 = disabled
static bool          g_suspend_remote_allowed = true; ///< CS-2194: false if the job's -suspend_remote is not yes
static cl_framework_t g_ijs_framework      = CL_CT_TCP;   ///< commlib framework copied from parent_loop, needed for reconnect attempts
static char          *g_job_owner          = nullptr;     ///< job owner copied from parent_loop, needed for commlib auth on reconnect

static char          *g_hostname           = nullptr; ///< host of the qrsh client, see #g_comm_mutex
/// Guards #g_comm_handle and #g_hostname against the swap after an IJS reconnect (CS-3404). commlib_to_pty is the
/// only thread that changes the pair; it swaps it under the mutex and shuts the old handle down after the swap. Every
/// other thread holds the mutex while it uses the pair, so no thread uses a handle that is being freed. commlib_to_pty
/// reads the pair without the mutex. The mutex is held across at most one commlib wait of up to one second (see
/// wait_for_send_queue_drained()) and never together with #g_x11_mutex.
static pthread_mutex_t g_comm_mutex       = PTHREAD_MUTEX_INITIALIZER;
/// Guards `g_p_ijs_fds->pipe_to_child`: commlib_to_pty writes to it, pty_to_commlib closes it once the job runs
/// (CS-3406). Held for the write, which is a few bytes the waiting child reads at once.
static pthread_mutex_t g_pipe_to_child_mutex = PTHREAD_MUTEX_INITIALIZER;
extern int           received_signal; /* defined in shepherd.c */

/* X11 forwarding state (set by commlib_to_pty on X11_AUTH_MSG, read by pty_to_commlib) */
/** @brief How many X11 connections a job may forward at once */
#define X11_MAX_CONNS  64
static int              g_x11_listen_fd                  = -1;   ///< Unix socket accepting X11 from job
static int              g_x11_client_fds[X11_MAX_CONNS]; ///< per-conn_id fd toward job X client (-1=unused); only
                                                         ///< pty_to_commlib closes it, it has the fd in its select()
static bool             g_x11_client_closing[X11_MAX_CONNS]; ///< per-conn_id: the client closed its side, the fd is
                                                             ///< shut down and waits for pty_to_commlib to close it
static int              g_x11_display_num                = -1;   ///< display number N for :N.0
static int              g_x11_next_conn_id               = 0;    ///< round-robin conn_id allocator
static uint16_t         g_x11_client_gen[X11_MAX_CONNS]  = {};   ///< per-conn_id generation of the open channel, see
                                                                 ///< #X11_CHANNEL_HEADER_SIZE (CS-3406)
static uint16_t         g_x11_next_gen                   = 0;    ///< generation given to the next channel
/// Most bytes from the real X server that the shepherd keeps for one job X client which does not read them; a
/// client that falls further behind loses its connection (CS-3406)
static constexpr size_t X11_MAX_PENDING = 4 * 1024 * 1024;
static std::string      g_x11_pending[X11_MAX_CONNS];    ///< per-conn_id bytes not yet written to the job's X client;
                                                         ///< pty_to_commlib writes them when the socket can take them
/// commlib_to_pty writes a byte to wake pty_to_commlib's select() when it queued data for a job X client; non-blocking
/// at both ends, created and closed by parent_loop() (CS-3406)
static int              g_x11_wakeup_pipe[2]             = {-1, -1};
static char             g_x11_socket_path[108]           = "";   ///< path to /tmp/.X11-unix/XN (for cleanup); 108 = sizeof(sockaddr_un.sun_path), not a general path buffer
static char             g_x11_xauth_path[SGE_PATH_MAX]   = "";   ///< path to ~/.Xauthority (for cleanup)
static uint8_t          g_x11_cookie[16]                 = {};   ///< this session's cookie -- identifies our own Xau record
static bool             g_x11_cookie_written             = false; ///< true once the record is in ~/.Xauthority
static uid_t            g_x11_xauth_uid                  = (uid_t)-1; ///< euid that wrote the record -- the cleanup needs the same one
static pthread_mutex_t  g_x11_mutex                      = PTHREAD_MUTEX_INITIALIZER;
/// Guards the xauth globals between setup_x11_forwarding() and cleanup_x11_xauth_entry(), so that the file I/O
/// and the euid switch of the cleanup are not done under #g_x11_mutex (CS-3365)
static pthread_mutex_t  g_x11_xauth_mutex                = PTHREAD_MUTEX_INITIALIZER;

/*
 * static functions
 */
#ifdef EXTENSIVE_TRACING
/**
 * @brief Write the commlib log to the shepherd trace file, only with EXTENSIVE_TRACING
 *
 * The flush function of the shepherd's commlib log list: writes a batch of messages to the trace file via
 * shepherd_trace(). The commlib calls it without the log list lock.
 *
 * @param entries the commlib log messages in the order they were logged
 * @return CL_RETVAL_OK
 */
static int
shepherd_log_list_flush_list(const std::vector<ocs::comm::LogEntry> &entries) {
   for (const ocs::comm::LogEntry &entry : entries) {
      if (entry.parameter.empty()) {
         shepherd_trace("COMMLIB|%s|%s|%s",
                        cl_thread_convert_state_id(entry.thread_state),
                        cl_log_list_convert_type_id(entry.type),
                        entry.message.c_str());
      } else {
         shepherd_trace("COMMLIB|%s|%s|%s %s",
                        cl_thread_convert_state_id(entry.thread_state),
                        cl_log_list_convert_type_id(entry.type),
                        entry.message.c_str(), entry.parameter.c_str());
      }
   }
   return CL_RETVAL_OK;
}

/****** trace_buf() **********************************************************
*  NAME
*     trace_buf() -- writes contents of a buffer partially to the trace file
*
*  SYNOPSIS
*     int trace_buf(const char *buffer, int length, const char *format, ...)
*
*  FUNCTION
*     Writes the contents of a buffer, preceeded by a formatted string,
*     partially to the trace file. I.e. it first writes the formatted
*     string to the trace file, replacing the printf placeholders with
*     the variables provided in ..., and then adds the first 99 or "length"
*     characters (which ever is smaller), encapsulated by hyphens, to
*     the formatted string.
*
*  INPUTS
*     const char *buffer - the buffer that is to be written to the trace file
*     int        length  - length of the content of the buffer
*     const char *format -
*     int  fd          - file descriptor to read from
*     char *pbuf       - working buffer, must be of size BUFSIZE
*     int  *buf_bytes  - number of bytes already in the buffer
*
*  OUTPUTS
*     int *buf_bytes   - number of bytes in the buffer
*
*  RESULT
*     int - >0: OK, number of bytes read from the fd
*           =0: EINTR or EAGAIN occurred, just call select() and read again
*           -1: error occcured, connection was closed
*
*  NOTES
*     MT-NOTE:
*
*  SEE ALSO
*******************************************************************************/
static int trace_buf(const char *buffer, int length, const char *format, ...) {
   int         ret;
   va_list     ap;
   dstring     message = DSTRING_INIT;
   char        tmpbuf[100];

   if (length > 0) {
      snprintf(tmpbuf, std::min(99,length), "%s", buffer);
   } else {
      strcpy(tmpbuf, "");
   }

   va_start(ap, format);

   sge_dstring_vsprintf(&message, format, ap);
   sge_dstring_append(&message, "\"");
   sge_dstring_append(&message, tmpbuf);
   sge_dstring_append(&message, "\"");
   ret = shepherd_trace("%s", sge_dstring_get_string(&message));

   sge_dstring_free(&message);
   va_end(ap);

   return ret;
}
#endif

/**
 * @brief Read data from the pty or pipe and append it to a buffer
 *
 * @param fd        file descriptor to read from; nothing is read if it is negative
 * @param pbuf      working buffer of size BUFSIZE
 * @param buf_bytes number of bytes already in the buffer, increased by the number of bytes read
 * @return >0 number of bytes read, 0 if nothing was read (EINTR or EAGAIN, or fd negative) and the
 *         caller should poll and read again, -1 on error or when the connection was closed
 */
static int append_to_buf(int fd, char *pbuf, int *buf_bytes) {
   int nread = 0;

   if (fd >= 0) {
      nread = read(fd, &pbuf[*buf_bytes], BUFSIZE-1-(*buf_bytes));

      if (nread < 0 && (errno == EINTR || errno == EAGAIN)) {
         nread = 0;
      } else if (nread <= 0) {
         nread = -1;
      } else {
         *buf_bytes += nread;
      }
   }
   return nread;
}

/**
 * @brief Send a buffer to the qrsh client
 *
 * Holds #g_comm_mutex while it sends, the connection may be swapped by an IJS reconnect (CS-3404).
 *
 * @param pbuf         the data to send
 * @param buf_bytes    number of bytes in pbuf
 * @param message_type STDOUT_DATA_MSG or STDERR_DATA_MSG, depending on where the data came from
 * @return 0 if all data was handed to the commlib, 1 if not
 * @note MT-NOTE: send_buf() is MT safe
 */
static int send_buf(char *pbuf, unsigned long buf_bytes, int message_type) {
   int ret = 0;
   DSTRING_STATIC(err_msg, MAX_STRING_SIZE);
   unsigned long nwritten;

   {
      ocs::uti::ScopedMutex comm_guard("comm_mutex", &g_comm_mutex);
      nwritten = comm_write_message(g_comm_handle, g_hostname, COMM_SERVER, 1, (unsigned char *)pbuf, buf_bytes,
                                    message_type, &err_msg);
   }
   if (nwritten != buf_bytes) {
      shepherd_trace("couldn't write all data: %s",
                     sge_dstring_get_string(&err_msg));
      ret = 1;
   } else {
#ifdef EXTENSIVE_TRACING
      shepherd_trace("successfully wrote all data: %s",
                     sge_dstring_get_string(&err_msg));
#endif
   }

   return ret;
}

/**
 * @brief Send a message to the qrsh client from a thread other than commlib_to_pty
 *
 * Holds #g_comm_mutex while it sends, the connection may be swapped by an IJS reconnect (CS-3404).
 *
 * @param data         the message payload
 * @param size         number of bytes in data
 * @param message_type the IJS message type, e.g. X11_DATA_MSG
 * @param err_msg      gets the reason if the message could not be sent
 * @return the number of bytes handed to the commlib, 0 on error
 * @note MT-NOTE: send_to_client() is MT safe
 */
static unsigned long
send_to_client(unsigned char *data, unsigned long size, int message_type, dstring *err_msg) {
   ocs::uti::ScopedMutex comm_guard("comm_mutex", &g_comm_mutex);
   return comm_write_message(g_comm_handle, g_hostname, COMM_SERVER, 1, data, size, message_type, err_msg);
}

/**
 * @brief Number of messages waiting in the send queue of the connection to the qrsh client
 *
 * @return the number of queued messages
 * @note MT-NOTE: messages_in_send_queue() is MT safe, it holds #g_comm_mutex (CS-3404)
 */
static unsigned long
messages_in_send_queue() {
   ocs::uti::ScopedMutex comm_guard("comm_mutex", &g_comm_mutex);
   return cl_com_messages_in_send_queue(g_comm_handle);
}

/**
 * @brief Wait until the commlib has sent the queued messages to the qrsh client
 *
 * Replaces comm_wait_for_all_messages_sent() in pty_to_commlib: that one keeps the handle across all its waits, and
 * the handle may be swapped and freed by an IJS reconnect meanwhile (CS-3404). This one works the same way, it
 * waits on the commlib until the queue is empty and gives up when the wait fails (e.g. one second without any
 * commlib activity), but it takes #g_comm_mutex for each single wait and releases it in between. A reconnect swap
 * is so delayed by at most one wait (the select timeout of the handle, one second).
 *
 * @param err_msg gets the reason if it gave up
 * @return 0 if the queue was empty at once, -n if it waited n times, a commlib error code > 0 if it gave up
 * @note MT-NOTE: wait_for_send_queue_drained() is MT safe
 */
static int
wait_for_send_queue_drained(dstring *err_msg) {
   int retries = 0;

   while (true) {
      ocs::uti::ScopedMutex comm_guard("comm_mutex", &g_comm_mutex);
      if (cl_com_messages_in_send_queue(g_comm_handle) == 0) {
         break;
      }
      // wakes up when the commlib sent or received a message, at the latest after the select timeout
      const int trigger_ret = cl_commlib_trigger(g_comm_handle, 1);
      if (trigger_ret != CL_RETVAL_OK && trigger_ret != CL_RETVAL_SELECT_TIMEOUT &&
          trigger_ret != CL_RETVAL_SELECT_INTERRUPT && trigger_ret != CL_RETVAL_THREADS_ENABLED) {
         sge_dstring_sprintf(err_msg, "wait_for_send_queue_drained(): cl_commlib_trigger() failed: %s - after %d retries",
                             cl_get_error_text(trigger_ret), retries);
         return trigger_ret;
      }
      retries++;
   }
   return -retries;
}

/**
 * @brief Parse reconnect.info written by execd into host/port/token.
 *
 * Format (one key=value per line):
 *   host=<hostname>
 *   port=<integer>
 *   token=<one-time token>
 *
 * @param path        Path to reconnect.info (relative to active_jobs/<jobid>).
 * @param host        Output buffer for hostname.
 * @param host_size   Size of host buffer.
 * @param port        Output for parsed port number.
 * @param token       Output buffer for token.
 * @param token_size  Size of token buffer.
 * Lines are read with ocs_read_raw_line() and can have any length (CS-3409); with the former 512 byte buffer
 * the tail of a long line was read as a line of its own. The port is parsed strictly (CS-3423): atoi() took
 * "6444x" as 6444 and an overflow was undefined.
 *
 * @return 0 on success (all three fields parsed); -1 on missing field or I/O error.
 */
static int parse_reconnect_info(const char *path,
                                char *host, size_t host_size,
                                int *port,
                                char *token, size_t token_size) {
   FILE *fp = fopen(path, "r");
   if (fp == nullptr) {
      return -1;
   }

   bool have_host = false;
   bool have_port = false;
   bool have_token = false;
   std::string line_buffer;

   while (ocs_read_raw_line(fp, line_buffer)) {
      const char *const line = line_buffer.c_str();

      if (strncmp(line, "host=", 5) == 0) {
         if (snprintf(host, host_size, "%s", line + 5) >= (int)host_size) {
            shepherd_trace("parse_reconnect_info: host= value too long, file is malformed");
            fclose(fp);
            return -1;
         }
         have_host = (strlen(host) > 0);
      } else if (strncmp(line, "port=", 5) == 0) {
         have_port = ocs::uti::parse_number(line + 5, *port) && *port > 0;
      } else if (strncmp(line, "token=", 6) == 0) {
         if (snprintf(token, token_size, "%s", line + 6) >= (int)token_size) {
            shepherd_trace("parse_reconnect_info: token= value too long, file is malformed");
            fclose(fp);
            return -1;
         }
         have_token = (strlen(token) > 0);
      }
   }

   fclose(fp);
   return (have_host && have_port && have_token) ? 0 : -1;
}

/**
 * @brief Create an X11 proxy display on the execution host.
 *
 * Sets up the server side of the X11 forwarding tunnel for the interactive job:
 *
 * 1. Finds a free display number N >= 10 and binds a Unix-domain listen
 *    socket at /tmp/.X11-unix/XN (the proxy display).
 * 2. Converts the 32-character hex MIT-MAGIC-COOKIE-1 into 16 binary bytes
 *    and appends a FamilyWild Xau record to the job owner's ~/.Xauthority so
 *    X clients can authenticate against the proxy display.
 * 3. Appends "DISPLAY=:N.0" and "XAUTHORITY=<path>" to ./environment so the
 *    job process inherits them via sge_set_environment().
 *
 * Must be called in the commlib_to_pty thread when X11_AUTH_MSG is received,
 * BEFORE SETTINGS_CTRL_MSG unblocks the child — TCP ordering guarantees that
 * the child sees DISPLAY in its environment before it runs the user's command.
 * The listen fd is stored in module-level g_x11_listen_fd for use by
 * pty_to_commlib when accepting incoming X11 connections.
 *
 * @param cookie_hex 32-character hex MIT-MAGIC-COOKIE-1 forwarded from the
 *                   qrsh client via X11_AUTH_MSG.
 * @return true on success; false if no free display number was found.
 * @note MT-NOTE: writes g_x11_listen_fd, g_x11_display_num and g_x11_socket_path under g_x11_mutex and the
 *       xauth globals under g_x11_xauth_mutex.  Uses geteuid() — not getuid() — to resolve the job owner's
 *       home directory; getuid() returns 0 in the shepherd parent which runs setuid root.
 */
static bool setup_x11_forwarding(const char *cookie_hex) {
   shepherd_trace("setup_x11_forwarding: starting with cookie_hex length %zu", strlen(cookie_hex));

   // Ensure /tmp/.X11-unix exists
   mkdir("/tmp/.X11-unix", 01777);

   // Serialize X11 proxy display setup across concurrent shepherds on the
   // same exec host.  Without this lock, the search loop below races
   // (CS-2187): two shepherds may both end up thinking they own the same
   // N because the second's unlink() removes the first's just-bound entry
   // and its bind() then succeeds at the now-free path.  Both jobs would
   // see DISPLAY=:N.0 pointing at the same proxy socket — X11 traffic
   // from one job would reach the other's X server.
   int lock_fd = open("/tmp/.X11-unix-shepherd.lock", O_CREAT | O_RDWR, 0666);
   if (lock_fd < 0) {
      shepherd_trace("setup_x11_forwarding: cannot open lock file: %s", ocs_strerror(errno));
      return false;
   }
   if (flock(lock_fd, LOCK_EX) != 0) {
      shepherd_trace("setup_x11_forwarding: cannot acquire X11 setup lock: %s", ocs_strerror(errno));
      close(lock_fd);
      return false;
   }

   // Find a free display number and bind a Unix socket
   bool found = false;
   for (int n = 10; n < 100 && !found; n++) {
      struct sockaddr_un addr;
      memset(&addr, 0, sizeof(addr));
      addr.sun_family = AF_UNIX;

      // Build the path where it is needed. sock_path used to be a second
      // buffer of exactly sun_path's size, and no strncpy between two equally
      // sized buffers can both terminate and stay clear of the truncation
      // warning that -O2 raises (CS-2668).
      snprintf(addr.sun_path, sizeof(addr.sun_path), "/tmp/.X11-unix/X%d", n);
      const char *sock_path = addr.sun_path;

      int fd = socket(AF_UNIX, SOCK_STREAM, 0);
      if (fd < 0) {
         continue;
      }

      // Try bind WITHOUT unlinking first — succeeds iff the path is
      // absent.  If a path exists, probe whether it has a live listener
      // to distinguish another shepherd or real X server (which we must
      // NOT hijack) from a stale socket left by a previous run (which
      // is safe to remove and replace).
      bool bound = (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
      if (!bound) {
         int probe_fd = socket(AF_UNIX, SOCK_STREAM, 0);
         if (probe_fd >= 0) {
            int connected = connect(probe_fd, (struct sockaddr *)&addr, sizeof(addr));
            close(probe_fd);
            if (connected == 0) {
               // Live listener owns this N — leave it alone, try N+1.
               close(fd);
               continue;
            }
         }
         // Path exists but no live listener → stale.  Safe to remove
         // and re-bind: the host-wide flock held above guarantees no
         // other shepherd is concurrently in this section.
         unlink(sock_path);
         bound = (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0);
      }

      if (bound && listen(fd, 16) == 0) {
         chmod(sock_path, 0600);
         {
            // pty_to_commlib reads and closes the listen fd under the X11 mutex (CS-3365)
            ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
            g_x11_listen_fd  = fd;
            g_x11_display_num = n;
            snprintf(g_x11_socket_path, sizeof(g_x11_socket_path), "%s", sock_path);
         }
         found = true;
         shepherd_trace("setup_x11_forwarding: bound display :%d on %s (fd=%d)", n, sock_path, fd);
      } else {
         close(fd);
      }
   }

   flock(lock_fd, LOCK_UN);
   close(lock_fd);

   if (!found) {
      shepherd_trace("setup_x11_forwarding: no free display number found");
      return false;
   }

   // Use euid (job owner), not uid (which is root in the shepherd parent process).
   struct passwd *pw = getpwuid(geteuid());
   const char *home = (pw != nullptr) ? pw->pw_dir : "/tmp";
   char xauth_path[SGE_PATH_MAX];
   snprintf(xauth_path, sizeof(xauth_path), "%s/.Xauthority", home);
   // Whether the record went into the file; published below for cleanup_x11_xauth_entry()
   bool cookie_written = false;

   // Convert 32-char hex cookie to 16 binary bytes and write an Xau entry directly.
   // Avoids calling system()/xauth in a multithreaded context where waitpid races can deadlock.
   // Strict (CS-3423): exactly 32 hex digits. "%02x" also took a sign, a blank or one digit followed by the end
   // of the string, and then went on reading behind the terminator.
   uint8_t cookie_bin[16];
   bool cookie_ok = strlen(cookie_hex) == 2 * sizeof(cookie_bin);
   for (size_t ci = 0; ci < sizeof(cookie_bin) && cookie_ok; ci++) {
      const char *const digits = cookie_hex + 2 * ci;
      const auto [ptr, ec] = std::from_chars(digits, digits + 2, cookie_bin[ci], 16);
      cookie_ok = ec == std::errc{} && ptr == digits + 2;
   }
   if (cookie_ok) {
      // Under the lock the cleanup uses, not the display lock released above: the
      // cleanup replaces ~/.Xauthority through a temp file and rename(), so an append
      // that lands in the old inode between its read and its rename is discarded with
      // that inode. Two sessions of one user then take each other's cookies away, and
      // the job ends up with a DISPLAY it is not authorised for (CS-2496).
      //
      // Failing to take the lock is not a reason to skip the entry - without it there
      // is no forwarding at all. That case degrades to the previous behaviour.
      // + suffix: xauth_path itself may use the full SGE_PATH_MAX, so a plain
      // SGE_PATH_MAX buffer would silently truncate the lock path (and two jobs
      // would then share one lock file name).
      char xauth_lock_path[SGE_PATH_MAX + sizeof("-shepherd.lock")];
      snprintf(xauth_lock_path, sizeof(xauth_lock_path), "%s-shepherd.lock", xauth_path);
      int xauth_lock_fd = open(xauth_lock_path, O_CREAT | O_RDWR, 0600);
      if (xauth_lock_fd >= 0 && flock(xauth_lock_fd, LOCK_EX) != 0) {
         shepherd_trace("setup_x11_forwarding: cannot acquire lock %s: %s",
                        xauth_lock_path, ocs_strerror(errno));
         close(xauth_lock_fd);
         xauth_lock_fd = -1;
      }

      // Append a FamilyWild Xau record — matches any host/display for this cookie.
      FILE *xaf = fopen(xauth_path, "ab");
      if (xaf != nullptr) {
         const char *auth_name = "MIT-MAGIC-COOKIE-1";
         char display_str[16];
         snprintf(display_str, sizeof(display_str), "%d", g_x11_display_num);
         uint16_t display_len = static_cast<uint16_t>(strlen(display_str));
         uint16_t name_len    = static_cast<uint16_t>(strlen(auth_name));
         // Xau big-endian helper
         auto w16 = [&](uint16_t v) {
            uint8_t b[2] = {static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v & 0xFF)};
            fwrite(b, 1, 2, xaf);
         };
         w16(0xFFFF);        // FamilyWild
         w16(0);             // address length = 0
         w16(display_len);   // display number length
         fwrite(display_str, 1, display_len, xaf);
         w16(name_len);      // auth name length
         fwrite(auth_name, 1, name_len, xaf);
         w16(16);            // auth data length = 16 bytes
         fwrite(cookie_bin, 1, 16, xaf);
         fclose(xaf);
         cookie_written = true;
         shepherd_trace("setup_x11_forwarding: wrote Xau entry to %s for display :%d",
                        xauth_path, g_x11_display_num);
      } else {
         shepherd_trace("setup_x11_forwarding: cannot open %s for writing: %s",
                        xauth_path, ocs_strerror(errno));
      }
      if (xauth_lock_fd >= 0) {
         flock(xauth_lock_fd, LOCK_UN);
         close(xauth_lock_fd);
      }
   } else {
      shepherd_trace("setup_x11_forwarding: cookie_hex parse failed");
   }
   if (cookie_written) {
      // Remember the path and what we wrote, so that cleanup_x11_xauth_entry() can find our record again at
      // session end and tell it apart from the records of other sessions (CS-2188). Published under the mutex
      // of the cleanup, which may run in pty_to_commlib as soon as the listen fd is set (CS-3365); taken only
      // after the per-user file lock was released, because the cleanup takes the two in the other order.
      ocs::uti::ScopedMutex xauth_guard("x11_xauth_mutex", &g_x11_xauth_mutex);
      snprintf(g_x11_xauth_path, sizeof(g_x11_xauth_path), "%s", xauth_path);
      memcpy(g_x11_cookie, cookie_bin, sizeof(g_x11_cookie));
      g_x11_xauth_uid = geteuid();
      g_x11_cookie_written = true;
   }

   // Append DISPLAY and XAUTHORITY to ./environment so the job picks them up.
   FILE *fp = fopen("./environment", "a");
   if (fp != nullptr) {
      fprintf(fp, "DISPLAY=:%d.0\n", g_x11_display_num);
      fprintf(fp, "XAUTHORITY=%s\n", xauth_path);
      fclose(fp);
      shepherd_trace("setup_x11_forwarding: appended DISPLAY=:%d.0 to ./environment",
                     g_x11_display_num);
   } else {
      shepherd_trace("setup_x11_forwarding: could not open ./environment for appending");
   }

   return true;
}

/**
 * @brief Switch the effective uid back after the Xauthority file work.
 *
 * The switch down to the file's owner is checked, so the way back has to be as
 * well: prev_euid is root here, the shepherd goes on to start processes, and
 * carrying the job owner's effective uid into that would be the wrong state to
 * do it in. A failure must not abort the cleanup, which is the whole point of
 * CS-2498, so it is traced and nothing more -- the same reaction the switch
 * down already has. Like the switch down, it changes the calling thread only
 * (ocs_seteuid(), CS-3410).
 *
 * @param prev_euid the effective uid to return to
 */
static void restore_euid_after_xauth(const uid_t prev_euid) {
   if (ocs_seteuid(prev_euid) != 0) {
      shepherd_trace("cleanup_x11_xauth_entry: cannot switch back to uid %d: %s",
                     (int)prev_euid, ocs_strerror(errno));
   }
}

/**
 * @brief Remove this session's Xau record from the user's ~/.Xauthority.
 *
 * Counterpart to the in-line Xau record append in setup_x11_forwarding()
 * (CS-2188).  Reads ~/.Xauthority record by record, skips the one carrying
 * this session's cookie, and atomically replaces the file via a temp +
 * rename.  A per-file flock at `<.Xauthority>-shepherd.lock` serialises
 * concurrent shepherd cleanups and, since CS-2496, the append side as well
 * -- which takes the same lock now instead of only the display lock.
 *
 * Direct file manipulation (rather than fork+exec'ing the xauth tool)
 * to avoid the system()/waitpid race that the append-side code also
 * avoids — see the comment block before the append in
 * setup_x11_forwarding.
 *
 * No-op if no entry was ever written (g_x11_xauth_path is empty) or if
 * the file is gone.
 *
 * Called without g_x11_mutex: the cleanup does file I/O, possibly on NFS, and switches the euid. It holds
 * g_x11_xauth_mutex, which guards the xauth globals against setup_x11_forwarding() (CS-3365).
 */
static void cleanup_x11_xauth_entry() {
   ocs::uti::ScopedMutex xauth_guard("x11_xauth_mutex", &g_x11_xauth_mutex);
   // Nothing of ours in the file means nothing to remove -- and without a cookie
   // there is no way to tell our record from anybody else's, so rewriting the file
   // could only do harm.
   if (g_x11_xauth_path[0] == '\0' || !g_x11_cookie_written) {
      return;
   }

   // Per-user flock so concurrent shepherd add/remove on the same
   // .Xauthority don't lose each other's edits.
   // + suffix, see setup_x11_forwarding()
   char lock_path[SGE_PATH_MAX + sizeof("-shepherd.lock")];
   snprintf(lock_path, sizeof(lock_path), "%s-shepherd.lock", g_x11_xauth_path);
   // Do the file work as the user who wrote the entry, not as root.
   //
   // setup_x11_forwarding() runs with euid = job owner, which is why appending
   // works. By the time we clean up, euid is root again -- and $HOME is regularly
   // an NFS mount with root_squash, where root is mapped to nobody and may neither
   // create the temp file nor rename it over the user's file. The cleanup then
   // fails silently and leaves one Xau record behind per session (CS-2498).
   struct stat xauth_st;
   uid_t owner_uid = g_x11_xauth_uid;
   if (stat(g_x11_xauth_path, &xauth_st) == 0) {
      owner_uid = xauth_st.st_uid;
   }
   uid_t prev_euid = geteuid();
   bool euid_switched = false;
   if (owner_uid != (uid_t)-1 && prev_euid != owner_uid) {
      // ocs_seteuid(): only this thread acts as the owner, the main thread may be signalling the job as root
      if (ocs_seteuid(owner_uid) == 0) {
         euid_switched = true;
      } else {
         shepherd_trace("cleanup_x11_xauth_entry: cannot switch to uid %d: %s -- trying as uid %d",
                        (int)owner_uid, ocs_strerror(errno), (int)prev_euid);
      }
   }

   // Not being able to lock must not stop the cleanup. $HOME is frequently an NFS
   // mount, and with root_squash the shepherd -- running as root at this point --
   // gets EACCES on the job owner's 0600 lock file. Returning here then leaks one
   // Xau record per session, forever (CS-2498). Serialising is the better case,
   // cleaning up unserialised is still much better than not cleaning up.
   int lock_fd = open(lock_path, O_CREAT | O_RDWR, 0600);
   if (lock_fd < 0) {
      shepherd_trace("cleanup_x11_xauth_entry: cannot open lock %s: %s -- continuing unserialised",
                     lock_path, ocs_strerror(errno));
   } else if (flock(lock_fd, LOCK_EX) != 0) {
      shepherd_trace("cleanup_x11_xauth_entry: cannot acquire lock %s: %s -- continuing unserialised",
                     lock_path, ocs_strerror(errno));
      close(lock_fd);
      lock_fd = -1;
   }

   FILE *src = fopen(g_x11_xauth_path, "rb");
   if (src == nullptr) {
      // No xauth file: nothing to clean.
      if (lock_fd >= 0) { flock(lock_fd, LOCK_UN); close(lock_fd); }
      if (euid_switched) { restore_euid_after_xauth(prev_euid); }
      return;
   }

   // Rewrite in place instead of writing a temp file and renaming it over the
   // original. The rename needs write permission on $HOME, which is regularly an
   // NFS mount with root_squash where even the switch to the owner does not buy
   // us directory rights reliably -- and a cleanup that cannot write leaves one
   // Xau record behind per session (CS-2498). Writing into the file itself needs
   // nothing but the file's own permissions.
   //
   // The price is atomicity: a reader arriving mid-write sees a truncated file.
   // The lock above covers the shepherds against each other; the window against
   // an unrelated xauth reader is a few hundred microseconds for a file of a few
   // hundred bytes, against a leak that is permanent.
   std::vector<char> keep_buf;
   keep_buf.reserve(4096);
   auto keep_append = [&](const void *data, const size_t len) {
      const auto *bytes = static_cast<const char *>(data);
      keep_buf.insert(keep_buf.end(), bytes, bytes + len);
   };

   // Our own record is the one that carries both this session's display number and
   // the cookie -- and there is exactly one of it, so at most one is dropped.
   //
   // Neither field identifies the session on its own. The display number is
   // released by the caller before we get here, so another shepherd may already
   // have taken it; and the cookie is the cookie of the user's real display, which
   // the client reads with "xauth list" -- every session of that user sends the
   // same 16 bytes. Matching on either alone removes the records of sessions that
   // are still running (CS-2496, CS-2498).
   char target_display_str[16];
   snprintf(target_display_str, sizeof(target_display_str), "%d", g_x11_display_num);
   size_t target_display_len = strlen(target_display_str);
   bool removed_own = false;

   auto read_u16 = [&](uint16_t *out) -> bool {
      uint8_t b[2];
      if (fread(b, 1, 2, src) != 2) return false;
      *out = static_cast<uint16_t>((static_cast<uint16_t>(b[0]) << 8) | b[1]);
      return true;
   };
   auto write_u16 = [&](uint16_t v) {
      uint8_t b[2] = {static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v & 0xFF)};
      keep_append(b, 2);
   };

   int removed = 0;
   while (true) {
      uint16_t family;
      if (!read_u16(&family)) break;  // clean EOF
      uint16_t addr_len;
      if (!read_u16(&addr_len)) break;
      char addr_buf[256];
      size_t addr_n = std::min<size_t>(addr_len, sizeof(addr_buf));
      if (fread(addr_buf, 1, addr_n, src) != addr_n) break;
      uint16_t disp_len;
      if (!read_u16(&disp_len)) break;
      char disp_buf[16];
      size_t disp_n = std::min<size_t>(disp_len, sizeof(disp_buf));
      if (fread(disp_buf, 1, disp_n, src) != disp_n) break;
      uint16_t name_len;
      if (!read_u16(&name_len)) break;
      char name_buf[64];
      size_t name_n = std::min<size_t>(name_len, sizeof(name_buf));
      if (fread(name_buf, 1, name_n, src) != name_n) break;
      uint16_t data_len;
      if (!read_u16(&data_len)) break;
      char data_buf[256];
      size_t data_n = std::min<size_t>(data_len, sizeof(data_buf));
      if (fread(data_buf, 1, data_n, src) != data_n) break;

      // Drop our own record: display number and cookie must both match, and only
      // the first such record goes -- see the note above the loop.
      if (!removed_own &&
          disp_n == target_display_len &&
          memcmp(disp_buf, target_display_str, target_display_len) == 0 &&
          data_n == sizeof(g_x11_cookie) &&
          memcmp(data_buf, g_x11_cookie, sizeof(g_x11_cookie)) == 0) {
         removed_own = true;
         removed++;
         continue;
      }

      // Keep this record.
      write_u16(family);
      write_u16(addr_len);
      keep_append(addr_buf, addr_n);
      write_u16(disp_len);
      keep_append(disp_buf, disp_n);
      write_u16(name_len);
      keep_append(name_buf, name_n);
      write_u16(data_len);
      keep_append(data_buf, data_n);
   }

   fclose(src);

   if (removed == 0) {
      shepherd_trace("cleanup_x11_xauth_entry: no entry of this session found (display :%d)",
                     g_x11_display_num);
   } else {
      int fd = open(g_x11_xauth_path, O_WRONLY);
      if (fd < 0) {
         shepherd_trace("cleanup_x11_xauth_entry: cannot open %s for writing: %s",
                        g_x11_xauth_path, ocs_strerror(errno));
      } else {
         bool ok = true;
         size_t off = 0;
         while (off < keep_buf.size()) {
            ssize_t n = write(fd, keep_buf.data() + off, keep_buf.size() - off);
            if (n <= 0) { ok = false; break; }
            off += static_cast<size_t>(n);
         }
         if (ok && ftruncate(fd, static_cast<off_t>(keep_buf.size())) != 0) { ok = false; }
         close(fd);
         if (ok) {
            // Our record is gone; a second call (see close_parent_loop) must not
            // rewrite the file again.
            g_x11_cookie_written = false;
            shepherd_trace("cleanup_x11_xauth_entry: removed %d xauth entry/entries of this session (display :%d)",
                           removed, g_x11_display_num);
         } else {
            shepherd_trace("cleanup_x11_xauth_entry: writing %s failed: %s",
                           g_x11_xauth_path, ocs_strerror(errno));
         }
      }
   }
   if (lock_fd >= 0) {
      flock(lock_fd, LOCK_UN);
      close(lock_fd);
   }
   if (euid_switched) {
      restore_euid_after_xauth(prev_euid);
   }
}

#ifdef MSG_NOSIGNAL
/// send() flags for an X11 socket: never block, report a closed peer as EPIPE instead of SIGPIPE
static constexpr int X11_SEND_FLAGS = MSG_DONTWAIT | MSG_NOSIGNAL;
#else
/// send() flags for an X11 socket: never block; the shepherd handles SIGPIPE, a closed peer is EPIPE as well
static constexpr int X11_SEND_FLAGS = MSG_DONTWAIT;
#endif

/**
 * @brief Write to the X11 socket of a job's X client without blocking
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
 * @brief Hand data from the real X server to a job's X client without blocking the receive thread
 *
 * commlib_to_pty receives the stdin of the job, the control messages and the X11 data of all channels. A blocking
 * write to a job X client that does not read would stop all of them (CS-3406). So the data is written as far as the
 * socket takes it, the rest is queued in #g_x11_pending and written by pty_to_commlib once the socket can take it.
 * Data queued before is written first, the stream keeps its order. A client with more than #X11_MAX_PENDING bytes
 * queued is too slow: its connection is shut down, pty_to_commlib then reads its end, closes it and tells the qrsh
 * client with X11_CLOSE_MSG.
 *
 * @param conn_id the channel; its connection must be open and not closing
 * @param data    the bytes for the job's X client
 * @param len     number of bytes
 * @return true if data was queued into an empty queue and pty_to_commlib must be woken up
 * @note MT-NOTE: to be called with #g_x11_mutex held
 */
static bool x11_queue_for_job(const int conn_id, const char *data, size_t len) {
   std::string &pending = g_x11_pending[conn_id];
   const int fd = g_x11_client_fds[conn_id];
   if (pending.empty()) {
      const ssize_t sent = x11_try_send(fd, data, len);
      if (sent < 0) {
         // the job's X client is gone; pty_to_commlib reads the end of the connection and closes it
         return false;
      }
      data += sent;
      len -= static_cast<size_t>(sent);
   }
   if (len == 0) {
      return false;
   }
   if (pending.size() + len > X11_MAX_PENDING) {
      shepherd_trace("commlib_to_pty: X11 conn %d: the job's X client does not read, %zu bytes are queued, shutting "
                     "the connection down", conn_id, pending.size());
      shutdown(fd, SHUT_RDWR);
      pending.clear();
      pending.shrink_to_fit();
      return false;
   }
   const bool wake = pending.empty();
   pending.append(data, len);
   return wake;
}

/**
 * @brief Write queued data to a job's X client as far as its socket takes it
 *
 * Called by pty_to_commlib when select() reports the socket writable, see x11_queue_for_job().
 *
 * @param conn_id the channel
 * @note MT-NOTE: to be called with #g_x11_mutex held
 */
static void x11_flush_to_job(const int conn_id) {
   std::string &pending = g_x11_pending[conn_id];
   if (pending.empty() || g_x11_client_fds[conn_id] < 0) {
      return;
   }
   const ssize_t sent = x11_try_send(g_x11_client_fds[conn_id], pending.data(), pending.size());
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
 * @brief Wake pty_to_commlib's select() up, see x11_queue_for_job()
 */
static void x11_wakeup_pty_to_commlib() {
   if (g_x11_wakeup_pipe[1] != -1) {
      const char byte = 'x';
      // a full pipe already holds a wakeup, the result does not matter
      [[maybe_unused]] const ssize_t ret = write(g_x11_wakeup_pipe[1], &byte, 1);
   }
}

/**
 * @brief Write to the pipe through which the child waits for the start of the job
 *
 * The write is done under #g_pipe_to_child_mutex, so pty_to_commlib cannot close the pipe meanwhile and the write
 * cannot reach a descriptor that was given to another file (CS-3406).
 *
 * @param data the bytes to write
 * @param len  number of bytes
 * @return true if all bytes were written, false if not or if the pipe is already closed
 */
static bool write_to_child(const char *data, const size_t len) {
   ocs::uti::ScopedMutex guard("pipe_to_child_mutex", &g_pipe_to_child_mutex);
   if (g_p_ijs_fds->pipe_to_child == -1) {
      shepherd_trace("write_to_child: the pipe to the child is already closed");
      return false;
   }
   return write(g_p_ijs_fds->pipe_to_child, data, len) == static_cast<ssize_t>(len);
}

/**
 * @brief Close the pipe through which the child waited for the start of the job
 *
 * Called by pty_to_commlib once the job produced output, so the job runs. Closed under #g_pipe_to_child_mutex
 * against a concurrent write_to_child() (CS-3406). Does nothing if the pipe is already closed.
 */
static void close_pipe_to_child() {
   ocs::uti::ScopedMutex guard("pipe_to_child_mutex", &g_pipe_to_child_mutex);
   if (g_p_ijs_fds->pipe_to_child != -1) {
      shepherd_trace("pty_to_commlib: closing pipe to child");
      close(g_p_ijs_fds->pipe_to_child);
      g_p_ijs_fds->pipe_to_child = -1;
   }
}

/**
 * @brief Entry point and main loop of the pty_to_commlib thread
 *
 * Reads data from the pty and the job's pipes and writes it to the commlib; accepts X11 connections of the job
 * and relays their data to the client, and writes the data that commlib_to_pty queued for a job X client once its
 * socket can take it (CS-3406). This thread alone closes the X11 connections of the job, because it has
 * them in its select() (CS-3404); commlib_to_pty only shuts one down when the client closed its side. It reaches
 * the client only through send_buf(), send_to_client(), messages_in_send_queue() and
 * wait_for_send_queue_drained(), which use the connection under #g_comm_mutex, because commlib_to_pty swaps it
 * after a reconnect (CS-3404).
 *
 * @param t_conf pointer to the cl_thread_settings_t struct of the thread
 * @return always nullptr
 */
static void *pty_to_commlib(void *t_conf) {
   int                  do_exit = 0;
   int                  fd_max = 0;
   int                  ret;
   fd_set               read_fds;
   fd_set               write_fds;
   struct timeval       timeout;
   // The working buffers (BUFSIZE = 64k) are static: the main thread cancels this thread in
   // thread_testcancel() below, a heap buffer would never be freed then. There is only one
   // pty_to_commlib thread per shepherd.
   static char          stdout_buf[BUFSIZE];
   static char          stderr_buf[BUFSIZE];
   int                  stdout_bytes = 0;
   int                  stderr_bytes = 0;
   bool                 b_select_timeout = false;
   DSTRING_STATIC(err_msg, MAX_STRING_SIZE);

   /* Report to thread lib that this thread starts up now */
   thread_func_startup(t_conf);

   /* The main loop of this thread */
   while (do_exit == 0) {
      /* Fill fd_set for select */
      FD_ZERO(&read_fds);
      FD_ZERO(&write_fds);

      if (g_p_ijs_fds->pty_master != -1) {
         FD_SET(g_p_ijs_fds->pty_master, &read_fds);
      }
      if (g_p_ijs_fds->pipe_out != -1) {
         FD_SET(g_p_ijs_fds->pipe_out, &read_fds);
      }
      if (g_p_ijs_fds->pipe_err != -1) {
         FD_SET(g_p_ijs_fds->pipe_err, &read_fds);
      }
      fd_max = std::max(g_p_ijs_fds->pty_master, g_p_ijs_fds->pipe_out);
      fd_max = std::max(fd_max, g_p_ijs_fds->pipe_err);

      // Add X11 listen socket and any active X11 client connection fds
      int local_x11_client_fds[X11_MAX_CONNS];
      bool local_x11_pending[X11_MAX_CONNS];
      int x11_listen;
      {
         ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
         x11_listen = g_x11_listen_fd;
         memcpy(local_x11_client_fds, g_x11_client_fds, sizeof(local_x11_client_fds));
         for (int xi = 0; xi < X11_MAX_CONNS; xi++) {
            local_x11_pending[xi] = !g_x11_pending[xi].empty();
         }
      }
      // CS-3406: commlib_to_pty wakes this select() up when it queued data for a job X client
      if (g_x11_wakeup_pipe[0] != -1) {
         FD_SET(g_x11_wakeup_pipe[0], &read_fds);
         fd_max = std::max(fd_max, g_x11_wakeup_pipe[0]);
      }
      if (x11_listen >= 0) {
         FD_SET(x11_listen, &read_fds);
         if (x11_listen > fd_max) {
            fd_max = x11_listen;
         }
      }
      for (int xi = 0; xi < X11_MAX_CONNS; xi++) {
         if (local_x11_client_fds[xi] >= 0) {
            FD_SET(local_x11_client_fds[xi], &read_fds);
            if (local_x11_pending[xi]) {
               FD_SET(local_x11_client_fds[xi], &write_fds);
            }
            if (local_x11_client_fds[xi] > fd_max) {
               fd_max = local_x11_client_fds[xi];
            }
         }
      }

#ifdef EXTENSIVE_TRACING
      shepherd_trace("pty_to_commlib: g_p_ijs_fds->pty_master = %d, "
                     "g_p_ijs_fds->pipe_out = %d, "
                     "g_p_ijs_fds->pipe_err = %d, fd_max = %d",
                     g_p_ijs_fds->pty_master, g_p_ijs_fds->pipe_out,
                     g_p_ijs_fds->pipe_err, fd_max);
#endif
      /* Fill timeout struct for select */
      b_select_timeout = false;
      if (do_exit == 1) {
         /* If we know that we have to exit, don't wait for data,
          * just peek into the fds and read all data available from the buffers. */
         timeout.tv_sec  = 0;
         timeout.tv_usec = 0;
      } else {
         if ((stdout_bytes > 0 && stdout_bytes < 256)
             || messages_in_send_queue() > 0) {
            /*
             * If we just received few data, wait another 10 milliseconds if new
             * data arrives to avoid sending data over the network in too small junks.
             * Also retry to send the messages that are still in the queue ASAP.
             */
            timeout.tv_sec  = 0;
            timeout.tv_usec = 10000;
         } else {
            /* Standard timeout is one second */
            timeout.tv_sec = 1;
            timeout.tv_usec = 0;
         }
      }
#ifdef EXTENSIVE_TRACING
      shepherd_trace("pty_to_commlib: doing select() with %d seconds, "
                     "%d usec timeout", timeout.tv_sec, timeout.tv_usec);
#endif
      /* Wait blocking for data from pty or pipe */
      errno = 0;
      ret = select(fd_max+1, &read_fds, &write_fds, nullptr, &timeout);
      thread_testcancel(t_conf);
/* This is a workaround for Darwin, where thread_testcancel() doesn't work.
 * TODO: Find the reason why it doesn't work and remove the workaround
 */
      if (g_raised_event > 0) {
         do_exit = 1;
      }
#ifdef EXTENSIVE_TRACING
      shepherd_trace("pty_to_commlib: select() returned %d", ret);
#endif
      if (ret < 0) {
         /* select error */
#ifdef EXTENSIVE_TRACING
         shepherd_trace("pty_to_commlib: select() returned %d, reason: %d, %s", ret, errno, ocs_strerror(errno));
#endif
         if (errno == EINTR) {
            /* If we have a buffer, send it now (as we don't want to care about
             * how long we actually waited), then just continue, the top of the
             * loop will handle signals.
             * b_select_timeout tells the bottom of the loop to send the buffer.
             */

            /* ATTENTION: Don't call shepherd_trace() here, because on some
             * architectures it causes another EINTR, leading to a infinte loop.
             */
            b_select_timeout = true;
         } else {
            shepherd_trace("pty_to_commlib: select() error -> exiting");
            do_exit = 1;
         }
      } else if (ret == 0) {
         /* timeout, if we have a buffer, send it now */
#ifdef EXTENSIVE_TRACING
         shepherd_trace("pty_to_commlib: select() timeout");
#endif
         b_select_timeout = true;
      } else {
         /* at least one fd is ready to read from */
         ret = 0;
         /* now we can be sure that our child has started the job,
          * we can close the pipe_to_child now
          */
         if (g_p_ijs_fds->pty_master != -1 && FD_ISSET(g_p_ijs_fds->pty_master, &read_fds)) {
#ifdef EXTENSIVE_TRACING
            shepherd_trace("pty_to_commlib: reading from ptym");
#endif
            ret = append_to_buf(g_p_ijs_fds->pty_master, stdout_buf, &stdout_bytes);
#ifdef EXTENSIVE_TRACING
            trace_buf(stdout_buf, ret, "pty_to_commlib: appended %d bytes, stdout_buf = ",
                      ret, stdout_buf);
#endif
         }
         if (ret >= 0 && g_p_ijs_fds->pipe_out != -1
             && FD_ISSET(g_p_ijs_fds->pipe_out, &read_fds)) {
#ifdef EXTENSIVE_TRACING
            shepherd_trace("pty_to_commlib: reading from pipe_out");
#endif
            ret = append_to_buf(g_p_ijs_fds->pipe_out, stdout_buf, &stdout_bytes);

#ifdef EXTENSIVE_TRACING
            trace_buf(stdout_buf, ret, "pty_to_commlib: appended %d bytes, stdout_buf = ",
                      ret, stdout_buf);
#endif
         }
         if (ret < 0) {
            shepherd_trace("pty_to_commlib: STDOUT was closed. Our child seems to have exited -> exiting");
            do_exit = 1;
         }
         if (g_p_ijs_fds->pipe_err != -1
             && FD_ISSET(g_p_ijs_fds->pipe_err, &read_fds)) {
#ifdef EXTENSIVE_TRACING
            shepherd_trace("pty_to_commlib: reading from pipe_err");
#endif
            ret = append_to_buf(g_p_ijs_fds->pipe_err, stderr_buf, &stderr_bytes);
#ifdef EXTENSIVE_TRACING
            trace_buf(stderr_buf, ret, "pty_to_commlib: appended %d bytes, stderr_buf = ",
                      ret, stderr_buf);
#endif
         }
         if (ret < 0) {
            /* A fd was closed, likely our child has exited, we can exit, too. */
            shepherd_trace("pty_to_commlib: STDERR was closed. Our child seems to have exited -> exiting");
            do_exit = 1;
         } else if (ret > 0) {
            close_pipe_to_child();
         }

         // Handle new X11 connections from the job (accept on listen socket)
         if (x11_listen >= 0 && FD_ISSET(x11_listen, &read_fds)) {
            int new_fd = accept(x11_listen, nullptr, nullptr);
            if (new_fd >= 0) {
               // Find an unused conn_id (round-robin search)
               int conn_id = -1;
               uint16_t generation = 0;
               {
                  ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                  for (int attempt = 0; attempt < X11_MAX_CONNS; attempt++) {
                     int cid = (g_x11_next_conn_id + attempt) % X11_MAX_CONNS;
                     if (g_x11_client_fds[cid] < 0) {
                        g_x11_client_fds[cid] = new_fd;
                        g_x11_client_closing[cid] = false;
                        g_x11_client_gen[cid] = ++g_x11_next_gen;
                        g_x11_next_conn_id = (cid + 1) % X11_MAX_CONNS;
                        conn_id = cid;
                        generation = g_x11_client_gen[cid];
                        break;
                     }
                  }
               }
               if (conn_id >= 0) {
                  // Tell client about the new connection so it can connect to the real X server
                  char open_msg[X11_CHANNEL_HEADER_SIZE];
                  ocs_ijs_x11_put_channel(open_msg, conn_id, generation);
                  DSTRING_STATIC(x11_err, MAX_STRING_SIZE);
                  send_to_client((unsigned char *)open_msg, X11_CHANNEL_HEADER_SIZE, X11_OPEN_MSG, &x11_err);
                  shepherd_trace("pty_to_commlib: X11 connection accepted, conn_id %d generation %d fd %d", conn_id,
                                 generation, new_fd);
               } else {
                  shepherd_trace("pty_to_commlib: X11_MAX_CONNS reached, refusing X11 connection");
                  close(new_fd);
               }
            }
         }

         // CS-3406: drain the wakeup pipe, then write queued data to the job's X clients that can take it
         if (g_x11_wakeup_pipe[0] != -1 && FD_ISSET(g_x11_wakeup_pipe[0], &read_fds)) {
            char drain[64];
            while (read(g_x11_wakeup_pipe[0], drain, sizeof(drain)) > 0) {
            }
         }
         for (int xi = 0; xi < X11_MAX_CONNS; xi++) {
            if (local_x11_client_fds[xi] >= 0 && FD_ISSET(local_x11_client_fds[xi], &write_fds)) {
               ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
               if (g_x11_client_fds[xi] == local_x11_client_fds[xi]) {
                  x11_flush_to_job(xi);
               }
            }
         }

         // Relay data from X11 job clients to the qrsh client (→ real X server)
         static char x11_buf[X11_CHANNEL_HEADER_SIZE + BUFSIZE];
         for (int xi = 0; xi < X11_MAX_CONNS; xi++) {
            if (local_x11_client_fds[xi] >= 0 && FD_ISSET(local_x11_client_fds[xi], &read_fds)) {
               int nread = read(local_x11_client_fds[xi], x11_buf + X11_CHANNEL_HEADER_SIZE, BUFSIZE - 1);
               if (nread <= 0) {
                  // CS-3404: this thread alone closes the fd, it has it in its select(); commlib_to_pty only shuts
                  // it down when the client closed its side, and then the client needs no X11_CLOSE_MSG
                  bool closed_by_client = false;
                  uint16_t generation = 0;
                  {
                     ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                     if (g_x11_client_fds[xi] == local_x11_client_fds[xi]) {
                        closed_by_client = g_x11_client_closing[xi];
                        generation = g_x11_client_gen[xi];
                        close(g_x11_client_fds[xi]);
                        g_x11_client_fds[xi] = -1;
                        g_x11_client_closing[xi] = false;
                        g_x11_pending[xi].clear();
                        g_x11_pending[xi].shrink_to_fit();
                     }
                  }
                  if (closed_by_client) {
                     shepherd_trace("pty_to_commlib: X11 client conn %d closed after the client closed it", xi);
                  } else {
                     shepherd_trace("pty_to_commlib: X11 client conn %d closed by job", xi);
                     ocs_ijs_x11_put_channel(x11_buf, xi, generation);
                     DSTRING_STATIC(x11_err, MAX_STRING_SIZE);
                     send_to_client((unsigned char *)x11_buf, X11_CHANNEL_HEADER_SIZE, X11_CLOSE_MSG, &x11_err);
                  }
               } else {
                  // CS-3404: data still buffered after the client closed its side is dropped, the client no longer
                  // knows the conn_id, and it may be given to a new connection
                  bool closing;
                  uint16_t generation;
                  {
                     ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                     closing = g_x11_client_closing[xi];
                     generation = g_x11_client_gen[xi];
                  }
                  if (!closing) {
                     ocs_ijs_x11_put_channel(x11_buf, xi, generation);
                     DSTRING_STATIC(x11_err, MAX_STRING_SIZE);
                     send_to_client((unsigned char *)x11_buf,
                                    static_cast<unsigned long>(nread) + X11_CHANNEL_HEADER_SIZE, X11_DATA_MSG,
                                    &x11_err);
                  }
               }
            }
         }

      } // At least one file handle was ready to read.

      /* Always send stderr buffer immediately */
      if (stderr_bytes != 0) {
         ret = send_buf(stderr_buf, stderr_bytes, STDERR_DATA_MSG);
#ifdef EXTENSIVE_TRACING
         shepherd_trace("pty_to_commlib: send %d bytes of stderr data", stderr_bytes);
#endif
         if (ret == 0) {
            stderr_bytes = 0;
         } else if (g_ijs_reconnect_timeout > 0) {
            // CS-2144: reconnect is enabled; the failure is most likely commlib_to_pty's
            // counterpart detecting a client disconnect.  Preserve the buffered output and
            // wait — commlib_to_pty's polling loop may swap g_comm_handle and the next
            // send_buf will go through on the new connection.  If the grace period expires
            // without a reconnect, the job will be SIGKILL'd and the PTY will close, which
            // ends this thread via the normal STDOUT/STDERR closed path.
            shepherd_trace("pty_to_commlib: stderr send_buf failed in reconnect window; preserving %d bytes", stderr_bytes);
         } else {
            shepherd_trace("pty_to_commlib: send_buf() returned %d " "-> exiting", ret);
            do_exit = 1;
         }
      }
      /*
       * Send stdout_buf if there is enough data in it
       * OR if there was a select timeout (don't wait too long to send data)
       * OR if we will exit the loop now and there is data in the stdout_buf
       */
      if (stdout_bytes >= 256 ||
          (b_select_timeout && stdout_bytes > 0) ||
          (do_exit == 1 && stdout_bytes > 0)) {
#ifdef EXTENSIVE_TRACING
         shepherd_trace("pty_to_commlib: sending %d bytes of stdout data", stdout_bytes);
#endif
         ret = send_buf(stdout_buf, stdout_bytes, STDOUT_DATA_MSG);
         if (ret == 0) {
            stdout_bytes = 0;
         } else if (g_ijs_reconnect_timeout > 0) {
            // CS-2144: see matching comment in the stderr branch above — preserve the
            // buffered output so the next send goes through after a successful reconnect.
            shepherd_trace("pty_to_commlib: stdout send_buf failed in reconnect window; preserving %d bytes", stdout_bytes);
         } else {
            stdout_bytes = 0;
            shepherd_trace("pty_to_commlib: send_buf() failed -> exiting");
            do_exit = 1;
         }
         int flush_ret = wait_for_send_queue_drained(&err_msg);
         if (flush_ret > 0) {
            // comm_flush_write_messages reported an error - log to trace file
            shepherd_trace("pty_to_commlib: comm_flush_write_messages() returned error %d: %s",
                           flush_ret, sge_dstring_get_string(&err_msg));

         } else if (flush_ret < 0) {
#ifdef EXTENSIVE_TRACING
            shepherd_trace("pty_to_commlib: comm_flush_write_messages() did %d retries", -flush_ret);
#endif
         } else {
#ifdef EXTENSIVE_TRACING
            shepherd_trace("pty_to_commlib: comm_flush_write_messages() succeeded without retries");
#endif
         }
      }
   }

#ifdef EXTENSIVE_TRACING
   shepherd_trace("pty_to_commlib: shutting down thread");
#endif

   // Close X11 listen socket and all X11 client connections
   bool x11_was_listening = false;
   {
      ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
      if (g_x11_listen_fd >= 0) {
         close(g_x11_listen_fd);
         g_x11_listen_fd = -1;
         if (g_x11_socket_path[0] != '\0') {
            unlink(g_x11_socket_path);
         }
         x11_was_listening = true;
      }
      for (int xi = 0; xi < X11_MAX_CONNS; xi++) {
         if (g_x11_client_fds[xi] >= 0) {
            close(g_x11_client_fds[xi]);
            g_x11_client_fds[xi] = -1;
         }
         g_x11_client_closing[xi] = false;
         g_x11_pending[xi].clear();
         g_x11_pending[xi].shrink_to_fit();
      }
   }
   if (x11_was_listening) {
      // CS-2188: also drop our entry from ~/.Xauthority so it doesn't accumulate across sessions; done outside
      // the X11 mutex because of its file I/O (CS-3365)
      cleanup_x11_xauth_entry();
   }

   thread_func_cleanup(t_conf);

/* TODO: This could cause race conditions in the main thread, replace with pthread_condition */
/* HP: How can this cause race conditions? */
#ifdef EXTENSIVE_TRACING
   shepherd_trace("pty_to_commlib: raising event for main thread");
#endif
   g_raised_event = 2;
   thread_trigger_event(&g_thread_main);

#ifdef EXTENSIVE_TRACING
   shepherd_trace("pty_to_commlib: leaving pty_to_commlib thread");
#endif
   return nullptr;
}

/**
 * @brief End the X11 channels of the job after a reconnect
 *
 * The connections to the real X server ended with the old client, the new client knows none of the channels. Each
 * open channel is shut down and marked closing, so pty_to_commlib reads its end, closes it and sends no X11_CLOSE_MSG
 * to the new client; the job's X client sees the end of its connection. A message of the old client that still
 * names such a channel carries a generation that no channel has any more and is dropped (CS-3406).
 */
static void retire_x11_channels() {
   ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
   for (int xi = 0; xi < X11_MAX_CONNS; xi++) {
      if (g_x11_client_fds[xi] >= 0 && !g_x11_client_closing[xi]) {
         shepherd_trace("commlib_to_pty: reconnect ends X11 conn %d generation %d", xi, g_x11_client_gen[xi]);
         shutdown(g_x11_client_fds[xi], SHUT_RDWR);
         g_x11_client_closing[xi] = true;
      }
   }
}

/**
 * @brief Run the IJS reconnect grace period: SIGSTOP the job, poll for reconnect.info,
 * attempt the handshake when it appears, swap g_comm_handle on success.
 *
 * Called from commlib_to_pty after the inner receive loop detected a client disconnect.
 * The polling loop runs at 1-second granularity for up to g_ijs_reconnect_timeout
 * seconds.  When reconnect.info appears the helper parses {host, port, token}, opens a
 * new commlib client connection to {host, port}, sends RECONNECT_REQUEST_MSG carrying
 * the token, and waits up to 5 seconds on the new handle for RECONNECT_ACCEPT_MSG.
 *
 * On a successful handshake:
 *   - g_comm_handle and g_hostname are swapped to the new client under g_comm_mutex
 *   - then the old handle is shut down (it has been dead since the disconnect); no other
 *     thread can still use it, they use the pair only under g_comm_mutex (CS-3404)
 *   - the X11 channels of the old client are ended, see retire_x11_channels() (CS-3406)
 *   - the job is SIGCONT'd (also thaws the cgroup that SIGSTOP froze)
 *   - returns true; the caller re-enters the inner receive loop on the new handle.
 *
 * On expiry or any handshake failure: returns false; the caller falls through to the
 * normal SIGCONT-then-SIGKILL path.
 */
static bool attempt_reconnect_grace_period() {
   shepherd_trace("commlib_to_pty: client disconnected, suspending job and polling for reconnect (timeout=%d s)",
                  g_ijs_reconnect_timeout);
   shepherd_signal_job(-g_job_pid, SIGSTOP);

   const char *reconnect_info_path = "reconnect.info";
   const time_t deadline = time(nullptr) + g_ijs_reconnect_timeout;
   DSTRING_STATIC(err_msg, MAX_STRING_SIZE);

   while (time(nullptr) < deadline) {
      sleep(1);

      struct stat st{};
      if (stat(reconnect_info_path, &st) != 0) {
         continue;
      }

      shepherd_trace("commlib_to_pty: reconnect.info appeared, parsing");

      char client_host[256] = {0};
      int  client_port      = 0;
      char token[256]       = {0};
      if (parse_reconnect_info(reconnect_info_path, client_host, sizeof(client_host),
                               &client_port, token, sizeof(token)) != 0) {
         shepherd_trace("commlib_to_pty: reconnect.info malformed; unlinking and continuing to poll");
         unlink(reconnect_info_path);
         continue;
      }

      shepherd_trace("commlib_to_pty: attempting reconnect to %s:%d", client_host, client_port);

      COMM_HANDLE *new_handle = nullptr;
      int orc = comm_open_connection(false, g_ijs_framework, COMM_CLIENT, client_port,
                                     COMM_SERVER, client_host, g_job_owner,
                                     &new_handle, &err_msg);
      if (orc != COMM_RETVAL_OK) {
         shepherd_trace("commlib_to_pty: reconnect comm_open_connection failed: %s",
                        sge_dstring_get_string(&err_msg));
         unlink(reconnect_info_path);
         continue;
      }

      int wrc = (int)comm_write_message(new_handle, client_host, COMM_SERVER, 1,
                                        (unsigned char *)token, strlen(token) + 1,
                                        RECONNECT_REQUEST_MSG, &err_msg);
      if (wrc <= 0) {
         shepherd_trace("commlib_to_pty: reconnect comm_write_message failed: %s",
                        sge_dstring_get_string(&err_msg));
         comm_shutdown_connection(new_handle, COMM_SERVER, client_host, &err_msg);
         unlink(reconnect_info_path);
         continue;
      }

      shepherd_trace("commlib_to_pty: RECONNECT_REQUEST_MSG sent, awaiting ACK (5 s)");

      cl_com_set_synchron_receive_timeout(new_handle, 5);
      recv_message_t reply{};
      reply.cl_message = nullptr;
      reply.data       = nullptr;
      int rrc = comm_recv_message(new_handle, &reply, &err_msg);

      bool accepted = (rrc == COMM_RETVAL_OK && reply.type == RECONNECT_ACCEPT_MSG);
      const int reply_type = (rrc == COMM_RETVAL_OK) ? (int)reply.type : -1;

      // CS-2145: parse the new client's PTY winsize from the ACCEPT payload so we can
      // apply it before SIGCONT — the new client almost always has different geometry
      // than the original and any output written between SIGCONT and the first SIGWINCH
      // would be formatted for the wrong size.
      struct winsize new_ws{};
      bool got_new_ws = false;
      if (accepted && reply.data != nullptr && reply.cl_message != nullptr) {
         int row = 0, col = 0, xpix = 0, ypix = 0;
         // reply.data points into the exactly-message_length-sized commlib buffer and is
         // NOT NUL-terminated; copy the (small) WS payload into a bounded, terminated
         // buffer before sscanf so it cannot read past the heap allocation (CWE-125, CS-2347).
         char ws_buf[64];
         const size_t ws_len = (reply.cl_message->message_length > 1)
                             ? std::min(static_cast<size_t>(reply.cl_message->message_length - 1),
                                        sizeof(ws_buf) - 1)
                             : 0;
         memcpy(ws_buf, reply.data, ws_len);
         ws_buf[ws_len] = '\0';
         // strict (CS-3423): exactly "WS <row> <col> <xpixel> <ypixel>", otherwise the old geometry stays
         constexpr std::string_view ws_prefix = "WS ";
         const std::string_view ws_text{ws_buf};
         if (ws_text.starts_with(ws_prefix) &&
             ocs::uti::parse_numbers(ws_text.substr(ws_prefix.size()), row, col, xpix, ypix) && row > 0 && col > 0) {
            new_ws.ws_row    = (unsigned short) row;
            new_ws.ws_col    = (unsigned short) col;
            new_ws.ws_xpixel = (unsigned short) xpix;
            new_ws.ws_ypixel = (unsigned short) ypix;
            got_new_ws = true;
         }
      }
      comm_free_message(&reply, &err_msg);

      if (!accepted) {
         shepherd_trace("commlib_to_pty: handshake failed (rc=%d, msg_type=%d); closing new handle",
                        rrc, reply_type);
         comm_shutdown_connection(new_handle, COMM_SERVER, client_host, &err_msg);
         unlink(reconnect_info_path);
         continue;
      }

      shepherd_trace("commlib_to_pty: RECONNECT_ACCEPT_MSG received from %s:%d, swapping handle and resuming job",
                     client_host, client_port);
      // Tear down OLD g_comm_handle.  The old client is gone; this connection has been
      // dead since the disconnect that started the grace period.
      // CS-3404: swap under g_comm_mutex first, then shut the old handle down: the other threads use the pair only
      // under the mutex, so none of them can still be using the old handle while the commlib frees it.
      COMM_HANDLE *old_handle;
      char *old_hostname;
      {
         ocs::uti::ScopedMutex comm_guard("comm_mutex", &g_comm_mutex);
         old_handle = g_comm_handle;
         old_hostname = g_hostname;
         g_comm_handle = new_handle;
         g_hostname = strdup(client_host);
      }
      DSTRING_STATIC(old_err, MAX_STRING_SIZE);
      comm_shutdown_connection(old_handle, COMM_SERVER, old_hostname, &old_err);
      retire_x11_channels();
      sge_free(&old_hostname);
      cl_com_set_synchron_receive_timeout(g_comm_handle, 1);

      // CS-2145: apply the new client's PTY winsize *before* SIGCONT so the job resumes
      // with correct geometry. If the ACCEPT payload didn't carry usable dimensions
      // (older client, ioctl failure), leave the PTY at the previous size — the next
      // SIGWINCH from the new client will catch us up via the normal WINDOW_SIZE_CTRL_MSG
      // path.
      if (got_new_ws && g_p_ijs_fds != nullptr && g_p_ijs_fds->pty_master != -1) {
         ioctl(g_p_ijs_fds->pty_master, TIOCSWINSZ, &new_ws);
         shepherd_trace("commlib_to_pty: applied reconnect winsize %d x %d to PTY before SIGCONT",
                        (int) new_ws.ws_row, (int) new_ws.ws_col);
      } else {
         shepherd_trace("commlib_to_pty: no usable winsize in ACCEPT payload; keeping previous PTY size");
      }

      // SIGCONT thaws the systemd cgroup and resumes the job.
      shepherd_signal_job(-g_job_pid, SIGCONT);

      unlink(reconnect_info_path);
      return true;
   }

   shepherd_trace("commlib_to_pty: reconnect grace period expired");
   // SIGCONT to thaw the frozen cgroup so the caller's SIGKILL actually takes effect.
   shepherd_signal_job(-g_job_pid, SIGCONT);
   return false;
}

/**
 * @brief Entry point and main loop of the commlib_to_pty thread.
 *
 * Reads data from the commlib and writes it to the pty (stdin of the job).
 * In addition to standard control messages (SETTINGS_CTRL_MSG, SUSPEND_CTRL_MSG,
 * WINDOW_SIZE_CTRL_MSG), handles X11 forwarding: X11_AUTH_MSG triggers
 * setup_x11_forwarding() to create the proxy display before the child is unblocked;
 * X11_DATA_MSG relays X protocol bytes from the client's X server to the job's X
 * client socket without blocking, see x11_queue_for_job() (CS-3406); X11_CLOSE_MSG shuts an X11 channel down,
 * pty_to_commlib then closes it (CS-3404).
 *
 * Reconnect (CS-2143/CS-2144): the receive loop is wrapped in an outer loop so that
 * on disconnect the function can enter attempt_reconnect_grace_period() and, on
 * successful reconnect, re-enter the receive loop on the swapped g_comm_handle.
 *
 * @param t_conf Pointer to cl_thread_settings_t struct of the thread.
 * @return Always nullptr.
 * @note MT-NOTE: not MT-safe (modifies shared shepherd state).
 */
static void *commlib_to_pty(void *t_conf) {
   recv_message_t       recv_mess;
   int                  b_was_connected = 0;
   bool                 b_sent_to_child = false;
   int                  ret;
   int                  do_exit = 0;
   int                  fd_write = -1;
   DSTRING_STATIC(err_msg, MAX_STRING_SIZE);

   /* report to thread lib that thread starts up now */
   thread_func_startup(t_conf);

   if (g_p_ijs_fds->pty_master != -1) {
      fd_write = g_p_ijs_fds->pty_master;
   } else if (g_p_ijs_fds->pipe_in != -1) {
      fd_write = g_p_ijs_fds->pipe_in;
   } else {
      do_exit = 1;
      shepherd_trace("commlib_to_pty: no valid handle for stdin available. Exiting!");
   }

   // Outer loop: each iteration is one "lifetime" of the receive loop on a given
   // commlib handle.  After a client disconnect we may enter the reconnect grace
   // period; if a new client successfully completes the handshake, g_comm_handle is
   // swapped and we re-enter the inner loop on the new connection.
   while (true) {
      // Set timeout for synchronous receiving of messages.  Re-applied each outer
      // iteration because g_comm_handle may have been swapped by the reconnect helper.
      cl_com_set_synchron_receive_timeout(g_comm_handle, 1);

      do_exit = 0;
   while (do_exit == 0) {
      // We wait synchronously (blocking) for a message from commlib, timeout is 1s.
      recv_mess.cl_message = nullptr;
      recv_mess.data       = nullptr;
      sge_dstring_clear(&err_msg);

      /*
       * Check if the thread was canceled. Exit the thread if it was.
       * The check is done before a message is received: a thread canceled after
       * comm_recv_message() would leak the received message.
       */
      thread_testcancel(t_conf);

#ifdef EXTENSIVE_TRACING
      shepherd_trace("commlib_to_pty: calling comm_recv_message() synchronously, timeout %d",
                     g_comm_handle->synchron_receive_timeout);
#endif

      ret = comm_recv_message(g_comm_handle, &recv_mess, &err_msg);

#ifdef EXTENSIVE_TRACING
      shepherd_trace("commlib_to_pty: comm_recv_message() returned %d, err_msg: %s",
                     ret, sge_dstring_get_string(&err_msg));
#endif

      // The main thread cancels this thread only after an event was raised, so this check ends
      // the thread as well; it is needed where thread_testcancel() doesn't work (Darwin).
      if (g_raised_event > 0) {
         // a message received together with the event is not processed any more, but freed
         comm_free_message(&recv_mess, &err_msg);
         do_exit = 1;
         continue;
      }

      if (ret != COMM_RETVAL_OK) {
         /* handle error cases */
         switch (ret) {
            case COMM_NO_SELECT_DESCRIPTORS:
               /*
                * As long as we're not connected, this return value is expected.
                * If we were already connected, it means the connection was closed.
                */
               if (b_was_connected == 1) {
                  shepherd_trace("commlib_to_pty: was connected, but lost connection -> exiting");
                  do_exit = 1;
               }
               break;
            case COMM_CONNECTION_NOT_FOUND:
               if (b_was_connected == 0) {
                  shepherd_trace("commlib_to_pty: our server is not running -> exiting. Error: %s", sge_dstring_get_string(&err_msg));
                  /*
                   * On some architectures (e.g. Darwin), the child doesn't recognize
                   * when the pipe gets closed, so we have to send the information
                   * that the parent will exit soon to the child.
                   * "noshell" may be 0 or 1, everything else indicates an error.
                   */
                  if (!b_sent_to_child) {
                     if (!write_to_child("noshell = 9", 11)) {
                        shepherd_trace("commlib_to_pty: error in communicating with child -> exiting");
                     } else {
                        b_sent_to_child = true;
                     }
                  }
               } else {
                  shepherd_trace("commlib_to_pty: was connected and still have "
                                 "selectors, but lost connection -> exiting. Error: %s", sge_dstring_get_string(&err_msg));
               }
               do_exit = 1;
               break;
            case COMM_INVALID_PARAMETER:
               shepherd_trace("commlib_to_pty: communication handle or "
                        "message buffer is invalid -> exiting");
               do_exit = 1;
               break;
            case COMM_CANT_TRIGGER:
               shepherd_trace("commlib_to_pty: can't trigger communication, likely the "
                              "communication was shut down by other thread -> exiting");
               shepherd_trace("commlib_to_pty: err_msg: %s",
                              sge_dstring_get_string(&err_msg));
               do_exit = 1;
               break;
            case COMM_CANT_RECEIVE_MESSAGE:
               if (check_client_alive(g_comm_handle,
                                      COMM_SERVER,
                                      g_hostname,
                                      &err_msg) != COMM_RETVAL_OK) {
                  shepherd_trace("commlib_to_pty: not connected any more -> exiting.");
                  do_exit = 1;
               } else {
#ifdef EXTENSIVE_TRACING
                  shepherd_trace("commlib_to_pty: can't receive message, reason: %s "
                                 "-> trying again",
                                 sge_dstring_get_string(&err_msg));
#endif
               }
               b_was_connected = 1;
               break;
            case COMM_GOT_TIMEOUT:
#ifdef EXTENSIVE_TRACING
               shepherd_trace("commlib_to_pty: got timeout -> trying again");
#endif
               b_was_connected = 1;
               break;
            case COMM_SELECT_INTERRUPT:
               /* Don't do tracing here */
               /* shepherd_trace("commlib_to_pty: interrupted select"); */
               b_was_connected = 1;
               break;
            case COMM_NO_MESSAGE_AVAILABLE:
#ifdef EXTENSIVE_TRACING
               shepherd_trace("commlib_to_pty: didn't receive a message within 1 s "
                  "timeout -> trying again");
#endif
               b_was_connected = 1;
               break;
            default:
               /* Unknown error, just try again */
#ifdef EXTENSIVE_TRACING
               shepherd_trace("commlib_to_pty: comm_recv_message() returned %d -> "
                              "trying again", ret);
#endif
               b_was_connected = 1;
               break;
         }
      } else {  /* if (ret == COMM_RETVAL_OK) */
         /* We received a message, 'parse' it */
         switch (recv_mess.type) {
            case STDIN_DATA_MSG:
               /* data message, write data to stdin of child */
#ifdef EXTENSIVE_TRACING
               shepherd_trace("commlib_to_pty: received data message");
               shepherd_trace("commlib_to_pty: writing data to stdin of child, "
                              "length = %d", recv_mess.cl_message->message_length-1);
#endif

               if (fd_write == -1) {
                  shepherd_trace("commlib_to_pty: stdin of the job was closed, dropping %d bytes",
                                 static_cast<int>(recv_mess.cl_message->message_length - 1));
               } else if (sge_writenbytes(fd_write,
                          recv_mess.data,
                          (int)(recv_mess.cl_message->message_length-1))
                       != (int)(recv_mess.cl_message->message_length-1)) {
                  shepherd_trace("commlib_to_pty: error writing to stdin of "
                                 "child: %d, %s", errno, ocs_strerror(errno));
               }
               b_was_connected = 1;
               break;

            case STDIN_CLOSE_MSG:
               /* CS-1759: In PTY mode, closing the master here sends SIGHUP to the
                * slave's session leader (the job).  Jobs that have not yet installed
                * their SIGHUP trap (e.g. shell scripts where `trap '' HUP` is the
                * first command) die with exit 129 before they can process the input
                * we just delivered.  Writing EOT (0x04) to the master instead makes
                * the slave's line discipline return EOF from read() cleanly — no
                * SIGHUP — so the script drains its read loop and exits normally.
                *
                * In pipe mode (qrsh without -pty) the SIGHUP race does not apply,
                * so keep the close-based behaviour required by GE-3580.
                */
               shepherd_trace("commlib_to_pty: received stdin_close message");
               if (g_p_ijs_fds->pty_master != -1) {
                  const char eot = 0x04;
                  if (write(fd_write, &eot, 1) != 1) {
                     shepherd_trace("commlib_to_pty: failed to write EOT to pty master: %d, %s",
                                    errno, ocs_strerror(errno));
                  }
               } else if (fd_write != -1) {
                  // CS-3406: this thread owns the pipe from here on and closes it; parent_loop() closes only what
                  // is left after both I/O threads were joined, a second close could hit a reused descriptor
                  close(fd_write);
                  fd_write = -1;
                  g_p_ijs_fds->pipe_in = -1;
               }
               b_was_connected = 1;
               break;

            case SUSPEND_CTRL_MSG:
               // CS-2194: the job attribute -suspend_remote decides, not the client
               if (!g_suspend_remote_allowed) {
                  shepherd_trace("commlib_to_pty: ignoring suspend message, "
                      "the job does not allow -suspend_remote");
                  break;
               }
               shepherd_trace("commlib_to_pty: received suspend message, "
                   "suspend the process");
               // the process group of the job, as a regular suspend (qmod -sj) signals it; on a systemd host
               // shepherd_signal_job() also freezes the job scope, which reaches detached children (CS-2194)
               shepherd_signal_job(-g_job_pid, SIGSTOP);
               break;

            case UNSUSPEND_CTRL_MSG:
               shepherd_trace("commlib_to_pty: received unsuspend message, "
                   "awake the process");
               shepherd_signal_job(-g_job_pid, SIGCONT);
               break;

            case WINDOW_SIZE_CTRL_MSG:
               /* control message, set size of pty */
               shepherd_trace("commlib_to_pty: received window size message, "
                  "changing window size");
               if (fd_write != -1) {
                  ioctl(fd_write, TIOCSWINSZ, &(recv_mess.ws));
               }
               b_was_connected = 1;
               break;

            case NOECHO_CTRL_MSG:
               /* CS-1759: Client tells us its local stdin is not a tty (file
                * redirect or pipe).  Disable ECHO on the slave PTY before the
                * child starts; otherwise every byte we forward to the slave is
                * echoed back through the master and the job's output stream
                * receives the input twice (once as the echo, once as the job's
                * actual stdout writes).  Sent by the client before
                * SETTINGS_CTRL_MSG triggers the child, so this lands before
                * any data is written to the slave.  In pipe mode pty_master
                * is -1 and this is a no-op.
                */
               shepherd_trace("commlib_to_pty: received NOECHO message");
               if (g_p_ijs_fds->pty_master != -1) {
                  struct termios tio;
                  if (tcgetattr(g_p_ijs_fds->pty_master, &tio) == 0) {
                     tio.c_lflag &= ~(ECHO | ECHOE | ECHOK | ECHONL);
                     if (tcsetattr(g_p_ijs_fds->pty_master, TCSANOW, &tio) == -1) {
                        shepherd_trace("commlib_to_pty: NOECHO tcsetattr failed: %d, %s",
                                       errno, ocs_strerror(errno));
                     }
                  } else {
                     shepherd_trace("commlib_to_pty: NOECHO tcgetattr failed: %d, %s",
                                    errno, ocs_strerror(errno));
                  }
               }
               b_was_connected = 1;
               break;
            case SETTINGS_CTRL_MSG: {
               /* control message */
               shepherd_trace("commlib_to_pty: received settings message");
               /* Forward the settings to the child process.
                * This is also tells the child process that it can start
                * the job 'in' the pty now.
                *
                * Use the authoritative wire length (message body minus the 1-byte type
                * tag), like the STDIN_DATA_MSG handler above. recv_mess.data points into
                * the exactly-message_length-sized commlib buffer, which is NOT
                * NUL-terminated, so strlen() here would read past the heap allocation
                * (CWE-125 over-read + heap info leak, CS-2347).
                */
               const size_t settings_len = (recv_mess.cl_message->message_length > 1)
                                         ? recv_mess.cl_message->message_length - 1 : 0;
               shepherd_trace("commlib_to_pty: writing to child %zu bytes: %.*s",
                              settings_len, (int)settings_len, recv_mess.data);
               if (!write_to_child(recv_mess.data, settings_len)) {
                  shepherd_trace("commlib_to_pty: error in communicating "
                     "with child -> exiting");
                  do_exit = 1;
               } else {
                  b_sent_to_child = true;
               }
               b_was_connected = 1;
               break;
            }
            case X11_AUTH_MSG: {
               // Client sent the real MIT-MAGIC-COOKIE-1; set up X11 proxy display.
               // Must arrive BEFORE SETTINGS_CTRL_MSG so DISPLAY is in ./environment
               // when the child reads it (TCP ordering guarantees this).
               if (recv_mess.cl_message->message_length < 2) {
                  shepherd_trace("commlib_to_pty: X11_AUTH_MSG too short");
                  break;
               }
               char cookie_hex[33];
               unsigned long cookie_len = std::min(recv_mess.cl_message->message_length - 1,
                                                   static_cast<unsigned long>(32));
               memcpy(cookie_hex, recv_mess.data, cookie_len);
               cookie_hex[cookie_len] = '\0';
               shepherd_trace("commlib_to_pty: received X11_AUTH_MSG, setting up X11 forwarding");
               if (!setup_x11_forwarding(cookie_hex)) {
                  shepherd_trace("commlib_to_pty: X11 forwarding setup failed");
               }
               b_was_connected = 1;
               break;
            }
            case X11_DATA_MSG: {
               // Data from client's real X server toward the job's X client connection.
               int conn_id;
               uint16_t generation;
               size_t payload_len;
               if (!ocs_ijs_x11_get_channel(&recv_mess, &conn_id, &generation, &payload_len)) {
                  shepherd_trace("commlib_to_pty: X11_DATA_MSG too short");
                  break;
               }
               if (conn_id >= X11_MAX_CONNS) {
                  shepherd_trace("commlib_to_pty: X11_DATA_MSG conn_id %d out of range", conn_id);
                  break;
               }
               // CS-3406: written without blocking under the mutex, the rest is queued for pty_to_commlib; a job X
               // client that does not read must not stop the stdin and the control messages of the job
               bool wake = false;
               {
                  ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                  // CS-3406: data of an earlier connection with this id is dropped
                  if (g_x11_client_fds[conn_id] >= 0 && !g_x11_client_closing[conn_id]
                      && g_x11_client_gen[conn_id] == generation) {
                     wake = x11_queue_for_job(conn_id, recv_mess.data + X11_CHANNEL_HEADER_SIZE, payload_len);
                  }
               }
               if (wake) {
                  x11_wakeup_pty_to_commlib();
               }
               b_was_connected = 1;
               break;
            }
            case X11_CLOSE_MSG: {
               // Client closed its connection to the real X server for this conn_id.
               int conn_id;
               uint16_t generation;
               size_t payload_len;
               if (!ocs_ijs_x11_get_channel(&recv_mess, &conn_id, &generation, &payload_len)) {
                  shepherd_trace("commlib_to_pty: X11_CLOSE_MSG too short");
                  break;
               }
               if (conn_id >= X11_MAX_CONNS) {
                  shepherd_trace("commlib_to_pty: X11_CLOSE_MSG conn_id %d out of range", conn_id);
                  break;
               }
               {
                  // CS-3404: pty_to_commlib has the fd in its select(); closing it here made select() fail with
                  // EBADF and ended the thread. Shut it down instead: select() reports it readable, and
                  // pty_to_commlib reads the end of file and closes it.
                  // CS-3406: a close of an earlier connection with this id, e.g. sent before a reconnect, is ignored
                  ocs::uti::ScopedMutex x11_guard("x11_mutex", &g_x11_mutex);
                  if (g_x11_client_gen[conn_id] != generation) {
                     shepherd_trace("commlib_to_pty: X11_CLOSE_MSG conn_id %d generation %d ignored, the channel has "
                                    "generation %d", conn_id, generation, g_x11_client_gen[conn_id]);
                  } else if (g_x11_client_fds[conn_id] >= 0 && !g_x11_client_closing[conn_id]) {
                     shepherd_trace("commlib_to_pty: X11_CLOSE_MSG conn_id %d generation %d", conn_id, generation);
                     shutdown(g_x11_client_fds[conn_id], SHUT_RDWR);
                     g_x11_client_closing[conn_id] = true;
                  }
               }
               b_was_connected = 1;
               break;
            }
            case KEEPALIVE_MSG: {
               shepherd_trace("commlib_to_pty: received KEEPALIVE, sending ACK");
               unsigned char ack_buf[1] = {0};
               comm_write_message(g_comm_handle, g_hostname, COMM_SERVER, 1,
                                  ack_buf, 1, KEEPALIVE_ACK_MSG, &err_msg);
               b_was_connected = 1;
               break;
            }
            default:
               shepherd_trace("commlib_to_pty: received unknown message");
               break;
         }
      }
      comm_free_message(&recv_mess, &err_msg);
   }
   /*
    * When we get here, the inner receive loop exited.  Either the client disconnected
    * or the thread was asked to shut down.  If reconnect is enabled and we just lost a
    * client, run the grace-period helper; on success it swaps g_comm_handle and we
    * re-enter the outer loop, otherwise we fall through to SIGKILL.
    */
   if (g_ijs_reconnect_timeout > 0 && attempt_reconnect_grace_period()) {
      b_was_connected = 1;   // handshake completed; treat the new connection as live
      continue;              // back to the outer loop -> re-enter receive loop on new handle
   }
   break;
   }   // end of outer while(true) reconnect-capable loop

   /*
    * TODO: Use SIGINT if qrsh client was quit with Ctrl-C
    */
   shepherd_signal_job(g_job_pid, SIGKILL);

#ifdef EXTENSIVE_TRACING
   shepherd_trace("commlib_to_pty: leaving commlib_to_pty function");
#endif
   thread_func_cleanup(t_conf);
/* TODO: pthread_condition, see other thread*/
#ifdef EXTENSIVE_TRACING
   shepherd_trace("commlib_to_pty: raising event for main thread");
#endif
   g_raised_event = 3;
   thread_trigger_event(&g_thread_main);
#ifdef EXTENSIVE_TRACING
   shepherd_trace("commlib_to_pty: leaving commlib_to_pty thread");
#endif
   return nullptr;
}

/**
 * @brief Close the descriptors that connect the shepherd to an interactive job
 *
 * Called by parent_loop() after both I/O threads have ended, so no thread can use a descriptor while it is closed.
 * A descriptor that a thread already closed itself is -1 and is skipped: commlib_to_pty closes pipe_in on
 * STDIN_CLOSE_MSG, pty_to_commlib closes pipe_to_child once the job runs (CS-3406).
 *
 * @param fds the descriptors; each one is set to -1 after it was closed
 */
static void close_ijs_fds(ijs_fds_t *fds) {
   for (int *fd : {&fds->pty_master, &fds->pipe_in, &fds->pipe_out, &fds->pipe_err, &fds->pipe_to_child}) {
      if (*fd != -1) {
         close(*fd);
         *fd = -1;
      }
   }
}

/** @brief Supervise an interactive job while relaying its terminal traffic
 *
 * The interactive counterpart of wait_my_child(): as well as reaping the job
 * and servicing signals, it moves data both ways between the job's pty or
 * pipes and the `qrsh` client over the commlib, and forwards window size
 * changes and X11 connections.
 *
 * @param job_pid the job process
 * @param childname what the child is, for the trace file
 * @param timeout seconds to wait before giving up; 0 for no timeout
 * @param p_ckpt_info the checkpointing configuration, or nullptr
 * @param p_ijs_fds the descriptors connecting the job to its client
 * @param job_owner the submitting user
 * @param remote_host where the client is
 * @param remote_port the port it listens on
 * @param communication_framework which commlib framework to use
 * @param[out] exit_status receives the job's exit status
 * @param[out] rusage receives what the kernel accounted for the job
 * @param[out] err_msg receives the reason on failure
 * @return 0 on success
 */
int parent_loop(int job_pid, const char *childname, int timeout, ckpt_info_t *p_ckpt_info,
                ijs_fds_t *p_ijs_fds, const char *job_owner, const char *remote_host,
                int remote_port, cl_framework_t communication_framework, int *exit_status, struct rusage *rusage,
                dstring *err_msg) {
   int               ret;
   THREAD_LIB_HANDLE *thread_lib_handle     = nullptr;
   THREAD_HANDLE     *thread_pty_to_commlib = nullptr;
   THREAD_HANDLE     *thread_commlib_to_pty = nullptr;
   ocs::comm::LogList *cl_com_log_list = nullptr;

   shepherd_trace("parent: starting parent loop with remote_host = %s, "
                  "remote_port = %d, job_owner = %s, fd_pty_master = %d, "
                  "fd_pipe_in = %d, fd_pipe_out = %d, "
                  "fd_pipe_err = %d, fd_pipe_to_child = %d",
                  remote_host, remote_port, job_owner, p_ijs_fds->pty_master,
                  p_ijs_fds->pipe_in, p_ijs_fds->pipe_out, p_ijs_fds->pipe_err,
                  p_ijs_fds->pipe_to_child);

   g_hostname  = strdup(remote_host);
   g_p_ijs_fds = p_ijs_fds;
   g_job_pid   = job_pid;
   g_ijs_framework = communication_framework;
   g_job_owner = strdup(job_owner);

   // Grace period before SIGKILL on unexpected client disconnect.  When > 0 the shepherd
   // SIGSTOPs the job and polls for a reconnect.info file written by execd up to this
   // many seconds before killing.
   g_ijs_reconnect_timeout = get_conf_number<int>("ijs_reconnect_timeout");

   // CS-2194: execd writes suspend_remote=0|1 for the master task of an interactive job; a task of
   // qrsh -inherit has no entry and keeps obeying the client.
   {
      // strict (CS-3438): a broken value is traced and keeps obeying the client, as a missing one
      const char *v = search_conf_val("suspend_remote");
      int suspend_remote = 1;
      if (v != nullptr && !ocs::uti::parse_number(v, suspend_remote)) {
         shepherd_trace("suspend_remote \"%s\" is no number, the client is obeyed", v);
         suspend_remote = 1;
      }
      g_suspend_remote_allowed = suspend_remote != 0;
   }

   // Initialize X11 forwarding state; setup happens lazily when X11_AUTH_MSG arrives.
   g_x11_listen_fd   = -1;
   g_x11_display_num = -1;
   g_x11_next_conn_id = 0;
   g_x11_next_gen = 0;
   g_x11_socket_path[0] = '\0';
   g_x11_xauth_path[0]  = '\0';
   for (int xi = 0; xi < X11_MAX_CONNS; xi++) {
      g_x11_client_fds[xi] = -1;
      g_x11_client_closing[xi] = false;
      g_x11_client_gen[xi] = 0;
      g_x11_pending[xi].clear();
   }
   if (pipe(g_x11_wakeup_pipe) != 0) {
      shepherd_trace("parent: can't create the X11 wakeup pipe: %s", ocs_strerror(errno));
      g_x11_wakeup_pipe[0] = g_x11_wakeup_pipe[1] = -1;
   } else {
      for (const int fd : g_x11_wakeup_pipe) {
         fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
         fcntl(fd, F_SETFD, FD_CLOEXEC);
      }
   }

   /*
    * Initialize err_msg, so it's never nullptr.
    */
   sge_dstring_sprintf(err_msg, "");


#ifdef EXTENSIVE_TRACING
   ret = comm_init_lib(err_msg, shepherd_log_list_flush_list);
#else
   ret = comm_init_lib(err_msg);
#endif
   if (ret != COMM_RETVAL_OK) {
      shepherd_trace("parent: init comm lib failed: %d", ret);
      return 1;
   }

   /*
    * Setup thread list.
    */
   ret = thread_init_lib(&thread_lib_handle);
   if (ret != CL_RETVAL_OK) {
      shepherd_trace("parent: init thread lib thread failed: %d", ret);
      return 1;
   }

   /*
    * Get log list of communication before a connection is opened.
    */
   cl_com_log_list = cl_com_get_log_list();

   /*
    * Register this main thread at the thread library, so it can
    * be triggered and create two worker threads.
    */
   ret = register_thread(cl_com_log_list, &g_thread_main, "main thread");
   if (ret != CL_RETVAL_OK) {
      shepherd_trace("parent: registering main thread failed: %d", ret);
      return 1;
   }

   /*
    * Open the connection port so we can connect to our server
    */
   shepherd_trace("parent: opening connection to qrsh/qlogin client");
   ret = comm_open_connection(false, communication_framework, COMM_CLIENT, remote_port,
                              COMM_SERVER, g_hostname, job_owner,
                              &g_comm_handle, err_msg);
   if (ret != COMM_RETVAL_OK) {
      shepherd_trace("parent: can't open commlib stream, err_msg = %s",
                     sge_dstring_get_string(err_msg));
      return 1;
   } else {
      shepherd_trace("parent: successfully opened connection to qrsh/qlogin client on host %s", g_hostname);
   }

   /*
    * register at qrsh/qlogin client, which is the server of the communication.
    * The answer of the server (a WINDOW_SIZE_CTRL_MSG) will be handled in the
    * commlib_to_pty thread.
    */
   shepherd_trace("parent: sending REGISTER_CTRL_MSG to qrsh/qlogin client");
   ret = (int)comm_write_message(g_comm_handle, g_hostname, COMM_SERVER, 1,
                      (unsigned char*)" ", 1, REGISTER_CTRL_MSG, err_msg);
   if (ret == 0) {
      /* No bytes written - error */
      shepherd_trace("parent: can't send REGISTER_CTRL_MSG, comm_write_message() "
                     "returned: %s", sge_dstring_get_string(err_msg));
   /* Don't exit here, the error handling is done in the commlib_to_tty-thread */
   /* Most likely, the qrsh client is not running, so it's not the shepherds fault,
    * we shouldn't return 1 (which leads to a shepherd_exit which sets the whole
    * queue in error!).
    */
   /*   return 1;*/
   }
#ifdef EXTENSIVE_TRACING
   else {
      shepherd_trace("parent: Sent %d bytes to qrsh client", ret);
   }
#endif

   {
      sigset_t old_sigmask;
      sge_thread_block_all_signals(&old_sigmask);

      shepherd_trace("parent: creating pty_to_commlib thread");
      ret = create_thread(thread_lib_handle,
                          &thread_pty_to_commlib,
                          cl_com_log_list,
                          "pty_to_commlib thread",
                          2,
                          pty_to_commlib);
      if (ret != CL_RETVAL_OK) {
         shepherd_trace("parent: creating pty_to_commlib thread failed: %d", ret);
      }

      shepherd_trace("parent: creating commlib_to_pty thread");
      ret = create_thread(thread_lib_handle,
                          &thread_commlib_to_pty,
                          cl_com_log_list,
                          "commlib_to_pty thread",
                          3,
                          commlib_to_pty);

      pthread_sigmask(SIG_SETMASK, &old_sigmask, nullptr);
   }

   if (ret != CL_RETVAL_OK) {
      shepherd_trace("parent: creating commlib_to_pty thread failed: %d", ret);
   }

   /* From here on, the two worker threads are doing all the work.
    * This main thread is just waiting until one of the to worker threads
    * wants to exit and sends an event to the main thread.
    * A worker thread wants to exit when either the communciation to
    * the server was shut down or the user application (likely the shell)
    * exited.
    * On some architectures, this thread awakens from the wait whenever
    * a signal arrives. Therefore we have to check if it was a signal
    * or a event that awoke this thread.
    */
   shepherd_trace("parent: created both worker threads, now waiting for jobs end");

   *exit_status = wait_my_child(job_pid, childname, timeout, p_ckpt_info, rusage, -1, -1);
   alarm(0);

   shepherd_trace("parent: wait_my_child returned exit_status = %d", *exit_status);
   shepherd_trace("parent:            rusage.ru_stime.tv_sec  = %d", rusage->ru_stime.tv_sec);
   shepherd_trace("parent:            rusage.ru_stime.tv_usec = %d", rusage->ru_stime.tv_usec);
   shepherd_trace("parent:            rusage.ru_utime.tv_sec  = %d", rusage->ru_utime.tv_sec);
   shepherd_trace("parent:            rusage.ru_utime.tv_usec = %d", rusage->ru_utime.tv_usec);

   /*
    * We are sure the job exited when we get here, but there could still be
    * some output in the buffers, so wait for the communication threads
    * to give them time to read, transmit and flush the buffers.
    */
   while (g_raised_event == 0) {
      ret = thread_wait_for_event(&g_thread_main, 0, 0);
   }
   shepherd_trace("parent: received event %d, g_raised_event = %d", ret, g_raised_event.load());

   /*
    * One of the worker threads sent an event, so shut down both threads now.
    * Shutdown the threads thread_pty_to_commlib and thread_commlib_to_pty
    */
   // the settings of both threads are owned here from now on and freed after the join below
   std::unique_ptr<cl_thread_settings_t> owned_pty_to_commlib = thread_lib_handle->remove(thread_pty_to_commlib);
   std::unique_ptr<cl_thread_settings_t> owned_commlib_to_pty = thread_lib_handle->remove(thread_commlib_to_pty);

   shepherd_trace("parent: shutting down pty_to_commlib thread");
   cl_thread_shutdown(thread_pty_to_commlib);
   shepherd_trace("parent: shutting down commlib_to_pty thread");
   cl_thread_shutdown(thread_commlib_to_pty);

   // Workaround for CS-982 - the trigger_thread_condition below does *not* wake up commlib_to_pty thread.
   cl_com_ignore_timeouts(true);

   /*
    * This will wake up all threads waiting for a message
    */
#ifdef EXTENSIVE_TRACING
   shepherd_trace("parent: calling cl_thread_trigger_thread_condition()");
#endif
   {
      // CS-3404: commlib_to_pty may still be swapping the handle after a reconnect
      ocs::uti::ScopedMutex comm_guard("comm_mutex", &g_comm_mutex);
      cl_thread_trigger_thread_condition(g_comm_handle->app_condition, 1);
   }
#ifdef EXTENSIVE_TRACING
   shepherd_trace("parent: after cl_thread_trigger_thread_condition()");
#endif

   /*
    * Wait until threads have shut down and call cleanup functions.
    * CS-3406: the descriptors of the job are closed only after both I/O threads have ended. Closed before, a thread
    * still in select(), read() or write() could use a descriptor that is closed or already given to a new file.
    */
   cl_thread_join(thread_pty_to_commlib);
   cl_thread_join(thread_commlib_to_pty);
   close_ijs_fds(g_p_ijs_fds);
   for (int &fd : g_x11_wakeup_pipe) {
      if (fd != -1) {
         close(fd);
         fd = -1;
      }
   }
   // both threads were removed from the thread list above, so they are freed here
   cl_thread_cleanup(thread_pty_to_commlib);
   cl_thread_cleanup(thread_commlib_to_pty);
   owned_pty_to_commlib.reset();
   owned_commlib_to_pty.reset();
   thread_pty_to_commlib = nullptr;
   thread_commlib_to_pty = nullptr;

   // Rollback workaround for CS-982
   cl_com_ignore_timeouts(false);


#if 0
{
struct timeb ts;
ftime(&ts);
shepherd_trace("+++++ timestamp: %d.%03d ++++", (int)ts.time, (int)ts.millitm);
}
#endif

   /* From here on, only the main thread is running */
   shepherd_trace("parent: thread_cleanup_lib()");
   thread_cleanup_lib(&thread_lib_handle);
   // the conditions register_thread() made for the main thread; nothing triggers it any more (CS-3468)
   cl_thread_cleanup(&g_thread_main);

   /* The communication will be freed in close_parent_loop() */
   sge_dstring_free(err_msg);
   shepherd_trace("parent: leaving main loop. From here on, only the main thread is running.");
   return 0;
}

/** @brief Tell the client the job has ended, and tear the connection down
 *
 * Separate from parent_loop() because the commlib connection has to outlive
 * the loop: the exit status still has to reach the client.
 *
 * @param exit_status the job's exit status
 * @return 0 on success
 */
int close_parent_loop(int exit_status) {
   int     ret = 0;
   char    sz_exit_status[21];
   DSTRING_STATIC(err_msg, MAX_STRING_SIZE);

   // Remove our ~/.Xauthority record here as well, not only in pty_to_commlib.
   // That thread exists in pty mode; a qrsh -X session runs without it and used to
   // leave its record behind, one per session, forever (CS-2498). The call is a
   // no-op when nothing was written or when the pty path already cleaned up.
   cleanup_x11_xauth_entry();

   /*
    * Send UNREGISTER_CTRL_MSG
    */
   snprintf(sz_exit_status, 20, "%d", exit_status);
   shepherd_trace("sending UNREGISTER_CTRL_MSG with exit_status = \"%s\"",
                  sz_exit_status);
   shepherd_trace("sending to host: %s",
                  g_hostname != nullptr ? g_hostname : "<null>");
   ret = (int)comm_write_message(g_comm_handle, g_hostname,
      COMM_SERVER, 1, (unsigned char*)sz_exit_status, strlen(sz_exit_status),
      UNREGISTER_CTRL_MSG, &err_msg);

   if (ret != (int)strlen(sz_exit_status)) {
      shepherd_trace("comm_write_message returned: %s",
                             sge_dstring_get_string(&err_msg));
      shepherd_trace("close_parent_loop: comm_write_message() returned %d "
                             "instead of %d!!!", ret, strlen(sz_exit_status));
   }

   /*
    * Wait for UNREGISTER_RESPONSE_CTRL_MSG
    */
   {
      int                  count = 0;
      recv_message_t       recv_mess;

      shepherd_trace("waiting for UNREGISTER_RESPONSE_CTRL_MSG");
      while (count < RESPONSE_MSG_TIMEOUT) {
         memset(&recv_mess, 0, sizeof(recv_message_t));
         ret = comm_recv_message(g_comm_handle, &recv_mess, &err_msg);
         count++;
         bool done = true;
         if (recv_mess.type == UNREGISTER_RESPONSE_CTRL_MSG) {
            shepherd_trace("Received UNREGISTER_RESPONSE_CTRL_MSG");
         } else if (ret == COMM_NO_MESSAGE_AVAILABLE) {
            /* trace this only every 10 loops (default: 1 loop = 1 s) */
            if (count%10 == 0) {
               shepherd_trace("still waiting for UNREGISTER_RESPONSE_CTRL_MSG");
            }
            done = false;
         } else if (ret == COMM_CONNECTION_NOT_FOUND) {
            shepherd_trace("client disconnected - break");
         } else {
            shepherd_trace("No connection or problem while waiting for message: %d", ret);
         }
         // free the message in every case, also another message received instead of the response
         comm_free_message(&recv_mess, &err_msg);
         if (done) {
            break;
         }
      }
   }
   /* Now we are completely logged of from the server and can shut down */

   /*
    * Tell the communication to shut down immediately, don't wait for
    * the next timeout
    */
   shepherd_trace("parent: cl_com_ignore_timeouts");
   comm_ignore_timeouts(true, &err_msg);

   /*
    * Do cleanup
    */
   ret = comm_cleanup_lib(&err_msg);
   if (ret != COMM_RETVAL_OK) {
      shepherd_trace("parent: error in comm_cleanup_lib(): %d", ret);
   }

   sge_free(&g_hostname);
   shepherd_trace("parent: leaving close_parent_loop()");
   return 0;
}
