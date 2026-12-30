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

/** @file
 * @brief Base view of `qhost`, and the interface the three output formats implement
 */

#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <climits>
#include <cmath>
#include <cfloat>
#include <format>
#include <string>

#include "uti/sge.h"               // INFINITY_STR
#include "uti/ocs_Bits.h"
#include "uti/sge_hostname.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/ocs_Bootstrap.h"
#include "uti/ocs_FormatText.h"
#include "uti/ocs_string_format.h"

#include "comm/cl_commlib.h"

#include "sgeobj/ocs_PriorityData.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/ocs_PriorityKey.h"
#include "sgeobj/parse.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_eval_expression.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_qinstance_state.h"
#include "sgeobj/sge_qinstance_type.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_str.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_JRE.h"
#include "sgeobj/tom/ocs_tom_QU.h"

#include "sched/sge_complex_schedd.h"
#include "sched/sge_select_queue.h"

#include "qhost/ocs_QHostModelBase.h"
#include "qhost/ocs_QHostViewXML.h"
#include "qhost/ocs_QHostViewPlain.h"
#include "qhost/ocs_QHostViewBase.h"

#include "qstat/ocs_QStatParameter.h"

#include "ocs_QHostViewJSON.h"

/** @brief Build a view for one qhost call
 * @param parameter the call's parameters
 */
ocs::QHostViewBase::QHostViewBase(const QHostParameter &parameter) : ProcedureView(parameter) {
}

/** @brief Render one execution host and everything under it
 *
 * A value the host does not report is shown as "-" in the plain and the XML output, the JSON
 * output leaves it out.
 *
 * @param out buffer to write to
 * @param hep the execution host
 * @param parameter the call's parameters
 * @param model the fetched lists
 * @param report_handler the view whose hooks are called; normally `*this`
 * @return none
 */
