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
 * @brief Base model of `qquota`: the lists the report is built from
 */

#include <cstring>

#include "uti/sge_rmon_macros.h"
#include "uti/ocs_Pattern.h"
#include "uti/sge.h"

#include "sgeobj/sge_resource_quota.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_hgroup.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_str.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "ocs_QQuotaModelBase.h"
#include "ocs_QQuotaParameterClient.h"
#include "sgeobj/sge_answer.h"

/** @brief Fetch raw lists into the member variables.
 *
 * Overridden by QQuotaModelClient (GDI calls) and QQuotaModelServer (master lists).
 *
 * @param answer_list receives error messages
 * @param host_list the hosts the user asked for; all hosts when empty
 * @return true when everything could be fetched
 */
bool ocs::QQuotaModelBase::fetch_data(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                      const ocs::tom::ConstList<ocs::tom::ST> host_list) {
   DENTER(TOP_LAYER);
   // Nothing to do here. Implemented in child classes.
   DRETURN(true);
}

/** @brief Run the full pipeline: fetch_data, then hand off to the view.
 *
 * The users of `-u` are kept in user_list_ for the time of fetch_data(), which
 * the server model needs to decide whether to copy the user sets.
 *
 * @param answer_list  Receives error messages on failure.
 * @param parameter    Parsed qquota parameters.
 * @return true if fetch_data succeeded.
 */
bool ocs::QQuotaModelBase::make_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QQuotaParameter &parameter) {
   DENTER(TOP_LAYER);

   // fetch_data() cannot be given the users without changing its signature in both models
   user_list_ = parameter.get_user_list();
   const bool fetched = fetch_data(answer_list, parameter.get_host_list());
   user_list_ = ocs::tom::ConstList<ocs::tom::ST>();
   if (!fetched) {
      DRETURN(false);
   }

   DRETURN(true);
}

/** @brief The resource quota set fields the model needs
 *
 * QQuotaController::process_request() reads the name, the enabled flag and the
 * rules of a set; the description is printed by no view.
 *
 * @return the selection
 */
ocs::tom::What<ocs::tom::RQS> ocs::QQuotaModelBase::get_rqs_what() {
   return ocs::tom::what<RQS_name, RQS_enabled, RQS_rule>();
}

/** @brief The complex entry fields the model needs
 * @return the selection of every field
 */
ocs::tom::What<ocs::tom::CE> ocs::QQuotaModelBase::get_centry_what() {
   return ocs::tom::what_all<ocs::tom::CE>();
}

/** @brief The user set fields the model needs
 *
 * A user set is looked up by name and asked for its members, see
 * rqs_match_user_host_scope() and sge_contained_in_access_list(); type,
 * shares and job counts are read by nothing qquota calls.
 *
 * @return the selection
 */
ocs::tom::What<ocs::tom::US> ocs::QQuotaModelBase::get_user_set_what() {
   return ocs::tom::what<US_name, US_entries>();
}

/** @brief The host group fields the model needs
 *
 * Every field: besides name and members, qref_hgroup_rejected() answers from
 * the resolved host cache of a group (HGRP_cached_hosts) when it is there.
 *
 * @return the selection of every field
 */
ocs::tom::What<ocs::tom::HGRP> ocs::QQuotaModelBase::get_hgroup_what() {
   return ocs::tom::what_all<ocs::tom::HGRP>();
}

/** @brief The execution host fields the model needs
 * @return the selection
 */
ocs::tom::What<ocs::tom::EH> ocs::QQuotaModelBase::get_host_what() {
   return ocs::tom::what<EH_name, EH_load_list, EH_consumable_config_list, EH_resource_utilization>();
}

/** @brief Whether a filter of a rule names a group
 *
 * A group is named with a leading '@'; an '@' anywhere in an entry counts, so
 * a pattern or a `host:` prefix in front of a group name is not overlooked.
 *
 * @param filter the filter of a rule (RQRF), may be an empty handle
 * @return true when an entry of the scope or of the excluded scope names a group
 */
static bool
filter_names_group(const ocs::tom::ConstElement<ocs::tom::RQRF> filter) {
   if (filter == nullptr) {
      return false;
   }
   for (const auto list : {filter.get<RQRF_scope>(), filter.get<RQRF_xscope>()}) {
      for (const auto entry : list) {
         if (const char *name = entry.get<ST_name>(); name != nullptr && strchr(name, '@') != nullptr) {
            return true;
         }
      }
   }
   return false;
}

