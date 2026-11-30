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
 * @brief The visible value of the priority, urgency and ticket values of jobs and tasks
 *
 * qstat and qhost show these values with a fixed number of digits. The functions below
 * reduce a value to exactly the digits the output shows, the key of the value. The outputs
 * (plain, XML and JSON) format the key, and the scheduler compares keys to decide whether
 * a value changed visibly (CS-913), so the comparison and the display cannot diverge.
 *
 * Every function maps NaN and -0 to 0 and keeps infinity, which the outputs show as `inf`.
 * A key formatted with the format of its value class gives the same text as the value
 * itself; only values that would show a negative zero ("-0.00000") or NaN show 0 instead.
 *
 * qmaster takes the urgency of a job and the tickets of a task from the scheduler's orders
 * only where a key changes, see ocs_PriorityTake.h (CS-913).
 */

#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_JTIX.h"
#include "sgeobj/tom/ocs_tom_JUR.h"

/** @brief Urgency values above this limit are shown with three significant digits instead of integral */
constexpr double OCS_PRIORITY_KEY_URGENCY_FIXED_MAX = 99999999;

double
ocs_priority_key_normalized(double value);

double
ocs_priority_key_urgency(double value);

double
ocs_priority_key_tickets(double value);

double
ocs_priority_key_share(double value);

bool
ocs_priority_urgency_visibly_equal(ocs::tom::ConstElement<ocs::tom::JUR> left,
                                   ocs::tom::ConstElement<ocs::tom::JUR> right);

bool
ocs_priority_tickets_visibly_equal(ocs::tom::ConstElement<ocs::tom::JTIX> left,
                                   ocs::tom::ConstElement<ocs::tom::JTIX> right);
