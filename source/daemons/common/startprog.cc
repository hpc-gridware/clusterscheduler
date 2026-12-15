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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Starting another program and waiting for it, for the daemons
 */
#include <cstdio>
#include <sys/wait.h>
#include <cstring>
#include <cstdlib>
#include <cerrno>

#include "uti/sge_arch.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_strerror.h"

#include <cinttypes>
#include "startprog.h"
#include "msg_daemons_common.h"

#if defined(SOLARIS)
#   include "uti/sge_smf.h"
#endif

static int do_wait(pid_t);

/** @brief Start a program and wait until it exits
 *
 * Blocks the caller, so in practice only useful to a daemon. The path is built
 * from `argv0` or `path`, because the configuration may not be readable yet at
 * the point this is called.
 *
 * @param out descriptor the child's standard output is sent to
 * @param err descriptor the child's standard error is sent to
 * @param argv0 the caller's own argv[0], used to locate the binary directory
 * @param path an explicit directory to look in instead
 * @param name the program to start
 * @param ... its arguments, terminated by a nullptr
 * @return 0 if ok, -1 if fork() or exec() failed or the child died through a
 *         signal, -2 if the executable is not stat()able, otherwise the exit
 *         status of the child. Exit status 8 is reserved for an unsuccessful
 *         exec().
 */
int startprog(int out, int err,
              char *argv0, char *path, char *name, ...) {
 DENTER(TOP_LAYER);

   SGE_STRUCT_STAT sb;
   char prog_path[SGE_PATH_MAX];
   pid_t pid;
   int ret;
   va_list argnp;
   char *argv[256];
   int i;
   char *str;
   char time_buf[128];
#if defined(SOLARIS)
 int err_length = 256;
 char err_str[err_length];
#endif

 va_start(argnp, name);

 for (i=0; i<256; i++)
   argv[i] = nullptr;
 
 for (i=1; i<256 && (str = va_arg(argnp, char*)); i++) {
   DPRINTF("argv[%d] %s\n", i, str);
   argv[i] = str;
 }   
 va_end(argnp);

 /* Check with $SGE_ROOT/bin/arch if argv0 == nullptr */
 if (argv0) {
   // the directory part of argv0 (up to and including the last '/') followed by the program name
   const char *const slash = strrchr(argv0, '/');
   int len;
   if (slash != nullptr) {
      len = snprintf(prog_path, sizeof(prog_path), "%.*s%s", static_cast<int>(slash - argv0 + 1), argv0, name);
   } else {
      len = snprintf(prog_path, sizeof(prog_path), "%s", name);
   }
   // a cut path would stat() and exec() a different file
   if (len < 0 || static_cast<size_t>(len) >= sizeof(prog_path)) {
      ERROR(MSG_FILE_STATFAILED_SS, prog_path, ocs_strerror(ENAMETOOLONG));
      DRETURN(-2);
   }
   if (slash != nullptr && SGE_STAT(prog_path, &sb)) {
      ERROR(MSG_FILE_STATFAILED_SS, prog_path, ocs_strerror(errno));
      DRETURN(-2);
   }
 } else {
    if (!path) {
       DRETURN(-2);
    }
    // prog_path stays a fixed buffer: the child execs it after fork(); a cut path would stat() and exec() a
    // different file, so a path that does not fit is rejected like in the argv0 branch above
    int len = snprintf(prog_path, sizeof(prog_path), "%s/%s/%s", path, sge_get_arch(), name);
    if (len < 0 || static_cast<size_t>(len) >= sizeof(prog_path) || SGE_STAT(prog_path, &sb)) {
       len = snprintf(prog_path, sizeof(prog_path), "%s/%s", path, name);
       if (len < 0 || static_cast<size_t>(len) >= sizeof(prog_path)) {
          ERROR(MSG_FILE_STATFAILED_SS, prog_path, ocs_strerror(ENAMETOOLONG));
          DRETURN(-2);
       }
       if (SGE_STAT(prog_path, &sb)) {
          ERROR(MSG_FILE_STATFAILED_SS, prog_path, ocs_strerror(errno));
          DRETURN(-2);
       }
    }
 }

 argv[0] = prog_path;

 WARNING(MSG_STARTUP_STARTINGPROGRAMMX_S, prog_path);

#if defined(SOLARIS)
 pid = sge_smf_contract_fork(err_str, err_length);
 if (pid < -1 && strlen(err_str) > 0) {
	 /* Print additional SMF related error message */
	 ERROR(MSG_SMF_STARTPROG_FORK_FAILED_S, err_str);
 }
#else
 pid = fork();
#endif
 if (pid < 0) {
   ERROR(MSG_PROC_CANTFORKPROCESSTOSTARTX_S, prog_path);
   DRETURN(-1);
 } else if (pid == 0) {
   /* child */
   if (getenv("SGE_DEBUG_LEVEL")) {
      putenv((char *)"SGE_DEBUG_LEVEL=0 0 0 0 0 0 0 0");
   }
   if (out != 1) {
      close(1);
      if (dup(out) == -1) {
         /* exit with special exit code 8 being treated as error */
         exit(8);
      }
   }
   if (err != 2) {
      close(2);
      if (dup(err) == -1) {
         /* exit with special exit code 8 being treated as error */
         exit(8);
      }
      fprintf(stderr, "######################\n");
      // the child between fork() and exec does not allocate: the time stamp goes into a fixed buffer
      ocs_ctime64_to(time_buf, sizeof(time_buf), 0);
      fprintf(stderr, " %s\n", time_buf);
      fprintf(stderr, "######################\n");
   }
   execvp(prog_path, argv);
   exit(8);
 } else {
    /* parent */
    ret = do_wait(pid);
    if (ret == -1) {
       CRITICAL(MSG_PROC_CANTEXECPROCESSORPROCESSDIEDTHROUGHSIGNALX_S, prog_path);
    } else if (ret > 0) {
       CRITICAL(MSG_PROC_CANTSTARTPROCESSX_S, prog_path);
    }
    DRETURN(ret);
 }
 /* should never be reached */
 DRETURN(-1);
}

/*-----------------------------------------------------------------------
 * do_wait
 * wait for child with given pid
 * return >= 0 exit status of child
 *       -1 if child exited with exit status 8 (exec failed)
 *          or child died through signal
 *-----------------------------------------------------------------------*/
static int do_wait(
pid_t pid 
) {
   DENTER(TOP_LAYER);

   pid_t npid;
   int status, exit_status, ret;

   /* This loop only ends if the process exited normally or
    * died through signal
    */
   do {
      npid = waitpid(pid, &status, 0);
   } while ((npid <= 0) || (!WIFSIGNALED(status) && !WIFEXITED(status)) ||
            (npid != pid));

   if (WIFEXITED(status))
      exit_status = WEXITSTATUS(status);
   else if (WIFSIGNALED(status))
      exit_status = 8;
   else {
      ERROR(SFNMAX, MSG_PROC_WAITPIDRETURNEDUNKNOWNSTATUS);
      exit_status = 8;
   }
 
   ret = exit_status == 8 ? -1 : exit_status;
   
   DPRINTF("exit status of child: %d\n",  ret);

   DRETURN(ret);
}
