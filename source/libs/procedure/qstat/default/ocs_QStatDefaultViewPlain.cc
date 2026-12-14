/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief Plain text rendering of plain `qstat`
 */

#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>

#include "uti/ocs_Bits.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/ocs_FormatText.h"

#include "sgeobj/sge_host.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/parse.h"
#include "sgeobj/sge_ulong.h"

#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_CE.h"

#include "qstat/default/ocs_QStatDefaultViewPlain.h"
#include "qstat/msg_qstat.h"


/** @brief Print a double in eight columns, whatever its magnitude
 *
 * A fixed point rendering is easier to read, but a value that no longer fits
 * eight columns would push the whole line out of alignment, so those fall back
 * to the general format.
 *
 * @param out buffer to write to
 * @param value the value
 */
inline void opti_print8(ocs::OutputBuffer &out, double value) {
   DENTER(TOP_LAYER);
   if (value > 99999999) {
      out.format("{:>8.3g} ", value);
   } else {
      out.format("{:>8.0f} ", value);
   }
   DRETURN_VOID;
}

/** @brief Write the header of a job section
 * @param out buffer to write to
 * @param parameter the call's parameters, which decide the columns
 * @param title the section's title
 */
void ocs::QStatDefaultViewPlain::show_header_with_title(OutputBuffer &out, const QStatParameter &parameter, const char *title) {
   DENTER(TOP_LAYER);
   const bool sge_ext = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_EXTENDED);
   const auto line = std::string(sge_ext ? 165 : 81, '#');

   out.append("\n").append(line).append("\n").append(title).append("\n").append(line);

   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_finished(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   // if anything was printed then close the last line with a newline-character
   if (header_printed || job_header_printed) {
      out.append("\n");
   }
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_section_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_section_finished(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}


void ocs::QStatDefaultViewPlain::report_queue_summary(OutputBuffer &out, const char *qname, queue_summary_t *summary, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   const bool sge_ext = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_EXTENDED);
   const int queue_length = parameter.get_longest_queue_length();

   // print queue header
   if (!header_printed) {
      header_printed = true;

      out.format("{:<{}.{}} ", ocs::ascii_width(MSG_QSTAT_PRT_QUEUENAME), queue_length, queue_length)
         .format("{:<5.5} ", ocs::ascii_width(MSG_QSTAT_PRT_QTYPE))
         .format("{:<14.14} ", ocs::ascii_width(MSG_QSTAT_PRT_RESVUSEDTOT))
         .format("{:<8.8} ", ocs::ascii_width(summary->load_avg_str))
         .format("{:<13.13} ", ocs::ascii_width(LOAD_ATTR_ARCH)).format("{} ", MSG_QSTAT_PRT_STATES);
   }

   // print separator line
   out.append("\n---------------------------------------------------------------------------------");
   if (sge_ext) {
      out.append("------------------------------------------------------------------------------------------------------------");
   }
   for(int i = 0; i < queue_length - 30; i++) {
      out.append("-");
   }

   // print line with queue's data fields
   out.append("\n");
   out.format("{:<{}.{}} ", ocs::ascii_width(qname), queue_length, queue_length);
   out.format("{:<5.5} ", ocs::ascii_width(summary->queue_type));

   // short enough for the small string buffer, no allocation
   const std::string res_used_total = std::format("{}/{}/{}", summary->resv_slots, summary->used_slots,
                                                  summary->total_slots);
   out.format("{:<14.14} ", ocs::ascii_width(res_used_total));

   std::string load_avg;
   if (!summary->has_load_value) {
      load_avg = "-NA-";
   } else {
      if (summary->has_load_value_from_object) {
         load_avg = std::format("{:2.2f}", summary->load_avg);
      } else {
         load_avg = "---";
      }
   }

   out.format("{:<8.8} ", ocs::ascii_width(load_avg));
   out.format("{:<13.13} ", ocs::ascii_width(summary->arch.empty() ? "-NA-" : summary->arch.c_str()));
   out.format("{} ", summary->state.c_str());   // empty state → empty column (normal queue); CS-2366 regression fix
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_started(OutputBuffer &out, const char* qname, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_jobs_started(OutputBuffer &out, const char *qname, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_finished(OutputBuffer &out, const char *qname, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_jobs_finished(OutputBuffer &out, const char *qname, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_load_alarm(OutputBuffer &out, const char* qname, const char* reason) {
   DENTER(TOP_LAYER);
   out.append("\n\t").append(reason ? reason : "no alarm reason given");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_suspend_alarm(OutputBuffer &out, const char* qname, const char* reason) {
   DENTER(TOP_LAYER);
   out.append("\n\t").append(reason ? reason : "no alarm reason given");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_message(OutputBuffer &out, const char* qname, const char *message) {
   DENTER(TOP_LAYER);
   out.append("\n\t").append(message != nullptr ? message : "no queue message given");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_resource_started(OutputBuffer &out, const char* name) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_queue_resource_finished(OutputBuffer &out, const char* name) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/** @brief Report one resource of the queue instance
 * @param out buffer to write to
 * @param resource the complex entry the value belongs to
 * @param dom where the value comes from, e.g. `hl` for a host load value
 * @param name the resource
 * @param value its value
 * @param details the value's origin, printed when the user asked for it
 * @return none
 */
void ocs::QStatDefaultViewPlain::report_queue_resource(OutputBuffer &out,
                                                       const ocs::tom::ConstElement<ocs::tom::CE> resource,
                                                       const char *dom, const char *name, const char *value,
                                                       const char *details) {
   DENTER(TOP_LAYER);
   out.append("\n\t");
   if (details != nullptr && strlen(details) > 0) {
      out.format("{}:{}={} ({})", dom, name, value, details);
   } else {
      out.format("{}:{}={}", dom, name, value);
   }
   DRETURN_VOID;
}

/** @brief Start the pending jobs section: write its header once, in full mode only
 * @param out buffer to write to
 * @param parameter the call's parameters
 */
void ocs::QStatDefaultViewPlain::report_pending_jobs_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (!pending_header_printed && ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL) &&
       ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_PENDING)) {
      show_header_with_title(out, parameter, MSG_QSTAT_PRT_PEDINGJOBS);
      pending_header_printed = true;
   }
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_pending_jobs_finished(OutputBuffer &out) {
}

void ocs::QStatDefaultViewPlain::report_finished_jobs_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   /* CS-1908 U7: the section header used to say "JOBS WAITING FOR
    * ACCOUNTING" (MSG_QSTAT_PRT_JOBSWAITINGFORACCOUNTING) which reflected
    * the transient meaning of JFINISHED pre-retention. Under retention
    * these ja_tasks are durable finished-history, so use the CS-1908
    * MSG_QSTAT_PRT_FINISHEDJOBS ("RETAINED FINISHED JOBS") instead.
    *
    * Note: unlike report_pending_jobs_started, the banner does NOT gate on
    * QSTAT_DISPLAY_FULL. The retention window is a semantically distinct
    * section (durable history vs live queue) and a plain `qstat -s f` or
    * `qstat -s a` should still visually separate it from any pending/running
    * rows above.
    *
    * The explicit trailing "\n" is required because show_header_with_title
    * ends with the closing `#####` line and no trailing newline, on the
    * assumption that the next writer will emit its own leading `\n`. That
    * assumption holds when QSTAT_DISPLAY_FULL is set (report_job:250-252
    * short-circuits the column-header block and line ~332 emits `\n` before
    * job data) but not under a bare `-s f`, where the column-header block
    * would otherwise glue itself to the closing `#####`. */
   if (!finished_header_printed && ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FINISHED)) {
      show_header_with_title(out, parameter, MSG_QSTAT_PRT_FINISHEDJOBS);
      out.append("\n");
      finished_header_printed = true;
   }
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_finished_jobs_finished(OutputBuffer &out) {
}

void ocs::QStatDefaultViewPlain::report_error_jobs_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (!error_header_printed) {
      show_header_with_title(out, parameter, MSG_QSTAT_PRT_ERRORJOBS);
   }
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_error_jobs_finished(OutputBuffer &out) {
}

/** @brief Write one job line, preceded by the job table header when it is still missing
 * @param out buffer to write to
 * @param jid the job number
 * @param summary the job, already reduced to what is printed
 * @param parameter the call's parameters
 * @param model the fetched lists
 * @return nothing
 */
void ocs::QStatDefaultViewPlain::report_job(OutputBuffer &out, uint32_t jid, job_summary_t *summary, QStatParameter &parameter, QStatModelBase &model) {
   DENTER(TOP_LAYER);
   const bool sge_ext = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_EXTENDED);
   const bool tsk_ext = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_TASKS);
   const bool sge_urg = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_URGENCY);
   const bool sge_pri = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_PRIORITY);
   const bool sge_time = !sge_ext | tsk_ext | sge_urg | sge_pri;

   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      job_header_printed = true;
   }

   const bool print_job_id = summary->print_jobid;

   if (!job_header_printed) {
      // the header is written in place; its length gives the length of the line of dashes below it
      const size_t header_start = out.size();

      out.format("{:<10} ", ocs::ascii_width("job-ID"));
      out.format("{:<7} ", ocs::ascii_width("prior"));
      if (sge_pri || sge_urg) {
         out.format("{:<7} ", ocs::ascii_width("nurg"));
      }
      if (sge_pri) {
         out.format("{:<7} ", ocs::ascii_width("npprior"));
      }
      if (sge_pri || sge_ext) {
         out.format("{:<7} ", ocs::ascii_width("ntckts"));
      }
      if (sge_urg) {
         out.format("{:<8} ", ocs::ascii_width("urg"));
         out.format("{:<8} ", ocs::ascii_width("rrcontr"));
         out.format("{:<8} ", ocs::ascii_width("wtcontr"));
         out.format("{:<8} ", ocs::ascii_width("dlcontr"));
      }
      if (sge_pri) {
         out.format("{:<5} ", ocs::ascii_width("pri"));
      }
      out.format("{:<10} ", ocs::ascii_width("name"));
      out.format("{:<12} ", ocs::ascii_width("user"));
      if (sge_ext) {
         out.format("{:<16} ", ocs::ascii_width("project"));
         out.format("{:<10} ", ocs::ascii_width("department"));
      }
      out.format("{:<5} ", ocs::ascii_width("state"));
      if (sge_time) {
         out.format("{:<19} ", ocs::ascii_width("submit/start at"));
      }
      if (sge_urg) {
         out.format("{:<19} ", ocs::ascii_width("deadline"));
      }
      if (sge_ext) {
         out.format("{:<10} ", ocs::ascii_width("cpu"));
         out.format("{:<7} ", ocs::ascii_width("mem"));
         out.format("{:<7} ", ocs::ascii_width("io"));
      }
      if (sge_ext) {
         out.format("{:<5} ", ocs::ascii_width("tckts"));
         out.format("{:<5} ", ocs::ascii_width("ovrts"));
         out.format("{:<5} ", ocs::ascii_width("otckt"));
         out.format("{:<5} ", ocs::ascii_width("ftckt"));
         out.format("{:<5} ", ocs::ascii_width("stckt"));
         out.format("{:<5} ", ocs::ascii_width("share"));
      }
      out.format("{:<{}} ", ocs::ascii_width("queue"), parameter.get_longest_queue_length());
      const bool master_column = ocs::uti::has_all(parameter.group_opt_, GROUP_NO_PETASK_GROUPS);
      out.format("{:<6} ", ocs::ascii_width(master_column ? "master" : "slots"));
      out.format("{:<10} ", ocs::ascii_width("ja-task-ID"));
      if (tsk_ext) {
         out.format("{:<16} ", ocs::ascii_width("task-ID"));
         out.format("{:<5} ", ocs::ascii_width("state"));
         out.format("{:<10} ", ocs::ascii_width("cpu"));
         out.format("{:<7} ", ocs::ascii_width("mem"));
         out.format("{:<7} ", ocs::ascii_width("io"));
         out.format("{:<4} ", ocs::ascii_width("stat"));
      }

      const size_t line_length = out.size() - header_start;

      out.append('\n');
      out.append(line_length, '-');

      job_header_printed = true;
   }

   out.append("\n");

   /* job id */
   if (print_job_id) {
      out.format("{:>10} ", jid);
   } else {
      out.format("{:>10} ", ocs::ascii_width(""));
   }

   if (print_job_id) {
      out.format("{:>7.5f} ", summary->nprior); /* nprio 0.0 - 1.0 */
   } else {
      out.append(7 + 1, ' ');
   }
   if (sge_pri || sge_urg) {
      if (print_job_id) {
         out.format("{:>7.5f} ", summary->nurg); /* nurg 0.0 - 1.0 */
      } else {
         out.append(7 + 1, ' ');
      }
   }
   if (sge_pri) {
      if (print_job_id) {
         out.format("{:>7.5f} ", summary->nppri); /* nppri 0.0 - 1.0 */
      } else {
         out.append(7 + 1, ' ');
      }
   }
   if (sge_pri || sge_ext) {
      if (print_job_id) {
         out.format("{:>7.5f} ", summary->ntckts); /* ntix 0.0 - 1.0 */
      } else {
         out.append(7 + 1, ' ');
      }
   }
   if (sge_urg) {
      if (print_job_id) {
         opti_print8(out, summary->urg);
         opti_print8(out, summary->rrcontr);
         opti_print8(out, summary->wtcontr);
         opti_print8(out, summary->dlcontr);
      } else {
         out.append((8 + 1) * 4, ' ');
      }
   }
   if (sge_pri) {
      if (print_job_id) {
         out.format("{:>5} ", summary->priority);
      } else {
         out.append(5 + 1, ' ');
      }
   }

   if (print_job_id) {
      out.format("{:<10.10} ", ocs::ascii_width(summary->name));
      out.format("{:<12.12} ", ocs::ascii_width(summary->user));
   } else {
      out.append(10 + 1 + 12 + 1, ' ');
   }

   if (sge_ext) {
      if (print_job_id) {
         out.format("{:<16.16} ", ocs::ascii_width(summary->project?summary->project:"NA"));
         out.format("{:<10.10} ", ocs::ascii_width(summary->department?summary->department:"NA"));
      } else {
         out.append(16 + 1 + 10 + 1, ' ');
      }
   }

   if (print_job_id) {
      out.format("{:<5.5} ", ocs::ascii_width(summary->state));
   } else {
      out.append(5 + 1, ' ');
   }

   if (sge_time) {
      if (print_job_id) {
         if (summary->is_running) {
            out.format("{:<19} ", ocs::ascii_width(ocs_ctime64_short(summary->start_time)));
         } else {
            out.format("{:<19} ", ocs::ascii_width(ocs_ctime64_short(summary->submit_time)));
         }
      } else {
         out.append(19 + 1, ' ');
      }
   }

   if (sge_urg) {
      if (print_job_id) {
         if (summary->deadline) {
            out.format("{:<19} ", ocs::ascii_width(ocs_ctime64_short(summary->deadline)));
         } else {
            out.append(19 + 1, ' ');
         }
      } else {
         out.append(19 + 1, ' ');
      }
   }

   if (sge_ext) {
      /* scaled cpu usage */
      if (!summary->has_cpu_usage) {
         out.format("{:<10.10} ", ocs::ascii_width(summary->is_running ? "NA" : ""));
      } else {
         int secs = static_cast<int>(summary->cpu_usage);
         int days = secs/(60*60*24);
         secs -= days*(60*60*24);
         int hours = secs/(60*60);
         secs -= hours*(60*60);
         int minutes = secs/60;
         secs -= minutes*60;

         out.format("{}:{:02}:{:02}:{:02} ", days, hours, minutes, secs);
      }
      /* scaled mem usage */
      if (summary->has_mem_usage) {
         out.format("{:<5.5f} ", summary->mem_usage);
      } else {
         out.format("{:<7.7} ", ocs::ascii_width(summary->is_running?"NA":""));
      }

      /* scaled io usage */
      if (summary->has_io_usage) {
         out.format("{:<5.5f} ", summary->io_usage);
      } else {
         out.format("{:<7.7} ", ocs::ascii_width(summary->is_running ? "NA" : ""));
      }

      /* report jobs dynamic scheduling attributes */
      /* only scheduled have these attribute */
      /* Pending jobs can also have tickets */
      if (sge_ext || summary->is_queue_assigned) {
         out.format("{:<5} ", summary->tickets);
         out.format("{:<5} ", summary->override_tickets);
         out.format("{:<5} ", summary->otickets);
         out.format("{:<5} ", summary->ftickets);
         out.format("{:<5} ", summary->stickets);
         out.format("{:<5.2f} ", summary->share);
      } else {
         out.append((5 + 1) * 6, ' ');
      }
   }

   // queue
   int queue_length = parameter.get_longest_queue_length();
   if (!ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      out.format("{:<{}.{}} ", ocs::ascii_width(summary->queue ? summary->queue : ""), queue_length, queue_length);
   }

   // master/slave or granted slots
   if (ocs::uti::has_all(parameter.group_opt_, GROUP_NO_PETASK_GROUPS)) {
      if (summary->master) {
         out.format("{:<6} ", ocs::ascii_width(summary->master));
      } else {
         out.append(6 + 1, ' ');
      }
   } else {
      out.format("{:<6} ", summary->slots);
   }

   // job array task id(s)
   if (summary->task_id && summary->is_array) {
      out.format("{:<10s} ", ocs::ascii_width(summary->task_id ? summary->task_id : ""));
   } else {
      out.append(10 + 1, ' ');
   }

   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_sub_tasks_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   sub_task_count = 0;
   DRETURN_VOID;
}

