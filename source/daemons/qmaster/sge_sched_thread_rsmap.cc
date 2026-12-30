/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024-2026 HPC-Gridware GmbH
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
 * @brief Granting resource map ids to a scheduled task
 */

#include <cinttypes>
#include <string>

#include "sge.h"

#include "sgeobj/sge_ulong.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_centry_rsmap.h"
#include "sgeobj/sge_grantedres.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_advance_reservation.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_resource_utilization.h"
#include "sgeobj/sge_str.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/tom/ocs_tom_RESL.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "sgeobj/tom/ocs_tom_ST.h"

#include "uti/sge_log.h"
#include "uti/sge_rmon_monitoring_level.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"

#include "sched/sge_resource_utilization.h"
#include "sched/schedd_message.h"
#include "sched/sge_schedd_text.h"

#include "sge_sched_thread_rsmap.h"
#include "msg_qmaster.h"

#include "ocs_GrantedResources.h"

static void
gru_report_booking_failure(const sge_assignment_t *a, ocs::tom::ConstElement<ocs::tom::JB> job,
                           ocs::tom::ConstElement<ocs::tom::JAT> ja_task, const char *name, const char *host_name);

/**
 * @brief add the instances a selection names to the granted resource map, with their characteristics
 *
 * The selection says which identifiers and how many of each; this records them and copies the
 * per instance characteristics across. The copy has to be deep: the source lives on the exec
 * host object and the granted list is owned by the task (CS-2462).
 *
 * @param gru                 the granted resource element being built
 * @param resource_definition the resource map on the host, for the characteristics
 * @param selected            the (identifier, amount) pairs to record
 */
static void
gru_add_selected_instances(const ocs::tom::Element<ocs::tom::GRU> gru,
                           const ocs::tom::ConstElement<ocs::tom::CE> resource_definition,
                           const ocs::tom::ConstList<ocs::tom::RESL> selected) {
   DENTER(TOP_LAYER);

   for (const auto sel_ep : selected) {
      const char *id = sel_ep.get<RESL_value>();

      auto resl = gru.find_first_in_rw<GRU_resource_map_list, RESL_value>(id);
      if (resl == nullptr) {
         resl = gru.emplace_back_in<GRU_resource_map_list, RESL_value>(id);
         const auto defined_ep = resource_definition.find_first_in<CE_resource_map_list, RESL_value>(id);
         const auto src_props = (defined_ep != nullptr) ? defined_ep.get<RESL_properties>()
                                                        : ocs::tom::ConstList<ocs::tom::CE>();
         if (src_props != nullptr) {
            resl.set<RESL_properties>(src_props.clone("granted_properties"));
         }
      }
      resl.add<RESL_amount>(sel_ep.get<RESL_amount>());
   }

   DRETURN_VOID;
}

/**
 * @brief choose the resource map ids this assignment is granted, and record the choice
 *
 * The ids are decided here, once, and kept on the assignment in a->granted_rsmaps - a GRU
 * list keyed the same way the granted resource list is, by name and host. Booking then copies
 * them (see gru_list_apply_selected_rsmap_ids()) instead of searching the host a second time.
 *
 * Matching and booking used to derive the ids separately, agreeing only because nothing is
 * debited between the two. Nothing enforced that, and it did not hold inside an advance
 * reservation, where sge_ar_swap_resource_lists() swaps the reservation's lists back before the
 * booking runs - booking had to reach into AR_reserved_hosts to find what matching had seen.
 *
 * The decision is now taken once, while matching's view of the hosts is still in place, and the
 * booking applies it (CS-2805).
 *
 * @param a          the assignment, receives the selection in a->granted_rsmaps
 * @param name       name of the resource map
 * @param host_name  host the instances are taken on
 * @param host_list  the host list holding configuration and utilization
 * @param amount     how many instances to select
 * @param same_key   nullptr when the request carries no same= constraint, otherwise what the
 *                   granted instances have to agree in: "id" or the name of a characteristic
 * @param id_expr    nullptr when the request carries no id= parameter, otherwise the expression
 *                   an instance's identifier has to satisfy to be used at all
 * @param required_props nullptr when the request names no characteristic, otherwise the
 *                   resolved requirements an instance has to carry, each holding the name, the
 *                   type and the relation operator of the characteristic's own complex - see
 *                   centry_rsmap_resolve_request_properties()
 * @param required_key nullptr when this host may choose its own group, otherwise the group the
 *                   choice is confined to - what scope=job binds every host of the job to, see
 *                   rsmap_job_scope_key()
 * @return true on success, false when no set of ids could be selected
 */
