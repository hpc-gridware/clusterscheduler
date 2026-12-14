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
 * @brief JSON rendering of plain `qstat`
 */

#include <cerrno>
#include <format>

#include "uti/ocs_Bits.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_PriorityKey.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/parse.h"

#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_CE.h"

#include "qstat/default/ocs_QStatDefaultViewJSON.h"

void ocs::QStatDefaultViewJSON::report_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   out.indent(indent).append("{\n");

   indent++;
   out.indent(indent).append("\"$schema\": \"https://json-schema.org/draft/2020-12/schema\",\n");
   out.indent(indent)
      .append(R"("$id": "https://raw.githubusercontent.com/hpc-gridware/clusterscheduler/master/source/dist/util/resources/json-schemas/v9.2/ocs-qstat-)");
   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      out.append("full");
   } else {
      out.append("reduced");
   }
   out.append(".schema.json\"");

   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_finished(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);

   if (within_running_section) {
      out.append("\n");
      indent--;
      out.indent(indent).append("]");
      first_job = true;
      within_running_section = false;
   }

   out.append("\n");
   indent--;
   out.indent(indent).append("}\n");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_section_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      out.append(",\n").indent(indent).append("\"queues\": [\n");
      indent++;
   }
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_section_finished(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      indent--;
      out.append("\n").indent(indent).append("]");
   }
   DRETURN_VOID;
}

/** @brief Add the summary columns of the queue instance being written
 *
 * As in the XML output, load_avg is left out when the host reports no load value, and arch
 * when the host has not reported its architecture.
 *
 * @param out buffer to write to
 * @param qname the queue instance
 * @param summary the values of the columns
 * @param parameter the call's parameters
 * @return none
 */
void ocs::QStatDefaultViewJSON::report_queue_summary(OutputBuffer &out, const char *qname, queue_summary_t *summary,
                                                     QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   out.append("\n").indent(indent).append("\"name\": ").append(raw2quotedJSON(qname));
   out.append(",\n").indent(indent).append("\"qtype\": ").append(raw2quotedJSON(summary->queue_type));
   out.append(",\n").indent(indent).append("\"slots_used\": ").format("{}", summary->used_slots);
   out.append(",\n").indent(indent).append("\"slots_resv\": ").format("{}", summary->resv_slots);
   out.append(",\n").indent(indent).append("\"slots_total\": ").format("{}", summary->total_slots);
   if (summary->has_load_value && summary->has_load_value_from_object) {
      out.append(",\n").indent(indent).append("\"load_avg\": ").format("{:g}", summary->load_avg);
   }
   if (!summary->arch.empty()) {
      out.append(",\n").indent(indent).append("\"arch\": ").append(raw2quotedJSON(summary->arch));
   }
   out.append(",\n").indent(indent).append("\"state\": ").append(raw2quotedJSON(summary->state));
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_started(OutputBuffer &out, const char *qname, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      within_queue_section = true;
      if (!first_queue) {
         out.append(",\n");
      } else {
         first_queue = false;
      }
      out.indent(indent).append("{");
      indent++;
   }
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_finished(OutputBuffer &out, const char *qname, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      out.append("\n");
      indent--;
      out.indent(indent).append("}");
      within_queue_section = false;
   }
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_load_alarm(OutputBuffer &out, const char *qname, const char *reason) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"load_alarm_reason\": ").append(raw2quotedJSON(reason));
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_suspend_alarm(OutputBuffer &out, const char *qname, const char *reason) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"suspend_alarm_reason\": ").append(raw2quotedJSON(reason));
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_message(OutputBuffer &out, const char *qname, const char *message) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"message\": ").append(raw2quotedJSON(message));
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_resource_started(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   out.append(",\n");
   out.indent(indent).append("\"queue_resources\": {");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_resource_finished(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("}");
   first_sub_object = true;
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
void ocs::QStatDefaultViewJSON::report_queue_resource(OutputBuffer &out,
                                                      const ocs::tom::ConstElement<ocs::tom::CE> resource,
                                                      const char *dom, const char *name, const char *value,
                                                      const char *details) {
   DENTER(TOP_LAYER);
   if (first_sub_object) {
      out.append("\n");
      first_sub_object = false;
   } else {
      out.append(",\n");
   }
   out.indent(indent).append(raw2quotedJSON(name)).append(": ");
   show_resource_as_JSON_type(out, resource);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_jobs_started(OutputBuffer &out, const char *qname,
                                                          QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (within_running_section) {
      DRETURN_VOID;
   }
   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      if (first_queue) {
         out.append("\n");
         first_queue = false;
      } else {
         out.append(",\n");
      }
   } else {
      out.append(",\n");
   }
   out.indent(indent).append("\"jobs_running\": [");
   indent++;
   if (!ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      within_running_section = true;
   }

   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_queue_jobs_finished(OutputBuffer &out, const char *qname,
                                                           QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (within_running_section) {
      DRETURN_VOID;
   }

   out.append("\n");
   indent--;
   out.indent(indent).append("]");
   first_job = true;
   DRETURN_VOID;
}


void ocs::QStatDefaultViewJSON::report_pending_jobs_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (within_running_section) {
      out.append("\n");
      indent--;
      out.indent(indent).append("]");
      first_job = true;
      within_running_section = false;
   }

   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      if (first_queue) {
         out.append("\n");
         first_queue = false;
      } else {
         out.append(",\n");
      }
   } else {
      out.append(",\n");
   }
   out.indent(indent).append("\"jobs_pending\": [");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_pending_jobs_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("\n");
   indent--;
   out.indent(indent).append("]");
   first_job = true;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_finished_jobs_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      if (first_queue) {
         out.append("\n");
         first_queue = false;
      } else {
         out.append(",\n");
      }
   } else {
      out.append(",\n");
   }
   /* CS-1908 U7: renamed from "jobs_finished" — under retention this array
    * contains the ja_tasks currently retained in the finished-history window
    * (not the transient JOBS-WAITING-FOR-ACCOUNTING queue it modeled before). */
   out.indent(indent).append("\"jobs_finished_retained\": [");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_finished_jobs_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("\n");
   indent--;
   out.indent(indent).append("]");
   first_job = true;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_error_jobs_started(OutputBuffer &out, QStatParameter &parameter) {
   DENTER(TOP_LAYER);
   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      if (first_queue) {
         out.append("\n");
         first_queue = false;
      } else {
         out.append(",\n");
      }
   } else {
      out.append(",\n");
   }
   out.indent(indent).append("\"jobs_error\": [");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_error_jobs_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append("\n");
   indent--;
   out.indent(indent).append("]");
   first_job = true;
   DRETURN_VOID;
}