/**
 * @brief Report one sub task row: task id, state and the usage of the task, as plain text
 * @param out buffer to write to
 * @param summary the sub task
 * @return nothing
 */
void ocs::QStatDefaultViewPlain::report_sub_task(OutputBuffer &out, task_summary_t *summary) {
   DENTER(TOP_LAYER);

   out.format("{:>16} ", ocs::ascii_width(summary->task_id ? summary->task_id : "x"));
   out.format("{:>5.5} ", ocs::ascii_width(summary->state));

   if (summary->has_cpu_usage) {
      out.format("{:>10.10} ", ocs::ascii_width(ocs_double_time(summary->cpu_usage, true)));
   } else {
      out.format("{:>10.10} ", ocs::ascii_width(summary->is_running? "NA" : ""));
   }
   if (summary->has_mem_usage) {
      out.format("{:>5.5f} ", summary->mem_usage);
   } else {
      out.format("{:>7.7} ", ocs::ascii_width(summary->is_running? "NA" : ""));
   }

   /* scaled io usage */
   if (summary->has_io_usage) {
      out.format("{:>5.5f} ", summary->io_usage);
   } else {
      out.format("{:>7.7} ", ocs::ascii_width(summary->is_running ? "NA" : ""));
   }

   if (summary->has_exit_status) {
      out.format("{:>4} ", summary->exit_status);
   }

   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_sub_tasks_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/** @brief Write one indented `name: value` line under a job
 * @param out buffer to write to
 * @param subtitle which extra column this is
 * @param name the label to print
 * @param value its value
 */
void ocs::QStatDefaultViewPlain::show_header_with_subtitle(OutputBuffer &out, job_additional_info_t subtitle, const char *name, const char *value) {
   DENTER(TOP_LAYER);

   const char *name_str = nullptr;
   switch (subtitle) {
      case CHECKPOINT_ENV:
         name_str = "Checkpoint Env.:";
         break;
      case MASTER_QUEUE:
         name_str = "Master Queue:";
         break;
      case FULL_JOB_NAME:
         name_str = "Full jobname:";
         break;
      case REQUESTED_PE:
         name_str = "Requested PE:";
         break;
      case GRANTED_PE:
         name_str = "Granted PE:";
         break;
      case JOB_ADDITIONAL_INFO_ERROR:
         name_str = "Error:";
         break;
   }

   // Show the name of the additional info (e.g. "Checkpoint Env.:") and the name.
   out.format("\n\t{:<36.36} {} ", ocs::ascii_width(name_str != nullptr ? name_str : ""), name != nullptr ? name : "");
   out.append(value != nullptr ? value : "");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_requested_pe(OutputBuffer &out, const char *pe_name, const char *pe_range) {
   DENTER(TOP_LAYER);
   show_header_with_subtitle(out, REQUESTED_PE, pe_name, pe_range);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_granted_pe(OutputBuffer &out, const char* pe_name, int pe_slots) {
   DENTER(TOP_LAYER);
   show_header_with_subtitle(out, GRANTED_PE, pe_name, std::to_string(pe_slots).c_str());
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_additional_info(OutputBuffer &out, job_additional_info_t name, const char *value) {
   DENTER(TOP_LAYER);
   show_header_with_subtitle(out, name, value, nullptr);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_default_request_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_default_request_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_default_request(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   out.format("\n\t{}={} (default)", name, value);
   DRETURN_VOID;
}


void ocs::QStatDefaultViewPlain::report_hard_requested_queue(OutputBuffer &out, int scope, const char *name) {
   DENTER(TOP_LAYER);
   if (hard_requested_queue_count > 0) {
      out.append(", ").append(name);
   } else {
      out.append(name);
   }
   hard_requested_queue_count++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_hard_requested_queues_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/** @brief Write the label introducing a request list
 * @param out buffer to write to
 * @param scope which request scope the list belongs to: global, master or slave
 * @param queue true for a queue request list, false for a resource list
 * @param hard true for hard requests, false for soft ones
 */
void ocs::QStatDefaultViewPlain::show_queues_or_resource_started(OutputBuffer &out, int scope, bool queue, bool hard) {
   DENTER(TOP_LAYER);

   out.append("\n\t");
   switch(scope) {
      case JRS_SCOPE_MASTER:
         if (queue) {
            if (hard) {
               out.format("{:<36.36} ", ocs::ascii_width("Master task hard requested queues:"));
            } else {
               out.format("{:<36.36} ", ocs::ascii_width("Master task soft requested queues:"));
            }
         } else {
            if (hard) {
               out.format("{:<36.36} ", ocs::ascii_width("Master Hard Resources:"));
            } else {
               out.format("{:<36.36} ", ocs::ascii_width("Master Soft Resources:"));
            }
         }
         break;
      case JRS_SCOPE_SLAVE:
         if (queue) {
            if (hard) {
               out.format("{:<36.36} ", ocs::ascii_width("Slave task hard requested queues:"));
            } else {
               out.format("{:<36.36} ", ocs::ascii_width("Slave task soft requested queues:"));
            }
         } else {
            if (hard) {
               out.format("{:<36.36} ", ocs::ascii_width("Slave Hard Resources:"));
            } else {
               out.format("{:<36.36} ", ocs::ascii_width("Slave Soft Resources:"));

            }
         }
         break;
      case JRS_SCOPE_GLOBAL:
         if (queue) {
            if (hard) {
               out.format("{:<36.36} ", ocs::ascii_width("Hard requested queues:"));
            } else {
               out.format("{:<36.36} ", ocs::ascii_width("Soft requested queues:"));
            }
         } else {
            if (hard) {
               out.format("{:<36.36} ", ocs::ascii_width("Hard Resources:"));
            } else {
               out.format("{:<36.36} ", ocs::ascii_width("Soft Resources:"));

            }
         }
      default:
         break;
   }

   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_hard_requested_queues_started(OutputBuffer &out, int scope) {
   DENTER(TOP_LAYER);
   show_queues_or_resource_started(out, scope,true,true);
   hard_requested_queue_count = 0;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_soft_requested_queues_started(OutputBuffer &out, int scope) {
   DENTER(TOP_LAYER);

   show_queues_or_resource_started(out, scope, true, false);
   soft_requested_queue_count = 0;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_hard_resources_started(OutputBuffer &out, int scope) {
   DENTER(TOP_LAYER);
   show_queues_or_resource_started(out, scope, false, true);
   hard_resource_count = 0;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_soft_resources_started(OutputBuffer &out, int scope) {
   DENTER(TOP_LAYER);
   show_queues_or_resource_started(out, scope, false, false);
   soft_resource_count = 0;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_soft_requested_queue(OutputBuffer &out, int scope, const char *name) {
   DENTER(TOP_LAYER);
   if (soft_requested_queue_count > 0) {
      out.append(", ").append(name);
   } else {
      out.append(name);
   }
   soft_requested_queue_count++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_soft_requested_queues_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/** @brief Report one hard resource request
 * @param out buffer to write to
 * @param scope which request scope the request belongs to: global, master or slave
 * @param resource the complex entry the value belongs to
 * @param name the resource
 * @param value the requested value
 * @param uc the urgency contribution of the request
 * @return none
 */
void ocs::QStatDefaultViewPlain::report_hard_resource(OutputBuffer &out, const int scope,
                                                      const ocs::tom::ConstElement<ocs::tom::CE> resource,
                                                      const char *name, const char *value, const double uc) {
   DENTER(TOP_LAYER);
   if (hard_resource_count > 0 ) {
      out.format("\n\t{:<36.36} ", ocs::ascii_width(" "));
   }
   out.format("{}={} ({:f})", name, (value ? value : ""), uc);
   hard_resource_count++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_hard_resources_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}


/** @brief Report one soft resource request
 * @param out buffer to write to
 * @param scope which request scope the request belongs to: global, master or slave
 * @param resource the complex entry the value belongs to
 * @param name the resource
 * @param value the requested value
 * @param uc the urgency contribution of the request
 * @return none
 */
void ocs::QStatDefaultViewPlain::report_soft_resource(OutputBuffer &out, const int scope,
                                                      const ocs::tom::ConstElement<ocs::tom::CE> resource,
                                                      const char *name, const char *value, const double uc) {
   DENTER(TOP_LAYER);
   if (soft_resource_count > 0 ) {
      out.format("\n\t{:<36.36} ", ocs::ascii_width(" "));
   }
   out.format("{}={}", name, value ? value : "");
   soft_resource_count++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_soft_resources_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_predecessors_requested_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.format("\n\t{:<36.36} ", ocs::ascii_width("Predecessor Jobs (request):"));
   predecessor_requested_count = 0;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_predecessor_requested(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   if (predecessor_requested_count > 0 ) {
      out.append(", ").append(name);
   } else {
      out.append(name);
   }
   predecessor_requested_count++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_predecessors_requested_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_predecessors_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.format("\n\t{:<36.36} ", ocs::ascii_width("Predecessor Jobs:"));
   predecessor_count = 0;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_predecessor(OutputBuffer &out, uint32_t jid) {
   DENTER(TOP_LAYER);
   if (predecessor_count > 0 ) {
      out.append(", ").format("{}", jid);
   } else {
      out.format("{}", jid);
   }
   predecessor_count++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_predecessors_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_ad_predecessors_requested_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.format("\n\t{:<36.36} ", ocs::ascii_width("Predecessor Array Jobs (request):"));
   ad_predecessor_requested_count = 0;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_ad_predecessor_requested(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   if (ad_predecessor_requested_count > 0) {
      out.append(", ").append(name);
   } else {
      out.append(name);
   }
   ad_predecessor_requested_count++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_ad_predecessors_requested_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_ad_predecessors_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.format("\n\t{:<36.36} ", ocs::ascii_width("Predecessor Array Jobs:"));
   ad_predecessor_count = 0;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_ad_predecessor(OutputBuffer &out, uint32_t jid) {
   DENTER(TOP_LAYER);
   if (ad_predecessor_count > 0) {
      out.append(", ").format("{}", jid);
   } else {
      out.format("{}", jid);
   }
   ad_predecessor_count++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_ad_predecessors_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_binding_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.format("\n\t{:<36.36} ", ocs::ascii_width("Binding:"));
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_binding_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_binding(OutputBuffer &out, const char *binding) {
   DENTER(TOP_LAYER);
   out.append(binding);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_binding_attribute(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_binding_attribute(OutputBuffer &out, const char *name, uint32_t value) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewPlain::report_job_finished(OutputBuffer &out, u_int jid) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}