void
ocs::QHostViewBase::show_host(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::EH> hep,
                              const QHostParameter &parameter, const QHostModelBase &model,
                              QHostViewBase &report_handler) {
   DENTER(TOP_LAYER);
   char *s, host_print[CL_MAXHOSTNAMELEN+1] = "";
   // one buffer for all values, it keeps its capacity
   std::string rs;
   uint32_t dominant = 0;
   bool ignore_fqdn = ocs::Bootstrap::get_ignore_fqdn();
   const char *host = hep.get<EH_name>();

   /* cut away domain in case of ignore_fqdn */
   sge_strlcpy(host_print, host, CL_MAXHOSTNAMELEN);
   if (ignore_fqdn && (s = strchr(host_print, '.'))) {
      *s = '\0';
   }

   const auto centry_list = model.get_centry_list();
   const auto load_adjustments = model.get_job_load_adjustments();

   // the value of one attribute of this host; neither the global host nor a queue take part
   const auto host_attribute = [&](const char *name) {
      return get_attribute_by_name(ocs::tom::ConstElement<ocs::tom::EH>(), hep, ocs::tom::ConstElement<ocs::tom::QU>(),
                                   name, centry_list, load_adjustments, DISPATCH_TIME_NOW, 0);
   };

   /**
    * @brief The dominant value of an attribute as text, in @p rs, which is cleared first
    * @param lep the attribute (CE)
    * @param dbl_value receives the value as a double, may be nullptr
    * @param uint64_value receives the value as an unsigned integer, may be nullptr
    * @return the text, nullptr for a string attribute without a value, as the sge_dstring buffer form returned
    */
   const auto dominant_value = [&](const ocs::tom::ConstElement<ocs::tom::CE> lep, double *dbl_value,
                                   uint64_t *uint64_value) -> const char * {
      rs.clear();
      return ocs_centry_dominant_value_append(rs, lep, dominant, dbl_value, uint64_value) ? rs.c_str() : nullptr;
   };

   // arch
   char arch_string[80];
   if (const auto lep = host_attribute(LOAD_ATTR_ARCH); lep != nullptr) {
      sge_strlcpy(arch_string, dominant_value(*lep, nullptr, nullptr),
                  sizeof(arch_string));
   } else {
      sge_strlcpy(arch_string, "-", sizeof(arch_string));
   }

   // num_proc
   char num_proc[20];
   uint64_t num_proc_value = 0;
   if (const auto lep = host_attribute(LOAD_ATTR_NUM_PROC); lep != nullptr) {
      const char *np_str = dominant_value(*lep, nullptr, &num_proc_value);
      sge_strlcpy(num_proc, np_str, sizeof(num_proc));
   } else {
      sge_strlcpy(num_proc, "-", sizeof(num_proc));
   }

   // nsoc (sockets)
   char socket[20];
   uint64_t sockets_value = 0;
   if (const auto lep = host_attribute(LOAD_ATTR_SOCKETS); lep != nullptr) {
      const char *socket_str = dominant_value(*lep, nullptr, &sockets_value);
      sge_strlcpy(socket, socket_str, sizeof(socket));
   } else {
      sge_strlcpy(socket, "-", sizeof(socket));
   }

   // nthr (threads)
   char thread[20];
   uint64_t threads_value = 0;
   if (const auto lep = host_attribute(LOAD_ATTR_THREADS); lep != nullptr) {
      const char *threads_str = dominant_value(*lep, nullptr, &threads_value);
      sge_strlcpy(thread, threads_str, sizeof(thread));
   } else {
      sge_strlcpy(thread, "-", sizeof(thread));
   }

   // ncor (cores)
   char core[20];
   uint64_t cores_value = 0;
   if (const auto lep = host_attribute(LOAD_ATTR_CORES); lep != nullptr) {
      const char *cores_str = dominant_value(*lep, nullptr, &cores_value);
      sge_strlcpy(core, cores_str, sizeof(core));
   } else {
      sge_strlcpy(core, "-", sizeof(core));
   }

   // load_avg
   char load_avg[20];
   double load_avg_value = 0.0;
   if (const auto lep = host_attribute("load_avg"); lep != nullptr) {
      const char *load_str = dominant_value(*lep, &load_avg_value, nullptr);
      reformat_double_string(load_avg, sizeof(load_avg), "%.2f%c", load_str);
   } else {
      sge_strlcpy(load_avg, "-", sizeof(load_avg));
   }

   // mem_total
   char mem_total[20];
   uint64_t mem_total_value = 0;
   if (const auto lep = host_attribute("mem_total"); lep != nullptr) {
      const char *mem_total_str = dominant_value(*lep, nullptr, &mem_total_value);
      reformat_double_string(mem_total, sizeof(mem_total), "%.1f%c", mem_total_str);
   } else {
      sge_strlcpy(mem_total, "-", sizeof(mem_total));
   }

   // mem_used
   char mem_used[20];
   uint64_t mem_used_value = 0;
   if (const auto lep = host_attribute("mem_used"); lep != nullptr) {
      const char *mem_used_str = dominant_value(*lep, nullptr, &mem_used_value);
      reformat_double_string(mem_used, sizeof(mem_used), "%.1f%c", mem_used_str);
   } else {
      sge_strlcpy(mem_used, "-", sizeof(mem_used));
   }

   // swap_total
   char swap_total[20];
   uint64_t swap_total_value = 0;
   if (const auto lep = host_attribute("swap_total"); lep != nullptr) {
      const char *swap_total_str = dominant_value(*lep, nullptr, &swap_total_value);
      reformat_double_string(swap_total, sizeof(swap_total), "%.1f%c", swap_total_str);
   } else {
      sge_strlcpy(swap_total, "-", sizeof(swap_total));
   }

   // swap_used
   char swap_used[20];
   uint64_t swap_used_value = 0;
   if (const auto lep = host_attribute("swap_used"); lep != nullptr) {
      const char *swap_used_str = dominant_value(*lep, nullptr, &swap_used_value);
      reformat_double_string(swap_used, sizeof(swap_used), "%.1f%c", swap_used_str);
   } else {
      sge_strlcpy(swap_used, "-", sizeof(swap_used));
   }


   // hostname
   if (typeid(report_handler) == typeid(QHostViewPlain)) {
      report_handler.host_value(out, "{:<23} ", nullptr, host ? host_print : "-");
   }

   // values
   if (typeid(report_handler) == typeid(QHostViewJSON)) {
      // a value the host does not report is "-" in the plain and the XML output, JSON leaves it out
      const auto json_value = [&](const char *name, const char *display, auto value) {
         if (strcmp(display, "-") != 0) {
            report_handler.host_value(out, nullptr, name, value);
         }
      };
      json_value("arch_string", arch_string, static_cast<const char *>(arch_string));
      json_value("num_proc", num_proc, num_proc_value);
      json_value("m_socket", socket, sockets_value);
      json_value("m_core", core, cores_value);
      json_value("m_thread", thread, threads_value);
      json_value("load_avg", load_avg, load_avg_value);
      json_value("mem_total", mem_total, mem_total_value);
      json_value("mem_used", mem_used, mem_used_value);
      json_value("swap_total", swap_total, swap_total_value);
      json_value("swap_used", swap_used, swap_used_value);
   } else {
      // Plain and XML
      report_handler.host_value(out, "{:<13.13} ", "arch_string", arch_string);
      report_handler.host_value(out, "{:>4.4} ", "num_proc", num_proc);
      report_handler.host_value(out, "{:>5.5} ", "m_socket", socket);
      report_handler.host_value(out, "{:>5.5} ", "m_core", core);
      report_handler.host_value(out, "{:>5.5} ", "m_thread", thread);
      report_handler.host_value(out, "{:>6.6} ", "load_avg", load_avg);
      report_handler.host_value(out, "{:>7.7} ", "mem_total", mem_total);
      report_handler.host_value(out, "{:>7.7} ", "mem_used", mem_used);
      report_handler.host_value(out, "{:>7.7} ", "swap_total", swap_total);
      report_handler.host_value(out, "{:>7.7} ", "swap_used", swap_used);
   }

   DRETURN_VOID;
}