static bool
rsmap_select_granted_ids(sge_assignment_t *a, const char *name, const char *host_name,
                         const ocs::tom::ConstList<ocs::tom::EH> host_list, const uint32_t amount,
                         const char *same_key, const char *id_expr,
                         const ocs::tom::ConstList<ocs::tom::CE> required_props, const char *required_key) {
   DENTER(TOP_LAYER);
   bool ret = true;

   // Inside an advance reservation the instances come from what the reservation holds rather
   // than from what the host has free, and the host answers that on its own here: this runs
   // while sge_ar_swap_resource_lists() still has the reservation's capacity and utilization
   // swapped into the host list, which is the same view matching worked from. Reading
   // AR_reserved_hosts instead would reach the real lists, which is the opposite of what is
   // wanted - while the swap is in place the reservation's copy is where the host's own
   // lists are parked.
   const auto host = ocs::tom::ConstElement<ocs::tom::EH>(host_list_locate(host_list, host_name));
   if (host == nullptr) {
      ret = false;
   }
   DPRINTF("      ==> rsmap_select_granted_ids: %s, %s, %d\n", name, host_name, amount);

   // the selection for this map on this host, created on the first request scope which
   // reaches it and added to by the ones which follow
   ocs::tom::Element<ocs::tom::GRU> gru;
   bool gru_created = false;
   if (ret) {
      gru = ocs::tom::Element<ocs::tom::GRU>(gru_list_search(*a->granted_rsmaps, name, host_name));
      if (gru == nullptr) {
         if (!a->granted_rsmaps) {
            a->granted_rsmaps = ocs::tom::ListPtr<ocs::tom::GRU>::create("");
         }
         gru = a->granted_rsmaps->emplace_back<GRU_name>(name);
         if (gru == nullptr) {
            ret = false;
         } else {
            gru_created = true;
            gru.set<GRU_host>(ocs::tom::Host(host_name));
            gru.set<GRU_type>(static_cast<uint32_t>(ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE));
         }
      }
   }
   if (ret) {
      const auto resource_definition = host.find_first_in<EH_consumable_config_list, CE_name>(name);
      const auto resource_utilization = host.find_first_in<EH_resource_utilization, RUE_name>(name);
      if (resource_definition == nullptr) {
         // the map is not configured on this host, which matching should have ruled out
         ret = false;
      } else {
         {
            // A host which has never had anything booked against this map has no utilization
            // entry for it at all, which means everything is free rather than nothing.
            // There is no separate check of the amount here. It would have to ask the same
            // question over the same window as the selection below, and asking it of the
            // utilization of this moment instead is wrong wherever the window is not now: a
            // reservation is granted for a time at which the instances it needs are free, and
            // what is in use while it is being worked out says nothing about that. The
            // selection answers both questions at once - it cannot name the instances unless
            // there are enough of them - so this asks it once.

            // A same= constraint requires every instance to agree - in the identifier, or in a
            // characteristic they carry - and matching established that some group can serve
            // the amount, from this same configuration and this same utilization. Without one,
            // any free instance will do and they are taken in the order the map defines them.
            //
            // Either way this function is entered once per request scope, so a parallel job
            // which requests the map for its master and for its slave tasks arrives here twice.
            // What has been granted so far is passed in: it says which group the first visit
            // took from, and how much of each instance this job already holds, which the host
            // utilization does not know yet because nothing is debited until the assignment is
            // complete.
            // what is not free over the time this job will run, the same question matching
            // asked of the same lists in rsmap_same_slots()
            auto taken = utilization_rsmap_max(resource_utilization, a->now, a->start, a->duration);

            // an empty handle means the map cannot serve the request
            const ocs::tom::ConstList<ocs::tom::RESL> already = gru.get<GRU_resource_map_list>();
            const auto selected =
               (same_key != nullptr)
                  ? centry_rsmap_select_group_instances(resource_definition, *taken, already, same_key, amount,
                                                        id_expr, required_props, required_key)
                  : centry_rsmap_select_instances(resource_definition, *taken, already, amount, id_expr,
                                                  required_props);

            if (!selected) {
               // matching said otherwise, so the two have diverged; refuse rather than hand
               // out a set which does not meet the request
               DPRINTF("rsmap_select_granted_ids: %s on %s cannot serve %d%s%s\n",
                       name, host_name, amount,
                       same_key != nullptr ? " sharing one " : "",
                       same_key != nullptr ? same_key : "");
               ret = false;
            } else {
               gru_add_selected_instances(gru, resource_definition, *selected);
            }
         }
      }
   }

   // An entry created here and left without ids would tell the booking pass that this map was
   // selected, and the task would be started without any id of it.
   if (!ret && gru_created && gru.get<GRU_resource_map_list>().empty()) {
      a->granted_rsmaps->erase(gru);
   }

   DRETURN(ret);
}

