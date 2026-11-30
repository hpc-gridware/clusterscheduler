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
 * @brief qmaster takes the job urgency and the task tickets of a scheduler order over only on a visible change
 */

#include <utility>

#include "sgeobj/ocs_PriorityKey.h"
#include "sgeobj/ocs_PriorityTake.h"

/**
 * @brief Take a new job urgency over into a job if it shows other values than the one held
 *
 * With a visible change, or a change to or from exact zero (see ocs_priority_urgency_visibly_equal()), the new
 * sub-object replaces the job's (JB_urgency) and the caller sends the event.
 * Without one the job keeps the values it holds, so what qmaster holds and what the event clients got with
 * the last event stay the same.
 *
 * @param job the job
 * @param urgency the new urgency; an empty handle has the values 0
 * @return true if the job took the new urgency and the event is to be sent
 */
bool
ocs_priority_take_urgency(const ocs::tom::Element<ocs::tom::JB> job, ocs::tom::ElementPtr<ocs::tom::JUR> urgency) {
   ocs::tom::ConstElement<ocs::tom::JUR> fresh;
   if (urgency) {
      fresh = *urgency;
   }
   if (ocs_priority_urgency_visibly_equal(job.get<JB_urgency>(), fresh)) {
      return false;
   }
   job.set<JB_urgency>(urgency ? std::move(urgency) : ocs::tom::ElementPtr<ocs::tom::JUR>::create());
   return true;
}

/**
 * @brief Take new tickets over into an array task or a template if they show other values than the ones held
 *
 * With a visible change, or a change to or from exact zero (see ocs_priority_tickets_visibly_equal()), the new
 * sub-object replaces the task's (JAT_tickets) and the caller sends the event.
 * Without one the task keeps the values it holds, so what qmaster holds and what the event clients got with
 * the last event stay the same.
 *
 * @param ja_task the array task or the template
 * @param tickets the new tickets; an empty handle has the values 0
 * @return true if the task took the new tickets and the event is to be sent
 */
bool
ocs_priority_take_tickets(const ocs::tom::Element<ocs::tom::JAT> ja_task,
                          ocs::tom::ElementPtr<ocs::tom::JTIX> tickets) {
   ocs::tom::ConstElement<ocs::tom::JTIX> fresh;
   if (tickets) {
      fresh = *tickets;
   }
   if (ocs_priority_tickets_visibly_equal(ja_task.get<JAT_tickets>(), fresh)) {
      return false;
   }
   ja_task.set<JAT_tickets>(tickets ? std::move(tickets) : ocs::tom::ElementPtr<ocs::tom::JTIX>::create());
   return true;
}