/** @brief Render the queues of one host
 *
 * Sets the load and suspend alarm of each queue instance it reports.
 *
 * @param out buffer to write to
 * @param host the execution host
 * @param parameter the call's parameters
 * @param model the fetched lists
 * @param report_handler the view whose hooks are called
 * @return none
 */
void
ocs::QHostViewBase::show_host_queues(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::EH> host,
                                     QHostParameter &parameter, QHostModelBase &model,
                                     QHostViewBase &report_handler) {
   DENTER(TOP_LAYER);
   uint32_t interval;
   const char *ehname = host.get<EH_name>();
   const auto qlp = model.get_queue_list();
   const auto ehl = model.get_exec_host_list();
   const auto cl = model.get_centry_list();
   uint32_t show = parameter.get_show();

   if (!ocs::uti::has_all(show, QHOST_DISPLAY_QUEUES) && !ocs::uti::has_all(show, QHOST_DISPLAY_JOBS)) {
      DRETURN_VOID;
   }

   for (const auto cqueue : qlp) {
      const auto qinstance_list = cqueue.get<CQ_qinstances>();

      if (const auto qep = qinstance_list.find_first<QU_qhostname>(ocs::tom::Host(ehname)); qep != nullptr) {
         const char *qname = qep.get<QU_qname>();

         if (ocs::uti::has_all(show, QHOST_DISPLAY_QUEUES)) {
            report_handler.queue_start(out, "   {:<20} ", qname);

            /*
            ** qtype
            */
            {
               std::string type_string;
               report_handler.queue_value(out, qname, "{:<5.5} ", "qtype_string",
                                          ocs_qinstance_print_qtype_append(type_string, qep, true).c_str());
            }

            // show reserved/used/tota slots
            report_handler.queue_value(out, qname, "{}/", "slots_resv", qinstance_slots_reserved(qep));
            report_handler.queue_value(out, qname, "{}/", "slots_used", qinstance_slots_used(qep));
            report_handler.queue_value(out, qname, "{} ", "slots", qep.get<QU_job_slots>());

            /*
            ** state of queue
            */
            const ocs::tom::ConstList<ocs::tom::CE> load_thresholds = qep.get<QU_load_thresholds>();
            const ocs::tom::ConstList<ocs::tom::CE> suspend_thresholds = qep.get<QU_suspend_thresholds>();
            if (sge_load_alarm(nullptr, 0, qep, load_thresholds, ehl, cl, ocs::tom::ConstList<ocs::tom::CE>(),
                               model.get_job_load_adjustments(), true)) {
               qinstance_state_set_alarm(qep, true);
            }
            parse_ulong_val(nullptr, &interval, CEntry::Type::TIME, qep.get<QU_suspend_interval>());
            if (qep.get<QU_nsuspend>() != 0 && interval != 0
                && sge_load_alarm(nullptr, 0, qep, suspend_thresholds, ehl, cl, ocs::tom::ConstList<ocs::tom::CE>(),
                                  model.get_job_load_adjustments(), false)) {
               qinstance_state_set_suspend_alarm(qep, true);
            }
            report_handler.queue_value(out, qname, "{}", "state_string", ocs_qinstance_state(qep).c_str());

            // Closing tag of CR/LF
            report_handler.queue_end(out);
         }

         /*
         ** tag all jobs, we have only fetched running jobs, so every job
         ** should be visible (necessary for the qstat printing functions)
         */
         if (ocs::uti::has_all(show, QHOST_DISPLAY_JOBS)) {
            uint32_t full_listing = ocs::uti::has_all(show, QHOST_DISPLAY_QUEUES) ?
                                    QSTAT_DISPLAY_FULL : 0;
            full_listing = full_listing | QSTAT_DISPLAY_ALL;
            report_handler.show_jobs_per_queue(out, qep, full_listing, "   ", 10, parameter, model, report_handler);
         }
      }
   }

   DRETURN_VOID;
}


