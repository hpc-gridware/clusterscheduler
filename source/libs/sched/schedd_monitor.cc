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
 * @brief Implementation of the scheduler run log
 */
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cerrno>

#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_bootstrap_files.h"
#include "uti/sge_time.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/ocs_parse_util.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "schedd_monitor.h"
#include "msg_common.h"

static char schedd_log_file[SGE_PATH_MAX + 1] = "";

/// The run log while a monitored run writes it; opened by the first line, closed by schedd_log_close()
static thread_local FILE *schedd_log_fp = nullptr;

/**
 * @brief Determines the path of the scheduler run log
 *
 * Composes `<cell root>/common/` #SCHED_LOG_NAME once; a second call does
 * nothing, so the path stays stable for the lifetime of the process.
 */
void schedd_set_schedd_log_file() {
   DENTER(TOP_LAYER);

   if (!*schedd_log_file) {
      const char *cell_root = bootstrap_get_cell_root();
      snprintf(schedd_log_file, sizeof(schedd_log_file), "%s/%s/%s", cell_root, "common", SCHED_LOG_NAME);
   }

   DRETURN_VOID;
}


/**
 * @brief Writes one line to the scheduler run log
 *
 * The line goes to the answer list if one was passed, and to the run log file
 * if `monitor_next_run` is set - both can happen in the same call, and
 * neither is an error.
 *
 * @param[in]     logstr           the line to log
 * @param[in,out] monitor_alpp     answer list for `qalter -w v`, or nullptr
 * @param[in]     monitor_next_run whether to append to the run log file
 *
 * @return 0 on success, -1 if the run log file could not be written
 */
int schedd_log(const char *logstr, ocs::tom::ListPtr<ocs::tom::AN> *monitor_alpp, bool monitor_next_run) {
   DENTER(TOP_LAYER);

   if (monitor_alpp != nullptr) {
      /* add to answer list for verification (-w v) */
      answer_list_add(monitor_alpp, logstr, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
   }

   if (monitor_next_run) {
      // do logging (-tsm): the file stays open for the run, a monitored run writes a line per decision and
      // opening and closing it per line costs several round trips each on a network file system
      if (schedd_log_fp == nullptr) {
         schedd_log_fp = fopen(schedd_log_file, "a");
         if (schedd_log_fp == nullptr) {
            DPRINTF("could not open schedd_log_file " SFQ "\n", schedd_log_file);
            DRETURN(-1);
         }
      }

      DSTRING_STATIC(dstr, 64);
      const char *time_str = sge_ctime64(sge_get_gmt64(), &dstr);
      // flushed per line, a write into the page cache: a reader on this host sees the file grow as before, one on
      // another host of a network file system sees the run when schedd_log_close() closes the file
      fprintf(schedd_log_fp, "%s|%s\n", time_str, logstr);
      fflush(schedd_log_fp);
   }

   DRETURN(0);
}

/**
 * @brief Close the scheduler run log after a monitored run
 *
 * schedd_log() opens the file with the first line of a run and keeps it open; the scheduler closes it here when
 * the run is over, and when it shuts down. Nothing happens if the run wrote no line.
 *
 * @return 0 on success or if the file was not open, -1 if closing it failed
 */
int schedd_log_close() {
   DENTER(TOP_LAYER);
   if (schedd_log_fp == nullptr) {
      DRETURN(0);
   }
   FILE *fp = schedd_log_fp;
   schedd_log_fp = nullptr;
   FCLOSE(fp);
   DRETURN(0);
FCLOSE_ERROR:
   DPRINTF(MSG_FILE_ERRORCLOSEINGXY_SS, schedd_log_file, ocs_strerror(errno));
   DRETURN(-1);
}


/** How many items schedd_log_list() puts on one log line */
#define NUM_ITEMS_ON_LINE 10

/**
 * @brief Logs a list of items behind a common prefix, wrapping the lines
 *
 * Used for enumerations such as job ids. The list is printed in chunks, so
 * that no single log line becomes unreadably long. Each chunk is copied into
 * a partial list of the list's own (possibly reduced) descriptor and printed
 * with uni_print_list().
 *
 * @tparam T the object type of the elements
 * @tparam F the field of an element to print
 * @param[in] monitor_next_run whether to append to the run log file
 * @param[in] logstr           prefix put in front of every line
 * @param[in] lp               the list of items to print
 */
template <typename T, auto F>
static void
log_list_impl(const bool monitor_next_run, const char *logstr, const ocs::tom::ConstList<T> lp) {
   DENTER(TOP_LAYER);

   if (!monitor_next_run) {
      DRETURN_VOID;
   }

   int fields[] = {static_cast<int>(F), 0};

   const char *delis[] = {nullptr, " ", nullptr};
   ocs::tom::ListPtr<T> lp_part;
   for (const auto ep : lp) {
      if (lp_part == nullptr) {
         lp_part = ocs::tom::ListPtr<T>::create_like("partial list", lp);
      }
      lp_part->push_back(ep.clone());
      if (lp_part->size() == NUM_ITEMS_ON_LINE || ep.next() == nullptr) {
         char log_string[2048];

         strcpy(log_string, logstr);
         uni_print_list(nullptr,
                        log_string + strlen(log_string),
                        sizeof(log_string) - strlen(log_string) - 1,
                        lp_part->raw(),
                        fields, delis, 0);
         schedd_log(log_string, nullptr, monitor_next_run);
         lp_part.reset();
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Logs the full names of a list of queue instances behind a common prefix, wrapping the lines
 *
 * @param[in] monitor_next_run whether to append to the run log file
 * @param[in] logstr           prefix put in front of every line
 * @param[in] lp               the queue instances
 */
void schedd_log_list(const bool monitor_next_run, const char *logstr, const ocs::tom::ConstList<ocs::tom::QU> lp) {
   log_list_impl<ocs::tom::QU, QU_full_name>(monitor_next_run, logstr, lp);
}

/**
 * @brief Logs the ids of a list of jobs behind a common prefix, wrapping the lines
 *
 * @param[in] monitor_next_run whether to append to the run log file
 * @param[in] logstr           prefix put in front of every line
 * @param[in] lp               the jobs
 */
void schedd_log_list(const bool monitor_next_run, const char *logstr, const ocs::tom::ConstList<ocs::tom::JB> lp) {
   log_list_impl<ocs::tom::JB, JB_job_number>(monitor_next_run, logstr, lp);
}

/**
 * @brief Returns a string representation of a job id for the run log
 *
 * @param[in] jobid the job id, or 0 when no single job is meant
 *
 * @return `"Job <id>"`, or `"Job"` for id 0
 *
 * @warning The result points into a static buffer and is overwritten by the
 *          next call.
 */
const char *
job_descr(uint32_t jobid) {
   static char descr[20];

   if (jobid) {
      snprintf(descr, sizeof(descr), "Job " sge_u32, jobid);
      return descr;
   }

   return "Job";
}