/**
 * @brief book one granted request of a job into the granted resource list
 *
 * @param a                      the assignment
 * @param granted_resources_list the list being built (`GRU`), created with the first entry
 * @param request                the request being booked, from the scope it was written in
 * @param host_name              host it is booked on
 * @param host_list              the host list
 * @param amount                 the requested amount
 * @param slots                  how often it is taken here
 * @param select_instances       true on the pass which chooses the resource map instances,
 *                               false on the one which books what was chosen
 * @return true on success, false when a resource map could not be granted
 */
static bool
gru_list_add_request(sge_assignment_t *a, ocs::tom::ListPtr<ocs::tom::GRU> &granted_resources_list,
                     const ocs::tom::ConstElement<ocs::tom::CE> request, const char *host_name,
                     const ocs::tom::ConstList<ocs::tom::EH> host_list, const double amount, const uint32_t slots,
                     const bool select_instances) {
   DENTER(TOP_LAYER);

   const char *name = request.get<CE_name>();
   const uint32_t consumable = request.get<CE_consumable>();
   const auto type = static_cast<ocs::CEntry::Type>(request.get<CE_valtype>());

   bool ret = true;

   // try to get the resource from the local host, if not available, then from the global host
   auto host = ocs::tom::ConstElement<ocs::tom::EH>(host_list_locate(host_list, host_name));
   if (host == nullptr || host.find_first_in<EH_consumable_config_list, CE_name>(name) == nullptr) {
      host_name = SGE_GLOBAL_NAME;
      host = a->gep;
      if (host == nullptr || host.find_first_in<EH_consumable_config_list, CE_name>(name) == nullptr) {
         // The resource has no capacity at host level. For a RSMAP that is an inconsistency: it can
         // only be configured on a host (see sge_complex(5)) and we would have to select instances
         // of it here.
         // Any other consumable may well be configured on the queue, or be satisfied from a load
         // value reported by the execution daemon. There is nothing to record for it in the granted
         // resource list: that list only carries the RSMAP ids and the binding information into the
         // booking, numeric consumables are debited from the job request itself
         // (see rc_debit_consumable()). So we skip it instead of failing.
         if (type != ocs::CEntry::Type::RSMAP) {
            DPRINTF("gru_list_add_request: %s not defined at host level, nothing to grant\n", name);
            DRETURN(true);
         }
         DPRINTF("gru_list_add_request: RSMAP %s not found on host %s\n", name, host_name);
         DRETURN(false);
      }
   }
   DPRINTF("  ==> gru_list_add_request: booking %s: " sge_u32 " * %f from host %s\n", name, slots, amount, host_name);
   auto gru = gru_list_search(*granted_resources_list, name, host_name);
   if (gru == nullptr) {
      DPRINTF("   -> adding new GRU\n");
      // a null name adds nothing, as the untyped emplace_back() did (soft path)
      if (name != nullptr) {
         if (!granted_resources_list) {
            granted_resources_list = ocs::tom::ListPtr<ocs::tom::GRU>::create("");
         }
         gru = granted_resources_list->emplace_back<GRU_name>(name);
      }
      if (gru != nullptr) {
         // initialize GRU element
         gru.set<GRU_host>(ocs::tom::Host(host_name));

         if (type == ocs::CEntry::Type::RSMAP) {
            gru.set<GRU_type>(static_cast<uint32_t>(ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE));
         } else {
            gru.set<GRU_type>(static_cast<uint32_t>(ocs::GrantedResources::Type::GRU_HARD_REQUEST_TYPE));
         }
      }
   } else {
      // if we have already booked a per-host consumable in the global host - don't repeat it
      if (consumable == CONSUMABLE_HOST && host == a->gep) {
         DPRINTF("   ==> gru_list_add_request: skipping subsequent per-host consumable %s on global host\n", name);
         DRETURN(true); // this is OK
      }
   }
   if (gru != nullptr) {
      // do the booking
      DPRINTF("   ==> gru_list_add_request: booking %f * %d\n", amount, slots);
      gru.add<GRU_amount>(amount * slots);
      if (type == ocs::CEntry::Type::RSMAP) {
         // Does the request require all the instances to carry the same id? It is read from
         // the request being booked rather than looked up by name, so that it is the one the
         // scope in hand actually carries. A lookup by name has to pick a scope, and a
         // constraint written in the master scope is then lost - matching walks every scope
         // and would have enforced it, and the two would disagree (CS-2769).
         std::string same_param;
         const char *same_key = nullptr;
         if (centry_rsmap_get_request_param(request, RSMAP_REQUEST_PARAM_SAME, same_param)) {
            same_key = same_param.c_str();
         }

         // id= narrows which instances may be used at all. Read from the request in hand for
         // the same reason same= is: a constraint written in the master scope belongs to that
         // scope, and a lookup by name would have to pick one.
         std::string id_param;
         const char *id_expr = nullptr;
         if (centry_rsmap_get_request_param(request, RSMAP_REQUEST_PARAM_ID, id_param)) {
            id_expr = id_param.c_str();
         }

         // the characteristics the request asks the instances to carry, resolved against the
         // complex list the same way matching resolved them
         const auto required_props = centry_rsmap_resolve_request_properties(request, a->centry_list);

         // scope=job: the group was chosen over all the hosts the job could run on while
         // matching, and this host has to take from that one. Asking for it again here returns
         // what matching decided - it is kept on the assignment - so the instances come from
         // the group the host was offered slots for.
         const char *required_key = nullptr;
         if (same_key != nullptr && rsmap_request_has_job_scope(a, request)) {
            required_key = rsmap_job_scope_key(a, request, same_key, id_expr, *required_props);
         }

         if (select_instances) {
            ret = rsmap_select_granted_ids(a, name, host_name, host_list, amount * slots,
                                           same_key, id_expr, *required_props, required_key);
         } else if (gru_list_search(*a->granted_rsmaps, name, host_name) == nullptr) {
            // The selection pass walks the same granted requests in the same order, so a map
            // reached here was reached there. Nothing recorded means the two have drifted
            // apart, and handing out a map with no instances would give the job a card the
            // accounting says it holds and the system never gave it.
            DPRINTF("gru_list_add_request: no instances were selected for %s on %s\n",
                    name, host_name);
            ret = false;
         }
      }
   } else {
      // couldn't malloc gru?
      DPRINTF("gru_list_add_request: couldn't malloc GRU\n");
      ret = false;
   }

   DRETURN(ret);
}