/** @brief Render the resources of one host
 * @param out buffer to write to
 * @param host the execution host
 * @param parameter the call's parameters
 * @param model the fetched lists
 * @param report_handler the view whose hooks are called
 * @return none
 */
void
ocs::QHostViewBase::show_host_resources(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::EH> host,
                                        const QHostParameter &parameter, const QHostModelBase &model,
                                        QHostViewBase &report_handler) {
   DENTER(TOP_LAYER);

   char dom[5];
   // one buffer for all resources, it keeps its capacity
   std::string resource_string;
   uint32_t dominant;
   int first = 1;
   const auto ehl = model.get_exec_host_list();
   const auto cl = model.get_centry_list();
   const auto resl = parameter.get_resource_visible_list();
   uint32_t show = parameter.get_show();

   if (!ocs::uti::has_all(show, QHOST_DISPLAY_RESOURCES)) {
      DRETURN_VOID;
   }
   const auto rlp = host_complexes2scheduler(host, ehl, cl, model.get_job_load_adjustments());
   for (const auto rep : *rlp) {
      if (resl != nullptr) {
         int found = 0;
         for (const auto r1 : resl) {
            if (!strcmp(r1.get<ST_name>(), rep.get<CE_name>()) ||
                !strcmp(r1.get<ST_name>(), rep.get<CE_shortcut>())) {
               found = 1;
               if (first) {
                  first = 0;
                  // @todo when is this shown
                  if (typeid(report_handler) == typeid(ocs::QHostViewPlain)) {
                     out.append('\n');
                     out.append("    Host Resource(s):   ");
                  }
               }
               break;
            }
         }
         if (!found) {
            continue;
         }
      }

      resource_string.clear();

      // get the dominant value of the resource for this host; nullptr for a string resource without a value
      uint64_t uint64_value = 0;
      double double_value = 0.0;
      const char *s = ocs_centry_dominant_value_append(resource_string, rep, dominant, &double_value, &uint64_value)
                         ? resource_string.c_str() : nullptr;

      // find current usage for m_topology
      std::string details;
      if (strcmp(rep.get<CE_name>(), LOAD_ATTR_TOPOLOGY) == 0) {
         details = host_get_topology_in_use(host);
      }

      monitor_dominance(dom, dominant);

      const auto type = static_cast<CEntry::Type>(rep.get<CE_valtype>());
      const bool as_string = type == CEntry::Type::STR || type == CEntry::Type::CSTR || type == CEntry::Type::HOST ||
                             type == CEntry::Type::RESTR || type == CEntry::Type::HOST;
      const bool as_double = type == CEntry::Type::DOUBLE;
      const bool as_bool = type == CEntry::Type::BOOL;
      const char *details_str = details.empty() ? nullptr : details.c_str();
      if (as_string) {
         report_handler.resource_value(out, dom, rep.get<CE_name>(), s, details_str, as_string);
      } else if (as_double) {
         report_handler.resource_value(out, dom, rep.get<CE_name>(), double_value, details_str, as_string);
      } else if (as_bool) {
         report_handler.resource_value(out, dom, rep.get<CE_name>(), uint64_value ? "true" : "false",
                                       details_str, false);
      } else {
         report_handler.resource_value(out, dom, rep.get<CE_name>(), uint64_value, details_str, as_string);
      }
   }

   DRETURN_VOID;
}

