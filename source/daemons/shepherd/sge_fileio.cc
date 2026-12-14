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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The files the shepherd leaves in the job's active_jobs directory
 *
 * @see sge_fileio.h for why the shepherd reports through files.
 */

#include <sys/resource.h>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <cinttypes>
#include <string>

#include "uti/config_file.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_stdio.h"
#include "uti/sge_time.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_strerror.h"

#include "err_trace.h"
#include "execution_states.h"
#include "msg_common.h"

/** @brief Write the shepherd's own pid to the `pid` file
 *
 * The daemon needs it to signal the shepherd, and to notice on restart that
 * this job already has one.
 *
 * @param pid the shepherd's process id
 * @param[out] errmsg receives the reason on failure, replacing its content; left as it is on success
 * @return true on success
 */
bool shepherd_write_pid_file(const pid_t pid, std::string &errmsg) {
   bool ret = true;
   FILE *fp = nullptr;

   fp = fopen("pid", "w");
   if (fp != nullptr) {
      if (fprintf(fp, pid_t_fmt "\n", pid) < 0) {
         errmsg.clear();
         ocs::uti::sprintf_append(errmsg, MSG_FILE_CANNOT_WRITE_SS, "pid", ocs_strerror(errno));
         ret = false;
      } else {
         if (fflush(fp) < 0) {
            errmsg.clear();
            ocs::uti::sprintf_append(errmsg, MSG_FILE_CANNOT_FLUSH_SS, "pid", ocs_strerror(errno));
            ret = false;
         }
      }
      FCLOSE(fp);
   } else {
      errmsg.clear();
      ocs::uti::sprintf_append(errmsg, MSG_FILE_NOOPEN_SS, "pid", ocs_strerror(errno));
      ret = false;
   }
   return ret;
FCLOSE_ERROR:
   errmsg.clear();
   ocs::uti::sprintf_append(errmsg, MSG_FILE_NOCLOSE_SS, "pid", ocs_strerror(errno));
   return false;
}

/** @brief Read the pid `qrsh_starter` recorded for the job it started
 *
 * @param filename the file to read
 * @param[out] qrsh_pid receives the pid
 * @param[out] replace_qrsh_pid receives whether the shepherd should track this
 *        pid instead of the one it started
 *
 * The pid is read with ocs_read_number() (CS-3409): text after it is an error now.
 *
 * @return true on success
 */
bool shepherd_read_qrsh_pid_file(const char *filename, pid_t *qrsh_pid,
                                 int *replace_qrsh_pid) {
   bool ret = true;
   FILE *fp = nullptr;

   fp = fopen(filename, "r");
   if (fp != nullptr) {
      if (ocs_read_number(fp, *qrsh_pid)) {
         char buffer[50];

         /* set pid from qrsh_starter as job_pid */
         snprintf(buffer, sizeof(buffer), pid_t_fmt, *qrsh_pid);
         // replaces a job_pid entry that was set before
         add_config_entry("job_pid", buffer);
         *replace_qrsh_pid = 0;
      } else {
         shepherd_trace("could not read qrsh_pid file");
         ret = false;
      }
      FCLOSE(fp);
   } else {
      /*
       * CR 6588743 - raising a shepherd_error here would set the queue in
       *              error state and rerun the job
       */
      shepherd_trace(MSG_FILE_NOOPEN_SS, filename, ocs_strerror(errno));
      ret = false;
   }
   return ret;
FCLOSE_ERROR:
   /*
    * CR 6588743 - raising a shepherd_error here would set the queue in
    *              error state and rerun the job
    */
   shepherd_trace(MSG_FILE_NOCLOSE_SS, filename, ocs_strerror(errno));
   return false;
}

/** @brief Write the job's resource usage to the `usage` file
 *
 * Written before the shepherd exits, because once it is gone nobody can ask
 * the kernel about the job any more.
 *
 * @param wait_status the status `wait()` returned
 * @param exit_status the job's exit status
 * @param child_signal the signal that killed the job, if any
 * @param start_time when the job started
 * @param end_time when it finished
 * @param rusage what the kernel accounted for it
 * @return true on success
 */