/**
 * @brief give every resource map in the granted resource list the ids selected for it
 *
 * The two lists are keyed alike, by name and host, so this is a copy and not a second search.
 * It is a deep copy: the granted resource list is handed to the ja_task and outlives the
 * assignment, which frees its selection in assignment_release().
 *
 * @param a                       the assignment carrying the selection
 * @param ja_task                 the task, for the failure messages
 * @param granted_resources_list  the list being built for the task
 * @return true on success, false when a selection has no resource map to belong to
 */
static bool
gru_list_apply_selected_rsmap_ids(const sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                                  const ocs::tom::List<ocs::tom::GRU> granted_resources_list) {
   DENTER(TOP_LAYER);
   bool ret = true;

   for (const auto selected : *a->granted_rsmaps) {
      const char *name = selected.get<GRU_name>();
      const char *host_name = selected.get<GRU_host>();

      const auto gru = gru_list_search(granted_resources_list, name, host_name);
      if (gru == nullptr) {
         // the selection is made from the same walk which creates these, so this cannot
         // happen without the two having drifted apart
         gru_report_booking_failure(a, a->job, ja_task, name, host_name);
         ret = false;
         continue;
      }

      const ocs::tom::ConstList<ocs::tom::RESL> ids = selected.get<GRU_resource_map_list>();
      if (ids != nullptr) {
         gru.set<GRU_resource_map_list>(ids.clone("granted_rsmap_ids"));
      }
   }

   // Every resource map has to hold as many ids as were requested of it. A map with fewer ids
   // would start the task without the devices it requested.
   const auto rsmap_type =
      static_cast<uint32_t>(ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE);
   for (const auto gru : granted_resources_list) {
      if (gru.get<GRU_type>() != rsmap_type) {
         continue;
      }

      const auto requested = static_cast<uint32_t>(gru.get<GRU_amount>() + 0.5);
      uint32_t granted = 0;
      for (const auto resl : gru.get<GRU_resource_map_list>()) {
         granted += resl.get<RESL_amount>();
      }
      if (granted != requested) {
         const char *name = gru.get<GRU_name>();
         const char *host_name = gru.get<GRU_host>();
         DPRINTF("gru_list_apply_selected_rsmap_ids: %s on %s holds " sge_u32 " of " sge_u32
                 " ids\n", name, host_name, granted, requested);
         gru_report_booking_failure(a, a->job, ja_task, name, host_name);
         ret = false;
      }
   }

   DRETURN(ret);
}

