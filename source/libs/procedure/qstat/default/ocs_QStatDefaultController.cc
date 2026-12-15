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
 * @brief Controller of plain `qstat`: runs the request and drives the view
 */

#include <limits>
#include <string>

#include "uti/ocs_Bits.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_log.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge.h"

#include "sgeobj/ocs_PriorityData.h"
#include "sgeobj/ocs_BindingIo.h"
#include "sgeobj/ocs_Job.h"
#include "sgeobj/ocs_PriorityKey.h"
#include "sgeobj/parse.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_qinstance_type.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_usage.h"
#include "sgeobj/ocs_BindingInstance.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_BN.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_JRE.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_PET.h"
#include "sgeobj/tom/ocs_tom_QIM.h"
#include "sgeobj/tom/ocs_tom_QR.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "sgeobj/tom/ocs_tom_UA.h"

#include "sched/load_correction.h"
#include "sched/sge_complex_schedd.h"
#include "sched/sge_job_schedd.h"
#include "sched/sge_select_queue.h"
#include "sched/sge_urgency.h"

#include "qstat/default/ocs_QStatDefaultController.h"
#include "sched/sge_resource_utilization.h"

/** @brief Drop the tasks that were already reported with their queue
 *
 * What is left are the tasks that wait for a queue.
 *
 * @param job_list the jobs, whose tasks tagged #TAG_FOUND_IT are freed
 * @return none
 */
void ocs::QStatDefaultController::remove_tagged_jobs(const ocs::tom::List<ocs::tom::JB> job_list) {
   DENTER(TOP_LAYER);

   for (const auto jep : job_list) {
      const auto task_list = jep.get<JB_ja_tasks>();
      auto jatep = task_list.front();
      while (jatep != nullptr) {
         const auto tmp_jatep = jatep.next();
         if (ocs::uti::has_all(jatep.get<JAT_suitable>(), TAG_FOUND_IT)) {
            task_list.erase(jatep);
         }
         jatep = tmp_jatep;
      }
   }

   DRETURN_VOID;
}

/** @brief Report the queue instances, each followed by the jobs running in it
 *
 * Without queues in the listing only the running jobs are reported.
 *
 * @param out buffer to write to
 * @param parameter the parsed parameters
 * @param model the fetched lists
 * @param view the view for the requested output format
 * @return none
 */
void
ocs::QStatDefaultController::process_queues_with_its_jobs(OutputBuffer &out, QStatParameter &parameter,
                                                          QStatModelBase &model, QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);

   /* no need to iterate through queues if queues are not printed */
   if (!parameter.need_queues_) {
      process_jobs_in_queue(out, nullptr, true, parameter, model, view);
      DRETURN_VOID;
   }

   // handle running jobs of a queue
   for (const auto qep : model.get_qinstance_list()) {

      const char* queue_name = qep.get<QU_full_name>();

      // here we have the queue
      if (ocs::uti::has_all(qep.get<QU_tag>(), TAG_SHOW_IT)) {
         if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_NOEMPTYQ) && !qinstance_slots_used(qep)) {
            continue;
         }

         view.report_queue_started(out, queue_name, parameter);

         process_queue(out, qep, parameter, model, view);
         process_jobs_in_queue(out, qep, true, parameter, model, view);

         view.report_queue_finished(out, queue_name, parameter);
      }
   }

   DRETURN_VOID;
}

/** @brief Report the resource requests of one scope of a job
 * @param out buffer to write to
 * @param cel the requests, nothing is reported for an empty one
 * @param centry_list the complex entries, for the urgency contribution
 * @param slots the slots the job requests
 * @param scope which request scope the requests belong to: global, master or slave
 * @param is_hard_resource true for the hard requests, false for the soft ones
 * @param view the view for the requested output format
 * @return none
 */
void
ocs::QStatDefaultController::process_resources(OutputBuffer &out, const ocs::tom::ConstList<ocs::tom::CE> cel,
                                               const ocs::tom::ConstList<ocs::tom::CE> centry_list, const int slots,
                                               const int scope, const bool is_hard_resource,
                                               QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);

   if (cel.empty()) {
       DRETURN_VOID;
   }

   if (is_hard_resource) {
      view.report_hard_resources_started(out, scope);
   } else {
      view.report_soft_resources_started(out, scope);
   }

   /* walk through complex entries */
   for (const auto ce : cel) {
      double uc{0.0};
      const char *name = ce.get<CE_name>();
      // by name or by shortcut
      if (const auto centry = ocs::tom::ConstElement<ocs::tom::CE>::from_typed(centry_list_locate(centry_list, name));
          centry != nullptr) {
         uc = centry_urgency_contribution(slots, name, ce.get<CE_doubleval>(), centry);
      }

      const char *s = ce.get<CE_stringval>();
      if (is_hard_resource) {
         view.report_hard_resource(out, scope, ce, name, s, uc);
      } else {
         view.report_soft_resource(out, scope, ce, name, s, uc);
      }
   }
   if (is_hard_resource) {
      view.report_hard_resources_finished(out);
   } else {
      view.report_soft_resources_finished(out);
   }
   DRETURN_VOID;
}

/** @brief Report the jobs running in one queue instance, or all running jobs
 *
 * Every task found is tagged #TAG_FOUND_IT, so that it is not reported again
 * as pending. Line counts derived from the granted slots are computed without
 * signed overflow (CS-2367).
 *
 * @param out buffer to write to
 * @param queue the queue instance, or an empty handle for the running jobs of all queues
 * @param print_jobs_of_queue whether the jobs are printed or only tagged
 * @param parameter the parsed parameters
 * @param model the fetched lists
 * @param view the view for the requested output format
 * @return none
 */
