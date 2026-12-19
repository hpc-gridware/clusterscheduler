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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Starting the protocol daemon of an interactive job, and reporting back to qrsh
 */
#include <unistd.h>
#include <cstdio>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <cerrno>
#include <csignal>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <ctime>
#include <cstdlib>
#include <cstring>
#include <netdb.h>
#include <string>
#include <string_view>
#include <vector>

#include "uti/ocs_Tokenizer.h"
#include "uti/sge_os.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_io.h"
#include "uti/sge_stdio.h"
#include "uti/sge_uidgid.h"
#include "uti/config_file.h"
#include "uti/sge_arch.h"
#include "uti/ocs_strerror.h"
#include "uti/ocs_string_format.h"

#include "err_trace.h"
#include "qlogin_starter.h"
#include <cinttypes>
#include "msg_common.h"

/** @brief Delete the pid file qrsh_starter created in `$TMPDIR`
 *
 * @return 1 if the file could be deleted, 0 if an error occurred - either the
 *         environment variable `TMPDIR` cannot be read, or the file cannot be
 *         deleted
 */
int delete_qrsh_pid_file() {
   char *pid_file_name = nullptr;
   int ret = 1;

   if((pid_file_name = search_conf_val("qrsh_pid_file")) == nullptr) {
      shepherd_trace("cannot get variable %s", "qrsh_pid_file");
      return 0;
   }
   
   if (unlink(pid_file_name) != 0) {
      shepherd_trace("cannot delete qrsh pid file %s", pid_file_name);
      ret = 0;
   }   
   
   return ret;
}


/** @brief Send a string back to the waiting `qrsh` client
 *
 * The client's host and port come from the configuration entry
 * `qrsh_control_port`. A fresh connection is opened for each message and
 * closed again, so this is a one-shot channel rather than a session.
 *
 * @param data null terminated string with data to write
 * @return 0 if function finishes correctly, 1 if the config entry
 *         `qrsh_control_port` does not exist, 2 if it contains illegal data,
 *         3 if opening the socket failed, 4 if the hostname cannot be
 *         resolved or has no IPv4 address, 5 if connecting to the socket fails, 6 if writing the data
 *         fails
 */
int write_to_qrsh(const char *data) {
   char *address = nullptr;
   char *host;
   char *c;
   int   port    = 0;
   int   sock    = 0;
   int datalen   = 0;
   struct sockaddr_in server;
   struct hostent *hp;

   shepherd_trace("write_to_qrsh - data = %s", data);

   /* read destination host and port from config */
   address = get_conf_val("qrsh_control_port");

   if (address == nullptr) {
      shepherd_trace("config does not contain entry for qrsh_control_port");
      return 1;
   }

   shepherd_trace("write_to_qrsh - address = %s", address);

   c = strchr(address, ':');
   if (c == nullptr) {
      shepherd_trace("illegal value for qrsh_control_port: \"%s\". "
                     "Should be host:port", address);
      return 2;
   }
  
   // strict (CS-3438): atoi() made a broken port 0 and the connect failed later without saying why
   if (!ocs::uti::parse_number(c + 1, port) || port <= 0 || port > 65535) {
      shepherd_trace("illegal port in qrsh_control_port: \"%s\". Should be host:port", address);
      return 2;
   }

   *c = 0;
   host = address;
  
   shepherd_trace("write_to_qrsh - host = %s, port = %d", host, port);

   /* create socket. */
   sock = socket( AF_INET, SOCK_STREAM, 0);
   if (sock == -1) {
      shepherd_trace("error opening stream socket: %s", ocs_strerror(errno));
      return 3;
   }

   /* connect socket using name specified by command line. */
   server.sin_family = AF_INET;
   hp = gethostbyname(host);
  
   /*
   * gethostbyname returns a structure including the network address
   * of the specified host.
   */
   if (hp == (struct hostent *) 0) {
      shepherd_trace("%s: unknown host", host);
      close(sock);
      return 4;
   }
   // CS-3501: the address was copied with its own length into the 4-byte sin_addr, an IPv6 one overflowed it
   if (hp->h_addrtype != AF_INET || hp->h_length != static_cast<int>(sizeof(server.sin_addr)) ||
       hp->h_addr == nullptr) {
      shepherd_trace("%s: no IPv4 address", host);
      close(sock);
      return 4;
   }

   memcpy(&server.sin_addr, hp->h_addr, sizeof(server.sin_addr));
   server.sin_port = htons(port);
 
   if (connect(sock, (struct sockaddr *) &server, sizeof server) == -1) {
      shepherd_trace("error connecting stream socket: %s", ocs_strerror(errno));
      close(sock);
      return 5;
   }

   /* write data */
   datalen = strlen(data) + 1;
   if (write(sock, data, datalen) != datalen) {
     shepherd_trace("error writing data to qrsh_control_port");
     close(sock);
     return 6;
   }

   /* close connection */
   close(sock);
   return 0;
}