/**
 * @brief report a resource which could not be granted on a host already selected for the task
 *
 * Only a resource map reaches this: gru_list_add_request() skips any other kind of consumable,
 * which is debited from the request itself rather than being granted as instances.
 *
 * It means matching and booking have disagreed. Both read the same host configuration and the
 * same utilization, with nothing debited between them, and matching checks everything booking
 * checks - the amount, the map being configured on the host, and a same= constraint on both the
 * sequential and the parallel path. So this is an inconsistency inside the scheduler and not a
 * host which filled up, which is why it is an error and not a warning (CS-2673, CS-2751).
 *
 * The message goes to the job as well as to the log. Left only in the qmaster messages file it
 * is invisible to the person whose job is affected, and a job which is not started because of it
 * would otherwise sit pending with nothing to say why.
 *
 * @param a         the assignment, for the scheduling message
 * @param job       the job the task belongs to
 * @param ja_task   the task which is being started
 * @param name      name of the resource which could not be booked
 * @param host_name host the booking was attempted on
 */
static void
gru_report_booking_failure(const sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::JB> job,
                           const ocs::tom::ConstElement<ocs::tom::JAT> ja_task, const char *name,
                           const char *host_name) {
   DENTER(TOP_LAYER);

   ERROR(MSG_JOB_CANNOTBOOKRESOURCE_SSUU, name, host_name,
         job.get<JB_job_number>(), ja_task.get<JAT_task_number>());
   schedd_mes_add(a->monitor_alpp, a->monitor_next_run, job.get<JB_job_number>(),
                  SCHEDD_INFO_CANNOTBOOKRESOURCE_SS, name, host_name);

   DRETURN_VOID;
}