/** @brief Whether a list of names given on the command line names a group
 * @param names the names (ST), may be an empty handle
 * @return true when a name starts with '@'
 */
static bool
names_group(const ocs::tom::ConstList<ocs::tom::ST> names) {
   for (const auto entry : names) {
      if (ocs::is_hgroup_name(entry.get<ST_name>())) {
         return true;
      }
   }
   return false;
}

/** @brief Whether the report reads the user sets
 *
 * QQuotaController::process_request() needs them only to resolve a user group:
 * one named in the users filter of an enabled rule, which rqs_is_matching_rule()
 * resolves, or one given with `-u @group`, which both rqs_is_matching_rule()
 * and the check of each usage entry resolve. Disabled sets are skipped by the
 * controller.
 *
 * @param rqs_list the resource quota sets
 * @param user_list the users of `-u`, may be an empty handle
 * @return true when the user sets are needed
 */
bool ocs::QQuotaModelBase::reads_user_set_list(const ocs::tom::ConstList<ocs::tom::RQS> rqs_list,
                                               const ocs::tom::ConstList<ocs::tom::ST> user_list) {
   if (names_group(user_list)) {
      return true;
   }
   for (const auto rqs : rqs_list) {
      if (!rqs.get<RQS_enabled>()) {
         continue;
      }
      for (const auto rule : rqs.get<RQS_rule>()) {
         if (filter_names_group(rule.get<RQR_filter_users>())) {
            return true;
         }
      }
   }
   return false;
}

/** @brief Whether the report reads the host groups
 *
 * QQuotaController::process_request() needs them only to resolve a host group:
 * one named in the hosts filter of an enabled rule, which rqs_is_matching_rule()
 * resolves, or one given with `-h @group`, which both rqs_is_matching_rule()
 * and the check of each usage entry resolve. The queues filter is matched as
 * text and needs no host group.
 *
 * @param rqs_list the resource quota sets
 * @param host_list the hosts of `-h`, may be an empty handle
 * @return true when the host groups are needed
 */
bool ocs::QQuotaModelBase::reads_hgroup_list(const ocs::tom::ConstList<ocs::tom::RQS> rqs_list,
                                             const ocs::tom::ConstList<ocs::tom::ST> host_list) {
   if (names_group(host_list)) {
      return true;
   }
   for (const auto rqs : rqs_list) {
      if (!rqs.get<RQS_enabled>()) {
         continue;
      }
      for (const auto rule : rqs.get<RQS_rule>()) {
         if (filter_names_group(rule.get<RQR_filter_hosts>())) {
            return true;
         }
      }
   }
   return false;
}

/** @brief Whether the report reads the execution hosts and the job load adjustments
 *
 * QQuotaController::process_request() reads them only to compute a dynamic
 * limit (RQRL_dynamic) with scaled_mixed_load(); the global host it looks up
 * first is passed nowhere else.
 *
 * @param rqs_list the resource quota sets
 * @return true when an enabled rule has a dynamic limit
 */
bool ocs::QQuotaModelBase::reads_exec_host_list(const ocs::tom::ConstList<ocs::tom::RQS> rqs_list) {
   for (const auto rqs : rqs_list) {
      if (!rqs.get<RQS_enabled>()) {
         continue;
      }
      for (const auto rule : rqs.get<RQS_rule>()) {
         for (const auto limit : rule.get<RQR_limit>()) {
            if (limit.get<RQRL_dynamic>()) {
               return true;
            }
         }
      }
   }
   return false;
}

/** @brief Build the condition selecting the hosts to fetch
 * @param host_list the hosts the user asked for; all hosts when empty
 * @return the condition: the hosts named and the global host, never the template host
 */
ocs::tom::Where<ocs::tom::EH> ocs::QQuotaModelBase::get_host_where(const ocs::tom::ConstList<ocs::tom::ST> host_list) {
   DENTER(TOP_LAYER);
   ocs::tom::Where<ocs::tom::EH> where;

   for (const auto ep : host_list) {
      where |= ocs::tom::field<EH_name>().same_host(ep.get<ST_name>());
   }
   if (where) {
      where |= ocs::tom::field<EH_name>() == SGE_GLOBAL_NAME;
   }
   where &= ocs::tom::field<EH_name>() != SGE_TEMPLATE_NAME;
   DRETURN(where);
}