/** @brief Report a job's exit code back to the waiting `qrsh` client
 *
 * Only meaningful when the job uses the rsh mechanism, that is when the
 * configuration value `rsh_daemon` is set.
 *
 * A non-zero @p exit_code means the shepherd itself failed and is reported as
 * given; zero means the job ran, and the real status is read from
 * `$TMPDIR/qrsh_exit_code` instead.
 *
 * @param exit_code status of the calling process
 * @return nothing
 * @see write_to_qrsh()
 */
void write_exit_code_to_qrsh(int exit_code) {
   /* rshd exited with OK: try to get returncode from qrsh_starter file */
   shepherd_trace("write_exit_code_to_qrsh(%d)", exit_code);

   /* write exit code as string number to qrsh */
   std::string text;
   ocs::uti::append_number(text, exit_code);
   if (write_to_qrsh(text.c_str()) != 0) {
      shepherd_trace("writing exit code to qrsh failed");
   }
}

/** @brief Read the real exit code of a job started through `qrsh_starter`
 *
 * `rshd` reports its own status, not the job's, so the job's is left in a file
 * in the job's `TMPDIR` for this to pick up. The code is read with ocs_read_number() (CS-3409): text after
 * it on its line is an error now and leaves @p exit_code at 1.
 *
 * @param[out] exit_code receives the exit code of qrsh_starter
 * @return 0 on success, 1 if an error occurred while trying to get the exit code
 */
int get_exit_code_of_qrsh_starter(int *exit_code) {
   // the path of the exit code file; it was a buffer of 1024 bytes that cut a longer path silently
   std::string buffer;
   int ret = 1;

   *exit_code = 1;

   /* rshd exited with OK: try to get returncode from qrsh_starter file */

   /* we only have an error file in TMPDIR in case of rsh, 
    * otherwise pass exit_code */
   if (search_conf_val("rsh_daemon") != nullptr) {
      char *tmpdir;
      char *taskid;
      FILE *errorfile;

      tmpdir = search_conf_val("qrsh_tmpdir");
      taskid = search_conf_val("pe_task_id");
      shepherd_trace("get_exit_code_of_qrsh_starter - TMPDIR = %s, pe_task_id = %s",
                     tmpdir ? tmpdir : "0", taskid ? taskid : "0");
      if (tmpdir != nullptr) {
         if (taskid != nullptr) {
            ocs::uti::sprintf_assign(buffer, "%s/qrsh_exit_code.%s", tmpdir, taskid);
         } else {
            ocs::uti::sprintf_assign(buffer, "%s/qrsh_exit_code", tmpdir);
         }

         errorfile = fopen(buffer.c_str(), "r");
         if (errorfile != nullptr) {
            ret = 0;
            // strict since CS-3409: text after the exit code leaves *exit_code unchanged
            if (ocs_read_number(errorfile, *exit_code)) {
               shepherd_trace("error code from remote command is %d", *exit_code);
            }
            FCLOSE(errorfile);
            if (unlink(buffer.c_str()) != 0) {
               shepherd_trace("can't delete %s", buffer.c_str());
            }
         } else {
            shepherd_trace("can't open file %s: %s", buffer.c_str(), ocs_strerror(errno));
         }
      } else {
        shepherd_trace("unable to get qrsh_tmpdir");
      }
   }
   return ret;        
FCLOSE_ERROR:
   shepherd_trace(MSG_FILE_NOCLOSE_SS, buffer.c_str(), ocs_strerror(errno));
   return ret;
}

/** @brief Read anything `qrsh_starter` said before the job could start
 *
 * The startup phase of a qrsh job runs where nobody is listening, so a failure
 * there is written into the job's tmpdir and collected here. The error file is
 * deleted after it was read.
 *
 * The line is read with ocs_read_line() (CS-3409), so it can have any length; before, it was cut at
 * MAX_STRING_SIZE. Different from before, the line has no trailing newline, and empty lines and leading
 * whitespace in front of it are skipped: a file of only whitespace is no error any more.
 *
 * @return the first line of the error message from qrsh_starter, or std::nullopt if no error was
 *         generated - the job started up without problems
 */