/** @brief Re-render a double that was already formatted as text
 *
 * @param new_string receives the result
 * @param result_size size of that buffer
 * @param format the format to apply
 * @param old_string the value as it was formatted before
 * @return nothing; the result is cut to @p result_size (the callers pass 20 bytes, which only a value of
 *         more than 10^16 exabytes exceeds)
 */
void ocs::QHostViewBase::reformat_double_string(char *new_string, const size_t result_size, const char *format,
                                               const char *old_string) {
   DENTER(TOP_LAYER);

   double dval;
   if (parse_ulong_val(&dval, nullptr, CEntry::Type::MEM, old_string)) {
      if (dval == DBL_MAX) {
         sge_strlcpy(new_string, INFINITY_STR, result_size);   // CS-2318: canonical uppercase token
      } else {
         static const char units[] = { '\0', 'K', 'M', 'G', 'T', 'P', 'E' };

         double absval = std::fabs(dval);
         int unit_index = 0;

         while (absval >= 1024.0 && unit_index < 6) {
            dval /= 1024.0;
            absval /= 1024.0;
            ++unit_index;
         }

         std::snprintf(new_string, result_size, format, dval, units[unit_index]);
      }
   } else {
      sge_strlcpy(new_string, "?", result_size);
   }

   DRETURN_VOID;
}


/** @brief Render one job line of `qhost -j`
 *
 * The parameter list is long because the caller has already worked out
 * everything about the job's place in the listing - which slot of which
 * queue, whether the id still has to be printed - and the hook only formats.
 *
 * qhost shows one line per granted slot (the job distribution view) with the
 * columns job-ID, prior, name, user, state, submit/start at, queue (only
 * without `-q`), master and ja-task-ID. The extended, urgency, priority and
 * task columns of the qstat job view, from which this function was taken
 * over, are not offered by qhost (CS-3334).
 *
 * @param out buffer to write to
 * @param job the job
 * @param jatep the array task
 * @param qep the queue instance the task runs in, an empty handle if there is none
 * @param print_jobid whether the job id still has to be printed on this line
 * @param master "MASTER" for the line of the master task, "SLAVE" for every other line
 * @param dyn_task_str the task id, pre-rendered
 * @param full_listing #QSTAT_DISPLAY_ALL, plus #QSTAT_DISPLAY_FULL with `-q`: the jobs are then listed
 *        below their queue instance, so neither the header nor the queue column is printed
 * @param indent leading whitespace for this nesting level
 * @param queue_name_length width of the queue name column
 * @param parameter the call's parameters
 * @param model the fetched lists
 * @param report_handler the view whose hooks are called
 * @return none
 */
