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
 * @brief qsh/qlogin/qrsh - submits an interactive job and connects the terminal to it
 */

/*----------------------------------------------------
 * qsh.c
 *
 *
 *--------------------------------------------------*/

#include <cstring>
#include <cstdlib>
#include <optional>
#include <string>
#include <sge_io.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <netinet/in.h>

#include "uti/ocs_TerminationManager.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/sge_bootstrap_files.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_signal.h"
#include "uti/sge_sl.h"
#include "uti/sge_stdio.h"
#include "uti/sge_string.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_var.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_job.h"

#include "gdi/sge_qexec.h"
#include "gdi/ocs_gdi_Client.h"

#include "sig_handlers.h"
#include <cinttypes>
#include "usage.h"
#include "parse_qsub.h"
#include "ocs_qsh_parse.h"
#include "ocs_client_parse.h"
#include "msg_clients_common.h"
#include "msg_qsh.h"
#include "msg_common.h"

#include <termios.h>

#include "ocs_Bootstrap.h"
#include "procedure/qstat/job/ocs_QStatJobViewPlain.h"
#if defined(DARWIN)
#  include <sys/ttycom.h>
#  include <sys/ioctl.h>
#endif

#include "sge_ijs_comm.h"
#include "sge_ijs_threads.h"
#include "sge_client_ijs.h"

#include "gdi/sge_gdi_data.h"

#include "uti/sge_pty.h"
#include "uti/sge_parse_args.h"
#include "uti/sge_arch.h"
#include "uti/sge_signal.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/ocs_parse_util.h"
#include "sgeobj/sge_feature.h"
#include "sgeobj/sge_jsv.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_CONF.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_PA.h"
#include "sgeobj/tom/ocs_tom_PN.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "sgeobj/tom/ocs_tom_SPA.h"
#include "sgeobj/tom/ocs_tom_VA.h"
#include "sgeobj/tom/ocs_tom_CF.h"
#include "sgeobj/tom/ocs_tom_ID.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_SME.h"
#include "tom/ocs_Select.h"

/* module variables */
static bool g_new_interactive_job_support = false;

static int open_qrsh_socket(int *port, ocs::tom::ConstList<ocs::tom::RN> port_range);
static int wait_for_qrsh_socket(int sock, int timeout);
static char *read_from_qrsh_socket(int msgsock);
static int get_remote_exit_code(int sock);
static const char *quote_argument(const char *arg);
static int parse_result_list(ocs::tom::ConstList<ocs::tom::AN> alp, int *alp_error);
static int start_client_program(const char *client_name,
                                ocs::tom::ConstList<ocs::tom::SPA> opts_qrsh,
                                const char *host,
                                const char *port,
                                const char *job_dir,
                                const char *utilbin_dir,
                                int is_rsh,
                                int is_rlogin,
                                int nostdin,
                                int noshell,
                                int sock);
/** @brief What qlogin_starter reports for a remote session: where to connect and which directories to use */
struct QloginContext {
   std::string port;        ///< port of the rshd/rlogind/telnetd
   std::string utilbin_dir; ///< utilbin directory on the remote host
   std::string job_dir;     ///< job directory on the remote host
   std::string host;        ///< host to connect to with rsh/rlogin/telnet
};

static int get_client_server_context(int msgsock, QloginContext &context);
static std::optional<std::string> get_client_name(int is_rsh, int is_rlogin, int inherit_job);
static void set_job_info(ocs::tom::Element<ocs::tom::JB> job, const char *name, int is_qlogin, int is_rsh,
                         int is_rlogin);
static void remove_unknown_opts(ocs::tom::List<ocs::tom::SPA> lp, uint32_t jb_now, int tightly_integrated, bool error,
                                int is_qlogin, int is_rsh, int is_qsh);
static void delete_job(uint32_t job_id, ocs::tom::ConstList<ocs::tom::JB> lp);
static void set_builtin_ijs_signals_and_handlers();

/** @brief Print progress to stderr, but only under `-verbose`
 *
 * Flushes immediately: the messages report how far a not-yet-started
 * interactive job has got, so a buffered line that arrives after the job
 * finally starts is worse than useless.
 *
 * @param x the whole `fprintf` argument list, brackets included
 */
#define VERBOSE_LOG(x) if (log_state_get_log_verbose()) { fprintf x; fflush(stderr); }

/****** Interactive/qsh/--Interactive ***************************************
*
*  NAME
*     qsh -- qsh, qlogin, qrsh, qrlogin, qrexec
*
*  SYNOPSIS
*     qsh    [options]
*     qlogin [options]
*     qrsh   [options] [arguments]
*
*  FUNCTION
*     Start an interactive job or task.
*     Different behavior is achieved by calling qsh with different names
*     (setting the links qlogin and qrsh to the qsh binary).
*
*     qsh starts an xterm on a host determined by the Sge/SGE scheduler
*
*     qlogin start a telnet session on a host determined by the Sge/SGE
*     scheduler
*
*     qrsh starts an rsh or rlogin session on a host determined by the
*     Sge/SGE scheduler.
*     qrsh can also be used, to start a task in an already scheduled,
*     parallel job on a specific host.
*
*  INPUTS
*
*  RESULT
*
*  EXAMPLE
*     qsh -l arch=solaris
*
*     qlogin -q balrog
*
*     qrsh -l netscape=1 netscape
*
*     qsub -pe foo 3 job_script.sh
*     within job_script.sh:
*     qrsh -inherit <hostname> <command> <args>
*
*  NOTES
*
*  BUGS
*
*  SEE ALSO
*     Interactive/qrsh/--qrsh_starter
*
****************************************************************************
*
*/

/****** Interactive/qsh/-Interactive-Global_Variables ***************************************
*
*  NAME
*     Global Variables -- global variables
*
*  SYNOPSIS
*     extern char **environ;
*     pid_t child_pid;
*
*  FUNCTION
*     environ                    - global array with environment of
*                                  current process
*     child_pid                  - pid of the child rsh/rlogin/telnet client.
*                                  used to pass signals to child.
*
****************************************************************************
*
*/

/** @brief The process environment, as the C library defines it
 *
 * Declared here rather than included, and passed to the command line parser so
 * that options which read an environment variable resolve it against the
 * submitting user's environment rather than against `getenv()`.
 */
extern char **environ;

/** @brief The rsh, rlogin or telnet client this qsh forked, or 0
 *
 * A global because the signal handlers need it: a signal the user sends to qsh
 * has to be passed on to the client that actually owns the terminal.
 */
pid_t child_pid = 0;

/****** Interactive/qsh/-Interactive-Defines ***************************************
*
*  NAME
*     Defines -- defines/constants
*
*  SYNOPSIS
*     #define MAX_JOB_NAME 128
*     #define QSH_INTERACTIVE_POLLING_MIN 2
*     #define QSH_BATCH_POLLING_MIN 32
*     #define QSH_POLLING_MAX 256
*     #define QSH_SOCKET_FINAL_TIMEOUT 60
*
*  FUNCTION
*     MAX_JOB_NAME                - maximum length of job names
*     QSH_INTERACTIVE_POLLING_MIN - first polling interval between two polls
*                                   The actual polling interval will be calculated
*                                   by doubling the interval after each poll until
*                                   QSH_POLLING_MAX is reached.
*     QSH_POLLING_QRSH_MIN        - first polling interval in case of qrsh, qlogin
*     QSH_POLLING_MAX             - final polling interval between two polls
*     QSH_SOCKET_FINAL_TIMEOUT    - timeout in second (and final) wait for
*                                   qlogin_starter to connect to our socket
****************************************************************************
*
*/
#define MAX_JOB_NAME 128   ///< longest job name qsh will build from the command

/** @name How often qsh asks whether its job has started
 *
 * There is no push notification, so the client polls. The interval starts at
 * the minimum and doubles up to #QSH_POLLING_MAX, so an interactive job that
 * starts at once is noticed immediately while one queued behind a long backlog
 * does not keep asking. The interactive minimum is far shorter than the batch
 * one because a user is waiting at a terminal.
 * @{
 */
#define QSH_INTERACTIVE_POLLING_MIN 3    ///< first interval for `qsh`/`qlogin`/`qrsh`, in seconds
#define QSH_BATCH_POLLING_MIN 32         ///< first interval when the job is not interactive, in seconds
#define QSH_POLLING_MAX 256              ///< the interval never grows past this, in seconds
/** @} */

/** @brief How long to wait for the job to connect back before giving up, in seconds */
#define QSH_SOCKET_FINAL_TIMEOUT 60

static void forward_signal(int sig) {
   DENTER(TOP_LAYER);
   if (child_pid > 0) {
      DPRINTF("forwarding signal %d to child %d\n", sig, child_pid);
      kill(child_pid, sig);
   }
   DRETURN_VOID;
}

/**
 * @brief Create socket for messages to qrsh
 *
 * Creates a TCP server socket. When port_range is nullptr or empty the OS
 * assigns a free ephemeral port (bind to port 0). When port_range is given
 * the function iterates through the ranges sequentially — honouring the
 * optional step size — and binds to the first port that is available.
 * If no port can be bound the program exits.
 *
 * @param port reference to port number; set to the bound port on success
 * @param port_ranges RN list of port ranges, or an empty handle for OS-assigned port
 *
 * @return socket file descriptor, or 0 if listen() failed
 */