bool shepherd_write_usage_file(uint32_t wait_status, int exit_status,
                               int child_signal, uint64_t start_time,
                               uint64_t end_time, struct rusage *rusage) {
   bool ret = true;
   const char *const filename = "usage";
   FILE *fp = nullptr;

   shepherd_trace("writing usage file to \"usage\"");

   fp = fopen(filename, "w");
   if (fp != nullptr) {
      /*
       * the wait status is returned by japi_wait()
       * see sge_reportL.h for bitmask and makro definition
       */
      FPRINTF((fp, "wait_status=" sge_u32 "\n", wait_status));
      FPRINTF((fp, "exit_status=%d\n", exit_status));
      FPRINTF((fp, "signal=%d\n", child_signal));

      FPRINTF((fp, "start_time=" sge_u64 "\n", start_time));
      FPRINTF((fp, "end_time=" sge_u64 "\n", end_time));
      FPRINTF((fp, "ru_wallclock=" sge_u64"\n", (uint64_t)sge_gmt64_to_time_t(end_time - start_time)));
      FPRINTF((fp, "ru_utime=%f\n", (double)rusage->ru_utime.tv_sec + (double)rusage->ru_utime.tv_usec / 1000000.0));
      FPRINTF((fp, "ru_stime=%f\n", (double)rusage->ru_stime.tv_sec + (double)rusage->ru_stime.tv_usec / 1000000.0));
      FPRINTF((fp, "ru_maxrss=%ld\n", rusage->ru_maxrss));
      FPRINTF((fp, "ru_ixrss=%ld\n", rusage->ru_ixrss));
#if defined(ultrix)
      FPRINTF((fp, "ru_ismrss=%ld\n", rusage->ru_ismrss));
#endif
      FPRINTF((fp, "ru_idrss=%ld\n", rusage->ru_idrss));
      FPRINTF((fp, "ru_isrss=%ld\n", rusage->ru_isrss));
      FPRINTF((fp, "ru_minflt=%ld\n", rusage->ru_minflt));
      FPRINTF((fp, "ru_majflt=%ld\n", rusage->ru_majflt));
      FPRINTF((fp, "ru_nswap=%ld\n", rusage->ru_nswap));
      FPRINTF((fp, "ru_inblock=%ld\n", rusage->ru_inblock));
      FPRINTF((fp, "ru_oublock=%ld\n", rusage->ru_oublock));
      FPRINTF((fp, "ru_msgsnd=%ld\n", rusage->ru_msgsnd));
      FPRINTF((fp, "ru_msgrcv=%ld\n", rusage->ru_msgrcv));
      FPRINTF((fp, "ru_nsignals=%ld\n", rusage->ru_nsignals));
      FPRINTF((fp, "ru_nvcsw=%ld\n", rusage->ru_nvcsw));
      FPRINTF((fp, "ru_nivcsw=%ld\n", rusage->ru_nivcsw));

      FCLOSE(fp);

   } else {
      shepherd_error(1, MSG_FILE_NOOPEN_SS, filename, ocs_strerror(errno));
      ret = false;
   }
   return ret;
FPRINTF_ERROR:
FCLOSE_ERROR:
   shepherd_error(1, MSG_FILE_NOCLOSE_SS, filename, ocs_strerror(errno));
   return false;
}

/** @brief Write the job's own pid, as opposed to the shepherd's
 * @param job_pid the pid, already rendered
 * @return true on success
 */
bool shepherd_write_job_pid_file(const char *job_pid) {
   bool ret = true;
   const char *const filename = "job_pid";
   FILE *fp = nullptr;

   fp = fopen(filename, "w");
   if (fp != nullptr) {
      FPRINTF((fp, "%s\n", job_pid));
      FCLOSE(fp);
   } else {
      shepherd_error(1, MSG_FILE_NOOPEN_SS, filename, ocs_strerror(errno));
      ret = false;
   }
   return ret;
FPRINTF_ERROR:
FCLOSE_ERROR:
   shepherd_error(1, MSG_FILE_NOCLOSE_SS, filename, ocs_strerror(errno));
   return false;
}

/** @brief Record that a task was signalled, and with what result
 * @param filename the file to write
 * @param task_id the task
 * @param exit_status the status to record
 * @return true on success
 */
bool shepherd_write_sig_info_file(const char *filename, const char *task_id, uint32_t exit_status) {
   bool ret = true;
   FILE *fp = nullptr;

   fp = fopen(filename, "a");
   if (fp != nullptr) {
      FPRINTF((fp, "%s " sge_u32 "\n", task_id, exit_status));
      FCLOSE(fp);
   } else {
      shepherd_error(1, MSG_FILE_NOOPEN_SS, filename, ocs_strerror(errno));
      ret = false;
   }
   return ret;
FPRINTF_ERROR:
FCLOSE_ERROR:
   shepherd_error(1, MSG_FILE_NOCLOSE_SS, filename, ocs_strerror(errno));
   return false;
}

/** @brief Record which processor set the job was placed in
 * @param proc_set the processor set
 * @return true on success
 */
bool shepherd_write_processor_set_number_file(int proc_set) {
   bool ret = true;
   const char *const filename = "processor_set_number";
   FILE *fp = nullptr;

   fp = fopen(filename, "w");
   if (fp != nullptr) {
      FPRINTF((fp, "%d\n", proc_set));
      FCLOSE(fp);
   } else {
      shepherd_error(1, MSG_FILE_NOOPEN_SS, filename, ocs_strerror(errno));
      ret = false;
   }
   return ret;
FPRINTF_ERROR:
FCLOSE_ERROR:
   shepherd_error(1, MSG_FILE_NOCLOSE_SS, filename, ocs_strerror(errno));
   return false;
}

/** @brief Leave the marker that says the shepherd got as far as exiting cleanly
 *
 * Its absence is how the daemon tells a shepherd that crashed from one that
 * finished: without it the job is reported as failed even when the job itself
 * ran.
 *
 * @return true on success
 */