/**
 * @brief walk the granted requests of a job, once per pass
 *
 * The granted resource list is built from the granted hard requests of the job, scope by scope
 * and host by host. Both passes over a job walk this same code, so the rules which decide
 * whether a request is booked on a host at all - the consumable kind, the master and slave
 * scopes, how often the amount is taken - are stated once and cannot drift between them.
 *
 * The selection pass runs first, while matching's view of the hosts is still in place, and
 * records the resource map instances on the assignment. It builds the granted resource list too
 * and throws it away: the list is what carries the "a per host consumable is booked once on the
 * global host" rule, and asking the question the same way on both passes is cheaper than
 * restating the rule beside it.
 *
 * @param a                      the assignment
 * @param ja_task                the task, for the failure messages
 * @param job                    the job being scheduled
 * @param host_list              the execution hosts, for their complex values
 * @param select_instances       true on the selection pass, false on the booking pass
 * @param granted_resources_list_out out: the list built, empty when nothing was granted
 * @return true in case of success, false in case of errors
 */
static bool
gru_build_granted_resource_list(sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                                const ocs::tom::ConstElement<ocs::tom::JB> job,
                                const ocs::tom::ConstList<ocs::tom::EH> host_list, const bool select_instances,
                                ocs::tom::ListPtr<ocs::tom::GRU> *granted_resources_list_out) {
   DENTER(TOP_LAYER);

   // check input parameters
   if (ja_task == nullptr || job == nullptr || a->gdil == nullptr || host_list == nullptr) {
      DRETURN(false);
   }

   bool ret = true;
   // built through ocs::GrantedResources::add_binding_to_use() and gru_list_add_request()
   ocs::tom::ListPtr<ocs::tom::GRU> granted_resources_list;

   // loop over the gdil and figure out the hosts
   // Attention: One host can appear multiple times in gdil (for different queue instances)!
   bool is_master_task = true;
   const char *last_host = nullptr;
   for (const auto gdil_ep : *a->gdil) {
      int slots = gdil_ep.get<JG_slots>();
      const char *host_name = gdil_ep.get<JG_qhostname>();

      DPRINTF("gdil_ep: %s, %d slots%s\n", host_name, slots, is_master_task ? ", master task" : "");

      // add the binding_touse information (copy from JG to GRU)
      const ocs::tom::ConstList<ocs::tom::ST> binding_to_use_list = gdil_ep.get<JG_binding_to_use>();
      ocs::GrantedResources::add_binding_to_use(granted_resources_list, host_name, binding_to_use_list);

      // book the global resources
      for (const auto request : job_get_hard_resource_list(job, JRS_SCOPE_GLOBAL)) {
         uint32_t consumable = request.get<CE_consumable>();

         if (consumable == CONSUMABLE_NO ||
             (consumable == CONSUMABLE_JOB && !is_master_task) ||
             (consumable == CONSUMABLE_HOST && sge_strnullcmp(last_host, host_name) == 0)) {
            continue;
         }

         int debit_slots = consumable_get_debit_slots(consumable, slots);
         const char *name = request.get<CE_name>();
         double amount = request.get<CE_doubleval>();
         DPRINTF("  global: %s, %d, %f\n", name, debit_slots, amount);
         if (!gru_list_add_request(a, granted_resources_list, request, host_name,
                                   host_list, amount, debit_slots, select_instances)) {
            gru_report_booking_failure(a, job, ja_task, name, host_name);
            ret = false;
         }
      }

      // book the master resources
      if (is_master_task) {
         for (const auto request :
              job_get_hard_resource_list(job, JRS_SCOPE_MASTER)) {
            uint32_t consumable = request.get<CE_consumable>();

            if (consumable == CONSUMABLE_NO) {
               continue;
            }

            int debit_slots = 1;
            const char *name = request.get<CE_name>();
            double amount = request.get<CE_doubleval>();
            DPRINTF("  master: %s, %d, %f\n", name, debit_slots, amount);
            if (!gru_list_add_request(a, granted_resources_list, request, host_name,
                                      host_list, amount, debit_slots, select_instances)) {
               gru_report_booking_failure(a, job, ja_task, name, host_name);
               ret = false;
            }
         }
         // we booked a master task, what remains are the slave tasks (one less slot)
         is_master_task = false;
         adjust_slave_task_debit_slots(a->pe, slots);
      }

      // book slave resources
      for (const auto request : job_get_hard_resource_list(job, JRS_SCOPE_SLAVE)) {
         uint32_t consumable = request.get<CE_consumable>();

         if (consumable == CONSUMABLE_NO) {
            continue;
         }

         int debit_slots = consumable_get_debit_slots(consumable, slots);
         const char *name = request.get<CE_name>();
         double amount = request.get<CE_doubleval>();
         DPRINTF("  slave: %s, %d, %f\n", name, debit_slots, amount);
         if (!gru_list_add_request(a, granted_resources_list, request, host_name,
                                   host_list, amount, debit_slots, select_instances)) {
            gru_report_booking_failure(a, job, ja_task, name, host_name);
            ret = false;
         }
      }

      last_host = host_name;
   }

   *granted_resources_list_out = std::move(granted_resources_list);

   DRETURN(ret);
}