void
ocs::QStatDefaultController::process_jobs_in_queue(OutputBuffer &out, const ocs::tom::Element<ocs::tom::QU> queue,
                                                   const bool print_jobs_of_queue, QStatParameter &parameter,
                                                   QStatModelBase &model, QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);
   uint32_t jid = 0, old_jid;
   uint32_t jataskid = 0, old_jataskid;
   const char *qnm = queue ? queue.get<QU_full_name>() : nullptr;
   // reused for every task
   std::string dyn_task_str;
   bool started = false;

   for (const auto jlep : model.get_job_list()) {
      int master, i;

      for (const auto jatep : jlep.get<JB_ja_tasks>()) {
         uint32_t jstate = jatep.get<JAT_state>();

         if (ocs::uti::has_all(jstate, JSUSPENDED_ON_SUBORDINATE) ||
             ocs::uti::has_all(jstate, JSUSPENDED_ON_SLOTWISE_SUBORDINATE)) {
            jatep.set<JAT_state>(ocs::uti::clear_bits(jstate, JRUNNING));
         }

         ocs::tom::ConstElement<ocs::tom::JG> old_gdilep;
         for (const auto gdilep : jatep.get<JAT_granted_destin_identifier_list>()) {

            if (!queue || !strcmp(gdilep.get<JG_qname>(), qnm)) {
               int slot_adjust = 0;
               int lines_to_print;
               int slots_per_line = 0;
               const u_long raw_slots = gdilep.get<JG_slots>();
               int slots_in_queue = raw_slots > static_cast<u_long>(std::numeric_limits<int>::max())
                                    ? std::numeric_limits<int>::max()
                                    : static_cast<int>(raw_slots);

               if (!queue)
                  qnm = gdilep.get<JG_qname>();

               uint32_t job_tag = jatep.get<JAT_suitable>();
               job_tag = ocs::uti::set_bits(job_tag, TAG_FOUND_IT);
               jatep.set<JAT_suitable>(job_tag);

               master = !strcmp(qnm,
                     jatep.get<JAT_granted_destin_identifier_list>().front().get<JG_qname>());

               if (master) {
                  const char *pe_name;
                  ocs::tom::ConstElement<ocs::tom::PE> pe;
                  if (((pe_name=jatep.get<JAT_granted_pe>())) &&
                      ((pe=model.get_pe_list().find_first<PE_name>(pe_name))) &&
                      !pe.get<PE_job_is_first_task>())

                      slot_adjust = 1;
               }

               /* job distribution view ? */
               if (!ocs::uti::has_all(parameter.group_opt_, GROUP_NO_PETASK_GROUPS)) {
                  /* no - condensed ouput format */
                  if (!master && !ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
                     /* skip all slave outputs except in full display mode */
                     continue;
                  }

                  /* print only on line per job for this queue */
                  lines_to_print = 1;

                  /* always only show the number of job slots represented by the line */
                  if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
                     slots_per_line = slots_in_queue;
                  } else {
                     slots_per_line = sge_granted_slots(jatep.get<JAT_granted_destin_identifier_list>());
                  }

               } else {
                  /* yes */
                  // saturating add: slots_in_queue is already clamped to INT_MAX,
                  // so a plain + slot_adjust could overflow (UB) (CS-2367, CWE-190)
                  lines_to_print = ProcedureView::add_saturating_int(slots_in_queue, slot_adjust);
                  slots_per_line = 1;
               }

               for (i=0; i<lines_to_print ;i++) {
                  bool print_jobid = false;
                  bool print_it = false;
                  int different;

                  old_jid = jid;
                  jid = jlep.get<JB_job_number>();
                  old_jataskid = jataskid;
                  jataskid = jatep.get<JAT_task_number>();

                  different = (jid != old_jid) || (jataskid != old_jataskid) || (gdilep != old_gdilep);
                  old_gdilep = gdilep;

                  if (different) {
                     print_jobid = true;
                  } else {
                     if (!ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_RUNNING)) {
                        print_jobid = ((master && (i==0)) ? true : false);
                     } else {
                        print_jobid = false;
                     }
                  }

                  if (parameter.get_user_list().empty() ||
                     (!parameter.get_user_list().empty() &&
                      ocs::uti::has_all(jatep.get<JAT_suitable>(), TAG_SELECT_IT))) {
                     if (print_jobs_of_queue && ocs::uti::has_all(job_tag, TAG_SHOW_IT)) {
                        const uint32_t state = jatep.get<JAT_state>();
                        const uint32_t hold = jatep.get<JAT_hold>();
                        if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_RUNNING) &&
                            ocs::uti::has_all(state, JRUNNING)) {
                           print_it = true;
                        } else if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_SUSPENDED) &&
                           (ocs::uti::has_all(state, JSUSPENDED) || ocs::uti::has_all(state, JSUSPENDED_ON_THRESHOLD) ||
                           ocs::uti::has_all(state, JSUSPENDED_ON_SUBORDINATE) ||
                           ocs::uti::has_all(state, JSUSPENDED_ON_SLOTWISE_SUBORDINATE))) {
                           print_it = true;
                        } else if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_USERHOLD) &&
                                   ocs::uti::has_all(hold, MINUS_H_TGT_USER)) {
                           print_it = true;
                        } else if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_OPERATORHOLD) &&
                                   ocs::uti::has_all(hold, MINUS_H_TGT_OPERATOR)) {
                           print_it = true;
                        } else if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_SYSTEMHOLD) &&
                                   ocs::uti::has_all(hold, MINUS_H_TGT_SYSTEM)) {
                           print_it = true;
                        } else if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_JOBARRAYHOLD) &&
                                   ocs::uti::has_all(hold, MINUS_H_TGT_JA_AD)) {
                           print_it = true;
                        } else {
                           print_it = false;
                        }
                        if (print_it) {
                           if (!started) {
                              view.report_queue_jobs_started(out, qnm, parameter);
                              started = true;
                           }

                           dyn_task_str.clear();
                           ocs::uti::append_number(dyn_task_str, jataskid);
                           process_job(out, jlep, jatep, queue, gdilep, print_jobid,
                                       (master && different && (i==0))?"MASTER":"SLAVE", dyn_task_str,
                                       ProcedureView::add_saturating_int(slots_in_queue, slot_adjust), i,
                                       slots_per_line, parameter, model, view);
                        }
                     }
                  }
               }
            }
         }
      }
   }

   if (parameter.get_output_format() != ProcedureParameter::OutputFormat::JSON && !started) {
      view.report_queue_jobs_started(out, qnm, parameter);
      started = true;
   }

   if (started) {
      view.report_queue_jobs_finished(out, qnm, parameter);
   }

   DRETURN_VOID;
}

/** @brief Report one line of a job: one task, or a group of tasks in the same state
 *
 * The summary columns come first, then, as requested, the sub-tasks and the
 * additional information of `-r`.
 *
 * @param out buffer to write to
 * @param job the job
 * @param jatep the task, or the first task of the group
 * @param qep the queue instance the line belongs to, an empty handle for a waiting job
 * @param gdil_ep the granted destination of the line, an empty handle for a waiting job
 * @param print_jobid whether the line starts with the job id
 * @param master `MASTER` or `SLAVE` for the job distribution view, nullptr otherwise
 * @param dyn_task_str the task id or task id range shown for an array job; empty for none
 * @param slots the slots of the job in the queue instance
 * @param slot which of those slots the line stands for
 * @param slots_per_line the slots one line stands for, 0 for the slots the job requests
 * @param parameter the parsed parameters
 * @param model the fetched lists
 * @param view the view for the requested output format
 * @return none
 */
