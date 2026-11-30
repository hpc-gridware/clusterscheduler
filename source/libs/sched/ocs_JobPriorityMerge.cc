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
 * @brief The final priority state of each job of a scheduling run, merged over all its splits (CS-913)
 */

#include <optional>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_job.h"
#include "sgeobj/sge_order.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_JUR.h"

#include "ocs_JobPriorityMerge.h"

/**
 * @brief Whether a job urgency is absent or has all values 0
 * @param urgency the urgency sub-object; may be empty
 * @return true if it is empty or all its values are 0
 */
bool
ocs_urgency_is_zero(const ocs::tom::ConstElement<ocs::tom::JUR> urgency) {
   return !urgency || (urgency.get<JUR_urg>() == 0.0 && urgency.get<JUR_nurg>() == 0.0 &&
                       urgency.get<JUR_rrcontr>() == 0.0 && urgency.get<JUR_dlcontr>() == 0.0 &&
                       urgency.get<JUR_wtcontr>() == 0.0);
}

/**
 * @brief Whether task tickets are absent or have all values 0
 * @param tickets the tickets sub-object; may be empty
 * @return true if it is empty or all its values are 0
 */
bool
ocs_tickets_are_zero(const ocs::tom::ConstElement<ocs::tom::JTIX> tickets) {
   return !tickets || (tickets.get<JTIX_tix>() == 0.0 && tickets.get<JTIX_oticket>() == 0.0 &&
                       tickets.get<JTIX_fticket>() == 0.0 && tickets.get<JTIX_sticket>() == 0.0 &&
                       tickets.get<JTIX_share>() == 0.0 && tickets.get<JTIX_prio>() == 0.0 &&
                       tickets.get<JTIX_ntix>() == 0.0);
}

/**
 * @brief The entry of a job, created on its first use
 * @param job a split copy of the job
 * @return the entry, valid until the next entry is created
 */
ocs::JobPriorityMerge::Entry &
ocs::JobPriorityMerge::entry(const ocs::tom::ConstElement<ocs::tom::JB> job) {
   const auto [position, inserted] = index_.try_emplace(job.get<JB_job_number>(), entries_.size());
   if (inserted) {
      entries_.push_back(Entry{.job = job});
   }
   return entries_[position->second];
}

/**
 * @brief Record the computed urgency of a split of a job
 *
 * A higher source replaces the urgency recorded before, an equal or lower one does not.
 *
 * @param job the split copy of the job whose urgency (JB_urgency) was computed in this run
 * @param source where the split comes from
 */
void
ocs::JobPriorityMerge::add_urgency(const ocs::tom::ConstElement<ocs::tom::JB> job, const UrgencySource source) {
   auto &merged = entry(job);
   if (!merged.urgency_job || source > merged.urgency_source) {
      merged.urgency_job = job;
      merged.urgency_source = source;
   }
}

/**
 * @brief Record the computed template of a split of a job
 *
 * The first computed template of a job is kept.
 *
 * @param job the split copy of the job
 * @param template_task the template of that copy, whose tickets were computed in this run
 */
void
ocs::JobPriorityMerge::add_template(const ocs::tom::ConstElement<ocs::tom::JB> job,
                                    const ocs::tom::ConstElement<ocs::tom::JAT> template_task) {
   auto &merged = entry(job);
   if (!merged.template_task) {
      merged.template_task = template_task;
   }
}

/**
 * @brief Record that a split of a job asks for the reset of the job's urgency and template tickets
 *
 * @param job the split copy of the job (hold, wait, error or excluded split)
 * @param only_if_set true if the reset goes out only for values that are not yet 0 in this copy (the copy holds
 *                    the qmaster state then); false if it goes out in any case. One call with false is enough
 *                    for the job.
 */
void
ocs::JobPriorityMerge::add_reset(const ocs::tom::ConstElement<ocs::tom::JB> job, const bool only_if_set) {
   auto &merged = entry(job);
   if (!merged.reset_job) {
      merged.reset_job = job;
   }
   if (!only_if_set) {
      merged.reset_always = true;
   }
}

