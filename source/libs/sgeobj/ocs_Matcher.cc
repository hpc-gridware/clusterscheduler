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
 * @brief Host group members that describe a set of hosts instead of naming one
 *
 * The stub of the open source edition. The real implementation is selected at
 * build time from the extension sources; this file carries the same interface
 * and answers so that everything downstream is inert without a case distinction
 * anywhere in the core.
 *
 * The classification in `uti/ocs_Pattern.h` answers the same in both editions -
 * a member *is* recognised as a matcher here, because a member can be refused
 * *as a matcher* only by something that recognises one. What differs is that
 * #ocs::Matcher::prepare refuses, so no host group ever comes to carry one; from
 * there on nothing downstream has anything to do.
 */

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/ocs_Matcher.h"

#include "msg_qmaster.h"
#include "msg_common.h"

/** @brief Refuses a matcher, because this edition does not carry the feature
 *
 * The two-message form the product uses elsewhere for a feature of the
 * commercial edition: the specific refusal, then where to get it.
 *
 * @param member the member as it was written
 * @param hgroup the host group the member is destined for
 * @param introducing whether the member is going in or coming out; irrelevant
 *        here, because neither is possible
 * @param[out] out unused; nothing is stored
 * @param[out] answer_list receives the refusal
 *
 * @return always false
 */
bool
ocs::Matcher::prepare(const char *member, const ocs::tom::ConstElement<ocs::tom::HGRP> hgroup, const bool introducing,
                      std::string &out, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_MATCHER_NOTSUPPORTED);
   answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_CONTACT_HPC_GRIDWARE);

   DRETURN(false);
}

/** @brief Contributes no hosts, because no member here is ever a matcher
 *
 * The caller unites this with the literal members and the members reached
 * through group references, so an empty contribution leaves the enumeration
 * exactly as it was before the feature existed.
 *
 * @param member_list the members to expand (HR), may be an empty handle
 * @param candidates the hosts a matcher would be resolved against (HR), may be an empty handle
 * @param[in,out] hosts receives nothing; left as it is
 * @param[out] answer_list receives nothing
 *
 * @return always true
 */
bool
ocs::Matcher::expand(const ocs::tom::ConstList<ocs::tom::HR> member_list,
                     const ocs::tom::ConstList<ocs::tom::HR> candidates, ocs::tom::ListPtr<ocs::tom::HR> &hosts,
                     ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   DRETURN(true);
}

/** @brief Answers no, because no host group here can carry a matcher
 *
 * The caller asks this only after the enumerated membership has already said
 * no, so answering no leaves the permission decision exactly what it was before
 * the feature existed.
 *
 * @param hgroup the group to ask
 * @param hostname the host in question
 * @param master_hgroup_list the groups its references resolve against
 *
 * @return always false
 */
bool
ocs::Matcher::admits(const ocs::tom::Element<ocs::tom::HGRP> hgroup, const char *hostname,
                     const ocs::tom::ConstList<ocs::tom::HGRP> master_hgroup_list) {
   DENTER(TOP_LAYER);
   DRETURN(false);
}

/** @brief Answers yes, because there is never anything to carry here
 *
 * No host group of this edition holds a matcher, so no matching cache is ever
 * filled. Answering yes keeps the caller on its short path: it hands an empty
 * list back and does no work. Answering no would be equally correct and would
 * make the caller throw away nothing, at the cost of pretending something had
 * changed.
 *
 * @param before the element as it was
 * @param after the element as it will be
 *
 * @return always true
 */
bool
ocs::Matcher::cache_carries_over(const ocs::tom::ConstElement<ocs::tom::HGRP> before,
                                 const ocs::tom::ConstElement<ocs::tom::HGRP> after) {
   DENTER(TOP_LAYER);
   DRETURN(true);
}

/** @brief Answers that there is no route, because no matcher can be reached
 *
 * The caller asks this only after the literal members and the group references
 * have failed to explain the membership, so answering *not a member* leaves the
 * diagnosis exactly what it was before the feature existed.
 *
 * @param hgroup the group to ask
 * @param hostname the host in question
 * @param master_hgroup_list the groups its references resolve against
 * @param[out] group receives nothing
 * @param[out] detail receives nothing
 *
 * @return always Route::NOT_A_MEMBER
 */
ocs::Matcher::Route
ocs::Matcher::why(const ocs::tom::ConstElement<ocs::tom::HGRP> hgroup, const char *hostname,
                  const ocs::tom::ConstList<ocs::tom::HGRP> master_hgroup_list, std::string &group,
                  std::string &detail) {
   DENTER(TOP_LAYER);
   DRETURN(Route::NOT_A_MEMBER);
}

/** @brief Reports nothing, because no host group can carry a matcher here
 *
 * @param master_hgroup_list the host groups to examine
 * @param[out] answer_list receives nothing
 *
 * @return always true
 */
bool
ocs::Matcher::report_ineffective(const ocs::tom::ConstList<ocs::tom::HGRP> master_hgroup_list,
                                 ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   DRETURN(true);
}