void
ocs::QHostViewBase::show_job(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                             const ocs::tom::ConstElement<ocs::tom::JAT> jatep,
                             const ocs::tom::ConstElement<ocs::tom::QU> qep, const bool print_jobid,
                             const char *master, const std::string &dyn_task_str, const uint32_t full_listing,
                             const char *indent, const int queue_name_length, QHostParameter &parameter,
                             QHostModelBase &model, QHostViewBase &report_handler) {
   DENTER(TOP_LAYER);
   char state_string[8];
   const char *queue_name = nullptr;
   std::string queue_name_buffer;
   const uint32_t jid = job.get<JB_job_number>();
   const bool queue_listing = ocs::uti::has_all(full_listing, QSTAT_DISPLAY_FULL);

   if (qep != nullptr) {
      queue_name = ocs_qinstance_name_append(queue_name_buffer, qep).c_str();
   }

   // the header line and the line of dashes below it, both preceded by the indentation
   std::string header;

   if (show_job_header_ && !queue_listing) {
      show_job_header_ = false;

      header += indent;
      header += std::format("{:<10} ", ocs::ascii_width("job-ID"));
      header += std::format("{:<7} ", ocs::ascii_width("prior"));
      header += std::format("{:<10} ", ocs::ascii_width("name"));
      header += std::format("{:<12} ", ocs::ascii_width("user"));
      header += std::format("{:<5} ", ocs::ascii_width("state"));
      header += std::format("{:<19} ", ocs::ascii_width("submit/start at"));

      // dynamic queue length
      const std::string fmt = std::format("{{:<{}.{}}} ", queue_name_length, queue_name_length);
      const auto queue_header = ocs::ascii_width("queue");
      header += std::vformat(fmt, std::make_format_args(queue_header));

      header += std::format("{:<6} ", ocs::ascii_width("master"));
      header += std::format("{:<10} ", ocs::ascii_width("ja-task-ID"));
      header += '\n';

      // print seperator line
      const size_t length_header = header.length() - strlen(indent) - 1;
      header += indent;
      header.append(length_header, '-');
      header += '\n';
   }
   report_handler.job_start(out, header.c_str(), jid);

   // Only Plain: indent
   report_handler.job_value(out, jid, indent, nullptr, nullptr);

   // Only Plain: job number
   // @todo avoid the cast - use template method
   report_handler.job_value(out, jid, "{:>10} ", nullptr, jid, false);

   // per job priority information
   if (typeid(report_handler) == typeid(ocs::QHostViewXML) || print_jobid) {
      report_handler.job_value(out, jid, "{:<7.5f} ", "priority",
                               ocs_priority_key_normalized(ocs_ja_task_get_tickets<JTIX_prio>(jatep)));
   } else {
      report_handler.job_value(out, jid, std::string(7 + 1, ' ').c_str(), nullptr, nullptr);
   }

   // XML: show qinstance name in any case
   if (typeid(report_handler) == typeid(ocs::QHostViewXML)) {
      report_handler.job_value(out, jid, nullptr, "qinstance_name", queue_name);
   }

   // XML and Plain with jobid: show job name, owner
   // or in Plain without jobid: just fill the gap
   if (typeid(report_handler) == typeid(ocs::QHostViewXML) || print_jobid) {
      report_handler.job_value(out, jid, "{:<10.10} ", "job_name", job.get<JB_job_name>());
      report_handler.job_value(out, jid, "{:<12.12} ", "job_owner", job.get<JB_owner>());
   } else {
      report_handler.job_value(out, jid, std::string(10 + 1, ' ').c_str(), nullptr, nullptr);
      report_handler.job_value(out, jid, std::string(12 + 1, ' ').c_str(), nullptr, nullptr);
   }

   /* move status info into state info */
   uint32_t jstate = jatep.get<JAT_state>();
   if (jatep.get<JAT_status>() == JTRANSFERING) {
      jstate = ocs::uti::set_bits(jstate, JTRANSFERING);
      jstate = ocs::uti::clear_bits(jstate, JRUNNING);
   }

   if (job.get<JB_jid_predecessor_list>() || jatep.get<JAT_hold>()) {
      jstate = ocs::uti::set_bits(jstate, JHELD);
   }

   if (jatep.get<JAT_job_restarted>()) {
      jstate = ocs::uti::clear_bits(jstate, JWAITING);
      jstate = ocs::uti::set_bits(jstate, JMIGRATING);
   }

   // XML and Plain with jobid: show job_state
   // or in Plain without jobid: just fill the gap
   if (typeid(report_handler) == typeid(ocs::QHostViewXML) || print_jobid) {
      job_get_state_string(state_string, jstate);
      report_handler.job_value(out, jid, "{:<5.5} ", "job_state", state_string);
   } else {
      report_handler.job_value(out, jid, std::string(6, ' ').c_str(), nullptr, nullptr);
   }

   if (print_jobid) {
      const char *name;
      uint64_t value;
      if (const uint64_t jat_start_time = jatep.get<JAT_start_time>(); jat_start_time != 0) {
         name = "start_time";
         value = jat_start_time;
      } else {
         name = "submit_time";
         value = job.get<JB_submission_time>();
      }
      if (typeid(report_handler) == typeid(QHostViewPlain)) {
         report_handler.job_value(out, jid, "{} ", name, ocs_ctime64_short(value).c_str());
      } else {
         report_handler.job_value(out, jid, "{} ", name, value, true);
      }
   } else {
      report_handler.job_value(out, jid, std::string(20, ' ').c_str(), nullptr, nullptr);
   }

   /* if not full listing we need the queue's name in each line */
   if (!queue_listing) {
      const std::string fmt = std::format("{{:<{}.{}}} ", queue_name_length, queue_name_length);
      report_handler.job_value(out, jid, fmt.c_str(), "queue_name", queue_name);
   }

   // MASTER/SLAVE information, the parallel job distribution
   report_handler.job_value(out, jid, "{:<6.6s} ", "pe_master", master);

   // ja-task-ID
   // If we have an ID for the ja-task, we print it.
   // If not, we print an empty string in the plain output, but nothing in the XML output
   // the caller always writes the task id before, it is never empty
   if (!dyn_task_str.empty() && job_is_array(job)) {
      report_handler.job_value(out, jid, "{:<10.10s} ", "taskid", dyn_task_str.c_str());
   } else if (typeid(report_handler) == typeid(ocs::QHostViewPlain)) {
      report_handler.job_value(out, jid, "{:<10.10s} ", "taskid", std::string(10 + 1, ' ').c_str());
   }

   report_handler.job_end(out);

   DRETURN_VOID;
}