static int open_qrsh_socket(int *port, const ocs::tom::ConstList<ocs::tom::RN> port_ranges) {
   DENTER(TOP_LAYER);

   struct sockaddr_in server;
   socklen_t length;
   int sock = -1;
   bool use_range = (port_ranges != nullptr && !port_ranges.empty());

   if (!use_range) {
      // OS-assigned ephemeral port
      sock = socket(AF_INET, SOCK_STREAM, 0);
      if (sock == -1) {
         ERROR(MSG_QSH_ERROROPENINGSTREAMSOCKET_S, ocs_strerror(errno));
         sge_exit(1);
      }
      server.sin_family      = AF_INET;
      server.sin_addr.s_addr = INADDR_ANY;
      server.sin_port        = 0;
      if (bind(sock, (struct sockaddr *) &server, sizeof server) == -1) {
         ERROR(MSG_QSH_ERRORBINDINGSTREAMSOCKET_S, ocs_strerror(errno));
         sge_exit(1);
      }
      length = sizeof server;
      if (getsockname(sock, (struct sockaddr *)&server, &length) == -1) {
         ERROR(MSG_QSH_ERRORGETTINGSOCKETNAME_S, ocs_strerror(errno));
         sge_exit(1);
      }
      *port = ntohs(server.sin_port);
   } else {
      // iterate through port_range; open a fresh socket for each candidate and try
      // to bind it — close and continue on failure, keep on first success.
      // A fresh socket per attempt avoids Linux's EINVAL on a second bind() call
      // on the same file descriptor.
      // SO_REUSEADDR lets us bind to a port still in TIME_WAIT from a prior qrsh
      // run; without it, rapid test repetition or back-to-back jobs can exhaust
      // the configured range.
      for (auto rep = port_ranges.front(); rep && sock == -1; rep = rep.next()) {
         uint32_t min  = rep.get<RN_min>();
         uint32_t max  = rep.get<RN_max>();
         uint32_t step = rep.get<RN_step>();
         if (step == 0) { step = 1; }
         for (uint32_t candidate = min; candidate <= max && sock == -1; candidate += step) {
            int try_sock = socket(AF_INET, SOCK_STREAM, 0);
            if (try_sock == -1) {
               continue;
            }
            int reuse = 1;
            setsockopt(try_sock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
            server.sin_family      = AF_INET;
            server.sin_addr.s_addr = INADDR_ANY;
            server.sin_port        = htons(static_cast<uint16_t>(candidate));
            if (bind(try_sock, (struct sockaddr *) &server, sizeof server) == 0) {
               sock  = try_sock;
               *port = static_cast<int>(candidate);
            } else {
               close(try_sock);
            }
         }
      }
      if (sock == -1) {
         ERROR(MSG_QSH_ERRORBINDINGSTREAMSOCKET_S, "no free port found in configured port_range");
         sge_exit(1);
      }
   }

   DPRINTF("qrsh will listen on port %d\n", *port);

   if (listen(sock, 1) == -1) {
      ERROR(MSG_QSH_ERRORLISTENINGONSOCKETCONNECTION_S, ocs_strerror(errno));
      DRETURN(0);
   }

   DRETURN(sock);
}

/**
 * @brief Wait for client connecting to socket
 *
 * Waits for a client to connect to the socket passed as parameter sock.
 * A timeout (in seconds) can be specified.
 *
 * @param sock socket, that has been correctly initialized
 * @param timeout timeout in seconds, if 0, wait forever
 *
 * @return 1, if an error occurs or the timeout expires
 *
 * @see #open_qrsh_socket
 */
static int wait_for_qrsh_socket(int sock, int timeout) {
   DENTER(TOP_LAYER);

   int msgsock = -1;
   fd_set ready;
   struct timeval to;

   /* wait for anyone connecting to socket, with timeout */
   FD_ZERO(&ready);
   FD_SET(sock, &ready);
   to.tv_sec  = timeout;
   to.tv_usec = 0;
   switch(select(sock + 1, &ready, (fd_set *)0, (fd_set *)0, &to)) {
      case -1:
         ERROR(MSG_QSH_ERRORWAITINGONSOCKETFORCLIENTTOCONNECT_S, ocs_strerror(errno));
         break;
      case 0:
         VERBOSE_LOG((stderr, "timeout (%d s) expired while waiting on socket fd %d\n", timeout, sock));
         break;
      default:
         if (FD_ISSET(sock, &ready)) {
            /* start accepting connections */
            msgsock = accept(sock,(struct sockaddr *) 0,(socklen_t *) nullptr);

            if (msgsock == -1) {
               ERROR(MSG_QSH_ERRORINACCEPTONSOCKET_S, ocs_strerror(errno));
            }
            DPRINTF("accepted client connection, fd = %d\n", msgsock);
         }
         break;
   }
   DRETURN(msgsock);
}

/**
 * @brief Read a message from socket
 *
 * Tries to read characters from the socket msgsock until a null byte
 * is received.
 *
 * @param msgsock file/socket descriptor to read from
 *
 * @return the read message, nullptr, if an error occurred
 *
 * @note The result points to a static buffer - in subsequent calls of
 *       read_from_qrsh_socket, this buffer will be overwritten.
 *
 *       ***************************************************************************
 */
static char *read_from_qrsh_socket(int msgsock) {
   DENTER(TOP_LAYER);

   int rval = 0;
   static char buffer[1024];
   char *c  = buffer;

   memset(buffer, 0, 1024);
   do {
      *c = 0;

      if ((rval = read(msgsock, c, 1)) == -1) {
         ERROR(MSG_QSH_ERRORREADINGSTREAMMESSAGE_S, ocs_strerror(errno));
         DRETURN(nullptr);
      } else {
         if (rval == 0) {
            ERROR(SFNMAX, MSG_QSH_ERRORENDINGCONNECTION);
            DRETURN(nullptr);
         }
      }
   } while (*c++ != 0);

   close(msgsock);
   DRETURN(buffer);
}

/**
 * @brief Read returncode from socket
 *
 * Reads the returncode of the client program from a socket connection
 * to qlogin_starter.
 * The message read from the socket connection may contain an additional
 * text separated from the return code by a colon.
 * This text is interpreted as an error message and written to stderr.
 * Will wait for some time period (QSH_SOCKET_FINAL_TIMEOUT) for
 * qlogin_starter to connect.
 *
 * @param sock socket file handle
 *
 * @return the returncode of the client program, -1, if the read failed
 *
 * @see #wait_for_qrsh_socket, #read_from_qrsh_socket
 */
static int get_remote_exit_code(int sock) {
   DENTER(TOP_LAYER);

   int msgsock;

   VERBOSE_LOG((stderr, SFNMAX, MSG_QSH_READINGEXITCODEFROMSHEPHERD));

   msgsock = wait_for_qrsh_socket(sock, QSH_SOCKET_FINAL_TIMEOUT);
   if (msgsock != -1) {
      char *s_ret = read_from_qrsh_socket(msgsock);
      if (s_ret && *s_ret) {
         char *message = strchr(s_ret, ':');
         if (message != nullptr && strlen(message) > 0) {
            fprintf(stderr, "%s\n", message + 1);
            *message = 0;
         }
         VERBOSE_LOG((stderr, "%s\n", s_ret));
         // strict (CS-3438): an exit code that is no number is an error reading it, atoi() made it 0 (success)
         if (int exit_code = 0; ocs::uti::parse_number(s_ret, exit_code)) {
            DRETURN(exit_code);
         }
      }
   }

   ERROR(SFNMAX, MSG_QSH_ERRORREADINGRETURNCODEOFREMOTECOMMAND);
   DRETURN(-1);
}

/**
 * @brief Quote an argument
 *
 * Encloses the contents of string arg into  quotes ('').
 * Memory for the new string is allocated using malloc.
 * It is in the responsibility of the user to free this memory.
 *
 * @code
 * const char *quoted = quote_argument("test");
 * printf("%s\n", quoted);
 * sge_free(&quoted);
 * @endcode
 *
 * @param arg the argument string to quote
 *
 * @return the quoted string
 *
 * @note Function might be moved to some library, same code is used in other
 *       modules.
 *
 *       ***************************************************************************
 */

static const char *quote_argument(const char *arg) {
   DENTER(TOP_LAYER);

   char *new_arg = nullptr;

   if (arg == nullptr) {
      return arg;
   }

   size_t new_arg_size = strlen(arg) + 3;
   new_arg = sge_malloc(new_arg_size);

   if (new_arg == nullptr) {
      ERROR(SFNMAX, MSG_QSH_MALLOCFAILED);
      DRETURN(nullptr);
   }

   snprintf(new_arg, new_arg_size, "'%s'", arg);
   DRETURN(new_arg);
}

/**
 * @brief Parse result list from sge function calls
 *
 * Parses through the list and outputs the errors and warnings contained
 * as list elements.
 * Returns info whether an error was contained or not in alp_error
 * and if qsh must exit in returncode.
 *
 * @param alp the result list
 * @param alp_error receives 1 if alp contains an error condition, else 0
 *
 * @return 1 if qsh must exit, else 0
 */
static int parse_result_list(const ocs::tom::ConstList<ocs::tom::AN> alp, int *alp_error) {
   DENTER(TOP_LAYER);
   int do_exit = 0;

   *alp_error = 0;

   for (const auto aep : alp) {
      uint32_t status  = aep.get<AN_status>();
      uint32_t quality = aep.get<AN_quality>();
      if (quality == ANSWER_QUALITY_ERROR) {
         ERROR("%s", aep.get<AN_text>());
         *alp_error = 1;

         switch(status) {
            case STATUS_EDENIED2HOST:
            case STATUS_ENOSUCHUSER:
            case STATUS_NOSUCHGROUP:
            case STATUS_DENIED:
            case STATUS_EVERSION:
               do_exit = 1;
            default:
               break;
         }
      } else if (quality == ANSWER_QUALITY_WARNING) {
         WARNING(SFN SFN, MSG_WARNING, aep.get<AN_text>());
      }
   }

   DRETURN(do_exit);
}


/**
 * @brief Start a telnet/rsh/rlogin/... client
 *
 * Builds the argument vector for the start of the client program,
 * creates a process (fork) and starts the client program in the
 * child process.
 * After termination of the child, read exit code of remote process
 * from qlogin_starter.
 *
 * @param client_name name of the program to start
 * @param opts_qrsh arguments passed to a qrsh call
 * @param host host on which to start command
 * @param port port on which to contact server process (telnetd etc.)
 * @param job_dir job directory
 * @param utilbin_dir path of the utilbin directory on the remote host
 * @param is_rsh do we call a rsh (or similar) program?
 * @param is_rlogin do we call a rlogin (or similar) program?
 * @param nostdin shall stdin be suppressed (parameter -n to rsh)?
 * @param noshell shall command be executed without wrapping login shell
 * @param sock socket descriptor of connection to qlogin_starter
 *
 * @return returncode of the executed command or EXIT_FAILURE, if exec failed ***************************************************************************
 */
static int start_client_program(const char *client_name,
                                ocs::tom::ConstList<ocs::tom::SPA> opts_qrsh,
                                const char *host,
                                const char *port,
                                const char *job_dir,
                                const char *utilbin_dir,
                                int is_rsh,
                                int is_rlogin,
                                int nostdin,
                                int noshell,
                                int sock) {
   DENTER(TOP_LAYER);

   child_pid = fork();

   if (child_pid == -1) {
      ERROR(MSG_QSH_CANNOTFORKPROCESS_S, ocs_strerror(errno));
      DRETURN(1);
   }

   if (child_pid) {
      bool done;
      struct sigaction forward_action;

      forward_action.sa_handler = forward_signal;
      sigemptyset(&forward_action.sa_mask);
      forward_action.sa_flags=0;

      sigaction(SIGINT, &forward_action, nullptr);
      sigaction(SIGQUIT, &forward_action, nullptr);
      sigaction(SIGTERM, &forward_action, nullptr);
      sge_unblock_all_signals();

      done = false;
      while (!done) {
         int status;

         /* Always try to get exit code (or error) from shepherd.
          * If rsh didn't return EXIT_SUCCESS or didn't exit (!WIFEXITED),
          * output a message "cleaning up ..." and delete the job
          */
         if (waitpid(child_pid, &status, 0) == child_pid) {
            int ret = -1;  /* default: delete job */

            if (WIFEXITED(status)) {
               ret = WEXITSTATUS(status);
               VERBOSE_LOG((stderr, MSG_QSH_EXITEDWITHCODE_SI, client_name, ret));
               VERBOSE_LOG((stderr, "\n"));
            }

            if (WIFSIGNALED(status)) {
               int code = WTERMSIG(status);
               VERBOSE_LOG((stderr, MSG_QSH_EXITEDONSIGNAL_SIS, client_name,
                           code, sge_sys_sig2str(code)));
               VERBOSE_LOG((stderr, "\n"));
               /* if not qrsh <command>: use default: delete job */
            }

            /* get exit code from shepherd for qrsh <command> */
            if (is_rsh) {
               ret = get_remote_exit_code(sock);
            }

            DRETURN(ret);
         }
      }
   } else {
      sge_sl_list_t *sl_args;
      char          shellpath[SGE_PATH_MAX];
      char          **args;
      char          *command = strdup(client_name); /* needn't be freed, as we exec */
      int           ret;

      /* create an argument list */
      if (!sge_sl_create(&sl_args)) {
         ERROR(SFNMAX, MSG_SGETEXT_NOMEM);
         exit(EXIT_FAILURE);
      }

      /* split command command line into single arguments in argument list */
      ret = parse_quoted_command_line(command, sl_args);
      if (ret != 0) {
         ERROR(MSG_QSH_UNMATCHED_C, ret==1 ? '\"' : '\'');
         exit(EXIT_FAILURE);
      }

      /* add additional arguments to argument list */
      if (is_rsh || is_rlogin) {
         sge_set_def_sig_mask(nullptr, nullptr);
         sge_unblock_all_signals();

         if (is_rsh && nostdin) {
            sge_sl_insert(sl_args, (void *)"-n", SGE_SL_BACKWARD);
         }

         sge_sl_insert(sl_args, (void *)"-p", SGE_SL_BACKWARD);
         sge_sl_insert(sl_args, (void*)port, SGE_SL_BACKWARD);
         sge_sl_insert(sl_args, (void*)host, SGE_SL_BACKWARD);
         if (is_rsh) {
            snprintf(shellpath, sizeof(shellpath), "%s/qrsh_starter", utilbin_dir);
            sge_sl_insert(sl_args, (void *)"exec", SGE_SL_BACKWARD);
            sge_sl_insert(sl_args, (void*)quote_argument(shellpath), SGE_SL_BACKWARD);
            sge_sl_insert(sl_args, (void*)quote_argument(job_dir), SGE_SL_BACKWARD);
            if (noshell) {
               sge_sl_insert(sl_args, (void *)"noshell", SGE_SL_BACKWARD);
            }
         }
      } else {
         sge_sl_insert(sl_args, (void*)host, SGE_SL_BACKWARD);
         sge_sl_insert(sl_args, (void*)port, SGE_SL_BACKWARD);
      }

      /* convert argument list to argument vector */
      convert_arg_list_to_vector(sl_args, &args);

      /* destroy the argument list, keep the argument buffers */
      sge_sl_destroy(&sl_args, nullptr);

#if 0
      /* just for debugging purposes */
      {
         int i;
         fflush(stdout); fflush(stderr);
         for(i = 0; args[i] != nullptr; i++) {
            printf("qsh: args[%d] = %s\n", i, args[i]);
         }
         fflush(stdout); fflush(stderr);
      }
#endif

      execvp(args[0], args);
      ERROR(MSG_EXEC_CANTEXECXYZ_SS, args[0], ocs_strerror(errno));
      exit(EXIT_FAILURE);
   }

   /* should never be reached */
   return -1;
}

/**
 * @brief Get parameters for client/server connection
 *
 * Tries to read the parameters port and job_dir from the socket connection
 * to qlogin_starter (msgsock).
 * They are sent from qlogin_starter in the format
 * 0:`port`:`utilbin_dir`:`job_dir`
 * The communication partner may also report an error, using the format
 * `error`:`message` where error is a number != 0
 * In this case, the error code and message will be written to stderr.
 *
 * @param msgsock socket descriptor of connection to qlogin_starter
 * @param context receives port, utilbin_dir, job_dir and host; copies, independent of the static buffer of
 *                read_from_qrsh_socket()
 *
 * @return 1, if everything ok, 0, if the required parameters are not found
 *
 * @see #read_from_qrsh_socket
 */
static int get_client_server_context(int msgsock, QloginContext &context) {
   DENTER(TOP_LAYER);

   const char *data = read_from_qrsh_socket(msgsock);

   if (data == nullptr || *data == 0) {
      ERROR(MSG_QSH_ERRORREADINGCONTEXTFROMQLOGIN_STARTER_S,"qlogin_starter");
      DRETURN(0);
   }

   DPRINTF("qlogin_starter sent: %s\n", data);

   ocs::uti::Tokenizer tok{data, ":"};
   const auto s_code = tok.next_string();

   if (!s_code) {
      ERROR(MSG_QSH_ERRORREADINGCONTEXTFROMQLOGIN_STARTER_S,"qlogin_starter");
      DRETURN(0);
   }

   if (*s_code == "0") {  /* qlogin_starter reports valid data */
      if (auto port = tok.next_string()) {
         if (auto utilbin_dir = tok.next_string()) {
            if (auto job_dir = tok.next_string()) {
               if (auto host = tok.next_string()) {
                  context.port = std::move(*port);
                  context.utilbin_dir = std::move(*utilbin_dir);
                  context.job_dir = std::move(*job_dir);
                  context.host = std::move(*host);
                  DRETURN(1);
               }
            }
         }
      }
      ERROR(MSG_QSH_ERRORREADINGCONTEXTFROMQLOGIN_STARTER_S,"qlogin_starter");
      DRETURN(0);
   } else {                        /* qlogin_starter reports error */
      const auto message = tok.next_string("\n");
      ERROR("%s: %s\n", s_code->c_str(), message ? message->c_str() : "");
   }

   DRETURN(0);
}

/**
 * @brief Get path and name of client program to start
 *
 * Determines path and name of the client program to start
 * (telnet, rsh, rlogin etc.).
 * Takes into consideration the cluster and host configuration.
 * If no value is set for the client program (value none), use
 * telnet in qlogin mode (try to find in path) or
 * $SGE_ROOT/utilbin/$ARCH/[rsh|rlogin] in rsh/rlogin mode.
 * In case of qrexec (inherit_job), try to read client name
 * from environment variable SGE_RSH_COMMAND, which is set by
 * sge_execd in the job environment.
 *
 * @param is_rsh are we treating a qrsh call
 * @param is_rlogin are we treating a qrsh call without commands (-> rlogin)
 * @param inherit_job we have inherited an existing environment
 *
 * @return path and name of client program, no value if an error occurs
 *
 * @note MT-NOTE: get_client_name() is thread safe
 */
static std::optional<std::string>
get_client_name(const int is_rsh, const int is_rlogin, const int inherit_job) {
   DENTER(TOP_LAYER);

   /* the client name as found in the environment or the configuration */
   const char *client_name  = nullptr;

   /* session type and config entry name */
   const char *session_type;
   const char *config_name;

   uint32_t progid = component_get_component_id();
   const char *qualified_hostname = component_get_qualified_hostname();
   const char *cell_root = bootstrap_get_cell_root();
   const char *sge_root = bootstrap_get_sge_root();

   /*
    * In case of qrsh -inherit, try to read client_command from
    * an environment variable set by sge_execd
    *
    * In case of new IJS, the environment variable contains "builtin" if the
    * rsh_command, rlogin_command or qlogin_command is builtin. So we can use
    * it like before.
    */
   if (inherit_job) {
      client_name = getenv("SGE_RSH_COMMAND");
      if (client_name != nullptr && strlen(client_name) > 0) {
         DPRINTF("rsh client name: %s\n", client_name);
         VERBOSE_LOG((stderr, MSG_QSH_RSH_CLIENT_FROM_ENVIRONMENT_S, client_name));
         VERBOSE_LOG((stderr, "\n"))
         if (strcasecmp(client_name, "builtin") == 0) {
            g_new_interactive_job_support = true;
         }
         DRETURN(std::optional<std::string>{client_name});
      }
   }

   /* set session type and the corresponding config entry name */
   if (is_rsh) {
      session_type = "rsh";
      config_name  = "rsh_command";
   } else if (is_rlogin) {
      session_type = "rlogin";
      config_name  = "rlogin_command";
   } else {
      session_type = "telnet";
      config_name  = "qlogin_command";
   }

   /* get configuration from qmaster */
   const auto [conf_ret, global, local] = ocs::gdi::Client::gdi_get_configuration(qualified_hostname, true);
   bool failed = conf_ret != 0;
   ocs::tom::ListPtr<ocs::tom::CF> conf_list;
   if (!failed) {
      int merge_ret;
      std::tie(merge_ret, conf_list) = merge_configuration(nullptr, progid, cell_root, *global, *local);
      failed = merge_ret != 0;
   }
   if (failed) {
      ERROR(SFNMAX, MSG_CONFIG_CANTGETCONFIGURATIONFROMQMASTER);
      DRETURN(std::nullopt);
   }

   /* search for config entry */
   ocs::tom::ConstElement<ocs::tom::CF> qlogin_cmd_elem = conf_list->find_first<CF_name>(config_name);
   if (qlogin_cmd_elem == nullptr) {
      ERROR(SFNMAX, MSG_CONFIG_CANTGETCONFIGURATIONFROMQMASTER);
      DRETURN(std::nullopt);
   }

   /* use config entry, if found */
   client_name = qlogin_cmd_elem.get<CF_value>();
   std::string result;

   /*
    * If no command is configured, or none is configured as command,
    * use a default: The rsh/rlogin distributed with SGE or telnet.
    */
   if (client_name == nullptr || sge_strnullcasecmp(client_name, "none") == 0) {
      if (is_rsh || is_rlogin) {
         char default_buffer[SGE_PATH_MAX];
         dstring default_dstring;

         // @todo 1262 there is no utilbin/arch/rsh any more
         sge_dstring_init(&default_dstring, default_buffer, SGE_PATH_MAX);
         sge_dstring_sprintf(&default_dstring, "%s/utilbin/%s/%s",
                             sge_root, sge_get_arch(),
                             session_type);
         result = sge_dstring_get_string(&default_dstring);
      } else {
         /* try to find telnet in PATH */
         result = session_type;
      }
      VERBOSE_LOG((stderr, MSG_QSH_RSH_NO_CONFIG_USING_DEFAULT_SS, session_type, result.c_str()));
      VERBOSE_LOG((stderr, "\n"))
   } else {
      result = client_name;
      DPRINTF("Got  %s_client name from global/local config: %s\n", session_type, result.c_str());
   }

   if (strcasecmp(result.c_str(), "builtin") == 0) {
      g_new_interactive_job_support = true;
   }

   DRETURN(std::optional<std::string>{std::move(result)});
}

/**
 * @brief Info about interactive job for execd/shepherd
 *
 * Sets the flag JB_type and the jobname JB_job_name to reasonable
 * values depending on the startmode of the qsh binary:
 *
 * @param job job data structure
 * @param name name of the program to start - if called with path, the path is stripped
 * @param is_qlogin are we treating a qlogin call
 * @param is_rsh are we treating a qrsh call
 * @param is_rlogin are we treating a qrsh call without commands (-> rlogin)
 */
static void set_job_info(const ocs::tom::Element<ocs::tom::JB> job, const char *name, const int is_qlogin,
                         const int is_rsh, const int is_rlogin) {
   DENTER(TOP_LAYER);

   uint32_t jb_now = job.get<JB_type>();
   const char *job_name  = job.get<JB_job_name>();

   if (is_rlogin) {
      JOB_TYPE_SET_QRLOGIN(jb_now);
      if (job_name == nullptr) {
         job_name = JOB_TYPE_STR_QRLOGIN;
      }
   } else {
      if (is_rsh) {
         JOB_TYPE_SET_QRSH(jb_now);
         if (job_name == nullptr) {
           job_name = name;
         }
      } else {
         if (is_qlogin && !is_rsh) {
            JOB_TYPE_SET_QLOGIN(jb_now);
            if (job_name == nullptr) {
               job_name = JOB_TYPE_STR_QLOGIN;
            }
         } else {
            JOB_TYPE_SET_QSH(jb_now);
            if (job_name == nullptr) {
               job_name = JOB_TYPE_STR_QSH;
            }
         }
      }
   }

   job.set<JB_type>(jb_now);
   job.set<JB_job_name>(job_name);

   [[maybe_unused]] const auto [path_ret, stdout_stderr_path] = ocs_parse_path_list("/dev/null");
   job.set<JB_stdout_path_list>(stdout_stderr_path->clone("stdout_path_list"));
   job.set<JB_stderr_path_list>(stdout_stderr_path->clone("stderr_path_list"));

   DRETURN_VOID;
}

/**
 * @brief Set command to execute in environment variable
 *
 * Creates an environment variable QRSH_COMMAND in the environment list
 * `envlp`, that contains the commandline passed in the argument list
 * `opts_qrsh`.
 * Arguments are separated by the character code 0xff.
 *
 * @param envlp environment list (`VA`); created if it is an empty handle
 * @param opts_qrsh list of commandline arguments (`SPA`)
 *
 * @bug In general, passing the commandline via environment variable is only
 *      a workaround for the problems occuring when passing the commandline
 *      via rsh command (quoting, backquotes etc. through several shells).
 *
 *      Better would be to pass the commandline over a save (not modifying)
 *      mechanism, e.g. passing each argument as a line over file (not possible)
 *      or a socket connection.
 *
 */
static void set_command_to_env(ocs::tom::ListPtr<ocs::tom::VA> &envlp,
                               const ocs::tom::ConstList<ocs::tom::SPA> opts_qrsh) {
   DENTER(TOP_LAYER);

   dstring buffer = DSTRING_INIT;

   if (opts_qrsh) {
      auto ep = opts_qrsh.front();
      if (ep) {
         char delimiter[2];
         const char *help = nullptr;
         snprintf(delimiter, sizeof(delimiter), "%c", 0xff);
         help = ep.get<SPA_argval_lStringT>();
         if (help != nullptr) {
            sge_dstring_copy_string(&buffer, help);
         }
         while ((ep = ep.next()) != nullptr) {
            const char *arg = ep.get<SPA_argval_lStringT>();
            sge_dstring_append(&buffer, delimiter);
            if (arg != nullptr) {
               sge_dstring_append(&buffer, arg);
            }
         }
      }
   }

#if 0
   fflush(stdout); fflush(stderr);
   fprintf(stderr, "qsh: QRSH_COMMAND = %s\n", buffer);
   fflush(stdout); fflush(stderr);
#endif

   var_list_set_string(envlp, "QRSH_COMMAND", sge_dstring_get_string(&buffer));
   sge_dstring_free(&buffer);

   DRETURN_VOID;
}

/**
 * @brief Sets signal mask and handlers
 *
 * In the builtin interactive job support, qsh/qrsh/qlogin need to catch
 * specific signals. The mask and handlers for this signals must be set
 * before the first thread (which is a commlib thread) is created, so that
 * every thread inherits the mask and handlers.
 *
 * @note static void - no result
 *
 * @note MT-NOTE: set_builtin_ijs_signals_and_handlers() is not MT safe
 */
static void set_builtin_ijs_signals_and_handlers() {
   sge_set_def_sig_mask(nullptr, nullptr);
   sge_unblock_all_signals();
   set_signal_handlers();
}

/**
 * @brief Writes the connection
 *
 * Writes the data necessary to connect to the commlib server that was
 * started before this function gets called to the job object.
 *
 * @param qualified_hostname The qualified hostname of this host. Returned by sge_gethostbyname().
 * @param com_handle the commlib server handle; its port is the one the shepherd connects to
 * @param job The job object where the connection data gets written to.
 * @param opts_qrsh The command line of this command. We need the name of the binary from the command line,
 *                  the shepherd must know which kind of interactive job this is.
 *
 * @note MT-NOTE: write_builtin_ijs_connection_data_to_job_object() is not MT safe
 */
static void write_builtin_ijs_connection_data_to_job_object(
        const char *qualified_hostname,
        cl_com_handle *com_handle,
        const ocs::tom::Element<ocs::tom::JB> job,
        const ocs::tom::ConstList<ocs::tom::SPA> opts_qrsh) {
   DENTER(TOP_LAYER);
   dstring connection_params = DSTRING_INIT;

   sge_dstring_sprintf(&connection_params, "%s:%d", qualified_hostname, com_handle->service_port);

   /*
    * Get environment from job object. If there is no environment yet,
    * create one. It is taken out for var_list_set_string() and put back below.
    */
   auto envlp = job.exchange<JB_env_list>(nullptr);
   if (!envlp) {
      envlp = ocs::tom::ListPtr<ocs::tom::VA>::create("environment list");
   }

   /* TODO: Instead of using env, use job field to transfer infos
    *       JB_qrsh_port field.
    * HP: Do this in the next minor release, not in a patch update.
    */
   var_list_set_string(envlp, "QRSH_PORT", sge_dstring_get_string(&connection_params));

   /* TODO: write the command in JB_job_args field
    * HP: Do this in the next minor release, not in a patch update.
    */
   set_command_to_env(envlp, opts_qrsh);
   static_cast<void>(job.exchange<JB_env_list>(std::move(envlp)));
   sge_dstring_free(&connection_params);

   // In case of TLS encryption, send the credentials to the shepherd
#if defined(OCS_WITH_OPENSSL)
   if (com_handle->ssl_server_context != nullptr) {
      if (const auto cred = com_handle->ssl_server_context->get_cert(); cred) {
         job.set<JB_cred>(cred->c_str());
      }
   }
#endif
   DRETURN_VOID;
}

/**
 * @brief Block signals used by -notify
 *
 * Makes sure that signals used for job notification are blocked
 * for qrsh -inherit.
 * Background: A job that is submitted with the -notify option
 * will get a notification signal some time before certain actions
 * are performed on the job, e.g. it gets notified with a SIGUSR2
 * when it shall be deleted by qdel, before it actually gets killed
 * with a SIGKILL. See submit.1 for more details.
 * Problem: The master task (job script) of a job being submitted
 * with -notify will handle the notification signal.
 * But the notification signal is sent to the whole process group
 * of the job, meaning to all qrsh -inherit processes as well.
 * But the qrsh -inherit may not exit on receiving the signal.
 * Therefore they have to block it.
 * The default notification signals are SIGUSR1 and SIGUSR2.
 * They can be redefined by the execd_params NOTIFY_SUSP and NOTIFY_KILL.
 * In this case, execd sets environment variables SGE_NOTIFY_SUSP_SIGNAL
 * and SGE_NOTIFY_KILL_SIGNAL.
 *
 * @note MT-NOTE: block_notification_signals() is MT safe
 */
void block_notification_signals() {
   DENTER(TOP_LAYER);

   /* default notification signals */
   int sig1 = SIGUSR1;
   int sig2 = SIGUSR2;

   const char *signal_name;

   /* check if they have been redefined */
   signal_name = getenv("SGE_NOTIFY_SUSP_SIGNAL");
   if (signal_name != nullptr) {
      sig1 = sge_sys_str2signal(signal_name);
   }
   signal_name = getenv("SGE_NOTIFY_KILL_SIGNAL");
   if (signal_name != nullptr) {
      sig2 = sge_sys_str2signal(signal_name);
   }

   if (sig1 > 0) {
      SIGIGNORE(sig1);
      DPRINTF("ignoring signal %d\n", (int)sig1);
   }
   if (sig2 > 0) {
      SIGIGNORE(sig2);
      DPRINTF("ignoring signal %d\n", (int)sig2);
   }

   DRETURN_VOID;
}

/**
 * @brief CS-2144: implement `qrsh -reconnect <job_id>` client mode.
 *
 * Sequence:
 *   1. Build port_range_list from mconf.
 *   2. Install builtin-IJS signal handlers (terminal raw-mode etc).
 *   3. Start the IJS commlib server (passive listen socket on a port from port_range).
 *   4. Send a GDI TRIGGER request with QI_DO_RECONNECT carrying
 *      <job_id>:<host>:<port>:<suspend_remote> to qmaster, which validates ownership and
 *      the -suspend_remote option, brokers a token, and relays to the execd of the running job.
 *   5. Parse the qmaster response — expect a single STATUS_OK answer
 *      "RECONNECT_OK <token> <exec_host> <suspend_remote>". The job's -suspend_remote value
 *      decides how Ctrl+Z behaves in the resumed session (CS-2194).
 *   6. Tell sge_client_ijs to expect the token on the inbound handshake.
 *   7. Wait for the shepherd to connect back, like the normal start does (CS-3407).
 *   8. Enter run_ijs_server which exchanges RECONNECT_REQUEST_MSG / RECONNECT_ACCEPT_MSG
 *      and resumes the PTY bridge.
 *
 * On any failure before run_ijs_server, returns non-zero so the caller can sge_exit.
 *
 * @param job_id_str the job to reconnect to, as given on the command line
 * @param communication_framework the commlib framework (TCP or TLS) for the IJS server
 * @param qualified_hostname the name of this host
 * @param username the user running qrsh
 * @param suspend_remote the -suspend_remote option of the command line, Ternary::Unset if not given;
 *                       qmaster rejects the reconnect if it differs from the job's value
 * @return the exit status of the remote session, or non-zero when the reconnect failed
 */
static int do_qrsh_reconnect(const char *job_id_str,
                             cl_framework_t communication_framework,
                             const char *qualified_hostname,
                             const char *username,
                             const ocs::Ternary suspend_remote) {
   DENTER(TOP_LAYER);

   // Build port_range_list from cluster config (same as the normal startup path).
   std::optional<std::string> port_range_str = mconf_get_port_range();
   ocs::tom::ListPtr<ocs::tom::AN> alp_pr;
   ocs::tom::ListPtr<ocs::tom::RN> port_range_list;
   if (port_range_str && strcmp(port_range_str->c_str(), NONE_STR) != 0) {
      range_list_parse_from_string(port_range_list, &alp_pr, port_range_str->c_str(), false, true, INF_NOT_ALLOWED);
      alp_pr.reset();
   }
   port_range_str.reset();

   set_builtin_ijs_signals_and_handlers();

   COMM_HANDLE *comm_handle = nullptr;
   DSTRING_STATIC(err_msg, MAX_STRING_SIZE);
   int rc = start_ijs_server(communication_framework, qualified_hostname, username,
                             *port_range_list, &comm_handle, &err_msg);
   if (rc != 0 || comm_handle == nullptr) {
      ERROR("qrsh -reconnect: failed to start IJS commlib server: %s",
            sge_dstring_get_string(&err_msg));
      DRETURN(1);
   }
   int my_port = comm_handle->service_port;
   port_range_list.reset();

   // GDI TRIGGER request encoding: <job_id>:<my_host>:<my_port>:<suspend_remote> in ID_str,
   // suspend_remote being the numeric ocs::Ternary of the command line option (CS-2194).
   char spec[1024];
   snprintf(spec, sizeof(spec), "%s:%s:%d:%d", job_id_str, qualified_hostname, my_port,
            static_cast<int>(suspend_remote));

   auto refs = ocs::tom::ListPtr<ocs::tom::ID>::create("reconnect ref");
   const auto idep = refs->emplace_back<ID_str>(spec);
   idep.set<ID_action>(QI_DO_RECONNECT | JOB_DO_ACTION);
   idep.set<ID_force>(0);

   // CS-2206: under TLS the shepherd authenticates the reconnecting client's
   // commlib server with the certificate execd wrote to cert.pem at job start —
   // which belongs to the ORIGINAL client.  This new client generated its own
   // in-memory certificate, so we must ship it through the reconnect broker
   // (qmaster -> execd -> cert.pem) or the TLS handshake fails and the job is
   // killed at grace expiry.  Carried in ID_user_list (unused by
   // QI_DO_RECONNECT) as a single ST_name element; absent in non-TLS mode.
#if defined(OCS_WITH_OPENSSL)
   if (comm_handle->ssl_server_context != nullptr) {
      if (const auto cred = comm_handle->ssl_server_context->get_cert(); cred) {
         auto cred_list = ocs::tom::ListPtr<ocs::tom::ST>::create("reconnect cred");
         auto cred_ep = ocs::tom::ElementPtr<ocs::tom::ST>::create();
         cred_ep->set<ST_name>(cred->c_str());
         cred_list->push_back(std::move(cred_ep));
         idep.set<ID_user_list>(std::move(cred_list));
      }
   }
#endif

   /* the request list is replaced by the response, if any, freed with the handle */
   auto alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::JB_LIST, ocs::gdi::Command::TRIGGER,
                                        ocs::gdi::SubCommand::NONE, refs);

   // Look for the one STATUS_OK answer carrying "RECONNECT_OK <token> <exec_host> <suspend_remote>".
   char token[128] = {0};
   char exec_host[256] = {0};
   int job_suspend_remote = static_cast<int>(ocs::Ternary::Unset);
   bool ok = false;
   for (const auto aep : *alp) {
      const char *text = aep.get<AN_text>();
      uint32_t status = aep.get<AN_status>();
      if (status == STATUS_OK && text != nullptr && strncmp(text, "RECONNECT_OK ", 13) == 0) {
         // strict (CS-3423): exactly three words, the last one a number; sscanf() ignored a fourth word and
         // text behind the number, and cut a token or host name that was too long
         ocs::uti::Tokenizer words(text + 13, nullptr);
         const auto token_word = words.next();
         const auto host_word = words.next();
         const auto suspend_word = words.next();
         if (token_word && host_word && suspend_word && !words.next() &&
             token_word->size() < sizeof(token) && host_word->size() < sizeof(exec_host) &&
             ocs::uti::parse_number(*suspend_word, job_suspend_remote) &&
             job_suspend_remote >= static_cast<int>(ocs::Ternary::No) &&
             job_suspend_remote <= static_cast<int>(ocs::Ternary::Unset)) {
            token_word->copy(token, token_word->size());
            token[token_word->size()] = '\0';
            host_word->copy(exec_host, host_word->size());
            exec_host[host_word->size()] = '\0';
            ok = true;
         }
      } else if (status != STATUS_OK && text != nullptr) {
         ERROR("qrsh -reconnect: %s", text);
      }
   }
   alp.reset();
   refs.reset();

   if (!ok) {
      ERROR("qrsh -reconnect: no RECONNECT_OK response from qmaster");
      stop_ijs_server(&comm_handle, &err_msg);
      DRETURN(1);
   }

   VERBOSE_LOG((stderr, "Reconnecting to job %s on host %s ...\n", job_id_str, exec_host));

   // The shepherd's handshake on its way in will present this same token; the
   // commlib_to_tty thread compares and accepts or rejects.
   set_expected_reconnect_token(token);

   // CS-3407: run_ijs_server() expects a connected shepherd, as in the normal start. Its stdin thread ends when
   // it finds no connection after its first one-second wait, and the resumed session would get no input.
   std::optional<std::string> shepherd_host;
   rc = comm_wait_for_connection(comm_handle, COMM_CLIENT, QSH_SOCKET_FINAL_TIMEOUT, shepherd_host, &err_msg);
   if (rc != COMM_RETVAL_OK) {
      ERROR(MSG_QSH_GOTNOCONNECTIONWITHINSECONDS_IS, QSH_SOCKET_FINAL_TIMEOUT, sge_dstring_get_string(&err_msg));
      set_expected_reconnect_token(nullptr);
      stop_ijs_server(&comm_handle, &err_msg);
      DRETURN(1);
   }

   int exit_status = 0;
   sge_dstring_sprintf(&err_msg, "<null>");
   // is_qlogin=1, is_rsh=0 → behaves like qlogin (PTY mode) for terminal setup; the
   // shepherd already chose pty/no-pty for the original session and we just resume it.
   // the job's -suspend_remote value wins over the client's default (CS-2194)
   rc = run_ijs_server(comm_handle, exec_host, /*nostdin=*/0, /*noshell=*/0,
                       /*is_rsh=*/0, /*is_qlogin=*/1,
                       ocs::Ternary::Unset, static_cast<ocs::Ternary>(job_suspend_remote),
                       &exit_status, &err_msg, /*forward_x11=*/false,
                       mconf_get_ijs_escape_char());
   if (rc != 0) {
      ERROR("qrsh -reconnect: run_ijs_server failed: %s", sge_dstring_get_string(&err_msg));
   }
   set_expected_reconnect_token(nullptr);
   stop_ijs_server(&comm_handle, &err_msg);

   DRETURN(rc != 0 ? rc : exit_status);
}