std::optional<std::string> get_error_of_qrsh_starter() {
   // the path of the error file; it was a buffer of SGE_PATH_MAX bytes that cut a longer path silently
   std::string buffer;
   std::optional<std::string> ret;

   /* rshd exited with OK: try to get error messages from qrsh_starter file */
   shepherd_trace("get_error_of_qrsh_starter()"); 

   /* we only have an error file in TMPDIR in case of rsh */
   if (search_conf_val("rsh_daemon") != nullptr) {
      const char *tmpdir = search_conf_val("qrsh_tmpdir");
      const char *taskid = search_conf_val("qrsh_task_id");
      shepherd_trace("get_error_of_qrsh_starter - TMPDIR = %s, qrsh_task_id = %s", 
                     tmpdir ? tmpdir : "0", taskid ? taskid : "0");
      if (tmpdir != nullptr) {
         if (taskid != nullptr) {
            ocs::uti::sprintf_assign(buffer, "%s/qrsh_error.%s", tmpdir, taskid);
         } else {
            ocs::uti::sprintf_assign(buffer, "%s/qrsh_error", tmpdir);
         }

         FILE *errorfile = fopen(buffer.c_str(), "r");
         if (errorfile != nullptr) {
            // the line got its own name: it shadowed the file name, so the error string was unlinked
            if (std::string line; ocs_read_line(errorfile, line)) {
               shepherd_trace("error string from qrsh_starter is %s", line.c_str());
               ret = std::move(line);
            }
            FCLOSE(errorfile);
            if (unlink(buffer.c_str()) != 0) {
               shepherd_trace("can't delete %s", buffer.c_str());
            }
         }
      }
   }
   return ret;  
FCLOSE_ERROR:
   shepherd_trace(MSG_FILE_NOCLOSE_SS, buffer.c_str(), ocs_strerror(errno));
   return ret;
}

/** @brief Start a protocol daemon for an interactive job, the way `inetd` would
 *
 * Called from the shepherd to run `telnetd`, `rshd` or `rlogind`:
 *
 * 1. a server socket is created, the operating system assigning any free port
 * 2. qlogin_starter waits for someone to connect to it
 * 3. the socket is redirected onto stdin, stdout and stderr
 * 4. the daemon is exec'd
 *
 * Beyond what `inetd` does, the port and some further information are sent
 * back to the `qrsh` process that set all this in motion - which reached here
 * by way of qmaster, the scheduler, the execution daemon and the shepherd, and
 * has no other way of learning which port to connect to.
 *
 * @param cwd the current working directory (the active_jobs directory)
 * @param daemon name and path of the daemon to start
 * @param env the environment to pass on to qrsh
 * @return on success the function does not return, because it exec's. Otherwise
 *         4 if there is a problem with permissions, 5 if a socket cannot be
 *         allocated, 6 if a socket bind fails, 7 if the socket name (port)
 *         cannot be determined, 8 if the environment to be passed to qrsh
 *         cannot be read, 9 if sending information to qrsh fails, 10 if nobody
 *         connects to the socket within one minute, 11 if accepting a
 *         connecting client fails, 12 if the execution of the daemon fails
 */