void ocs::QStatDefaultController::process_job(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                              const ocs::tom::ConstElement<ocs::tom::JAT> jatep,
                                              const ocs::tom::ConstElement<ocs::tom::QU> qep,
                                              const ocs::tom::ConstElement<ocs::tom::JG> gdil_ep,
                                              const bool print_jobid, const char *master,
                                              const std::string &dyn_task_str,
                                              const int slots, const int slot, const int slots_per_line,
                                              QStatParameter &parameter, QStatModelBase &model,
                                              QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);
   uint32_t jstate;
   ocs::tom::ConstList<ocs::tom::QR> ql;
   QStatDefaultViewBase::job_summary_t summary{};

   summary.print_jobid = print_jobid;

   if (gdil_ep) {
      summary.queue = gdil_ep.get<JG_qname>();
   }

   const bool sge_ext = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_EXTENDED) ? true : false;
   const bool tsk_ext = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_TASKS) ? true : false;
   const bool sge_urg = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_URGENCY) ? true : false;
   const bool sge_pri = ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_PRIORITY) ? true : false;
   const bool sge_time = !sge_ext | tsk_ext | sge_urg | sge_pri;

   // the views format the visible value (key) of the priority values, so all formats show the same (CS-913)
   summary.nprior = ocs_priority_key_normalized(ocs_ja_task_get_tickets<JTIX_prio>(jatep));
   if (sge_pri || sge_urg) {
      summary.nurg = ocs_priority_key_normalized(ocs_job_get_urgency<JUR_nurg>(job));
   }
   if (sge_pri) {
      summary.nppri = ocs_priority_key_normalized(job.get<JB_nppri>());
   }
   if (sge_pri || sge_ext) {
      summary.ntckts = ocs_priority_key_normalized(ocs_ja_task_get_tickets<JTIX_ntix>(jatep));
   }
   if (sge_urg) {
      summary.urg = ocs_priority_key_urgency(ocs_job_get_urgency<JUR_urg>(job));
      summary.rrcontr = ocs_priority_key_urgency(ocs_job_get_urgency<JUR_rrcontr>(job));
      summary.wtcontr = ocs_priority_key_urgency(ocs_job_get_urgency<JUR_wtcontr>(job));
      summary.dlcontr = ocs_priority_key_urgency(ocs_job_get_urgency<JUR_dlcontr>(job));
   }
   if (sge_pri) {
      summary.priority = static_cast<int>(job.get<JB_priority>()) - BASE_PRIORITY;
   }
   summary.name = job.get<JB_job_name>();
   summary.user = job.get<JB_owner>();
   if (sge_ext) {
      summary.project = job.get<JB_project>();
      summary.department = job.get<JB_department>();
   }

   /* CS-1908: reuse the shared status-into-state combiner so the state
    * character reflects JAT_status transitions (JRUNNING, JTRANSFERING,
    * JFINISHED) plus the JAT_hold / JB_jid_predecessor / JAT_job_restarted
    * overlays. Under retention, JAT_status == JFINISHED yields
    * JFINISHED_DISPLAY -> FINISHED_SYM ('f'), matching the `-s f` filter
    * letter and distinct from the pre-retention transient 'x' (JEXITING).
    * Also picks up the JSUSPENDED handling the inlined logic was missing. */
   jstate = jatask_combine_state_and_status_for_output(job, jatep);

   job_get_state_string(summary.state, jstate);
   if (sge_time) {
      summary.submit_time = job.get<JB_submission_time>();
      summary.start_time = jatep.get<JAT_start_time>();
   }

   if (jatep.get<JAT_status>()==JRUNNING || jatep.get<JAT_status>()==JTRANSFERING) {
      summary.is_running = true;
   } else {
      summary.is_running = false;
   }

   if (sge_urg) {
      summary.deadline = job.get<JB_deadline>();
   }

   if (sge_ext) {
      ocs::tom::ConstElement<ocs::tom::UA> up;
      ocs::tom::ConstElement<ocs::tom::PE> pe;
      ocs::tom::ListPtr<ocs::tom::UA> job_usage_list;
      const char *pe_name;
      bool sum_pe_tasks = false;

      if (master == nullptr || strcmp(master, "MASTER") == 0) {
         if (!ocs::uti::has_all(parameter.group_opt_, GROUP_NO_PETASK_GROUPS)) {
            sum_pe_tasks = true;
         }
         job_usage_list = jatep.get<JAT_scaled_usage_list>().clone();
      } else {
         job_usage_list = ocs::tom::ListPtr<ocs::tom::UA>::create("");
      }

      /* sum pe-task usage based on queue slots */
      if (job_usage_list) {
         int subtask_ndx=1;
         for (ocs::tom::ConstElement<ocs::tom::PET> task : jatep.get<JAT_task_list>()) {
            ocs::tom::Element<ocs::tom::UA> dst;
            ocs::tom::ConstElement<ocs::tom::JG> ep;
            const char *qname;

            if (sum_pe_tasks ||
                (summary.queue &&
                 ((ep=task.get<PET_granted_destin_identifier_list>().front())) &&
                 ((qname=ep.get<JG_qname>())) &&
                 !strcmp(qname, summary.queue) && ((subtask_ndx++%slots)==slot))) {
               for (const auto src : task.get<PET_scaled_usage>()) {
                  if ((dst=job_usage_list->find_first<UA_name>(src.get<UA_name>())))
                     dst.set<UA_value>(dst.get<UA_value>() + src.get<UA_value>());
                  else
                     job_usage_list->push_back(src.clone());
               }
            }
         }
      }


      /* scaled cpu usage */
      if (!(up = job_usage_list->find_first<UA_name>(USAGE_ATTR_CPU))) {
         summary.has_cpu_usage = false;
      } else {
         summary.has_cpu_usage = true;
         summary.cpu_usage = up.get<UA_value>();
      }
      /* scaled mem usage */
      if (!(up = job_usage_list->find_first<UA_name>(USAGE_ATTR_MEM))) {
         summary.has_mem_usage = false;
      } else {
         summary.has_mem_usage = true;
         summary.mem_usage = up.get<UA_value>();
      }
      /* scaled io usage */
      if (!(up = job_usage_list->find_first<UA_name>(USAGE_ATTR_IO))) {
         summary.has_io_usage = false;
      } else {
         summary.has_io_usage = true;
         summary.io_usage = up.get<UA_value>();
      }

      /* get tickets for job/slot */

      summary.override_tickets = job.get<JB_override_tickets>();
      summary.share = ocs_priority_key_share(ocs_ja_task_get_tickets<JTIX_share>(jatep));
      if (sge_ext) {
         summary.is_queue_assigned = false;
      } else {
         if (jatep.get<JAT_granted_destin_identifier_list>() != nullptr) {
            summary.is_queue_assigned = true;
         } else {
            summary.is_queue_assigned = false;
         }
      }

      /* braces needed to suppress compiler warnings */
      if ((pe_name=jatep.get<JAT_granted_pe>()) &&
           (pe=model.get_pe_list().find_first<PE_name>(pe_name)) &&
           pe.get<PE_control_slaves>() && slots) {
         // the tickets of the granted queue instance (JG_tickets); 0 without the sub-object (CS-3330)
         const double queue_tix = ocs_granted_queue_get_tickets<JTIX_tix>(gdil_ep);
         const double queue_otickets = ocs_granted_queue_get_tickets<JTIX_oticket>(gdil_ep);
         const double queue_ftickets = ocs_granted_queue_get_tickets<JTIX_fticket>(gdil_ep);
         const double queue_stickets = ocs_granted_queue_get_tickets<JTIX_sticket>(gdil_ep);
         if (slot == 0) {
            summary.tickets = static_cast<u_long>(ocs_priority_key_tickets(queue_tix));
            summary.otickets = static_cast<u_long>(ocs_priority_key_tickets(queue_otickets));
            summary.ftickets = static_cast<u_long>(ocs_priority_key_tickets(queue_ftickets));
            summary.stickets = static_cast<u_long>(ocs_priority_key_tickets(queue_stickets));
         }
         else {
            if (slots) {
               summary.tickets = static_cast<u_long>(ocs_priority_key_tickets(queue_tix / slots));
               summary.otickets = static_cast<u_long>(ocs_priority_key_tickets(queue_otickets / slots));
               summary.ftickets = static_cast<u_long>(ocs_priority_key_tickets(queue_ftickets / slots));
               summary.stickets = static_cast<u_long>(ocs_priority_key_tickets(queue_stickets / slots));
            }
            else {
               summary.tickets = summary.otickets = summary.ftickets = summary.stickets = 0;
            }
         }
      }
      else {
         summary.tickets = static_cast<u_long>(ocs_priority_key_tickets(ocs_ja_task_get_tickets<JTIX_tix>(jatep)));
         summary.otickets = static_cast<u_long>(ocs_priority_key_tickets(ocs_ja_task_get_tickets<JTIX_oticket>(jatep)));
         summary.ftickets = static_cast<u_long>(ocs_priority_key_tickets(ocs_ja_task_get_tickets<JTIX_fticket>(jatep)));
         summary.stickets = static_cast<u_long>(ocs_priority_key_tickets(ocs_ja_task_get_tickets<JTIX_sticket>(jatep)));
      }

   }

   summary.master = master;
   if (slots_per_line == 0) {
      summary.slots = sge_job_slot_request(job, model.get_pe_list());
   } else {
      summary.slots = slots_per_line;
   }

   summary.is_array = job_is_array(job);

   if (summary.is_array) {
      // an empty text is passed as nullptr, as the untouched sge_dstring buffer gave it (a hold id list without ids)
      summary.task_id = dyn_task_str.empty() ? nullptr : dyn_task_str.c_str();
   } else {
      summary.task_id = nullptr;
   }

   view.report_job(out, job.get<JB_job_number>(), &summary, parameter, model);

   if (tsk_ext) {
      ocs::tom::ConstList<ocs::tom::PET> task_list = jatep.get<JAT_task_list>();
      ocs::tom::ConstElement<ocs::tom::JG> ep;
      const char *qname;
      int subtask_ndx=1;
      bool close_tasks{false};

      /* print master sub-task belonging to this queue */
      if (!slot && task_list && summary.queue &&
          ((ep=jatep.get<JAT_granted_destin_identifier_list>().front())) &&
          ((qname=ep.get<JG_qname>())) &&
          !strcmp(qname, summary.queue)) {

         if (!close_tasks) {
            view.report_sub_tasks_started(out);
            close_tasks = true;
         }

         process_subtask(out, job, jatep, nullptr, view);
      }

      /* print sub-tasks belonging to this queue */
      for (const auto task : task_list) {
         if (!slots || (summary.queue &&
              ((ep=task.get<PET_granted_destin_identifier_list>().front())) &&
              ((qname=ep.get<JG_qname>())) &&
              !strcmp(qname, summary.queue) && ((subtask_ndx++%slots)==slot))) {
            if (!close_tasks) {
               view.report_sub_tasks_started(out);
               close_tasks = true;
            }
            process_subtask(out, job, jatep, task, view);
         }
      }

      if (close_tasks) {
         view.report_sub_tasks_finished(out);
      }
   }

   /* print additional job info if requested */
   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_RESOURCES)) {

      view.report_additional_info(out, QStatDefaultViewBase::FULL_JOB_NAME, job.get<JB_job_name>());
      if (summary.queue) {
         view.report_additional_info(out, QStatDefaultViewBase::MASTER_QUEUE, summary.queue);
      }

      if (job.get<JB_pe>()) {
         view.report_requested_pe(out, job.get<JB_pe>(),
                                  ocs_range_list_text(job.get<JB_pe_range>(), true, false, false).c_str());
      }

      if (jatep.get<JAT_granted_pe>()) {
         uint32_t pe_slots = 0;
         for (const auto l_gdil_ep : jatep.get<JAT_granted_destin_identifier_list>()) {
            pe_slots += l_gdil_ep.get<JG_slots>();
         }

         view.report_granted_pe(out, jatep.get<JAT_granted_pe>(), pe_slots);
      }
      if (job.get<JB_checkpoint_name>()) {
         view.report_additional_info(out, QStatDefaultViewBase::CHECKPOINT_ENV, job.get<JB_checkpoint_name>());
      }

      /* Handle the Hard Resources (global, master, slave) */
      for (const uint32_t scope : {JRS_SCOPE_GLOBAL, JRS_SCOPE_MASTER, JRS_SCOPE_SLAVE}) {
         const auto hard_resources =
            ocs::tom::ConstList<ocs::tom::CE>::from_typed(job_get_hard_resource_list(job, scope));
         process_resources(out, hard_resources, model.get_centry_list(), sge_job_slot_request(job, model.get_pe_list()),
                           static_cast<int>(scope), true, view);
      }

      /* display default requests if necessary */
      {
         const char *name;
         ocs::tom::ConstElement<ocs::tom::EH> hep;
         bool first_default_request{true};

         const auto attributes = queue_complexes2scheduler(qep, model.get_exechost_list(), model.get_centry_list(),
                                                           model.get_job_load_adjustments());
         for (const auto ce : *attributes) {
            name = ce.get<CE_name>();
            if (!ce.get<CE_consumable>() || !strcmp(name, "slots") ||
                job_get_request(job, name)) {
               continue;
            }

            // CS-459: parsed once by qmaster, 0 if the default does not parse
            if (ce.get<CE_default_doubleval>() == 0.0) {
               continue;
            }

            /* For pending jobs (no queue/no exec host) we may print default request only
               if the consumable is specified in the global host. For running we print it
               if the resource is managed at this node/queue */
            if ((qep && qep.get<QU_consumable_config_list>().find_first<CE_name>(name)) ||
                (qep && (hep=ocs::tom::ConstElement<ocs::tom::EH>::from_typed(
                            host_list_locate(model.get_exechost_list(), qep.get<QU_qhostname>()))) &&
                 hep.get<EH_consumable_config_list>().find_first<CE_name>(name)) ||
                  ((hep=ocs::tom::ConstElement<ocs::tom::EH>::from_typed(
                       host_list_locate(model.get_exechost_list(), SGE_GLOBAL_NAME))) &&
                  hep.get<EH_consumable_config_list>().find_first<CE_name>(name))) {
               if (first_default_request) {
                  view.report_default_request_started(out);
                  first_default_request = false;
               }
               view.report_default_request(out, name, ce.get<CE_defaultval>());
            }
         }
         if (!first_default_request) {
            view.report_default_request_finished(out);
         }
      }

      /* Handle the Soft Resources */
      process_resources(out, ocs::tom::ConstList<ocs::tom::CE>::from_typed(job_get_soft_resource_list(job)),
                        model.get_centry_list(), sge_job_slot_request(job, model.get_pe_list()), JRS_SCOPE_GLOBAL,
                        false, view);

      {
         ql = ocs::tom::ConstList<ocs::tom::QR>::from_typed(job_get_hard_queue_list(job, JRS_SCOPE_GLOBAL));
         if (!ql.empty()) {
            view.report_hard_requested_queues_started(out, JRS_SCOPE_GLOBAL);
            for (const auto qrep : ql) {
               view.report_hard_requested_queue(out, JRS_SCOPE_GLOBAL, qrep.get<QR_name>());
            }
            view.report_hard_requested_queues_finished(out);
         }
         ql = ocs::tom::ConstList<ocs::tom::QR>::from_typed(job_get_hard_queue_list(job, JRS_SCOPE_MASTER));
         if (!ql.empty()) {
            view.report_hard_requested_queues_started(out, JRS_SCOPE_MASTER);
            for (const auto qrep : ql) {
               view.report_hard_requested_queue(out, JRS_SCOPE_MASTER, qrep.get<QR_name>());
            }
            view.report_hard_requested_queues_finished(out);
         }
         ql = ocs::tom::ConstList<ocs::tom::QR>::from_typed(job_get_hard_queue_list(job, JRS_SCOPE_SLAVE));
         if (!ql.empty()) {
            view.report_hard_requested_queues_started(out, JRS_SCOPE_SLAVE);
            for (const auto qrep : ql) {
               view.report_hard_requested_queue(out, JRS_SCOPE_SLAVE, qrep.get<QR_name>());
            }
            view.report_hard_requested_queues_finished(out);
         }
      }

      {
         ql = ocs::tom::ConstList<ocs::tom::QR>::from_typed(job_get_soft_queue_list(job, JRS_SCOPE_GLOBAL));
         if (!ql.empty()) {
            view.report_soft_requested_queues_started(out,JRS_SCOPE_GLOBAL);
            for (const auto qrep : ql) {
               view.report_soft_requested_queue(out, JRS_SCOPE_GLOBAL, qrep.get<QR_name>());
            }
            view.report_soft_requested_queues_finished(out);
         }
         ql = ocs::tom::ConstList<ocs::tom::QR>::from_typed(job_get_soft_queue_list(job, JRS_SCOPE_MASTER));
         if (!ql.empty()) {
            view.report_soft_requested_queues_started(out, JRS_SCOPE_MASTER);
            for (const auto qrep : ql) {
               view.report_soft_requested_queue(out, JRS_SCOPE_MASTER, qrep.get<QR_name>());
            }
            view.report_soft_requested_queues_finished(out);
         }
         ql = ocs::tom::ConstList<ocs::tom::QR>::from_typed(job_get_soft_queue_list(job, JRS_SCOPE_SLAVE));
         if (!ql.empty()) {
            view.report_soft_requested_queues_started(out, JRS_SCOPE_SLAVE);
            for (const auto qrep : ql) {
               view.report_soft_requested_queue(out, JRS_SCOPE_SLAVE, qrep.get<QR_name>());
            }
            view.report_soft_requested_queues_finished(out);
         }
      }

      {
         ocs::tom::ConstList<ocs::tom::JRE> ql = job.get<JB_jid_request_list>();
         if (ql) {
            view.report_predecessors_requested_started(out);
            for (ocs::tom::ConstElement<ocs::tom::JRE> qrep : ql) {
               view.report_predecessor_requested(out, qrep.get<JRE_job_name>());
            }
            view.report_predecessors_requested_finished(out);
         }
      }
      {
         ocs::tom::ConstList<ocs::tom::JRE> ql = job.get<JB_jid_predecessor_list>();
         if (ql) {
            view.report_predecessors_started(out);
            for (ocs::tom::ConstElement<ocs::tom::JRE> qrep : ql) {
               view.report_predecessor(out, qrep.get<JRE_job_number>());
            }
            view.report_predecessors_finished(out);
         }
      }

      {
         ocs::tom::ConstList<ocs::tom::JRE> ql = job.get<JB_ja_ad_request_list>();
         if (ql) {
            view.report_ad_predecessors_requested_started(out);
            for (ocs::tom::ConstElement<ocs::tom::JRE> qrep : ql) {
               view.report_ad_predecessor_requested(out, qrep.get<JRE_job_name>());
            }
            view.report_ad_predecessors_requested_finished(out);
         }
      }
      {
         ocs::tom::ConstList<ocs::tom::JRE> ql = job.get<JB_ja_ad_predecessor_list>();
         if (ql) {
            view.report_ad_predecessors_started(out);
            for (ocs::tom::ConstElement<ocs::tom::JRE> qrep : ql) {
               view.report_ad_predecessor(out, qrep.get<JRE_job_number>());
            }
            view.report_ad_predecessors_finished(out);
         }
      }

      if (ocs::tom::ConstElement<ocs::tom::BN> binding_elem = job.get<JB_binding>(); binding_elem != nullptr) {
         // all binding specific parameter as one string
         std::string binding_str;
         BindingIo::binding_print_to_string(binding_elem, binding_str);

         view.report_binding_started(out);
         // up to a NUL in the text, as the copy through "%s" was
         view.report_binding(out, binding_str.c_str());
         view.report_binding_attribute(out, "bamount", binding_elem.get<BN_amount>());
         view.report_binding_attribute(out, "binstance", BindingInstance::to_string(
            static_cast<BindingInstance::Instance>(binding_elem.get<BN_instance>())).c_str());
         view.report_binding_attribute(out, "bstrategy", BindingStrategy::to_string(
            static_cast<BindingStrategy::Strategy>(binding_elem.get<BN_strategy>())).c_str());
         view.report_binding_attribute(out, "btype", BindingType::to_string(
            static_cast<BindingType::Type>(binding_elem.get<BN_new_type>())).c_str());
         view.report_binding_attribute(out, "bunit", BindingUnit::to_string(
            static_cast<BindingUnit::Unit>(binding_elem.get<BN_unit>())).c_str());
         view.report_binding_attribute(out, "bfilter", binding_elem.get<BN_filter>());
         view.report_binding_attribute(out, "bsort", binding_elem.get<BN_sort>());
         view.report_binding_attribute(out, "bstart", BindingStart::to_string(
            static_cast<BindingStart::Start>(binding_elem.get<BN_start>())).c_str());
         view.report_binding_attribute(out, "bstop", BindingStop::to_string(
            static_cast<BindingStop::Stop>(binding_elem.get<BN_stop>())).c_str());
         view.report_binding_finished(out);
      }
   }

   view.report_job_finished(out, job.get<JB_job_number>());

   DRETURN_VOID;
}