/**
 * @brief Add one priority order per job with its final urgency and template tickets
 *
 * Per job: a computed urgency goes out with its value; without one, a job a split asked to reset gets an
 * urgency with the values 0, unless the reset asked only for set values and the urgency is 0 already. The
 * same holds for the template tickets. A job with nothing to send gets no order. The orders follow the order
 * in which the jobs were first recorded.
 *
 * @param[in,out] or_list the order list the orders are added to; created with the first order
 * @param counters the counters of the run, the orders are counted as built; may be nullptr
 */
void
ocs::JobPriorityMerge::create_orders(ocs::tom::ListPtr<ocs::tom::OR> &or_list,
                                     PriorityOrderCounters *counters) const {
   DENTER(TOP_LAYER);

   for (const auto &merged : entries_) {
      std::optional<ocs::tom::ConstElement<ocs::tom::JUR>> urgency;
      if (merged.urgency_job) {
         urgency = merged.urgency_job.get<JB_urgency>();
      } else if (merged.reset_job &&
                 (merged.reset_always || !ocs_urgency_is_zero(merged.reset_job.get<JB_urgency>()))) {
         urgency = ocs::tom::ConstElement<ocs::tom::JUR>();
      }

      std::optional<ocs::tom::ConstElement<ocs::tom::JAT>> template_task;
      if (merged.template_task) {
         template_task = merged.template_task;
      } else if (merged.reset_job) {
         const auto reset_template = merged.reset_job.get<JB_ja_template>().front();
         if (merged.reset_always ||
             (reset_template && !ocs_tickets_are_zero(reset_template.get<JAT_tickets>()))) {
            template_task = ocs::tom::ConstElement<ocs::tom::JAT>();
         }
      }

      if (!urgency && !template_task) {
         continue;
      }
      ocs_order_create_job_priority(or_list, merged.job, urgency, template_task);
      if (counters != nullptr) {
         ocs_order_count_priority(counters->built, or_list->back());
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Reset the priority values of a job split that has no computed values in this run
 *
 * The urgency and the template of the job go to the merge, which resets them only if no other split of the
 * job computed them. With ocs::PriorityReset::IfSet and ocs::PriorityReset::Always every enrolled task of the
 * split that is not running gets an ORT_clear_pri_info order, addressed to the task; with IfSet only a task
 * whose tickets are not 0 yet, and the job's urgency and template only if they are not 0 yet: the split copy
 * holds the qmaster state then, the run does not clear it (CS-913).
 *
 * @param orders the orders of the run; the reset orders are added to its pending order list and counted
 * @param job the split copy of the job
 * @param mode which values are reset, and whether only values that are not 0 yet
 * @param merge receives the reset of the job's urgency and template; may be nullptr
 */
void
ocs_sched_add_priority_reset(order_t *orders, const ocs::tom::ConstElement<ocs::tom::JB> job,
                             const ocs::PriorityReset mode, ocs::JobPriorityMerge *merge) {
   DENTER(TOP_LAYER);

   if (mode != ocs::PriorityReset::JobOnly) {
      for (const auto ja_task : job.get<JB_ja_tasks>()) {
         // a running task keeps its tickets, they come with ORT_tickets
         if (ja_task.get<JAT_status>() != JIDLE) {
            continue;
         }
         if (mode == ocs::PriorityReset::IfSet && ocs_tickets_are_zero(ja_task.get<JAT_tickets>())) {
            continue;
         }
         sge_create_orders(orders->pendingOrderList, ORT_clear_pri_info, job, ja_task,
                           ocs::tom::ConstList<ocs::tom::JG>(), false);
         ocs_order_count_priority(orders->priorityOrders.built, orders->pendingOrderList->back());
      }
   }
   if (merge != nullptr) {
      merge->add_reset(job, mode == ocs::PriorityReset::IfSet);
   }

   DRETURN_VOID;
}