int qlogin_starter(const char *cwd, char *daemon, char **env) {
   int ret;
   int port;
   int sockfd;
   int on = 1;
   int sso = 1;
   int newsfd;
   fd_set fds;
   struct sockaddr_in serv_addr;
   struct timeval timeout;
   char buffer[2048];
   const char *sge_root = nullptr;
   const char *arch = nullptr;
   
   socklen_t length;
   socklen_t len;

   len = sizeof(serv_addr);

   /* must be root because we must access /dev/something */
   if( setgid(SGE_SUPERUSER_GID) ||
       setuid(SGE_SUPERUSER_UID) ||
       setegid(SGE_SUPERUSER_GID) ||
       seteuid(SGE_SUPERUSER_UID)) {
      shepherd_trace("cannot change uid/gid\n");
      return 4;
   }
   shepherd_trace("uid = " uid_t_fmt ", euid = " uid_t_fmt ", gid = " gid_t_fmt ", egid = " gid_t_fmt,
                  getuid(), geteuid(), getgid(), getegid());
   
   /* socket stuff from here */
   sockfd = socket(AF_INET, SOCK_STREAM, 0);

   if (sockfd == -1) {
      shepherd_trace("cannot open socket.");
      return 5;
   }
   shepherd_trace("using sfd %d", sockfd);

   setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, (char *) &on, sizeof(on));
   
   /* bind an address to any socket */
   memset((char *) &serv_addr, 0, sizeof(serv_addr));
   serv_addr.sin_port = 0; 
   serv_addr.sin_family = AF_INET;
   serv_addr.sin_addr.s_addr = INADDR_ANY;
   ret = bind(sockfd, (struct sockaddr *) &serv_addr, sizeof(serv_addr)); 
   if (ret != 0) {
      shepherd_trace("cannot bind socket: %s", ocs_strerror(errno));
      shutdown(sockfd, 2);
      close(sockfd);
      return 6;
   }

   /* find out assigned port number and pass it to caller */
   length = sizeof(serv_addr);
   if (getsockname(sockfd,(struct sockaddr *) &serv_addr, &length) == -1) {
      shepherd_trace("getting socket name failed: %s", ocs_strerror(errno));
      shutdown(sockfd, 2);
      close(sockfd);
      return 7;
   }
   
   /* listen on socked - make connections be accepted */
   if (listen(sockfd, 1) != 0) {
      shepherd_trace("listen failed: %s", ocs_strerror(errno));
      shutdown(sockfd, 2);
      close(sockfd);
      return 8;
   }

   /* send necessary info to qrsh: port + utilbin directory + active job 
    * directory 
    */
   port = ntohs(serv_addr.sin_port);
   shepherd_trace("bound to port %d", port);
 
   sge_root = sge_get_root_dir(0, nullptr, 0, 1);
   arch = sge_get_arch();
   
   if (sge_root == nullptr || arch == nullptr) {
      shepherd_trace("reading environment SGE_ROOT and ARC failed");
      shutdown(sockfd, 2);
      close(sockfd);
      return 9;
   }
  
   // a fixed stack buffer: this runs in the shepherd's child, between fork() and the exec() of the daemon;
   // CS-3568: a message that does not fit is not sent, a cut one names a wrong directory or host
   const int msg_len = snprintf(buffer, sizeof(buffer), "0:%d:%s/utilbin/%s:%s:%s",
                                port, sge_root, arch, cwd, get_conf_val("host"));
   if (msg_len < 0 || static_cast<size_t>(msg_len) >= sizeof(buffer)) {
      shepherd_trace("the message to qrsh does not fit into %zu bytes", sizeof(buffer));
      shutdown(sockfd, 2);
      close(sockfd);
      return 9;
   }

   if (write_to_qrsh(buffer) != 0) {
      shepherd_trace("communication with qrsh failed");
      shutdown(sockfd, 2);
      close(sockfd);
      return 10;
   }
   
   /* wait for connection */
   shepherd_trace("waiting for connection.");
   /* use a reasonable timeout (60 seconds) to prevent hanging here forever */
   FD_ZERO(&fds);
   FD_SET(sockfd, &fds);
   timeout.tv_sec = 60;
   timeout.tv_usec = 0;
   if (select(sockfd+1, &fds, nullptr, nullptr, &timeout) < 1) {
      shepherd_trace("nobody connected to the socket");
      shutdown(sockfd, 2);
      close(sockfd);
      return 11;
   }

   /* accept connection */
   newsfd = accept(sockfd, (struct sockaddr *)(&serv_addr), &len);
   if (newsfd == -1) {
      shepherd_trace("error when accepting socket conection");
      shutdown(sockfd, 2);
      close(sockfd);
      return 12;
   }
   shepherd_trace("accepted connection on fd %d", newsfd);

   /* now we have a connection and do no longer need the "well known" port 
    * free this resource.
    */
   shutdown(sockfd, 2);
   close(sockfd);

   /* don't close on exec */
   fcntl( newsfd, F_SETFD, 0 );

   /* speed up ;-) */
   setsockopt(newsfd, IPPROTO_TCP, TCP_NODELAY, (const char *) &sso, sizeof(int));

   /* use this fd as stdin,out,err */
   dup2( newsfd, 0 );
   dup2( newsfd, 1 );
   dup2( newsfd, 2 );
   
   /* Close all the rest, the socket itself included - it lives on as stdin,
    * stdout and stderr.
    */
   int keep_open[3];
   keep_open[0] = 0;
   keep_open[1] = 1;
   keep_open[2] = 2;
   sge_close_all_fds(keep_open, 3);

   shepherd_trace("daemon to start: |%s|", daemon);

   /* split daemon commandline into single arguments */
   /* JG: TODO: might contain quoted arguments containing spaces 
    *           make function to split or use an already existing one
    */
   std::vector<std::string> words;
   for (const std::string_view word : ocs::uti::Tokens(daemon, " ")) {
      words.emplace_back(word);
   }
   std::vector<char *> args;
   for (std::string &word : words) {
      args.push_back(word.data());
   }
   args.push_back(nullptr);

   /* that it. */
   execve(args[0], args.data(), env);

   /* oh oh, exec failed */
   /* no way to tell anyone, becuase all FDs are closed */
   /* last chance -> tell parent process */
   shutdown(newsfd, 2);
   close(newsfd);
   return 13;
}