/**
 * @brief A normalized priority value (0.0 - 1.0) with the precision of the plain output (5 decimals, CS-913)
 * @param value the key of the value, see ocs_priority_key_normalized()
 * @return the JSON number
 */
static std::string json_normalized(const double value) {
   return std::format("{:.5f}", value);
}

/**
 * @brief An urgency value or contribution with the precision of the plain output (CS-913)
 *
 * Integral like the plain columns, above OCS_PRIORITY_KEY_URGENCY_FIXED_MAX with 3 significant digits.
 *
 * @param value the key of the value, see ocs_priority_key_urgency()
 * @return the JSON number
 */
static std::string json_urgency(const double value) {
   return value > OCS_PRIORITY_KEY_URGENCY_FIXED_MAX ? std::format("{:.3g}", value) : std::format("{:.0f}", value);
}

/**
 * @brief A share with the precision of the plain output (2 decimals, CS-913)
 * @param value the key of the value, see ocs_priority_key_share()
 * @return the JSON number
 */
static std::string json_share(const double value) {
   return std::format("{:.2f}", value);
}

/**
 * @brief Write one job of the job lists as a JSON object
 *
 * The priority, urgency and ticket values have the precision of the plain output (CS-913).
 *
 * @param out buffer to write to
 * @param jid the job id
 * @param summary the job's values as the controller collected them
 * @param parameter the call's parameters (which columns are shown)
 * @param model the fetched lists, unused
 */