/**
 * @brief Entry point of qsh, qrsh and qlogin
 *
 * The program name decides which of the three interactive clients runs.
 *
 * @param argc number of command line arguments
 * @param argv the command line arguments
 * @return the exit status of the client or of the remote command
 */
int main(int argc, const char **argv) {
   DENTER_MAIN(TOP_LAYER, "qsh");

   ProgName my_who = QSH;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_cmdline;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_defaults;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_scriptfile;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_all;
   ocs::tom::ListPtr<ocs::tom::SPA> opts_qrsh;
   ocs::tom::ElementPtr<ocs::tom::JB> job;
   ocs::tom::ListPtr<ocs::tom::JB> lp_jobs;
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   ocs::tom::ListPtr<ocs::tom::AN> answer;
   uint32_t status = STATUS_OK;
   uint32_t quality;
   uint32_t job_id = 0;
   int do_exit = 0;
   int exit_status = 0;
   int is_qlogin = 0;
   int is_rsh = 0;
   int is_rlogin = 0;
   int is_qsh = 0;
   int just_verify = 0;
   int inherit_job  = 0;
   int existing_job = 0;
   int nostdin = 0;
   int noshell = 0;
   ocs::Ternary pty_option = ocs::Ternary::Unset;
   ocs::Ternary suspend_remote_option = ocs::Ternary::Unset;
   bool forward_x11 = false;
   const char *host = nullptr;
   std::string inherit_host; // owns the host of qrsh -inherit, which host points to until it is replaced
   std::optional<std::string> ijs_host; // owns the host a builtin IJS client connected from, host points to it
   char name[MAX_JOB_NAME + 1];
   std::optional<std::string> client_name_owner; // owns what client_name points to
   const char *client_name = nullptr;
   QloginContext qlogin_context; // owns what host points to after get_client_server_context()
   int alp_error;
   ocs::tom::Element<ocs::tom::SPA> ep;
   int sock = 0;
   const char* progname = nullptr;
   const char* unqualified_hostname = nullptr;
   const char* qualified_hostname = nullptr;
   const char* cell_root = nullptr;
   uint32_t myuid = 0;
   const char* username = nullptr;
   const char* mastername = nullptr;
   COMM_HANDLE *comm_handle = nullptr;

   /*
   ** get command name: qlogin, qrsh or qsh
   */
   if (!strcmp(sge_basename(argv[0], '/'), "qlogin")) {
      is_qlogin = 1;
      my_who = QLOGIN;
   } else if (!strcmp(sge_basename(argv[0], '/'), "qrsh")) {
      is_qlogin = 1;
      is_rsh    = 1;
      my_who = QRSH;
   } else if (!strcmp(sge_basename(argv[0], '/'), "qsh")) {
      is_qsh = 1;
      my_who = QSH;
   }

   sge_setup_sig_handlers(my_who);

   ocs::TerminationManager::install_signal_handler();
   ocs::TerminationManager::install_terminate_handler();

   if (ocs::gdi::ClientBase::setup_and_enroll(my_who, MAIN_THREAD, &alp) != ocs::gdi::ErrorValue::AE_OK) {
      answer_list_output(&alp);
      sge_exit(1);
   }

   progname = component_get_component_name();
   unqualified_hostname = component_get_unqualified_hostname();
   qualified_hostname = component_get_qualified_hostname();
   cell_root = bootstrap_get_cell_root();
   myuid = component_get_uid();
   username = component_get_username();
   mastername = ocs::gdi::ClientBase::gdi_get_act_master_host(false);

   cl_framework_t communication_framework;
   if (ocs::Bootstrap::has_security_mode(ocs::Bootstrap::BS_SEC_MODE_TLS)) {
      communication_framework = CL_CT_SSL_TLS;
   } else {
      communication_framework = CL_CT_TCP;
   }

   // CS-2144: `qrsh -reconnect <job_id>` / `qlogin -reconnect <job_id>` client mode.
   // Detected before normal arg parsing because it short-circuits the entire qsub-style
   // flow — there is no job to submit, we just attach to an existing one.  The shepherd-
   // side IJS protocol is identical whether the original session was qrsh or qlogin, so
   // both clients accept -reconnect.  qsh (X-terminal style) is intentionally excluded:
   // its xterm wrapping makes session takeover semantics non-trivial.
   if (is_qlogin) {
      for (int i = 1; i < argc - 1; ++i) {
         if (strcmp(argv[i], "-reconnect") == 0) {
            // -suspend_remote is a job attribute (CS-2194): qmaster rejects a value that differs from the job's
            ocs::Ternary reconnect_suspend_remote = ocs::Ternary::Unset;
            if (strcmp(argv[argc - 1], "-suspend_remote") == 0) {
               ERROR("qrsh -reconnect: -suspend_remote needs a value, yes or no");
               sge_exit(1);
            }
            for (int j = 1; j < argc - 1; ++j) {
               if (strcmp(argv[j], "-suspend_remote") == 0) {
                  const char *value = argv[j + 1];
                  if (strcasecmp(value, "y") == 0 || strcasecmp(value, "yes") == 0) {
                     reconnect_suspend_remote = ocs::Ternary::Yes;
                  } else if (strcasecmp(value, "n") == 0 || strcasecmp(value, "no") == 0) {
                     reconnect_suspend_remote = ocs::Ternary::No;
                  } else {
                     ERROR("qrsh -reconnect: invalid value \"%s\" of -suspend_remote, expected yes or no", value);
                     sge_exit(1);
                  }
               }
            }
            int rc = do_qrsh_reconnect(argv[i + 1], communication_framework,
                                       qualified_hostname, username, reconnect_suspend_remote);
            sge_exit(rc);
         }
      }
   }

   /*
   ** begin to work
   */

   /*
   ** set verbosity default: qlogin and qsh: verbose to be backwards compatible,
   ** qrsh: quiet
   */
   if (is_rsh) {
      log_state_set_log_verbose(0);
   } else {
      log_state_set_log_verbose(1);
   }

   /*
   ** read switches from the various defaults files
   */
   opt_list_append_opts_from_default_files(my_who, cell_root, username, opts_defaults, &alp, environ);
   do_exit = parse_result_list(alp, &alp_error);
   alp.reset();

   if (alp_error) {
      sge_exit(1);
   }

   /*
   ** append the commandline switches to the list
   */
   // the option list is created by the parser
   opts_cmdline.reset();
   alp = ocs_parse_cmdline(my_who, argv + 1, environ, opts_cmdline, FLG_USE_PSEUDOS);
   do_exit = parse_result_list(alp, &alp_error);
   alp.reset();

   if (alp_error) {
      sge_exit(1);
   }

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();

   if (job == nullptr) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_MEM_MEMORYALLOCFAILED_S, __func__);
      answer_list_add(&answer, SGE_EVENT,
                      STATUS_EMALLOC, ANSWER_QUALITY_ERROR);
      do_exit = parse_result_list(alp, &alp_error);
      answer.reset();

      if (alp_error) {
         sge_exit(1);
      }
   }

   if (opt_list_has_X(*opts_cmdline, "-help")) {
      sge_usage(my_who, stdout);
      sge_exit(0);
   }

   /* set verbosity */
   while ((ep = opts_cmdline->find_first<SPA_switch_val>("-verbose"))) {
      opts_cmdline->erase(ep);
      log_state_set_log_verbose(1);
   }

   /* parse -noshell */
   while ((ep = opts_cmdline->find_first<SPA_switch_val>("-noshell"))) {
      opts_cmdline->erase(ep);
      noshell = 1;
   }

   /* parse -X (X11 forwarding, builtin IJS only) — mode check happens after get_client_name() */
   while ((ep = opts_cmdline->find_first<SPA_switch_val>("-X"))) {
      opts_cmdline->erase(ep);
      forward_x11 = true;
   }

   /* parse -suspend_remote <yes|no>, a job attribute since CS-2194 so that a JSV can see and change it */
   if (opt_list_has_X(*opts_cmdline, "-suspend_remote")) {
      suspend_remote_option = static_cast<ocs::Ternary>(opt_list_is_X_true(*opts_cmdline, "-suspend_remote"));
   }
   ocs_job_set_suspend_remote(*job, suspend_remote_option);
   /* remove the suspend_remote option from commandline before proceeding */
   while ((ep = opts_cmdline->find_first<SPA_switch_val>("-suspend_remote"))) {
      opts_cmdline->erase(ep);
   }

   /* parse -pty <yes|no> */
   if (opt_list_has_X(*opts_cmdline, "-pty")) {
      pty_option = static_cast<ocs::Ternary>(opt_list_is_X_true(*opts_cmdline, "-pty"));
   }
   job->set<JB_pty>(static_cast<uint32_t>(pty_option));
   /* remove the pty option from commandline before proceeding */
   while ((ep = opts_cmdline->find_first<SPA_switch_val>("-pty"))) {
      opts_cmdline->erase(ep);
   }

   /*
   ** if qrsh, parse command to call
   */
   if (is_rsh) {
      while ((ep = opts_cmdline->find_first<SPA_switch_val>("-nostdin"))) {
         opts_cmdline->erase(ep);
         nostdin = 1;
      }

      while ((ep = opts_cmdline->find_first<SPA_switch_val>("-inherit"))) {
         opts_cmdline->erase(ep);
         inherit_job = 1;
      }

      if (inherit_job) {
         char *s_existing_job = getenv("JOB_ID");
         if (s_existing_job != nullptr) {
            // strict (CS-3423), as the JOB_ID of qrsh -inherit in sge_qexec.cc: "123x" is no job id
            if (!ocs::uti::parse_number(s_existing_job, existing_job)) {
               ERROR(MSG_QSH_INVALIDJOB_ID_SS, "JOB_ID", s_existing_job);
               sge_exit(1);
            }
         } else {
            ERROR(MSG_QSH_INHERITBUTJOB_IDNOTSET_SSS, "qrsh", "-inherit","JOB_ID");
            sge_exit(1);
         }
      }

      strcpy(name, "QRSH");
      host = nullptr;

      /* the command line options are full SPA elements, as sge_add_arg() creates them; the list is created
       * even without a command line, where lCreateList() with the missing descriptor had left it nullptr, which
       * reads as the empty list everywhere below */
      opts_qrsh = ocs::tom::ListPtr<ocs::tom::SPA>::create("opts_qrsh");

      if ((ep = opts_cmdline->find_first<SPA_switch_val>("script"))) {
         if (existing_job) {
            inherit_host = ep.get<SPA_argval_lStringT>();
            host = inherit_host.c_str();
            opts_cmdline->erase(ep);
            ep = opts_cmdline->find_first<SPA_switch_val>("jobarg");
         }

         if (ep) {
            job->set<JB_script_file>(ep.get<SPA_argval_lStringT>());
            const auto moved = opts_qrsh->push_back(opts_cmdline->extract(ep));

            if (const auto new_name = ocs_jobname(moved.get<SPA_argval_lStringT>())) {
               sge_strlcpy(name, new_name->c_str(), MAX_JOB_NAME);
            }

            while ((ep = opts_cmdline->find_first<SPA_switch_val>("jobarg"))) {
               opts_qrsh->push_back(opts_cmdline->extract(ep));
            }
         }
      }

      if (opts_qrsh->size() == 0) {
         if (inherit_job) {
            ERROR(MSG_QSH_INHERITUSAGE_SS, "-inherit", "qrsh -inherit ... <host> <command> [args]");
            sge_exit(1);
         } else {
            is_rsh = 0;
            is_rlogin = 1;
         }
      }
   }

   /* handle binary vs. script submission */
   if (is_rsh && !inherit_job) {
      bool binary = true;

      /* do we have -b in commandline? */
      if (opt_list_has_X(*opts_cmdline, "-b")) {
         /* then commandline will determine over binary vs. script submiss. */
         binary = opt_list_is_X_true(*opts_cmdline, "-b");
      } else if (opt_list_has_X(*opts_defaults, "-b")) {
         /* we have -b in defaults files, this one will decide */
         binary = opt_list_is_X_true(*opts_defaults, "-b");
      }

      /* remove the binary option from commandline before proceeding */
      while ((ep = opts_defaults->find_first<SPA_switch_val>("-b"))) {
         opts_defaults->erase(ep);
      }
      while ((ep = opts_cmdline->find_first<SPA_switch_val>("-b"))) {
         opts_cmdline->erase(ep);
      }

      /* set binary bit or handle script submission */
      if (binary) {
         uint32_t jb_type = job->get<JB_type>();

         JOB_TYPE_SET_BINARY(jb_type);
         job->set<JB_type>(jb_type);

         /* CS-2153 / Bug 1255: qrsh_starter's join_command() decides quoting
          * heuristically — single-arg invocations (`qrsh 'echo $VAR'`) are
          * plain-joined so $VAR expands; multi-arg invocations
          * (`qrsh -b y /bin/sh -c "echo a; echo b"`) are shell-quoted so the
          * argv boundaries survive bash's re-tokenisation.  No client-side
          * signal needed.
          */
      } else {
         DPRINTF("handling script submission\n");

         /* move -C directives into opts_qrsh - we need them for parsing
          * the script
          */
         while ((ep = opts_defaults->find_first<SPA_switch_val>("-C"))) {
            opts_qrsh->push_back(opts_defaults->extract(ep));
         }
         while ((ep = opts_cmdline->find_first<SPA_switch_val>("-C"))) {
            opts_qrsh->push_back(opts_cmdline->extract(ep));
         }

         /* read scriptfile and parse script options */
         opt_list_append_opts_from_script(my_who, opts_scriptfile, &alp, *opts_qrsh, environ);
         do_exit = parse_result_list(alp, &alp_error);
         alp.reset();

         if (alp_error) {
            sge_exit(1);
         }

         /* set length and script contents in job */
         if ((ep = opts_scriptfile->find_first<SPA_switch_val>(STR_PSEUDO_SCRIPTLEN))) {
            job->set<JB_script_size>(ep.get<SPA_argval_lUlongT>());
            opts_scriptfile->erase(ep);
         }
         if ((ep = opts_scriptfile->find_first<SPA_switch_val>(STR_PSEUDO_SCRIPTPTR))) {
            job->set<JB_script_ptr>(ep.get<SPA_argval_lStringT>());
            opts_scriptfile->erase(ep);
         }
      }
   }

   if (!existing_job) {
      set_job_info(*job, name, is_qlogin, is_rsh, is_rlogin);
   }

   if (is_qlogin) {
      /* get configuration from qmaster */
      client_name_owner = get_client_name(is_rsh, is_rlogin, inherit_job);
      if (!client_name_owner) {
         sge_exit(1);
      }
      client_name = client_name_owner->c_str();
   }

   // Validate -X after get_client_name() has resolved g_new_interactive_job_support.
   if (forward_x11 && !g_new_interactive_job_support) {
      ERROR(MSG_OPTION_ONLY_WITH_BUILTIN_IJS_S, "-X");
      sge_exit(EXIT_FAILURE);
   }

   remove_unknown_opts(*opts_cmdline, job->get<JB_type>(), existing_job, true, is_qlogin, is_rsh, is_qsh);
   remove_unknown_opts(*opts_defaults, job->get<JB_type>(), existing_job, false, is_qlogin, is_rsh, is_qsh);
   remove_unknown_opts(*opts_scriptfile, job->get<JB_type>(), existing_job, false, is_qlogin, is_rsh, is_qsh);

   opt_list_merge_command_lines(opts_all, std::move(opts_defaults), std::move(opts_scriptfile),
                                std::move(opts_cmdline));

   opt_list_verify_scope(*opts_all, &alp);
   do_exit = answer_list_print_err_warn(&alp, nullptr, nullptr, nullptr);
   if (do_exit > 0) {
      sge_exit(1);
   }

   alp = ocs_parse_qsh_parameter(my_who, myuid, username, cell_root, unqualified_hostname, qualified_hostname,
                                  *opts_all, *job);
   do_exit = parse_result_list(alp, &alp_error);
   alp.reset();
   opts_all.reset();
   if (alp_error) {
      sge_exit(1);
   }

   // For X11 forwarding: remove the statically-forwarded DISPLAY (added by ocs_parse_qsh_parameter
   // from the user's DISPLAY env var) and inject SGE_X11_FORWARD=1 instead. The shepherd will
   // create a local proxy display and inject the real DISPLAY into the job's environment.
   if (forward_x11) {
      job->erase_in<JB_env_list, VA_variable>("DISPLAY");
      // taken out for var_list_set_string() and put back; a list created here now reaches the job
      auto envlp = job->exchange<JB_env_list>(nullptr);
      var_list_set_string(envlp, "SGE_X11_FORWARD", "1");
      static_cast<void>(job->exchange<JB_env_list>(std::move(envlp)));
   }

   job_set_command_line(*job, argc, argv);

   // print() throws on an empty handle where lWriteElemTo() printed nothing
   if (sge_getenv("SGE_DEBUG_DUMP_JOB") != nullptr && job) {
      job->print(stdout);
   }

   if (!existing_job) {
      DPRINTF("Everything ok\n");

      if (job->get<JB_verify>()) {
         ocs::OutputBuffer details;
         ocs::QStatJobViewPlain::show_job_details(details, ocs::tom::ConstList<ocs::tom::SME>(), *job, 0);
         const std::string_view text = details.view();
         if (!text.empty()) {
            fwrite(text.data(), 1, text.size(), stdout);
         }
         sge_exit(0);
      }

      just_verify = (job->get<JB_verify_suitable_queues>() == JUST_VERIFY ||
                     job->get<JB_verify_suitable_queues>() == POKE_VERIFY);
   }

   /*
   ** start a network server where the telnetd/rlogind or the shepherd (for
   ** builtin ijs) can connect to and set it's hostname and port
   ** in the job environment variable QRSH_PORT, so the qrsh_starter or the
   ** shepherd can parse it and establish a connection.
   */

   // fetch optional port_range; nullptr/NONE_STR means OS-assigned port in both modes
   std::optional<std::string> port_range_str = mconf_get_port_range();
   // fetch IJS escape character (default '~', '\0' = disabled via ijs_escape_char=none)
   char ijs_escape_char = mconf_get_ijs_escape_char();
   ocs::tom::ListPtr<ocs::tom::AN> alp_pr;
   ocs::tom::ListPtr<ocs::tom::RN> port_range_list;
   if (port_range_str && strcmp(port_range_str->c_str(), NONE_STR) != 0) {
      range_list_parse_from_string(port_range_list, &alp_pr, port_range_str->c_str(), false, true, INF_NOT_ALLOWED);
      alp_pr.reset();
   }
   port_range_str.reset();

   if (!g_new_interactive_job_support) {
      /*
      ** open socket for qlogin communication and set host and port
      ** in environment QRSH_PORT
      */
      char buffer[1024];
      int my_port = 0;
      sock = open_qrsh_socket(&my_port, *port_range_list);
      snprintf(buffer, sizeof(buffer), "%s:%d", qualified_hostname, my_port);

      // taken out for var_list_set_string() and put back
      auto envlp = job->exchange<JB_env_list>(nullptr);
      if (!envlp) {
         envlp = ocs::tom::ListPtr<ocs::tom::VA>::create("environment list");
      }

      var_list_set_string(envlp, "QRSH_PORT", buffer);
      set_command_to_env(envlp, *opts_qrsh);
      static_cast<void>(job->exchange<JB_env_list>(std::move(envlp)));
   } else {
      int     ret = 0;
      dstring err_msg = DSTRING_INIT;

      /* before starting a commlib server, we must set signal masks and handlers */
      set_builtin_ijs_signals_and_handlers();

      /* then start the commlib server */
      ret = start_ijs_server(communication_framework, qualified_hostname, username, *port_range_list,
                             &comm_handle, &err_msg);
      if (ret != 0) {
         if (ret == 1) {
            ERROR(MSG_QSH_CREATINGCOMMLIBSERVER_S, sge_dstring_get_string(&err_msg));
         } else if (ret == 2) {
            ERROR(MSG_QSH_SETTINGCONNECTIONPARAMS_S, sge_dstring_get_string(&err_msg));
         }
         sge_exit(1);
      }

      /* if it started successfully, write the connection data to the job object,
       * so it can be sent over the QMaster to the execution host.
       */
      // Also for qrsh -inherit we set variables in the environment and in the job object.
      // They will be used in sge_qexecve().
      write_builtin_ijs_connection_data_to_job_object(qualified_hostname, comm_handle, *job, *opts_qrsh);
   }
   port_range_list.reset();

   /*
   ** if environment QRSH_WRAPPER is set, pass it through environment
   */
   {
      char  *wrapper = getenv("QRSH_WRAPPER");

      if (wrapper != nullptr) {
         // taken out for var_list_set_string() and put back; a list created here now reaches the job
         auto envlp = job->exchange<JB_env_list>(nullptr);
         var_list_set_string(envlp, "QRSH_WRAPPER", wrapper);
         static_cast<void>(job->exchange<JB_env_list>(std::move(envlp)));
      }
   }

   /*
   ** add the job
   */
   if (existing_job) {
#if 0
      int execd_status = -1;
#endif
      int msgsock   = -1;
      sge_tid_t tid;

      VERBOSE_LOG((stderr, MSG_QSH_SENDINGTASKTO_S, host));
      VERBOSE_LOG((stderr, "\n"));

      /* block certain signals to allow qrsh -inherit for jobs which
       * have been started with the -notify switch
       */
      block_notification_signals();

      /* connection to qmaster is not needed any longer */
      cl_commlib_shutdown_handle(cl_com_get_handle(progname, 0), false);

      /* start task in tightly integrated job */
      /* directly connect to commlib of exec daemon and submit task */
      // sge_qexecve() has no typed form yet
      tid = sge_qexecve(host, nullptr,
                        job->get<JB_cwd>(),
                        job->get<JB_env_list>(),
                        job->get<JB_path_aliases>(), job->get<JB_cred>());
      if (tid == nullptr) {
         const char *qexec_lasterror = qexec_last_err();

         ERROR(MSG_QSH_EXECUTINGTASKOFJOBFAILED_IS, existing_job,
               qexec_lasterror != nullptr ? qexec_lasterror : "unknown");
         sge_exit(EXIT_FAILURE);
      }

      VERBOSE_LOG((stderr, MSG_QSH_SERVERDAEMONSUCCESSFULLYSTARTEDWITHTASKID_S, tid));
      VERBOSE_LOG((stderr, "\n"));

      if (!g_new_interactive_job_support) {
         /* wait for a client to connect */
         if ((msgsock = wait_for_qrsh_socket(sock, QSH_SOCKET_FINAL_TIMEOUT)) == -1) {
            ERROR(MSG_QSH_CANNOTGETCONNECTIONTOQLOGIN_STARTER_SS,"shepherd", host);
            sge_exit(EXIT_FAILURE);
         }

         host = nullptr;
         inherit_host.clear();
         /* get host and port of rshd, job_dir and utilbin_dir over connection */
         if (!get_client_server_context(msgsock, qlogin_context)) {
            sge_exit(EXIT_FAILURE);
         }
         host = qlogin_context.host.c_str();

         VERBOSE_LOG((stderr, MSG_QSH_ESTABLISHINGREMOTESESSIONTO_SS,
            client_name, host));
         VERBOSE_LOG((stderr, "\n"));

         /* start task via rsh on rshd */
         exit_status = start_client_program(client_name, *opts_qrsh, host, qlogin_context.port.c_str(),
            qlogin_context.job_dir.c_str(), qlogin_context.utilbin_dir.c_str(), is_rsh, is_rlogin, nostdin, noshell,
            sock);
      } else { /* g_new_interactive_job_support is true */
         int     ret;
         dstring err_msg = DSTRING_INIT;

         /*
          * Wait for the client (=shepherd) to connect to us
          */
         DPRINTF("waiting for connection\n");
         ret = comm_wait_for_connection(comm_handle, COMM_CLIENT,
                                        QSH_SOCKET_FINAL_TIMEOUT, ijs_host, &err_msg);
         if (ijs_host) {
            host = ijs_host->c_str();
         }
         if (ret != COMM_RETVAL_OK) {
            ERROR(MSG_QSH_GOTNOCONNECTIONWITHINSECONDS_IS, QSH_SOCKET_FINAL_TIMEOUT, sge_dstring_get_string(&err_msg));
            sge_dstring_free(&err_msg);
            return 1;
         }

         if (nostdin == 1) {
            close(STDIN_FILENO);
         }

         DPRINTF("starting IJS server\n");
         sge_dstring_sprintf(&err_msg, "<null>");
         ret = run_ijs_server(comm_handle, host, nostdin, noshell, is_rsh, is_qlogin,
                              pty_option, suspend_remote_option, &exit_status, &err_msg, forward_x11, ijs_escape_char);
         if (ret != 0) {
            ERROR(MSG_QSH_ERRORRUNNINGIJSSERVER_S, sge_dstring_get_string(&err_msg));
         }
         stop_ijs_server(&comm_handle, &err_msg);
         DPRINTF("stop_ijs_server returned error: %s\n", sge_dstring_get_string(&err_msg));
         sge_dstring_free(&err_msg);
         if (ret != 0) {
            return 1;
         }
      }

      /* CR: TODO: This code is not active because there is no need to wait for an
       *           task exit message. The exit_status is already reported by
       *           start_client_program().
       *
       *           The code which sends the task exit message is located in the
       *           execd code in file reaper_execd.c, function clean_up_job().
       *           Activate this code to enable task exit messages again and
       *           use sge_qwaittid() to wait for task exit messages.
       */
#if 0
      sge_qwaittid(tid,&execd_status,1);
#endif
   } else {
      int polling_interval;
      dstring id_dstring = DSTRING_INIT;

      srand(getpid());

      /* initialize first polling interval, batch jobs have longer polling interval */
      if (JOB_TYPE_IS_IMMEDIATE(job->get<JB_type>())) {
         polling_interval = QSH_INTERACTIVE_POLLING_MIN;
      } else {
         polling_interval = QSH_BATCH_POLLING_MIN;
      }

      job_add_parent_id_to_context(*job);

      /*
       * fill in user and group
       *
       * following is not used for security. qmaster can not rely
       * on that information. but it is still necessary to set the
       * attributes in the job so that the information is available
       * in the JSV client context
       */
      int amount;
      ocs_grp_elem_t *grp_array;
      component_get_supplementray_groups(&amount, &grp_array);
      job_set_owner_and_group(*job, component_get_uid(), component_get_gid(),
                              component_get_username(), component_get_groupname(),
                              amount, grp_array);

      lp_jobs = ocs::tom::ListPtr<ocs::tom::JB>::create("submitted jobs");
      lp_jobs->push_back(std::move(job));

      DPRINTF("B E F O R E     S E N D I N G! ! ! ! ! ! ! ! ! ! ! ! ! !\n");
      DPRINTF("=====================================================\n");

      /* submit the job to the QMaster; the request list is replaced by the response, a JB list */
      alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::JB_LIST, ocs::gdi::Command::ADD,
                                      ocs::gdi::SubCommand::RETURN_NEW_VERSION, lp_jobs);

      /* the new version of the job from qmaster */
      if (const auto new_job = lp_jobs->front()) {
        job_id = new_job.get<JB_job_number>();
        // a server JSV may have changed -suspend_remote, the job's value decides (CS-2194)
        suspend_remote_option = ocs_job_get_suspend_remote(new_job);
      } else {
        job_id = 0;
      }
      DPRINTF("job id is: %ld\n", job_id);

      status = 0;

      for (const auto aep : *alp) {
         quality = aep.get<AN_quality>();
         if (quality == ANSWER_QUALITY_ERROR) {
            fprintf(stderr, "%s\n", aep.get<AN_text>());
            do_exit = 1;
            if (aep.get<AN_status>()==STATUS_NOTOK_DOAGAIN) {
               status = STATUS_NOTOK_DOAGAIN;
            } else {
               /* set return value to error when doing verification */
               status = 1;
            }
         } else if (quality == ANSWER_QUALITY_WARNING) {
            fprintf(stderr, "%s\n", aep.get<AN_text>());
         } else {
            if (log_state_get_log_verbose() || just_verify) {
               fprintf(stdout, "%s\n", aep.get<AN_text>());
            }
         }
      }

      alp.reset();

      if (just_verify)
         do_exit = 1;

      if (do_exit) {
         lp_jobs.reset();
         if (status == STATUS_NOTOK_DOAGAIN || just_verify) {
            sge_exit(status);
         } else {
            sge_exit(1);
         }
      }

      VERBOSE_LOG((stderr, SFNMAX, MSG_QSH_WAITINGFORINTERACTIVEJOBTOBESCHEDULED));

      DPRINTF("R E A D I N G    J O B ! ! ! ! ! ! ! ! ! ! !\n");
      DPRINTF("============================================\n");

      while (!do_exit) {
         uint32_t job_status;
         int do_shut = 0;
         bool b_already_logged_job_was_scheduled = false;
         int msgsock = -1;
         int random_poll = polling_interval + (rand() % polling_interval);

         DPRINTF("random polling set to %d\n", random_poll);

         // close connection to sge_qmaster
         // re-read the sge_qmaster host name, as it might have changed due to migration (see CS-1540)
         mastername = gdi_data_get_master_host();
         cl_commlib_close_connection(cl_com_get_handle(progname,0),
                                     (char*)mastername,
                                     to_cstr(QMASTER),
                                     1, false);
         DPRINTF("closed commlib connection to sge_qmaster on host %s\n", mastername);

         if (is_qlogin) {
            if (!g_new_interactive_job_support) {
               /* if qlogin_starter is used (qlogin, rsh, rlogin): wait for context */
               msgsock = wait_for_qrsh_socket(sock, random_poll);

               /* qlogin_starter reports "ready to start" */
               if (msgsock >= 0) {
                  if (!get_client_server_context(msgsock, qlogin_context)) {
                     cl_com_ignore_timeouts(false);
                     // re-read the act_qmaster file
                     // it would be enough to do this if cl_commlib_open_connection fails, but even after a
                     // sge_qmaster migration, the first call to cl_commlib_open_connection seems to return OK
                     mastername = ocs::gdi::ClientBase::gdi_get_act_master_host(true);
                     int cl_ret = cl_commlib_open_connection(cl_com_get_handle(progname,0),
                                        (char*)mastername,
                                        to_cstr(QMASTER),
                                        1);
                     DPRINTF("cl_commlib_open_connection (%s) returned %d\n", mastername, cl_ret);
                     delete_job(job_id, *lp_jobs);
                     do_exit = 1;
                     exit_status = 1;
                     break;
                  }
                  host = qlogin_context.host.c_str();
                  VERBOSE_LOG((stderr, "\n"));
                  VERBOSE_LOG((stderr, MSG_QSH_INTERACTIVEJOBHASBEENSCHEDULED_S,
                               job_get_id_string(job_id, 0, nullptr, &id_dstring)));
                  VERBOSE_LOG((stderr, "\n"));
                  VERBOSE_LOG((stderr, MSG_QSH_ESTABLISHINGREMOTESESSIONTO_SS,
                     client_name, host));
                  VERBOSE_LOG((stderr, "\n"));
                  b_already_logged_job_was_scheduled = true;

                  /*
                   * start client program (e.g. rsh) and wait blocking until
                   * it quits.
                   */
                  exit_status = start_client_program(client_name, *opts_qrsh,
                     host, qlogin_context.port.c_str(), qlogin_context.job_dir.c_str(),
                     qlogin_context.utilbin_dir.c_str(), is_rsh, is_rlogin,
                     nostdin, noshell, sock);

                  DPRINTF("exit_status = %d\n", exit_status);

                  if (exit_status < 0) {
                     WARNING(MSG_QSH_CLEANINGUPAFTERABNORMALEXITOF_S, client_name);
                     cl_com_ignore_timeouts(false);
                     // re-read the act_qmaster file
                     // it would be enough to do this if cl_commlib_open_connection fails, but even after a
                     // sge_qmaster migration, the first call to cl_commlib_open_connection seems to return OK
                     mastername = ocs::gdi::ClientBase::gdi_get_act_master_host(true);
                     int cl_ret = cl_commlib_open_connection(cl_com_get_handle(progname,0),
                        (char*)mastername, to_cstr(QMASTER), 1);
                     DPRINTF("cl_commlib_open_connection (%s) returned %d\n", mastername, cl_ret);
                     DPRINTF("deleting job\n");
                     delete_job(job_id, *lp_jobs);
                     exit_status = EXIT_FAILURE;
                  }

                  do_exit = 1;
                  continue;
               } else {
                  DPRINTF("---- got NO valid socket! ----\n");
               }
            } else { /* if (g_new_interactive_job_support is true) */
               int     ret;
               dstring err_msg = DSTRING_INIT;

               if (comm_handle == nullptr) {
                  /* If we get here we already had a connection that was closed
                   * and the loop was done again accidentally.
                   * However, we can just exit the loop here.
                   */
                  do_exit = 1;
                  continue;
               }

               /*
                * Wait for the client to connect to us
                */
               DPRINTF("waiting for connection\n");
               sge_dstring_sprintf(&err_msg, "<null>");
               ret = comm_wait_for_connection(comm_handle, COMM_CLIENT, random_poll, ijs_host, &err_msg);
               if (ijs_host) {
                  host = ijs_host->c_str();
               }

               if (ret != COMM_RETVAL_OK) {
                  if (ret == COMM_GOT_TIMEOUT) {
                     DPRINTF("got no connection within timeout of %d s\n", random_poll);
                     /* Loop again */
                  } else {
                     /* comm_wait_for_connection() returned an error */
                     ERROR(MSG_QSH_ERRORWHILEWAITINGFORBUILTINIJSCONNECTION_S, sge_dstring_get_string(&err_msg));

                     DPRINTF("got error while waiting for connection\n");
                     cl_com_ignore_timeouts(false);
                     /* Tell the master to delete the job */
                     // re-read the act_qmaster file
                     // it would be enough to do this if cl_commlib_open_connection fails, but even after a
                     // sge_qmaster migration, the first call to cl_commlib_open_connection seems to return OK
                     mastername = ocs::gdi::ClientBase::gdi_get_act_master_host(true);
                     int cl_ret = cl_commlib_open_connection(cl_com_get_handle(progname,0),
                                        (char*)mastername,
                                        to_cstr(QMASTER),
                                        1);
                     DPRINTF("cl_commlib_open_connection (%s) returned %d\n", mastername, cl_ret);
                     delete_job(job_id, *lp_jobs);

                     do_exit = 1;
                     exit_status = 1;
                     sge_dstring_free(&err_msg);
                     break;
                  }
               } else { /* if (ret == COMM_RETVAL_OK) */
                  VERBOSE_LOG((stderr, "\n"));
                  VERBOSE_LOG((stderr, MSG_QSH_INTERACTIVEJOBHASBEENSCHEDULED_S,
                               job_get_id_string(job_id, 0, nullptr, &id_dstring)));
                  VERBOSE_LOG((stderr, "\n"));
                  VERBOSE_LOG((stderr, MSG_QSH_ESTABLISHINGREMOTESESSIONTO_SS,
                     client_name, host));
                  VERBOSE_LOG((stderr, "\n"));
                  b_already_logged_job_was_scheduled = true;

                  if (nostdin == 1) {
                     DPRINTF("closing STDIN\n");
                     close(STDIN_FILENO);
                  }

                  /* run_ijs_server() loops until the client has disconnected */
                  sge_dstring_sprintf(&err_msg, "<null>");
                  ret = run_ijs_server(comm_handle, host, nostdin, noshell, is_rsh, is_qlogin,
                                       pty_option, suspend_remote_option, &exit_status, &err_msg, forward_x11,
                                       ijs_escape_char);
                  if (ret != 0) {
                     ERROR(MSG_QSH_ERRORRUNNINGIJSSERVER_S, sge_dstring_get_string(&err_msg));
                  }
                  stop_ijs_server(&comm_handle, &err_msg);
                  DPRINTF("stop_ijs_server returned: %s\n", sge_dstring_get_string(&err_msg));

                  if (ret == 0) {
                     // we are done
                     do_exit = 1;
                  } else {
                     /* run_ijs_server() didn't return 0, some unexpected error
                      * occurred -> do the while loop again. */
                  }
                  sge_dstring_free(&err_msg);
                  continue;
               }
               sge_dstring_free(&err_msg);
            }
         } else {
            /* wait for qsh job to be scheduled */
            sleep(random_poll);
         }

         // re-read the act_qmaster file
         // it would be enough to do this if cl_commlib_open_connection fails, but even after a
         // sge_qmaster migration, the first call to cl_commlib_open_connection seems to return OK
         mastername = ocs::gdi::ClientBase::gdi_get_act_master_host(true);
         cl_com_ignore_timeouts(false);
         int cl_ret = cl_commlib_open_connection(cl_com_get_handle(progname,0),
                                    (char*)mastername,
                                    to_cstr(QMASTER),
                                    1);

         DPRINTF("cl_commlib_open_connection (%s) returned %d\n", mastername, cl_ret);

         /* get job from qmaster: to handle qsh and to detect deleted qrsh job */
         const auto what = ocs::tom::what<JB_ja_tasks>();
         const auto where = ocs::tom::field<JB_job_number>() == job_id;
         /* the GDI GET answers with a job list (JB, reduced to JB_ja_tasks) */
         ocs::tom::ListPtr<ocs::tom::JB> lp_poll;
         alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::JB_LIST, ocs::gdi::Command::GET,
                                         ocs::gdi::SubCommand::NONE, lp_poll, where, what);

         do_exit = parse_result_list(alp, &alp_error);

         alp.reset();

         do_shut = shut_me_down;
         if (do_shut || do_exit) {
            WARNING(SFNMAX, MSG_QSH_REQUESTFORINTERACTIVEJOBHASBEENCANCELED);
            delete_job(job_id, *lp_jobs);
            do_exit = 1;
            exit_status = 1;
            continue;
         }

         if (alp_error) {
            continue;
         }

         const auto jep = lp_poll->front();
         if (!jep) {
            WARNING("\n");
            log_state_set_log_verbose(1);
            WARNING(MSG_QSH_REQUESTCANTBESCHEDULEDTRYLATER_S, progname);
            do_exit = 1;
            exit_status = 1;
            continue;
         }

         const auto ja_task = jep.get<JB_ja_tasks>().front();
         if (ja_task) {
            job_status = ja_task.get<JAT_status>();
            DPRINTF("Job Status is: %lx\n", job_status);
         } else {
            job_status = JIDLE;
            DPRINTF("Job Status is: %lx (unenrolled)\n", job_status);
         }

         switch(job_status) {
            /* qsh or future -wait case */
            case JIDLE:
               VERBOSE_LOG((stderr, "."));
               break;

            case JRUNNING:
            case JTRANSFERING:
               /* log this only once */
               if (!b_already_logged_job_was_scheduled) {
                  VERBOSE_LOG((stderr, "\n"));
                  VERBOSE_LOG((stderr, MSG_QSH_INTERACTIVEJOBHASBEENSCHEDULED_S,
                               job_get_id_string(job_id, 0, nullptr, &id_dstring)));
                  VERBOSE_LOG((stderr, "\n"));
                  b_already_logged_job_was_scheduled = true;
               }

               /* qrsh/qlogin: the job runs, but its shepherd has not connected yet - it
                * may still run a prolog, or the execution host is busy. With the new IJS
                * we only get here before the connection, run_ijs_server() ends the loop.
                * Keep waiting for the connection (CS-3034).
                */
               if (is_qlogin) {
                  continue;
               }
               /* qsh: xterm has been started -> exit */
               do_exit = 1;
               continue; /* continue loop immediately, don't break out of switch first */

            case JFINISHED:
               /* This was (or might have been) true for the old IJS
                * - in the new IJS, a finished job is really finished,
                * so exit qrsh/qlogin with real exit_status.
                */
               if (!g_new_interactive_job_support) {
                  WARNING(SFNMAX, MSG_QSH_CANTSTARTINTERACTIVEJOB);
                  do_exit = 1;
                  exit_status = 1;
               } else {
                  do_exit = 1;
               }
               continue; /* continue loop immediatley, don't break out of switch first */

            default:
               ERROR(MSG_QSH_UNKNOWNJOBSTATUS_X, job_status);
               do_exit = 1;
               exit_status = 1;
               break;
         }

         if (!do_exit && polling_interval < QSH_POLLING_MAX) {
            polling_interval *= 2;
            DPRINTF("polling_interval set to %d\n", polling_interval);
         }
      } /* end of while (1) polling */
      if (g_new_interactive_job_support && comm_handle != nullptr) {
         dstring err_msg = DSTRING_INIT;

         if (force_ijs_server_shutdown(&comm_handle, COMM_CLIENT, &err_msg) != 0) {
            ERROR("%s", sge_dstring_get_string(&err_msg));
         }
         sge_dstring_free(&err_msg);
      }

      lp_jobs.reset();
      sge_dstring_free(&id_dstring);
   }

   client_name = nullptr;
   client_name_owner.reset();
   sge_exit(exit_status);
   DRETURN(exit_status);
}

