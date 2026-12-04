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
 * @brief qmaster takes the job urgency and the task tickets of a scheduler order over only on a visible change
 *
 * Equal keys (ocs_PriorityKey.h) leave the values held and send no event, so qmaster and the mirrors of the
 * event clients hold the same values (CS-913). The tickets of the granted queue instances (JG_tickets) follow
 * the same rule and travel with the task tickets in sgeE_JOB_TICKETS_MOD (CS-3330).
 */

#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_JTIX.h"
#include "sgeobj/tom/ocs_tom_JUR.h"

bool
ocs_priority_take_urgency(ocs::tom::Element<ocs::tom::JB> job, ocs::tom::ElementPtr<ocs::tom::JUR> urgency);

bool
ocs_priority_take_tickets(ocs::tom::Element<ocs::tom::JAT> ja_task, ocs::tom::ElementPtr<ocs::tom::JTIX> tickets);

bool
ocs_priority_take_queue_tickets(ocs::tom::Element<ocs::tom::JG> granted, ocs::tom::ElementPtr<ocs::tom::JTIX> tickets);

[[nodiscard]] bool
ocs_priority_has_queue_tickets(ocs::tom::ConstElement<ocs::tom::JAT> ja_task);

[[nodiscard]] ocs::tom::ElementPtr<ocs::tom::JTIX>
ocs_priority_tickets_payload(ocs::tom::ConstElement<ocs::tom::JAT> ja_task);

[[nodiscard]] ocs::tom::ListPtr<ocs::tom::JTIX>
ocs_priority_take_queue_tickets_list(ocs::tom::Element<ocs::tom::JAT> ja_task);

void
ocs_priority_put_queue_tickets(ocs::tom::Element<ocs::tom::JAT> ja_task, ocs::tom::ListPtr<ocs::tom::JTIX> queues);

void
ocs_priority_apply_tickets_payload(ocs::tom::Element<ocs::tom::JAT> ja_task,
                                   ocs::tom::ElementPtr<ocs::tom::JTIX> tickets);