void ocs::QStatDefaultViewJSON::report_job(OutputBuffer &out, const uint32_t jid, job_summary_t *summary,
                                           QStatParameter &parameter, QStatModelBase &model) {
   DENTER(TOP_LAYER);

   const bool show_ext = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_EXTENDED) ? true : false;
   const bool show_urg = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_URGENCY) ? true : false;
   const bool show_pri = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_PRIORITY) ? true : false;
   const bool show_tsk_ext = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_TASKS) ? true : false;
   const bool show_time = !show_ext | show_tsk_ext | show_urg | show_pri;

   if (first_job) {
      out.append("\n");
      first_job = false;
   } else {
      out.append(",\n");
   }

   out.indent(indent).append("{\n");
   indent++;

   out.indent(indent).append("\"job_number\": ").format("{}", jid);
   out.append(",\n").indent(indent).append("\"prio\": ").append(json_normalized(summary->nprior));
   // the same columns as the plain output: ntckts with -ext and -pri, nurg with -urg and -pri
   if (show_ext || show_pri) {
      out.append(",\n").indent(indent).append("\"ntckts\": ").append(json_normalized(summary->ntckts));
   }
   if (show_urg || show_pri) {
      out.append(",\n").indent(indent).append("\"nurg\": ").append(json_normalized(summary->nurg));
   }
   if (show_urg) {
      out.append(",\n").indent(indent).append("\"urg\": ").append(json_urgency(summary->urg));
      out.append(",\n").indent(indent).append("\"rrcontr\": ").append(json_urgency(summary->rrcontr));
      out.append(",\n").indent(indent).append("\"wtcontr\": ").append(json_urgency(summary->wtcontr));
      out.append(",\n").indent(indent).append("\"dlcontr\": ").append(json_urgency(summary->dlcontr));
   }
   if (show_pri) {
      out.append(",\n").indent(indent).append("\"nppri\": ").append(json_normalized(summary->nppri));
      out.append(",\n").indent(indent).append("\"priority\": ").format("{}", summary->priority);
   }
   out.append(",\n").indent(indent).append("\"name\": ").append(raw2quotedJSON(summary->name));
   out.append(",\n").indent(indent).append("\"owner\": ").append(raw2quotedJSON(summary->user));
   if (show_ext) {
      out.append(",\n").indent(indent).append("\"project\": ")
         .append(raw2quotedJSON(summary->project ? summary->project : ""));
      out.append(",\n").indent(indent).append("\"department\": ")
         .append(raw2quotedJSON(summary->department ? summary->department : ""));
   }
   out.append(",\n").indent(indent).append("\"state\": ").append(raw2quotedJSON(summary->state));
   if (show_time) {
      const char *attrib = summary->is_running ? "start_time" : "submission_time";
      const uint64_t timestamp = summary->is_running ? summary->start_time : summary->submit_time;

      out.append(",\n").indent(indent).append(raw2quotedJSON(attrib)).append(": \"");
      show_ISO_8601_timestamp(out, timestamp);
      out.append("\"");
   }
   if (show_urg && summary->deadline > 0) {
      out.append(",\n").indent(indent).append("\"").append("deadline").append("\": \"");
      show_ISO_8601_timestamp(out, summary->deadline);
      out.append("\"");
   }
   if (summary->is_running) {
      out.append(",\n").indent(indent).append("\"queue_name\": ")
         .append(raw2quotedJSON(summary->queue ? summary->queue : ""));
   }
   if (show_ext) {
      if (summary->has_cpu_usage) {
         out.append(",\n").indent(indent).append("\"cpu_usage\": ").format("{}", summary->cpu_usage);
      }
      if (summary->has_mem_usage) {
         out.append(",\n").indent(indent).append("\"mem_usage\": ").format("{:g}", summary->mem_usage);
      }
      if (summary->has_io_usage) {
         out.append(",\n").indent(indent).append("\"io_usage\": ").format("{:g}", summary->io_usage);
      }
      if (summary->is_queue_assigned) {
         out.append(",\n").indent(indent).append("\"tickets\": ").format("{}", summary->tickets);
         out.append(",\n").indent(indent).append("\"override_tickets\": ").format("{}", summary->override_tickets);
         out.append(",\n").indent(indent).append("\"jobshare\": ").append(json_share(summary->share));
         out.append(",\n").indent(indent).append("\"otickets\": ").format("{}", summary->otickets);
         out.append(",\n").indent(indent).append("\"ftickets\": ").format("{}", summary->ftickets);
         out.append(",\n").indent(indent).append("\"stickets\": ").format("{}", summary->stickets);
      }
   }
   if (ocs::uti::has_all(parameter.group_opt_, GROUP_NO_PETASK_GROUPS)) {
      out.append(",\n").indent(indent).append("\"master\": ")
         .append(raw2quotedJSON(summary->master ? summary->master : ""));
   }
   out.append(",\n").indent(indent).append("\"slots\": ").format("{}", summary->slots);
   if (summary->task_id && summary->is_array) {
      out.append(",\n").indent(indent).append("\"tasks\": ").append(raw2quotedJSON(summary->task_id));
   }

   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_job_finished(OutputBuffer &out, u_int jid) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("}");
   DRETURN_VOID;
}