bool shepherd_write_shepherd_about_to_exit_file() {
   bool ret = true;
   const char *const filename = "shepherd_about_to_exit";
   FILE *fd = nullptr;

   fd = fopen(filename, "w");
   if (fd != nullptr) {
      FCLOSE(fd);
   } else {
      shepherd_error(1, MSG_FILE_NOOPEN_SS, filename, ocs_strerror(errno));
      ret = false;
   }
   return ret;
FCLOSE_ERROR:
   shepherd_error(1, MSG_FILE_NOCLOSE_SS, filename, ocs_strerror(errno));
   return false;
}

/** @brief Read the job's exit status back
 *
 * The first line of the file is read with ocs_read_number() (CS-3409): text after the number is an error now.
 *
 * @param[out] return_code receives the status
 * @return true on success
 */
bool shepherd_read_exit_status_file(int *return_code) {
   bool ret = true;
   FILE *fp = nullptr;
   const char *const filename = "exit_status";

   fp = fopen(filename, "r");
   if (fp != nullptr) {
      // the first exit status of the file, strict since CS-3409
      if (!ocs_read_number(fp, *return_code)) {
         shepherd_trace("could not read exit_status file");
         *return_code = ESSTATE_NO_EXITSTATUS;
         ret = false;
      }
   } else {
      shepherd_error(1, MSG_FILE_NOOPEN_SS, filename, ocs_strerror(errno));
      ret = false;
   }
   FCLOSE(fp);
   return ret;
FCLOSE_ERROR:
   shepherd_error(1, MSG_FILE_NOCLOSE_SS, filename, ocs_strerror(errno));
   return false;
}

/** @brief Read a pid out of a `qrsh` pid file
 *
 * The pid is read with ocs_read_number() (CS-3409): text after it is an error now.
 *
 * @param pid_file_name the file to read
 * @param[out] qrsh_pid receives the pid
 * @return true on success
 */
bool shepherd_read_qrsh_file(const char *pid_file_name, pid_t *qrsh_pid) {
   bool ret = true;
   FILE *fp = nullptr;

   fp = fopen(pid_file_name, "r");
   if (fp != nullptr) {
      // strict since CS-3409: text after the pid is an error
      if (!ocs_read_number(fp, *qrsh_pid)) {
         shepherd_trace("could not read qrsh_pid_file '%s'", pid_file_name);
         *qrsh_pid = 0;
         ret = false;
      } 
      FCLOSE(fp);
   } else {
      /*
       * CR 6588743 - raising a shepherd_error here would set the queue in
       *              error state and rerun the job
       */
      shepherd_trace(MSG_FILE_NOOPEN_SS, pid_file_name, ocs_strerror(errno));
      ret = false;
   }
   return ret;
FCLOSE_ERROR:
   /*
    * CR 6588743 - raising a shepherd_error here would set the queue in
    *              error state and rerun the job
    */
   shepherd_trace(MSG_FILE_NOCLOSE_SS, pid_file_name, ocs_strerror(errno));
   return false;
}

/** @brief Read back which processor set the job was placed in
 *
 * The number is read with ocs_read_number() (CS-3409): text after it is an error now.
 *
 * @param[out] proc_set receives the processor set
 * @return true on success
 */
bool shepherd_read_processor_set_number_file(int *proc_set) {
   bool ret = true;
   FILE *fp = nullptr;
   const char *const filename = "processor_set_number";

   fp = fopen(filename, "r");
   if (fp != nullptr) {
      // strict since CS-3409: text after the number is an error
      if (!ocs_read_number(fp, *proc_set)) {
         shepherd_trace("could not read processor_set_number file");
         *proc_set = 0;
         ret = false;
      } 
   } else {
      shepherd_error(1, MSG_FILE_NOOPEN_SS, filename, ocs_strerror(errno));
      ret = false;
   }
   FCLOSE(fp);
   return ret;
FCLOSE_ERROR:
   shepherd_error(1, MSG_FILE_NOCLOSE_SS, filename, ocs_strerror(errno));
   return false;
}

/** @brief Leave the marker that says the job has been checkpointed
 * @param ckpt_is_in_arena whether the checkpoint lives in the checkpointing arena
 */
void create_checkpointed_file(int ckpt_is_in_arena) {
   const char *const filename = "checkpointed";
   FILE *fp = nullptr;

   fp = fopen(filename, "w");
   if (fp != nullptr) {
      if (ckpt_is_in_arena) {
         FPRINTF((fp, "1\n"));
      }
      FCLOSE(fp);
   } else {
      shepherd_error(1, MSG_FILE_NOOPEN_SS, filename, ocs_strerror(errno));
   }
   return;
FPRINTF_ERROR:
FCLOSE_ERROR:
   shepherd_error(1, MSG_FILE_NOCLOSE_SS, filename, ocs_strerror(errno));
   return;
}

/** @brief Has the job been checkpointed?
 * @return non-zero when the marker is there
 */
int checkpointed_file_exists() {
   SGE_STRUCT_STAT buf;
   return !SGE_STAT("checkpointed", &buf);
}