/** @brief Report one sub-task of a parallel job: the master task or one PE task
 * @param out buffer to write to
 * @param job the job
 * @param ja_task the array task
 * @param pe_task the PE task, or an empty handle for the master task
 * @param view the view for the requested output format
 * @return none
 */
void
ocs::QStatDefaultController::process_subtask(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::JB> job,
                                             const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                                             const ocs::tom::ConstElement<ocs::tom::PET> pe_task,
                                             QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);
   char task_state_string[8];
   uint32_t tstate, tstatus;
   ocs::tom::ConstList<ocs::tom::UA> usage_list;
   ocs::tom::ConstList<ocs::tom::UA> scaled_usage_list;

   QStatDefaultViewBase::task_summary_t summary{};

   /* is sub-task logically running */
   if (pe_task == nullptr) {
      tstatus = ja_task.get<JAT_status>();
      usage_list = ja_task.get<JAT_usage_list>();
      scaled_usage_list = ja_task.get<JAT_scaled_usage_list>();
   } else {
      tstatus = pe_task.get<PET_status>();
      usage_list = pe_task.get<PET_usage>();
      scaled_usage_list = pe_task.get<PET_scaled_usage>();
   }

   if (pe_task == nullptr) {
      summary.task_id = "";
   } else {
      summary.task_id = pe_task.get<PET_id>();
   }

   /* move status info into state info */
   tstate = ja_task.get<JAT_state>();
   if (tstatus==JRUNNING) {
      tstate = ocs::uti::set_bits(tstate, JRUNNING);
      tstate = ocs::uti::clear_bits(tstate, JTRANSFERING);
   } else if (tstatus==JTRANSFERING) {
      tstate = ocs::uti::set_bits(tstate, JTRANSFERING);
      tstate = ocs::uti::clear_bits(tstate, JRUNNING);
   } else if (tstatus==JFINISHED) {
      /* CS-1908: retained finished ja_task rows render as 'f'
       * (FINISHED_SYM via JFINISHED_DISPLAY) rather than the pre-retention
       * transient 'x' (EXITING_SYM via JEXITING). See the parallel change
       * in jatask_combine_state_and_status_for_output. */
      tstate = ocs::uti::set_bits(tstate, JFINISHED_DISPLAY);
      tstate = ocs::uti::clear_bits(tstate, JRUNNING|JTRANSFERING|JEXITING);
   }

   if (job.get<JB_jid_predecessor_list>() || ja_task.get<JAT_hold>()) {
      tstate = ocs::uti::set_bits(tstate, JHELD);
   }

   if (ja_task.get<JAT_job_restarted>()) {
      tstate = ocs::uti::clear_bits(tstate, JWAITING);
      tstate = ocs::uti::set_bits(tstate, JMIGRATING);
   }

   /* write states into string */
   job_get_state_string(task_state_string, tstate);
   summary.state = task_state_string;

   {
      ocs::tom::ConstElement<ocs::tom::UA> up;

      /* scaled cpu usage */
      if (!(up = scaled_usage_list.find_first<UA_name>(USAGE_ATTR_CPU))) {
         summary.has_cpu_usage = false;
      } else {
         summary.has_cpu_usage = true;
         summary.cpu_usage = up.get<UA_value>();
      }

      /* scaled mem usage */
      if (!(up = scaled_usage_list.find_first<UA_name>(USAGE_ATTR_MEM))) {
         summary.has_mem_usage = false;
      } else {
         summary.has_mem_usage = true;
         summary.mem_usage = up.get<UA_value>();
      }

      /* scaled io usage */
      if (!(up = scaled_usage_list.find_first<UA_name>(USAGE_ATTR_IO))) {
         summary.has_io_usage = false;
      } else {
         summary.has_io_usage = true;
         summary.io_usage = up.get<UA_value>();
      }
   }

   if (tstatus==JFINISHED) {
      ocs::tom::ConstElement<ocs::tom::UA> ep=usage_list.find_first<UA_name>("exit_status");
      if (ep) {
         summary.has_exit_status = true;
         summary.exit_status = ep.get<UA_value>();
      } else {
         summary.has_exit_status = false;
      }
   } else {
      summary.has_exit_status = false;
   }

   view.report_sub_task(out, &summary);

   DRETURN_VOID;
}