void ocs::QStatDefaultViewJSON::report_requested_pe(OutputBuffer &out, const char *pe_name, const char *pe_range) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"requested_pe\": {");
   indent++;
   out.append("\n").indent(indent).append("\"pe_name\": ").append(raw2quotedJSON(pe_name ? pe_name : ""));
   out.append(",\n").indent(indent).append("\"pe_range\": ").append(raw2quotedJSON(pe_range ? pe_range : ""));
   indent--;
   out.append("\n").indent(indent).append("}");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_granted_pe(OutputBuffer &out, const char *pe_name, const int pe_slots) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"granted_pe\": {");
   indent++;
   out.append("\n").indent(indent).append("\"pe_name\": ").append(raw2quotedJSON(pe_name ? pe_name : ""));
   out.append(",\n").indent(indent).append("\"slots\": ").format("{}", pe_slots);
   indent--;
   out.append("\n").indent(indent).append("}");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_hard_requested_queues_started(OutputBuffer &out, const int scope) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"").append(scope_to_string(scope)).append("_hard_queue\": {");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_hard_requested_queues_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("}");
   first_sub_object = true;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_hard_requested_queue(OutputBuffer &out, int scope, const char *name) {
   DENTER(TOP_LAYER);
   if (first_sub_object) {
      out.append("\n");
      first_sub_object = false;
   } else {
      out.append(",\n");
   }
   out.indent(indent).append(raw2quotedJSON(name));
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_soft_requested_queues_started(OutputBuffer &out, int scope) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"").append(scope_to_string(scope)).append("_soft_queue\": {");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_soft_requested_queues_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("}");
   first_sub_object = true;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_soft_requested_queue(OutputBuffer &out, int scope, const char *name) {
   DENTER(TOP_LAYER);
   if (first_sub_object) {
      out.append("\n");
      first_sub_object = false;
   } else {
      out.append(",\n");
   }
   out.indent(indent).append(raw2quotedJSON(name));
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_hard_resources_started(OutputBuffer &out, const int scope) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"").append(scope_to_string(scope)).append("_hard_request\": [");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_hard_resources_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("]");
   first_sub_object = true;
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
void ocs::QStatDefaultViewJSON::report_hard_resource(OutputBuffer &out, const int scope,
                                                     const ocs::tom::ConstElement<ocs::tom::CE> resource,
                                                     const char *name, const char *value, const double uc) {
   DENTER(TOP_LAYER);
   if (first_sub_object) {
      out.append("\n");
      first_sub_object = false;
   } else {
      out.append(",\n");
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"value\": ");
   show_resource_as_JSON_type(out, resource);
   out.append(",\n");
   out.indent(indent).append("\"utilization_contribution\": ").format("{:g}", uc).append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_default_request_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"").append("default_hard_request\": [");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_default_request_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("]");
   first_sub_object = true;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_default_request(OutputBuffer &out, const char *name, const char *value) {
   DENTER(TOP_LAYER);
   if (first_sub_object) {
      out.append("\n");
      first_sub_object = false;
   } else {
      out.append(",\n");
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   {
      // Emit the value unquoted only if it is a valid JSON number; otherwise
      // quote/escape it. A runtime strtod() sniff would accept inf/nan/hex etc.
      // and corrupt the JSON (CS-2365, CWE-74).
      out.indent(indent).append("\"value\": ");
      if (is_JSON_number(value)) {
         out.append(value);
      } else {
         out.append(raw2quotedJSON(value != nullptr ? value : ""));
      }
      out.append(",\n");
   }
   out.indent(indent).append("\"is_default_request\": ").append("true").append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}


void ocs::QStatDefaultViewJSON::report_soft_resources_started(OutputBuffer &out, int scope) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"").append(scope_to_string(scope)).append("_soft_request\": [");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_soft_resources_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("]");
   first_sub_object = true;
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
void ocs::QStatDefaultViewJSON::report_soft_resource(OutputBuffer &out, const int scope,
                                                     const ocs::tom::ConstElement<ocs::tom::CE> resource,
                                                     const char *name, const char *value, const double uc) {
   DENTER(TOP_LAYER);
   if (first_sub_object) {
      out.append("\n");
      first_sub_object = false;
   } else {
      out.append(",\n");
   }
   out.indent(indent).append("{\n");
   indent++;
   out.indent(indent).append("\"name\": ").append(raw2quotedJSON(name)).append(",\n");
   out.indent(indent).append("\"value\": ");
   show_resource_as_JSON_type(out, resource);
   out.append(",\n");
   out.indent(indent).append("\"utilization_contribution\": ").format("{:g}", uc).append("\n");
   indent--;
   out.indent(indent).append("}");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_predecessors_requested_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"predecessors_requested\": [");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_predecessors_requested_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("]");
   first_sub_object = true;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_predecessor_requested(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   if (first_sub_object) {
      out.append("\n");
      first_sub_object = false;
   } else {
      out.append(",\n");
   }
   out.indent(indent).append(raw2quotedJSON(name));
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_binding_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"requested_binding\": {");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_binding_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("}");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_binding(OutputBuffer &out, const char *binding) {
   DENTER(TOP_LAYER);
   // not implemented because parameters are shown individually
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_binding_attribute(OutputBuffer &out, const char *name, const char *value) {
   out.append(",\n").indent(indent).append("\"").append(name).append("\": ").append(raw2quotedJSON(value));
}

void ocs::QStatDefaultViewJSON::report_binding_attribute(OutputBuffer &out, const char *name, const uint32_t value) {
   out.append(",\n").indent(indent).append("\"").append(name).append("\": ").format("{}", value);
}


void ocs::QStatDefaultViewJSON::report_predecessors_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"predecessors\": {");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_predecessors_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("}");
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_predecessor(OutputBuffer &out, const uint32_t jid) {
   DENTER(TOP_LAYER);
   if (first_sub_object) {
      out.append("\n");
      first_sub_object = false;
   } else {
      out.append(",\n");
   }
   out.indent(indent).format("{}", jid);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_ad_predecessors_requested_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"ad_predecessors_requested\": [");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_ad_predecessors_requested_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("]");
   first_sub_object = true;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_ad_predecessor_requested(OutputBuffer &out, const char *name) {
   DENTER(TOP_LAYER);
   if (first_sub_object) {
      out.append("\n");
      first_sub_object = false;
   } else {
      out.append(",\n");
   }
   out.indent(indent).append(raw2quotedJSON(name));
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_ad_predecessors_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   out.append(",\n").indent(indent).append("\"ad_predecessors_requested\": [");
   indent++;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_ad_predecessors_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   indent--;
   out.append("\n").indent(indent).append("]");
   first_sub_object = true;
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_ad_predecessor(OutputBuffer &out, uint32_t jid) {
   DENTER(TOP_LAYER);
   if (first_sub_object) {
      out.append("\n");
      first_sub_object = false;
   } else {
      out.append(",\n");
   }
   out.indent(indent).format("{}", jid);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_sub_tasks_started(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

void ocs::QStatDefaultViewJSON::report_sub_tasks_finished(OutputBuffer &out) {
   DENTER(TOP_LAYER);
   DRETURN_VOID;
}

/** @brief Add the columns of a sub task to the job row being written
 * @param out buffer to write to
 * @param summary the values of the task's columns
 * @return none
 */
void ocs::QStatDefaultViewJSON::report_sub_task(OutputBuffer &out, task_summary_t *summary) {
   DENTER(TOP_LAYER);
   if (summary->task_id) {
      out.append(",\n").indent(indent).append("\"task_id\": ").append(raw2quotedJSON(summary->task_id));
   }
   if (summary->state) {
      out.append(",\n").indent(indent).append("\"task_state\": ").append(raw2quotedJSON(summary->state));
   }
   if (summary->has_cpu_usage) {
      out.append(",\n").indent(indent).append("\"cpu_usage\": ").format("{:g}", summary->cpu_usage);
   }
   if (summary->has_mem_usage) {
      out.append(",\n").indent(indent).append("\"mem_usage\": ").format("{:g}", summary->mem_usage);
   }
   if (summary->has_io_usage) {
      out.append(",\n").indent(indent).append("\"io_usage\": ").format("{:g}", summary->io_usage);
   }
   if (summary->has_exit_status) {
      out.append(",\n").indent(indent).append("\"stat\": ").format("{}", summary->exit_status);
   }
   DRETURN_VOID;
}

void
ocs::QStatDefaultViewJSON::report_additional_info(OutputBuffer &out, job_additional_info_t name, const char *value) {
   DENTER(TOP_LAYER);
   // no need to show this again.
   DRETURN_VOID;
}