/**
 * @brief choose the resource map instances this assignment is granted
 *
 * Runs as soon as the assignment is fixed and before sge_ar_swap_resource_lists() puts an
 * advance reservation's lists back, so that the choice is made from the host configuration and
 * the utilization matching worked from. The choice is recorded on the assignment; the booking
 * applies it.
 *
 * @param a         the assignment, receives the choice in a->granted_rsmaps
 * @param ja_task   the task, for the failure messages
 * @param job       the job being scheduled
 * @param host_list the execution hosts, for their complex values
 * @return true in case of success, false when a resource map could not be served
 */
bool
select_granted_rsmap_instances(sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                               const ocs::tom::ConstElement<ocs::tom::JB> job,
                               const ocs::tom::ConstList<ocs::tom::EH> host_list) {
   DENTER(TOP_LAYER);

   // only the selection on the assignment is kept, the list built on the way is freed
   ocs::tom::ListPtr<ocs::tom::GRU> granted_resources_list;
   const bool ret = gru_build_granted_resource_list(a, ja_task, job, host_list, true, &granted_resources_list);

   DRETURN(ret);
}

/**
 * @brief add a granted resource list to a just scheduled ja_task
 *
 * Books what select_granted_rsmap_instances() chose. The resource map instances are not decided
 * here: this runs after an advance reservation's lists have been swapped back, so the hosts no
 * longer show what the choice was made from.
 *
 * @param a the scheduling assignment being committed
 * @param ja_task the array task the resources are granted to
 * @param job the job (`JB`)
 * @param host_list the execution hosts, for their complex values
 * @return true in case of success, false in case of errors
 */
bool
add_granted_resource_list(sge_assignment_t *a, const ocs::tom::Element<ocs::tom::JAT> ja_task,
                          const ocs::tom::ConstElement<ocs::tom::JB> job,
                          const ocs::tom::ConstList<ocs::tom::EH> host_list) {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<ocs::tom::GRU> granted_resources_list;
   bool ret = gru_build_granted_resource_list(a, ja_task, job, host_list, false, &granted_resources_list);

   // The ids were selected once, onto the assignment; hand them to the resource maps they
   // were selected for. Doing it after the walk rather than inside it means a map requested
   // in more than one scope is copied once, when its selection is complete.
   if (granted_resources_list && !gru_list_apply_selected_rsmap_ids(a, ja_task, *granted_resources_list)) {
      ret = false;
   }

   // If we had some consumables, add the list to the ja_task - also when one of the requests
   // could not be booked. Such a resource says nothing about the others: throwing the list away
   // would cost the task the RSMAP ids and the binding information of every unrelated request
   // as well (CS-2672).
   if (granted_resources_list) {
      ja_task.set<JAT_granted_resources_list>(std::move(granted_resources_list));
   }

   DRETURN(ret);
}