/** @brief Report the waiting tasks of all jobs
 *
 * Tasks in the same state are grouped into one line with a task id range,
 * unless `-g d` asks for one line per task. The tasks not yet enrolled
 * follow per job.
 *
 * @param out buffer to write to
 * @param parameter the parsed parameters
 * @param model the fetched lists
 * @param view the view for the requested output format
 * @return none
 */
void ocs::QStatDefaultController::process_jobs_pending_state(OutputBuffer &out, QStatParameter &parameter,
                                                             QStatModelBase &model, QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<ocs::tom::JAT> ja_task_list;
   int FoundTasks;
   int count = 0;
   // reused for every task and task group
   std::string dyn_task_str;

   auto nxt = model.get_job_list().front();
   while (nxt != nullptr) {
      const auto jep = nxt;
      nxt = jep.next();
      auto nxt_jatep = jep.get<JB_ja_tasks>().front();
      FoundTasks = 0;

      bool hide_data = !job_is_visible(parameter.get_packet(), jep.get<JB_owner>(), model.is_manager());
      if (hide_data) {
         continue;
      }

      while (nxt_jatep != nullptr) {
         const auto jatep = nxt_jatep;
         nxt_jatep = jatep.next();

         if (!((ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_OPERATORHOLD) &&
                ocs::uti::has_all(jatep.get<JAT_hold>(), MINUS_H_TGT_OPERATOR))
               ||
             (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_USERHOLD) &&
              ocs::uti::has_all(jatep.get<JAT_hold>(), MINUS_H_TGT_USER))
               ||
             (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_SYSTEMHOLD) &&
              ocs::uti::has_all(jatep.get<JAT_hold>(), MINUS_H_TGT_SYSTEM))
               ||
             (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_JOBARRAYHOLD) &&
              ocs::uti::has_all(jatep.get<JAT_hold>(), MINUS_H_TGT_JA_AD))
               ||
             (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_JOBHOLD) && jep.get<JB_jid_predecessor_list>())
               ||
             (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_STARTTIMEHOLD) && jep.get<JB_execution_time>())
               ||
             !ocs::uti::has_any(parameter.show_, QSTAT_DISPLAY_HOLD))
            ) {
            break;
         }

         if (!ocs::uti::has_all(jatep.get<JAT_suitable>(), TAG_FOUND_IT) &&
            ocs::uti::has_all(jatep.get<JAT_state>(), JQUEUED) &&
            !ocs::uti::has_all(jatep.get<JAT_status>(), JFINISHED)) {
            jatep.set<JAT_suitable>(
            ocs::uti::set_bits(jatep.get<JAT_suitable>(), TAG_FOUND_IT));

            if ((parameter.get_user_list().empty() ||
                 (!parameter.get_user_list().empty() && ocs::uti::has_all(jatep.get<JAT_suitable>(), TAG_SELECT_IT))) &&
                ocs::uti::has_all(jatep.get<JAT_suitable>(), TAG_SHOW_IT)) {

               if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_PENDING) &&
                   ocs::uti::has_all(parameter.group_opt_, GROUP_NO_TASK_GROUPS)) {

                  dyn_task_str.clear();
                  ocs::uti::append_number(dyn_task_str, jatep.get<JAT_task_number>());

                  if (count == 0) {
                     view.report_pending_jobs_started(out, parameter);
                  }
                  process_job(out, jep, jatep, nullptr, nullptr, true, nullptr, dyn_task_str, 0, 0, 0, parameter,
                              model, view);

                  count++;
               } else {
                  if (!ja_task_list) {
                     // the copies keep the reduced layout the tasks were fetched with
                     ja_task_list = ocs::tom::ListPtr<ocs::tom::JAT>::create_like("", jatep);
                  }
                  ja_task_list->push_back(jatep.clone());
                  FoundTasks = 1;
               }
            }
         }
      }
      if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_PENDING)  &&
          !ocs::uti::has_all(parameter.group_opt_, GROUP_NO_TASK_GROUPS) &&
          FoundTasks &&
          ja_task_list) {
         while (const auto task_group = ja_task_list_split_group(ja_task_list)) {
            // the task group is never empty, so the ranges are never an empty text
            dyn_task_str.clear();
            ocs_ja_task_list_append(dyn_task_str, *task_group);

            if (count == 0) {
               view.report_pending_jobs_started(out, parameter);
            }
            process_job(out, jep, task_group->front(), nullptr, nullptr, true, nullptr, dyn_task_str, 0, 0, 0,
                        parameter, model, view);

            count++;
         }
      }
      if (jep != nxt && ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_PENDING)) {
         process_jobs_not_enrolled(out, jep, true, nullptr, 0, 0, &count, parameter, model, view);
      }
   }

   if (count > 0) {
      view.report_pending_jobs_finished(out);
   }

   DRETURN_VOID;
}