/** @brief Render the jobs running in one queue instance for `qhost -j`
 *
 * Tags the array tasks it finds in the queue instance. Every array task
 * granted to the queue instance gets one line per slot it holds there, plus
 * one for the master task of a parallel job whose PE does not count the
 * job script as first task. Only running and suspended tasks are shown:
 * the hold states of the qstat job filter are not part of #QSTAT_DISPLAY_ALL.
 *
 * @param out buffer to write to
 * @param qep the queue instance
 * @param full_listing #QSTAT_DISPLAY_ALL, plus #QSTAT_DISPLAY_FULL with `-q`, see show_job()
 * @param indent leading whitespace for this nesting level
 * @param queue_name_length width of the queue name column
 * @param parameter the call's parameters
 * @param model the fetched lists
 * @param report_handler the view whose hooks are called
 * @return none
 */
void
ocs::QHostViewBase::show_jobs_per_queue(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::QU> qep,
                                        const uint32_t full_listing, const char *indent,
                                        const int queue_name_length, QHostParameter &parameter,
                                        QHostModelBase &model, QHostViewBase &report_handler) {
   DENTER(TOP_LAYER);

   uint32_t jid = 0;
   uint32_t jataskid = 0;
   // reused for every task
   std::string dyn_task_str;

   const char *qnm = qep.get<QU_full_name>();

   const auto job_list = model.get_job_list();
   const auto pe_list = model.get_pe_list();

   for (const auto jlep : job_list) {
      for (const auto jatep : jlep.get<JB_ja_tasks>()) {
         const uint32_t jstate = jatep.get<JAT_state>();

         if (ocs::uti::has_all(jstate, JSUSPENDED_ON_SUBORDINATE) ||
             ocs::uti::has_all(jstate, JSUSPENDED_ON_SLOTWISE_SUBORDINATE)) {
            jatep.set<JAT_state>(ocs::uti::clear_bits(jstate, JRUNNING));
         }

         const auto gdilep = jatep.get<JAT_granted_destin_identifier_list>().find_first<JG_qname>(qnm);
         if (gdilep == nullptr) {
            continue;
         }

         const uint32_t job_tag = ocs::uti::set_bits(jatep.get<JAT_suitable>(), TAG_FOUND_IT);
         jatep.set<JAT_suitable>(job_tag);
         if (!ocs::uti::has_all(job_tag, TAG_SHOW_IT)) {
            continue;
         }

         const bool master = !strcmp(qnm, jatep.get<JAT_granted_destin_identifier_list>().front().get<JG_qname>());

         int slot_adjust = 0;
         if (master) {
            const char *pe_name;
            ocs::tom::ConstElement<ocs::tom::PE> pe;
            if (((pe_name = jatep.get<JAT_granted_pe>())) &&
                ((pe = pe_list.find_first<PE_name>(pe_name))) && !pe.get<PE_job_is_first_task>()) {
               slot_adjust = 1;
            }
         }

         // job distribution view: one line per slot
         const int lines_to_print = static_cast<int>(gdilep.get<JG_slots>()) + slot_adjust;

         for (int i = 0; i < lines_to_print; i++) {
            const uint32_t old_jid = jid;
            jid = jlep.get<JB_job_number>();
            const uint32_t old_jataskid = jataskid;
            jataskid = jatep.get<JAT_task_number>();
            dyn_task_str.clear();
            ocs::uti::append_number(dyn_task_str, jataskid);
            const bool different = (jid != old_jid) || (jataskid != old_jataskid);

            const uint32_t state = jatep.get<JAT_state>();
            if (ocs::uti::has_all(state, JRUNNING) || ocs::uti::has_all(state, JSUSPENDED) ||
                ocs::uti::has_all(state, JSUSPENDED_ON_THRESHOLD) ||
                ocs::uti::has_all(state, JSUSPENDED_ON_SUBORDINATE) ||
                ocs::uti::has_all(state, JSUSPENDED_ON_SLOTWISE_SUBORDINATE)) {
               report_handler.show_job(out, jlep, jatep, qep, different,
                                       (master && different && (i == 0)) ? "MASTER" : "SLAVE", dyn_task_str,
                                       full_listing, indent, queue_name_length, parameter, model, report_handler);
            }
         }
      }
   }

   DRETURN_VOID;
}

/**
 * @brief The text of a floating point value in the format of its plain column, without the padding
 *
 * XML and JSON show a value of a job with exactly the digits the plain output shows (CS-913).
 *
 * @param format_str the std::format specification of the plain column, e.g. `{:<7.5f} `
 * @param value the value
 * @return the formatted value without leading and trailing blanks
 */
std::string
ocs::QHostViewBase::format_plain_value(const char *format_str, const double value) {
   const std::string text = std::vformat(format_str, std::make_format_args(value));
   const auto first = text.find_first_not_of(' ');
   if (first == std::string::npos) {
      return text;
   }
   const auto last = text.find_last_not_of(' ');
   return text.substr(first, last - first + 1);
}
