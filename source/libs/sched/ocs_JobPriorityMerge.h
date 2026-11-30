#pragma once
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
 *
 * split_jobs() splits a job by the state of its tasks: an array job can be running, pending and in hold at the
 * same time, and every split holds its own copy of the job with its own urgency (JB_urgency) and template
 * (JB_ja_template). The urgency and the template tickets belong to the job, not to a split, so they must go to
 * qmaster once per job and run, with the value of the job's final state:
 *
 * - a value computed in any split wins: the urgency of a running or pending split, the template tickets of a
 *   pending split;
 * - only a job without a computed value gets the reset to 0, and only if one of its splits asks for it (hold,
 *   wait, error and excluded splits) and the value is not 0 yet.
 *
 * The merge lives for one scheduling run only. It refers to the job copies of the split lists, which must
 * outlive create_orders().
 */

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JTIX.h"
#include "sgeobj/tom/ocs_tom_JUR.h"
#include "sgeobj/tom/ocs_tom_OR.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "sge_orders.h"

namespace ocs {
   /**
    * @brief Which priority values a split without computed values resets
    */
   enum class PriorityReset : std::uint8_t {
      IfSet,    ///< the enrolled idle tasks and the job, only values that are not 0 in the split copy
      JobOnly,  ///< only the job's urgency and template, in any case; the enrolled tasks are left alone
      Always    ///< the enrolled idle tasks and the job, in any case
   };

   /**
    * @brief Collects the priority values of the splits of each job and builds one order per job from them
    */
   class JobPriorityMerge {
   public:
      /**
       * @brief Where a computed urgency comes from; a higher source wins over a lower one
       *
       * The urgency of a pending split wins over that of a running split, because qmaster held the pending one
       * last when both still went out with the task orders of the job.
       */
      enum class UrgencySource : std::uint8_t {
         Running = 1,  ///< the urgency of the running split
         Pending = 2   ///< the urgency of a pending or not started split
      };

      void
      add_urgency(ocs::tom::ConstElement<ocs::tom::JB> job, UrgencySource source);

      void
      add_template(ocs::tom::ConstElement<ocs::tom::JB> job, ocs::tom::ConstElement<ocs::tom::JAT> template_task);

      void
      add_reset(ocs::tom::ConstElement<ocs::tom::JB> job, bool only_if_set);

      void
      create_orders(ocs::tom::ListPtr<ocs::tom::OR> &or_list, PriorityOrderCounters *counters) const;

      /**
       * @brief The number of jobs the merge knows
       * @return the number of jobs
       */
      [[nodiscard]] std::size_t
      size() const noexcept {
         return entries_.size();
      }

   private:
      /** @brief The merged priority state of one job */
      struct Entry {
         ocs::tom::ConstElement<ocs::tom::JB> job;          ///< the first split copy of the job seen
         ocs::tom::ConstElement<ocs::tom::JB> urgency_job;  ///< the split copy with the winning urgency
         UrgencySource urgency_source{};                     ///< the source of urgency_job
         ocs::tom::ConstElement<ocs::tom::JAT> template_task; ///< the computed template, empty if none
         ocs::tom::ConstElement<ocs::tom::JB> reset_job;      ///< the first split copy that asks for the reset
         bool reset_always{false};                            ///< a split asks for the reset of zero values too
      };

      Entry &
      entry(ocs::tom::ConstElement<ocs::tom::JB> job);

      std::unordered_map<std::uint32_t, std::size_t> index_; ///< job number to position in entries_
      std::vector<Entry> entries_;                          ///< the jobs in the order they were first seen
   };
}

[[nodiscard]] bool
ocs_urgency_is_zero(ocs::tom::ConstElement<ocs::tom::JUR> urgency);

[[nodiscard]] bool
ocs_tickets_are_zero(ocs::tom::ConstElement<ocs::tom::JTIX> tickets);

void
ocs_sched_add_priority_reset(order_t *orders, ocs::tom::ConstElement<ocs::tom::JB> job, ocs::PriorityReset mode,
                             ocs::JobPriorityMerge *merge);