/** @brief Report the finished tasks the retention window still holds
 *
 * Only with `-s f` or an all-states filter. Tasks are grouped as in
 * process_jobs_pending_state().
 *
 * @param out buffer to write to
 * @param parameter the parsed parameters
 * @param model the fetched lists
 * @param view the view for the requested output format
 * @return none
 */
void ocs::QStatDefaultController::process_jobs_finished_state(OutputBuffer &out, QStatParameter &parameter,
                                                              QStatModelBase &model, QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);
   int count = 0;
   // reused for every task and task group
   std::string dyn_task_str;

   /* CS-1908 U7: render finished ja_tasks only when the caller opted in via
    * qstat -s f (QSTAT_DISPLAY_FINISHED bit) or an all-states filter. Prior
    * to CS-1908 this branch was gated behind the MORE_INFO env-var debug
    * hook. */
   if (!ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FINISHED)) {
      DRETURN_VOID;
   }

   for (const auto jep : model.get_job_list()) {
      ocs::tom::ListPtr<ocs::tom::JAT> ja_task_list;
      bool FoundTasks = false;

      for (const auto jatep : jep.get<JB_ja_tasks>()) {
         if (jatep.get<JAT_status>() != JFINISHED) {
            continue;
         }
         jatep.set<JAT_suitable>(ocs::uti::set_bits(jatep.get<JAT_suitable>(), TAG_FOUND_IT));

         if (!parameter.get_user_list().empty() &&
             !ocs::uti::has_all(jatep.get<JAT_suitable>(), TAG_SELECT_IT)) {
            continue;
         }

         /* CS-1908 U7: -g d drills down to per-JAT rows; otherwise range-group
          * the finished JATs of this JB into one summary row (state character
          * `f`, JAT-id-range in the ja-task-ID column). Mirrors the pending
          * path's summary-vs-detail fork. */
         if (ocs::uti::has_all(parameter.group_opt_, GROUP_NO_TASK_GROUPS)) {
            dyn_task_str.clear();
            ocs::uti::append_number(dyn_task_str, jatep.get<JAT_task_number>());

            if (count == 0) {
               view.report_finished_jobs_started(out, parameter);
            }
            process_job(out, jep, jatep, nullptr, nullptr, true, nullptr, dyn_task_str, 0, 0, 0, parameter, model,
                        view);

            count++;
         } else {
            if (ja_task_list == nullptr) {
               // the copies keep the reduced layout the tasks were fetched with
               ja_task_list = ocs::tom::ListPtr<ocs::tom::JAT>::create_like("", jatep);
            }
            ja_task_list->push_back(jatep.clone());
            FoundTasks = true;
         }
      }

      if (!ocs::uti::has_all(parameter.group_opt_, GROUP_NO_TASK_GROUPS) && FoundTasks && ja_task_list != nullptr) {
         while (const auto task_group = ja_task_list_split_group(ja_task_list)) {
            // the task group is never empty, so the ranges are never an empty text
            dyn_task_str.clear();
            ocs_ja_task_list_append(dyn_task_str, *task_group);

            if (count == 0) {
               view.report_finished_jobs_started(out, parameter);
            }
            process_job(out, jep, task_group->front(), nullptr, nullptr, true, nullptr, dyn_task_str, 0, 0, 0,
                        parameter, model, view);

            count++;
         }
      }
   }

   if (count > 0) {
      view.report_finished_jobs_finished(out);
   }

   DRETURN_VOID;
}

