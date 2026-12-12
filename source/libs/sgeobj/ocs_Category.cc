/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2025-2026 HPC-Gridware GmbH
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
 * @brief Job categories, grouping jobs with identical scheduling requirements
 */

#include <cstdio>

#include "uti/sge_dstring.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"

#include "ocs_Category.h"

#include "ocs_BindingIo.h"
#include "sge_job.h"
#include "sge_resource_quota_service.h"
#include "sge_userprj.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_JRS.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_PR.h"

uint32_t ocs::Category::next_id = 0;

/**
 * @brief Hand out an unused category id
 *
 * @param master_category_list the categories in use (CT), so no id is handed out twice; may be an empty handle
 *
 * @return an id that is neither 0 nor already taken
 */
uint32_t
ocs::Category::get_next_id(const ocs::tom::ConstList<ocs::tom::CT> master_category_list) {
   DENTER(TOP_LAYER);

   uint32_t id;

   // do not use 0 as ID or IDs that already have been used
   do {
      id = next_id++;
   } while (id == 0 || master_category_list.find_first<CT_id>(id));

   DRETURN(id);
}

/**
 * @brief Build the job category string
 *
 * This function builds the job category string for a job. The category string is
 * used to group jobs together for scheduling purposes. The function takes a
 * string to store the category string and a job object to extract
 * information from. It also takes a lists to identify if a job indirectly
 * references certain configuration objects (e.g. resource quota sets).
 *
 * The queue and resource request lists of the job are sorted in place.
 *
 * A job without any category relevant request gets the category `-`. A job whose requests render as blanks
 * only (an existing but empty queue or resource request list) gets an empty category string, as it did when the
 * string was a dstring.
 *
 * @param category_str   The target string, receives the category; its previous content is replaced
 * @param job            The job for the category creating (JB, possibly reduced)
 * @param acl_list       Global access list (US), may be an empty handle
 * @param prj_list       Project list (PR), may be an empty handle
 * @param rqs_list       Resource quota set list (RQS), may be an empty handle
 */