/**
 * @brief Delete the submitted interactive job in qmaster
 *
 * No error handling, the job is deleted if it can be.
 *
 * @param job_id the id of the job
 * @param jlp the submitted jobs (`JB`); nothing is done when it is empty
 */
static void delete_job(const uint32_t job_id, const ocs::tom::ConstList<ocs::tom::JB> jlp) {
   DENTER(TOP_LAYER);
   char job_str[128];

   if (!jlp.front()) {
      DRETURN_VOID;
   }

   snprintf(job_str, sizeof(job_str), sge_u32, job_id);
   auto idlp = ocs::tom::ListPtr<ocs::tom::ID>::create("job id list");
   idlp->emplace_back<ID_str>(job_str);

   // the request list is replaced by the response, if any, freed with the handle
   auto alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::JB_LIST, ocs::gdi::Command::DEL,
                                        ocs::gdi::SubCommand::NONE, idlp);

   /* no error handling here, we try to delete the job if we can */
   idlp.reset();
   alp.reset();
   DRETURN_VOID;
}

/**
 * @brief Remove the options an interactive job does not know, or reject them
 *
 * @param lp the options (`SPA`); an empty handle has nothing to remove
 * @param jb_now the job type of the interactive job
 * @param tightly_integrated true for `qrsh -inherit`, which only allows a few options
 * @param error true to reject an unknown option and exit, false to remove it
 * @param is_qlogin are we treating a qlogin call
 * @param is_rsh are we treating a qrsh call
 * @param is_qsh are we treating a qsh call
 */