/** @brief Report the tasks in error state that were not reported yet
 * @param out buffer to write to
 * @param parameter the parsed parameters
 * @param model the fetched lists
 * @param view the view for the requested output format
 * @return none
 */
void ocs::QStatDefaultController::process_jobs_error_state(OutputBuffer &out, QStatParameter &parameter,
                                                           QStatModelBase &model, QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);
   int count = 0;
   // reused for every task
   std::string dyn_task_str;

   for (const auto jep : model.get_job_list()) {
      for (const auto jatep : jep.get<JB_ja_tasks>()) {
         if (!ocs::uti::has_all(jatep.get<JAT_suitable>(), TAG_FOUND_IT) && jatep.get<JAT_status>() == JERROR) {
            jatep.set<JAT_suitable>(ocs::uti::set_bits(jatep.get<JAT_suitable>(), TAG_FOUND_IT));

            if (parameter.get_user_list().empty() ||
                (!parameter.get_user_list().empty() && ocs::uti::has_all(jatep.get<JAT_suitable>(), TAG_SELECT_IT))) {
               dyn_task_str.clear();
               ocs::uti::append_number(dyn_task_str, jatep.get<JAT_task_number>());

               if (count == 0) {
                   view.report_error_jobs_started(out, parameter);
               }
               process_job(out, jep, jatep, nullptr, nullptr, true, nullptr, dyn_task_str, 0, 0, 0, parameter, model,
                           view);

               count++;
            }
         }
      }
   }
   if (count > 0 ) {
       view.report_error_jobs_finished(out);
   }

   DRETURN_VOID;
}

/** @brief Report the tasks of a job that are not enrolled yet, by hold state
 *
 * Tasks with the same hold state are one line with a task id range, unless
 * `-g d` asks for one line per task.
 *
 * @param out buffer to write to
 * @param job the job; its id lists of held tasks are taken out while a line is reported and put back after
 * @param print_jobid whether the lines start with the job id
 * @param master `MASTER` or `SLAVE` for the job distribution view, nullptr otherwise
 * @param slots the slots of the job in the queue instance, 0 for a waiting job
 * @param slot which of those slots the line stands for
 * @param count the number of lines reported in the section so far, increased by the lines reported here
 * @param parameter the parsed parameters
 * @param model the fetched lists
 * @param view the view for the requested output format
 * @return none
 */
void ocs::QStatDefaultController::process_jobs_not_enrolled(OutputBuffer &out,
                                                            const ocs::tom::Element<ocs::tom::JB> job,
                                                            const bool print_jobid, char *master, const int slots,
                                                            const int slot, int *count, QStatParameter &parameter,
                                                            QStatModelBase &model, QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);
   // reused for every id list and task
   std::string ja_task_id_string;

   const auto hold_id_lists = job_create_hold_id_lists(job);
   for (const auto &[hold_state, range_list] : hold_id_lists) {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      uint32_t first_id;
      int show = 0;

      if ((ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_USERHOLD) &&
           ocs::uti::has_all(hold_state, MINUS_H_TGT_USER)) ||
          (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_OPERATORHOLD) &&
           ocs::uti::has_all(hold_state, MINUS_H_TGT_OPERATOR)) ||
          (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_SYSTEMHOLD) &&
           ocs::uti::has_all(hold_state, MINUS_H_TGT_SYSTEM)) ||
          (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_JOBARRAYHOLD) &&
           ocs::uti::has_all(hold_state, MINUS_H_TGT_JA_AD)) ||
          (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_STARTTIMEHOLD) && (job.get<JB_execution_time>() > 0)) ||
          (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_JOBHOLD) &&
           (job.get<JB_jid_predecessor_list>() != nullptr)) ||
          (!ocs::uti::has_any(parameter.show_, QSTAT_DISPLAY_HOLD))
         ) {
         show = 1;
      }
      if (range_list && show) {
         if (!ocs::uti::has_all(parameter.group_opt_, GROUP_NO_TASK_GROUPS)) {
            ja_task_id_string.clear();
            ocs_range_list_append(ja_task_id_string, *range_list, false, false, false);
            first_id = range_list_get_first_id(*range_list, &answer_list);
            if (answer_list_has_error(&answer_list) != 1) {
               const auto ja_task = ocs::tom::ConstElement<ocs::tom::JAT>::from_typed(
                  job_get_ja_task_template_hold(job, first_id, hold_state));
               // the id lists are taken out while the line is reported and put back after
               auto n_h_ids = job.exchange<JB_ja_n_h_ids>({});
               auto u_h_ids = job.exchange<JB_ja_u_h_ids>({});
               auto o_h_ids = job.exchange<JB_ja_o_h_ids>({});
               auto s_h_ids = job.exchange<JB_ja_s_h_ids>({});
               auto a_h_ids = job.exchange<JB_ja_a_h_ids>({});

               if (*count == 0) {
                  view.report_pending_jobs_started(out, parameter);
               }
               process_job(out, job, ja_task, nullptr, nullptr, print_jobid, master, ja_task_id_string, slots, slot,
                           0, parameter, model, view);
               job.exchange<JB_ja_n_h_ids>(std::move(n_h_ids));
               job.exchange<JB_ja_u_h_ids>(std::move(u_h_ids));
               job.exchange<JB_ja_o_h_ids>(std::move(o_h_ids));
               job.exchange<JB_ja_s_h_ids>(std::move(s_h_ids));
               job.exchange<JB_ja_a_h_ids>(std::move(a_h_ids));
               (*count)++;
            }
         } else {
            for (const auto range : *range_list) {
               uint32_t start, end, step;
               range_get_all_ids(range, &start, &end, &step);
               for (; start <= end; start += step) {
                  const auto ja_task = ocs::tom::ConstElement<ocs::tom::JAT>::from_typed(
                     job_get_ja_task_template_hold(job, start, hold_state));
                  ja_task_id_string.clear();
                  ocs::uti::append_number(ja_task_id_string, start);

                  if (*count == 0) {
                     view.report_pending_jobs_started(out, parameter);
                  }
                  process_job(out, job, ja_task, nullptr, nullptr, print_jobid, nullptr, ja_task_id_string, slots,
                              slot, 0, parameter, model, view);
                  (*count)++;
               }
            }
         }
      }
      answer_list.reset();
   }

   DRETURN_VOID;
}

/** @brief Report the summary line of one queue instance and, as requested, why it is in alarm and its resources
 *
 * Nothing is reported without `-f`. The load and suspend alarm states of the
 * instance are set on the way.
 *
 * @param out buffer to write to
 * @param queue the queue instance
 * @param parameter the parsed parameters
 * @param model the fetched lists
 * @param view the view for the requested output format
 * @return none
 */