void
ocs::Category::build_string(std::string &category_str, const ocs::tom::Element<ocs::tom::JB> job,
                            const ocs::tom::ConstList<ocs::tom::US> acl_list,
                            const ocs::tom::ConstList<ocs::tom::PR> prj_list,
                            const ocs::tom::ConstList<ocs::tom::RQS> rqs_list) {
   DENTER(TOP_LAYER);

   category_str.clear();

   // owner (user, UNIX group, and ACLs)
   const char *owner = job.get<JB_owner>();
   const char *group = job.get<JB_group>();
   const ocs::tom::ConstList<ocs::tom::ST> grp_list = job.get<JB_grp_list>();
   ocs_unparse_acl_append(category_str, owner, group, grp_list, acl_list, "-U");

   // -u if referenced in resource quota sets
   //
   // TODO: A possible performance enhancement is to split user and group inside category.
   // Some users are only referenced by the unix group. Their jobs could be grouped
   // together by referencing only the group in the category string
   if (sge_user_is_referenced_in_rqs(rqs_list, owner, group, grp_list, acl_list)) {
      category_str.append("-u ");
      if (owner != nullptr) {
         category_str.append(owner);
      }
      category_str.push_back(' ');
   }

   // -scope global -hard -q <queue_list>
   ocs_unparse_queue_list_append(category_str, job_get_queue_listRW(job, JRS_SCOPE_GLOBAL, true),
                                  "-scope global -hard -q");

   // -scope master -hard -q <queue_list>
   ocs_unparse_queue_list_append(category_str, job_get_queue_listRW(job, JRS_SCOPE_MASTER, true),
                                  "-scope master -hard -q");

   // -scope slave -hard -q <queue_list>
   ocs_unparse_queue_list_append(category_str, job_get_queue_listRW(job, JRS_SCOPE_SLAVE, true),
                                  "-scope slave -hard -q");

   // -scope global -hard -l <resource_list>
   ocs_unparse_resource_list_append(category_str, job_get_resource_listRW(job, JRS_SCOPE_GLOBAL, true),
                                     "-scope global -hard -l");

   // -scope master -hard -l <resource_list>
   ocs_unparse_resource_list_append(category_str, job_get_resource_listRW(job, JRS_SCOPE_MASTER, true),
                                     "-scope master -hard -l");

   // -scope slave -hard -l <resource_list>
   ocs_unparse_resource_list_append(category_str, job_get_resource_listRW(job, JRS_SCOPE_SLAVE, true),
                                     "-scope slave -hard -l");

   // -scope global|master|slave -hard -par <allocation_rule>
   for (const auto request_set : job.get<JB_request_set_list>()) {
      // Add the -par switch(es) to the category string.
      const char *allocation_rule = request_set.get<JRS_allocation_rule>();
      switch (request_set.get<JRS_scope>()) {
         case JRS_SCOPE_GLOBAL:
            ocs_unparse_string_option_append(category_str, allocation_rule, "-scope global -par");
            break;
         case JRS_SCOPE_MASTER:
            ocs_unparse_string_option_append(category_str, allocation_rule, "-scope master -par");
            break;
         case JRS_SCOPE_SLAVE:
            ocs_unparse_string_option_append(category_str, allocation_rule, "-scope slave -par");
            break;
      }
   }

   // TODO: evaluate if soft requests should be part of the category string
#if 1
   // -scope global -soft -q <resource_list>
   ocs_unparse_queue_list_append(category_str, job_get_queue_listRW(job, JRS_SCOPE_GLOBAL, false),
                                  "-scope global -soft -q");

   // -scope global -soft -l <resource_list>
   ocs_unparse_resource_list_append(category_str, job_get_resource_listRW(job, JRS_SCOPE_GLOBAL, false),
                                     "-scope global -soft -l");
#endif

   // -btype -bunit -bamount -bsort -bstart -bstop
   ocs_unparse_binding_append(category_str, job.get<JB_binding>());

   // -pe pe_name pe_range
   ocs_unparse_pe_append(category_str, job, "-pe");

   // -ckpt ckpt_name
   ocs_unparse_string_option_append(category_str, job.get<JB_checkpoint_name>(), "-ckpt");

   // interactive job type
   const uint32_t job_type = job.get<JB_type>();
   if (JOB_TYPE_IS_IMMEDIATE(job_type)) {
      category_str.append("-I y ");
   }

   // -P project
   const char *project = job.get<JB_project>();

   if (project != nullptr) {
      const auto prj = prj_list.find_first<PR_name>(project);

      if (prj && prj.get<PR_consider_with_categories>()) {
         ocs_unparse_string_option_append(category_str, project, "-P");
      }
   }

   // -ar ar_id
   ocs_unparse_ulong_option_append(category_str, job.get<JB_ar>(), "-ar");

   // avoid an empty category string in case job has no specific requests; a string of blanks only becomes empty
   // after stripping, as the dstring did
   if (category_str.empty()) {
      category_str.push_back('-');
   } else {
      // remove the last white space that the last unparse function has written
      category_str.erase(category_str.find_last_not_of(" \t") + 1);
   }

   DRETURN_VOID;
}

/**
 * @brief Build the job category string into a dstring, a bridge over the std::string form
 *
 * Goes with its last caller (CS-3463).
 *
 * @param category_str   The target dstring, receives the category, appended
 * @param job            The job for the category creating (JB, possibly reduced)
 * @param acl_list       Global access list (US), may be an empty handle
 * @param prj_list       Project list (PR), may be an empty handle
 * @param rqs_list       Resource quota set list (RQS), may be an empty handle
 */
void
ocs::Category::build_string(dstring *category_str, const ocs::tom::Element<ocs::tom::JB> job,
                            const ocs::tom::ConstList<ocs::tom::US> acl_list,
                            const ocs::tom::ConstList<ocs::tom::PR> prj_list,
                            const ocs::tom::ConstList<ocs::tom::RQS> rqs_list) {
   std::string text;
   build_string(text, job, acl_list, prj_list, rqs_list);
   sge_dstring_append(category_str, text.c_str());
}