static void remove_unknown_opts(const ocs::tom::List<ocs::tom::SPA> lp, const uint32_t jb_now,
                                const int tightly_integrated, const bool error, [[maybe_unused]] const int is_qlogin,
                                const int is_rsh, [[maybe_unused]] const int is_qsh) {
   DENTER(TOP_LAYER);

   ocs::tom::Element<ocs::tom::SPA> ep;

   /* no options given - nothing to remove */
   if (!lp) {
      DRETURN_VOID;
   }

   /* loop over all options and remove the ones that are not allowed */
   auto next = lp.front();
   while ((ep = next)) {
      const char *cp;

      next = ep.next();
      cp = ep.get<SPA_switch_val>();

      if (cp != nullptr) {
         /* these are the options allowed for all flavors of interactive jobs
          * all other will be deleted
          */

         /* -hold_jid and -h are only allowed in qrsh mode */
         if (!is_rsh && (!strcmp(cp, "-hold_jid") || !strcmp(cp, "-hold_jid_ad")
             || !strcmp(cp, "-h"))){
            if (error) {
               ERROR(MSG_ANSWER_UNKNOWNOPTIONX_S, cp);
               sge_exit(EXIT_FAILURE);
            } else {
               lp.erase(ep);
               continue;
            }
         }

         if (strcmp(cp, "jobarg") && strcmp(cp, "script") && strcmp(cp, "-ar") &&
            strcmp(cp, "-bamount") && strcmp(cp, "-bstrategy") && strcmp(cp, "-binstance") &&
            strcmp(cp, "-bfilter") && strcmp(cp, "-bstart") && strcmp(cp, "-bstop") && strcmp(cp, "-bsort") &&
            strcmp(cp, "-btype") && strcmp(cp, "-bunit") &&
            strcmp(cp, "-A") && strcmp(cp, "-cell") && strcmp(cp, "-clear") &&
            strcmp(cp, "-cwd") && strcmp(cp, "-dept") && strcmp(cp, "-hard") && strcmp(cp, "-help") &&
            strcmp(cp, "-hold_jid") && strcmp(cp, "-hold_jid_ad") && strcmp(cp, "-h") &&
            strcmp(cp, "-l") && strcmp(cp, "-m") && strcmp(cp, "-masterq") &&
            strcmp(cp, "-N") && strcmp(cp, "-noshell") && strcmp(cp, "-now") &&
            strcmp(cp, "-notify") && strcmp(cp, "-P") && strcmp(cp, "-p") && strcmp(cp, "-par") &&
            strcmp(cp, "-pe") && strcmp(cp, "-q") && strcmp(cp, "-v") &&
            strcmp(cp, "-V") && strcmp(cp, "-display") && strcmp(cp, "-verify") &&
            strcmp(cp, "-soft") && strcmp(cp, "-M") && strcmp(cp, "-verbose") &&
            strcmp(cp, "-ac") && strcmp(cp, "-dc") && strcmp(cp, "-sc") && strcmp(cp, "-scope") &&
            strcmp(cp, "-S") && strcmp(cp, "-w") && strcmp(cp, "-js") && strcmp(cp, "-R") &&
            strcmp(cp, "-o") && strcmp(cp, "-e") && strcmp(cp, "-j") && strcmp(cp, "-wd") &&
            strcmp(cp, "-jsv") && strcmp(cp, "-X")
           ) {
            if (error) {
               ERROR(MSG_ANSWER_UNKNOWNOPTIONX_S, cp);
               sge_exit(EXIT_FAILURE);
            } else {
               DPRINTF("removing option %s\n", cp);
               lp.erase(ep);
               continue;
            }
         }

         // the login type interactive jobs do not allow some options - delete these
         if (JOB_TYPE_IS_QLOGIN(jb_now) || JOB_TYPE_IS_QRLOGIN(jb_now)) {
            if (strcmp(cp, "-display") == 0 ||
                strcmp(cp, "-cwd") == 0 ||
                strcmp(cp, "-wd") == 0
              ) {
               if (error) {
                  ERROR(MSG_ANSWER_UNKNOWNOPTIONX_S, cp);
                  sge_exit(EXIT_FAILURE);
               } else {
                  lp.erase(ep);
                  continue;
               }
            }
            // some options are only available when the transport method is "builtin" (new interactive job support)
            if (g_new_interactive_job_support == false) {
               if (strcmp(cp, "-v") == 0 ||
                   strcmp(cp, "-V") == 0
                 ) {
                  if (error) {
                     ERROR(MSG_OPTION_ONLY_WITH_BUILTIN_IJS_S, cp);
                     sge_exit(EXIT_FAILURE);
                  } else {
                     lp.erase(ep);
                     continue;
                  }
               }
            }
         }

         /* the -S switch is only allowed for qsh */
         if (!JOB_TYPE_IS_QSH(jb_now)) {
            if (strcmp(cp, "-S") == 0) {
               if (error) {
                  ERROR(MSG_ANSWER_UNKNOWNOPTIONX_S, cp);
                  sge_exit(EXIT_FAILURE);
               } else {
                  lp.erase(ep);
                  continue;
               }
            }
         }

         /* qrsh -inherit only allows -cwd and setting of environment */
         if (tightly_integrated) {
            if (strcmp(cp, "-cwd") &&
               strcmp(cp, "-wd") &&
               strcmp(cp, "-display") &&
               strcmp(cp, "-v") &&
               strcmp(cp, "-V")
              ) {
               if (error) {
                  ERROR(MSG_ANSWER_UNKNOWNOPTIONX_S, cp);
                  sge_exit(EXIT_FAILURE);
               } else {
                  lp.erase(ep);
                  continue;
               }
            }
         }
      }
   }

   DRETURN_VOID;
}