void
ocs::QStatDefaultController::process_queue(OutputBuffer &out, const ocs::tom::Element<ocs::tom::QU> queue,
                                           QStatParameter &parameter, QStatModelBase &model,
                                           QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);

   if (!ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_FULL)) {
      DRETURN_VOID;
   }

   QStatDefaultViewBase::queue_summary_t summary {};
   // These fields must own their storage: they used to be const char* aliasing
   // stack locals below (a latent use-after-scope). Pin that a revert to a
   // non-owning type fails to compile (CS-2366, LOW-QSTAT-003).
   static_assert(std::is_same_v<decltype(summary.queue_type), std::string> &&
                 std::is_same_v<decltype(summary.arch), std::string> &&
                 std::is_same_v<decltype(summary.state), std::string>,
                 "queue_summary_t queue_type/arch/state must own their storage");

   // CS-2387: load variable resolved on the client from SGE_QSTAT_LOAD_AVG and
   // marshalled through QStatParameter, so both client- and server-rendered
   // qstat (see ExecContext::SERVER path in ocs_qstat.cc) honour the caller's env.
   summary.load_avg_str = parameter.get_load_avg_variable();

   // compute the load and check for alarm states
   summary.has_load_value = sge_get_double_qattr(&summary.load_avg, summary.load_avg_str, queue,
                                                 model.get_exechost_list(), model.get_centry_list(),
                                                 model.get_job_load_adjustments(),
                                                 &summary.has_load_value_from_object) == 0;

   std::string load_alarm_reason;
   if (sge_load_alarm(nullptr, 0, queue, queue.get<QU_load_thresholds>(), model.get_exechost_list(),
                      model.get_centry_list(), ocs::tom::ConstList<ocs::tom::CE>(), model.get_job_load_adjustments(),
                      true)) {
      qinstance_state_set_alarm(queue, true);

      ocs_load_alarm_reason_append(load_alarm_reason, queue, queue.get<QU_load_thresholds>(),
                                   model.get_exechost_list(), model.get_centry_list(),
                                   model.get_job_load_adjustments(), "load");
   }

   std::string suspend_alarm_reason;
   uint32_t interval;
   parse_ulong_val(nullptr, &interval, CEntry::Type::TIME, queue.get<QU_suspend_interval>());
   if (queue.get<QU_nsuspend>() != 0 && interval != 0 &&
       sge_load_alarm(nullptr, 0, queue, queue.get<QU_suspend_thresholds>(), model.get_exechost_list(),
                      model.get_centry_list(), ocs::tom::ConstList<ocs::tom::CE>(), model.get_job_load_adjustments(),
                      false)) {
      qinstance_state_set_suspend_alarm(queue, true);
      ocs_load_alarm_reason_append(suspend_alarm_reason, queue, queue.get<QU_suspend_thresholds>(),
                                   model.get_exechost_list(), model.get_centry_list(),
                                   model.get_job_load_adjustments(), "suspend");
   }

   summary.queue_type.clear();
   ocs_qinstance_print_qtype_append(summary.queue_type, queue, true);
   summary.resv_slots = qinstance_slots_reserved_now(queue);
   summary.used_slots = qinstance_slots_used(queue);
   summary.total_slots = (int)queue.get<QU_job_slots>();

   /* arch */
   char arch_string[80];
   if (!sge_get_string_qattr(arch_string, sizeof(arch_string)-1, LOAD_ATTR_ARCH, queue, model.get_exechost_list(),
                             model.get_centry_list(), model.get_job_load_adjustments())) {
      summary.arch = arch_string;   // std::string copies; no longer aliases the stack array
   } else {
      summary.arch.clear();         // absent → empty (was nullptr)
   }

   summary.state.clear();
   ocs_qinstance_state_append(summary.state, queue);
   // the load of a host in unknown state is outdated
   if (summary.state.find('u') != std::string::npos) {
      summary.has_load_value = false;
   }

   // does the executing qstat user have access to this queue?
   const char *queue_name = queue.get<QU_full_name>();
   view.report_queue_summary(out, queue_name, &summary, parameter);

   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_ALARMREASON)) {
      if (!load_alarm_reason.empty()) {
         view.report_queue_load_alarm(out, queue_name, load_alarm_reason.c_str());
      }
      if (!suspend_alarm_reason.empty()) {
         view.report_queue_suspend_alarm(out,queue_name, suspend_alarm_reason.c_str());
      }
   }

   if (ocs::uti::has_all(parameter.explain_bits_, QI_ALARM)) {
      if (!load_alarm_reason.empty()) {
         view.report_queue_load_alarm(out,queue_name, load_alarm_reason.c_str());
      }
   }
   if (ocs::uti::has_all(parameter.explain_bits_, QI_SUSPEND_ALARM)) {
      if (!suspend_alarm_reason.empty()) {
         view.report_queue_suspend_alarm(out, queue_name, suspend_alarm_reason.c_str());
      }
   }
   if (parameter.explain_bits_ != QI_DEFAULT) {
      for (ocs::tom::ConstElement<ocs::tom::QIM> qim : queue.get<QU_message_list>()) {
         uint32_t type = qim.get<QIM_type>();

         if ((parameter.explain_bits_ & QI_AMBIGUOUS) == type || (parameter.explain_bits_ & QI_ERROR) == type) {
            const char *message = qim.get<QIM_message>();

            view.report_queue_message(out, queue_name, message);
         }
      }
   }

   /* view (selected) resources of queue in case of -F [attr,attr,..] */
   if (ocs::uti::has_all(parameter.show_, QSTAT_DISPLAY_QRESOURCES)) {
      // one buffer for all resources, it keeps its capacity
      std::string resource_string;

      const auto rlp = queue_complexes2scheduler(queue, model.get_exechost_list(), model.get_centry_list(),
                                                 model.get_job_load_adjustments());

      bool in_resource_list = false;
      for (const auto rep : *rlp) {
         /* we had a -F request */
         if (const auto q_resource_list = parameter.get_q_resource_list(); q_resource_list) {
            auto qres = q_resource_list.find_first<CE_name>(rep.get<CE_name>());
            if (qres == nullptr) {
               qres = q_resource_list.find_first<CE_name>(rep.get<CE_shortcut>());
            }

            /* if this complex variable wasn't requested with -F, skip it */
            if (qres == nullptr) {
               continue ;
            }
         }

         resource_string.clear();
         char dom[5];
         uint32_t dominant = 0;
         // nullptr for a string resource without a value, as the sge_dstring buffer form returned
         const char *s = ocs_centry_dominant_value_append(resource_string, rep, dominant, nullptr, nullptr)
                            ? resource_string.c_str() : nullptr;
         monitor_dominance(dom, dominant);

         std::string details;
         if (strcmp(rep.get<CE_name>(), LOAD_ATTR_TOPOLOGY) == 0) {
            const char *hostname = queue.get<QU_qhostname>();
            const auto host = model.get_exechost_list().find_first<EH_name>(ocs::tom::Host(hostname));
            details = host_get_topology_in_use(host);
         }

         if (!in_resource_list) {
            view.report_queue_resource_started(out, "");
            in_resource_list = true;
         }
         view.report_queue_resource(out, rep, dom, rep.get<CE_name>(), s, details.c_str());
      }

      if (in_resource_list) {
         view.report_queue_resource_finished(out, "");
      }

   }

   DRETURN_VOID;
}

/** @brief Run the request
 * @param parameter the parsed parameters
 * @param model the model, client or server side
 * @param view the view for the requested output format
 * @return none
 */
void ocs::QStatDefaultController::process_request(QStatParameter &parameter, QStatModelBase &model,
                                                  QStatDefaultViewBase &view) {
   DENTER(TOP_LAYER);

   model.calc_longest_queue_length(parameter);

   correct_capacities(model.get_exechost_list(), model.get_centry_list(), model.get_job_load_adjustments());

   view.report_started(out_, parameter);
   view.report_queue_section_started(out_, parameter);

   process_queues_with_its_jobs(out_, parameter, model, view);

   remove_tagged_jobs(model.get_job_list());

   // sort pending jobs
   if (!model.get_job_list().empty()) {
      Job::sgeee_sort_jobs(model.get_job_list());
   }

   view.report_queue_section_finished(out_, parameter);

   process_jobs_pending_state(out_, parameter, model, view);

   // @todo when will following two states be shown if all is printed as part of the pending section
   process_jobs_finished_state(out_, parameter, model, view);
   process_jobs_error_state(out_, parameter, model, view);

   view.report_finished(out_, parameter);

   DRETURN_VOID;
}
