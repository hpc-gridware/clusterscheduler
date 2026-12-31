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
 * @brief The scheduler's side of core binding
 *
 * A job may ask to be bound to a number of topology units - cores, sockets,
 * threads. The scheduler has to answer two questions per host: how many of
 * the offered slots can actually be bound, and which units the job gets. The
 * first is test_strategy(), which only reports a count, the second is
 * apply_strategy(), which records the decision in the assignment.
 */

#include <sstream>
#include <string>
#include <vector>

#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_hostname.h"

#include "sgeobj/ocs_GrantedResources.h"
#include "sgeobj/ocs_Job.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_resource_utilization.h"
#include "sgeobj/sge_advance_reservation.h"
#include "sgeobj/sge_str.h"

#include "ocs_BindingSchedd.h"
#include "sge_pe_schedd.h"

#include "sgeobj/sge_conf.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_BN.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_RUE.h"

/**
 * @brief Find the binding in use (either now, reservation, within AR or for reservation within AR)
 *
 * @param[in]     a           the assignment being built
 * @param[in]     host        the execution host (`EH`)
 * @param[in,out] host_in_use the reservation binding in use on entry, if any; the binding in use on return
 *
 * @return true if an initial binding in use was found
 */
bool
ocs::BindingSchedd::find_initial_in_use(const sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::EH> host,
                                        TopologyString& host_in_use) {
   DENTER(TOP_LAYER);

   bool in_reservation_mode = !host_in_use.is_empty();

   // multiple things come together in this function
   // - reservation or now scheduling
   // - scheduling within an AR or not
   // - initialize and uninitialized utilized_now_binding
   // independent of that we try to find out what is currently in use on the host for the specific scenario

   bool found_now_utilization = false;

   // If we have no binding utilization from a resource schedule as input, then we will try to find
   // the utilization from the host itself. This might still be uninitialized.
   if (in_reservation_mode) {
      DPRINTF("Host's %s reservation binding util. is:  %s\n", host.get<EH_name>().c_str(),
              host_in_use.to_product_topology_string().c_str());
      found_now_utilization = true;
   } else {
      ocs::tom::ConstElement<ocs::tom::RUE> utilization_slots =
         host.find_first_in<EH_resource_utilization, RUE_name>(SGE_ATTR_SLOTS);
      if (utilization_slots != nullptr) {
         const char *src = utilization_slots.get<RUE_utilized_now_binding_inuse>();
         if (src != nullptr) {
            host_in_use.reset_topology(src);
            found_now_utilization = true;
            DPRINTF("Host's %s binding now utilization is:    %s\n", host.get<EH_name>().c_str(),
                    host_in_use.to_product_topology_string().c_str());
         } else {
            DPRINTF("Host %s has still no binding now utilization\n", host.get<EH_name>().c_str());
         }
      } else {
         DPRINTF("Host %s has still no binding now utilization\n", host.get<EH_name>().c_str());
      }
   }

   // now assigment + now utilization not initialized + no AR scheduling => use the topology string as a starting point for binding
   if (!in_reservation_mode && !found_now_utilization) {
      const char *internal_topo = host.get<EH_internal_topology>();
      if (internal_topo != nullptr) {
         host_in_use.reset_topology(internal_topo);
         found_now_utilization = true;
         DPRINTF("Internal topology of host %s:            %s\n", host.get<EH_name>().c_str(),
                 host_in_use.to_product_topology_string().c_str());
      }
   }

   // For non-AR scheduling we are done
   if (a->ar == nullptr) {
      if (found_now_utilization) {
         DRETURN(true);
      } else {
         DPRINTF("Host %s has no initial now utilization (should not be possible)\n", host.get<EH_name>().c_str());
         DRETURN(false);
      }
   }

   // For AR scheduling we have to mask those parts of the topology that where not granted to the AR
   // this is independent of reservation or now scheduling
   TopologyString ar_in_use;
   const char *hostname = host.get<EH_name>();
   bool first_entry = true;
   for (ocs::tom::ConstElement<ocs::tom::GRU> granted_resource : a->ar.get<AR_granted_resources_list>()) {
      // skip resources that do not contain binding information
      if (static_cast<GrantedResources::Type>(granted_resource.get<GRU_type>()) !=
          GrantedResources::Type::GRU_BINDING_TYPE) {
         continue;
      }
      // skip resources that do not belong to the host
      if (sge_hostcmp(hostname, granted_resource.get<GRU_host>()) != 0) {
         continue;
      }

      // accumulate binding information of the AR
      for (ocs::tom::ConstElement<ocs::tom::ST> binding_in_use_elem : granted_resource.get<GRU_binding_inuse>()) {
         const char *bind_str = binding_in_use_elem.get<ST_name>();
         if (bind_str != nullptr) {
            if (first_entry) {
               ar_in_use.reset_topology(bind_str);
               first_entry = false;
            } else {
               TopologyString binding_to_add(bind_str);
               ar_in_use.mark_nodes_as_used_or_unused(binding_to_add, true);
            }
            found_now_utilization = true;
         }
      }
   }
   DPRINTF("Granted binding for AR on %s:            %s\n", host.get<EH_name>().c_str(),
           ar_in_use.to_product_topology_string().c_str());

   // Invert the binding string. The AR binds what can be used by jobs.
   ar_in_use.invert_binding();
   DPRINTF("Inverted granted binding for AR on %s:   %s\n", host.get<EH_name>().c_str(),
           ar_in_use.to_product_topology_string().c_str());

   // Remove the non-granted parts from the binding mask
   if (found_now_utilization) {
      host_in_use.mark_nodes_as_used_or_unused(ar_in_use, true);
   } else {
      host_in_use.reset_topology(ar_in_use.to_string(true, true, true, false, false, false));
   }
   DPRINTF("Final binding used for AR scheduling %s: %s\n", host.get<EH_name>().c_str(),
           host_in_use.to_product_topology_string().c_str());

   DRETURN(true);
}

/** @brief Applies additional constraints to the given binding in use
 *
 * This method takes the given binding_in_use which represents the 'current' state of the host
 * and applies additional constraints like job filter (-bfilter) and other constraints in the future.
 * The resulting binding_in_use_sorted is a sorted version of the final binding_in_use (-bsort).
 *
 * @param a                     Assignment data structure
 * @param binding_in_use        Topology string representing the current binding in use except for filtered units
 * @param binding_in_use_sorted Topology string representing the sorted final binding in use
 * @returns                     true if after applying all constraints there are still threads available
 */
bool
ocs::BindingSchedd::find_final_in_use(const sge_assignment_t *a, TopologyString& binding_in_use, TopologyString& binding_in_use_sorted) {
   DENTER(TOP_LAYER);

   // Remove first core if binding filter is set to 'first_core'
   if (a->filter_first_core) {
      if (const int node_id = binding_in_use.find_first_core(); node_id != TopologyString::NO_POS) {
         binding_in_use.mark_node_as_used_or_unused(node_id, true);
      }
   }

   // Remove all threads that are defined by an optional job specific filter (-bfilter)
   const std::string binding_filter = Job::binding_get_filter(a->job);
   DPRINTF("find_final_in_use: job filter is %s\n", binding_filter.c_str());
   if (!binding_filter.empty() && binding_filter != NONE_STR) {
      const TopologyString binding_filter_mask(binding_filter);
      bool same = TopologyString::is_same_topology(binding_in_use, binding_filter_mask);
      if (!same) {
         DPRINTF("find_final_in_use: filter does not match binding in use topology\n");
         DRETURN(false);
      }

      binding_in_use.mark_nodes_as_used_or_unused(binding_filter_mask, true);
   }

   // @todo CS-1547: If a job also requests RSMAPS and when those have a topology mask
   // we can remove all threads that can never match in case certain RSMAPS are already in use by others

   // @todo CS-1549: If affinity information is available and also enforced we can remove all threads
   // where the affinity mask will prevent scheduling

   // @todo CS-1551: If memory binding is active and constrains for NUMA memory (or caches) apply them
   // we can remove those threads belonging to NUMA nodes not having enough memory available

   // Finally, make a copy of the topology string and sort it (-bsort)
   const std::string binding_sort = Job::binding_get_sort(a->job);
   binding_in_use_sorted.reset_topology(binding_in_use.to_string(true, true, true, false, false, false));
   binding_in_use_sorted.sort_tree(binding_sort, 't');

   DRETURN(true);
}

/** @brief Returns true if binding checks and binding should not be done
 *
 * Binding is disabled if:
 *    - binding is disabled in the assignment structure (binding params of the configuration)
 *    - binding code would be called on other places than on host level
 *    - job is not requesting binding
 *    - job is requesting binding, but host does not provide binding information
 *      and configuration allows to schedule binding jobs to such hosts
 *
 * @param a     Assignment data structure
 * @param host  Object where binding should be checked (`EH`)
 * @return      true if a binding request can be ignored
 */
bool
ocs::BindingSchedd::ignore_binding(const sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::EH> host) {
   DENTER(TOP_LAYER);

   if (a == nullptr || host == nullptr || !a->is_binding_enabled
      || host == nullptr
      || a->job == nullptr || static_cast<ocs::tom::ElementData *>(a->job.get<JB_binding>()) == nullptr) {
      DRETURN(true);
   }

   // We have a binding request + host does not report topology + admin wants to allow binding job on such hosts
   if (a->do_binding_on_any_host && host.get<EH_internal_topology>() == nullptr) {
      DRETURN(true);
   }

   DRETURN(false);
}

/**
 * @brief Whether the free topology units limit the slots a request can get on a host
 *
 * That is only the case when the request carries a binding with at least one unit and the binding has to be
 * respected on this host. For every other request the booked slots alone decide how many are left, no matter which
 * units are in use. An implicit binding is part of the request already, qmaster adds it at submission.
 *
 * @param[in] a     the assignment being built, may be nullptr
 * @param[in] host  the execution host (`EH`), may be an empty handle
 *
 * @return true if a free unit has to be found for the slots, false if units do not matter for this request
 */
bool
ocs::BindingSchedd::binding_limits_slots(const sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::EH> host) {
   DENTER(TOP_LAYER);
   const bool limits = !ignore_binding(a, host) && Job::binding_get_amount(a->job) != 0;
   DRETURN(limits);
}

int
ocs::BindingSchedd::slots_reduced_to_available_maximum(const sge_assignment_t *a, int slots_max_available) {
   DENTER(TOP_LAYER);

   // if we do not know the number of available slots (e.g. value is not stored in resource diagram)
   // then we assume that there is no limit.
   if (slots_max_available <= 0) {
      slots_max_available = std::numeric_limits<int>::max();
      DPRINTF("slots_reduced_to_available_maximum: no information about available slots, assume no limit\n");
   }

   // the available maximum will now be reduced to the max number as specified by the allocation rule
   // @todo We operate on a->slots. But we call this function for every host - shouldn't we consider
   //       the already scheduled tasks (accu_host_slots) and whether we already have the master task?
   //       As it is now, why call it for every host? The data will never change and it is pretty expensive.
   int max{0};
   int slots{a->slots};
   if (a->mallocation_rule != nullptr) {
      const int max_slots_according_to_allocation_rule = a->mallocation_parsed;
      DPRINTF("slots_reduced_to_available_maximum: master allocation rule: %d\n", max_slots_according_to_allocation_rule);
      if (max_slots_according_to_allocation_rule == ALLOC_RULE_ROUNDROBIN) {
         DPRINTF("slots_reduced_to_available_maximum: master allocation rule is round robin, so we can only handle 1 slot at a time\n");
         max = 1;
         // Reduce the slot count (for slave hosts) by our one master task.
         slots -= 1;
      } else if (max_slots_according_to_allocation_rule > 0) {
         DPRINTF("slots_reduced_to_available_maximum: master allocation rule allows only %d slots\n", max_slots_according_to_allocation_rule);
         max = (MIN(slots_max_available, max_slots_according_to_allocation_rule));
         // Reduce the slot count (for slave hosts) by the allocation on the master host.
         slots -= max_slots_according_to_allocation_rule;
      }
   }
   // We always call pe_allocation_rule_slots, even with nullptr as allocation rule.
   // This indicates that it is a sequential job and the function will return 1.
   if (a->allocation_rule == nullptr) {
      max = 1;
   } else {
      int max_slots_according_to_allocation_rule = a->allocation_parsed;
      DPRINTF("slots_reduced_to_available_maximum: allocation rule: %d\n", max_slots_according_to_allocation_rule);
      if (max_slots_according_to_allocation_rule == ALLOC_RULE_ROUNDROBIN) {
         // $round_robin hands out the slots one at a time, but a host can get as many of them as
         // it has, like with $fill_up, so the binding has to be found for all of them (CS-3675)
         DPRINTF("slots_reduced_to_available_maximum: allocation rule is round robin, "
                 "so we can try to handle all available slots\n");
         DRETURN(slots_max_available);
      } else if (max_slots_according_to_allocation_rule > 0) {
         max_slots_according_to_allocation_rule = MIN(max_slots_according_to_allocation_rule, slots);
         DPRINTF("slots_reduced_to_available_maximum: allocation rule allows only %d slots\n", max_slots_according_to_allocation_rule);
         max = MAX(max, MIN(slots_max_available, max_slots_according_to_allocation_rule));
      }
   }

   if (max > 0) {
      DPRINTF("slots_reduced_to_available_maximum: final result: %d slots\n", max);
      DRETURN(max);
   }

   // for ALLOC_RULE_FILLUP or if value is unknown
   DPRINTF("slots_reduced_to_available_maximum: allocation rule is fill up or unknown, so we can try to handle all available slots\n");
   DRETURN(slots_max_available);
}

/**
 * @brief Tries a binding and reports how many slots could be bound
 *
 * Nothing is booked - this only answers whether and how far the host can
 * satisfy the binding request, so the scheduler can compare hosts. The
 * counterpart that commits the decision is apply_strategy().
 *
 * @param[in] a               the assignment being built
 * @param[in] host            the execution host (`EH`)
 * @param[in] slots           number of slots offered on this host
 * @param[in] binding_in_use  topology units already taken on this host
 *
 * @return the number of slots a binding could be found for; `slots` when
 *         binding is not requested or has to be ignored, 0 when none fits
 */
double
ocs::BindingSchedd::test_strategy(const sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::EH> host,
                                  double slots, const TopologyString &binding_in_use) {
   DENTER(TOP_LAYER);

   // Without a binding to respect the units in use do not matter
   if (!binding_limits_slots(a, host)) {
      DPRINTF("max_binding_idleness: slots are not limited by binding\n");
      DRETURN(slots);
   }

   // Reduce slots to available maximum (available or according to allocation rule)
   const unsigned binding_amount = Job::binding_get_amount(a->job);
   slots = slots_reduced_to_available_maximum(a, static_cast<int>(slots));

   // Use the given binding in use and apply additional filter based on context and do sort
   TopologyString tmp_binding_in_use(binding_in_use.to_string(true, true, true, false, false, false));
   TopologyString tmp_binding_in_use_sorted;
   bool ret = find_final_in_use(a, tmp_binding_in_use, tmp_binding_in_use_sorted);
   if (!ret) {
      DRETURN(0);
   }

   // Adapt binding unit if topology does not provide that unit
   BindingUnit::Unit binding_unit = Job::binding_get_unit(a->job);
   binding_unit = tmp_binding_in_use.adapt_binding_unit(binding_unit);

   // handle different binding types
   const BindingType::Type binding_type = Job::binding_get_type(a->job);
   const BindingStart::Start binding_start = Job::binding_get_start(a->job);
   const BindingStop::Stop binding_end = Job::binding_get_stop(a->job);
   if (binding_type == BindingType::HOST) {

      // host binding can handle all slots per definition
      auto ids = tmp_binding_in_use_sorted.find_n_packed_units(binding_amount, binding_unit, binding_start, binding_end);
      if (ids.size() >= binding_amount) {
         // enough units found -> report that requested slots are idle
         DPRINTF("max_binding_idleness: enough units found for host-binding of %f slots\n", slots);
         DRETURN(slots);
      }

   } else if (binding_type == BindingType::SLOT) {
      int max_slots = 0;

      // find the requested binding for all slots
      for (max_slots = 0; max_slots < slots; max_slots++) {
         auto ids = tmp_binding_in_use_sorted.find_n_packed_units(binding_amount, binding_unit, binding_start, binding_end);
         if (ids.size() < binding_amount) {
            break;
         }

         // add the task binding to the sorted binding mask so that we can continue
         // finding the next binding for the next task on the remaining units
         tmp_binding_in_use_sorted.mark_units_as_used_or_unused(ids, binding_unit, true);
      }

      if (max_slots > 0) {
         const double min = std::min<double>(max_slots, slots);
         DPRINTF("max_binding_idleness: units found for slots-binding of %f/%f slots\n", min, slots);
         DRETURN(min);
      }
   }

   DPRINTF("max_binding_idleness: no binding found for %s\n", host.get<EH_name>().c_str());
   DRETURN(0.0);
}

/**
 * @brief Renders a vector of integers for a debug message
 *
 * @param[in] vec the vector to render
 *
 * @return the elements as `[a, b, c]`
 */
std::string vector_to_string(const std::vector<int>& vec) {
    std::ostringstream oss;
    oss << "[";
    for (size_t i = 0; i < vec.size(); ++i) {
        oss << vec[i];
        if (i + 1 < vec.size()) oss << ", ";
    }
    oss << "]";
    return oss.str();
}


/**
 * @brief Applies the binding strategy and stores the decision in the assignment
 *
 * Unlike test_strategy(), this actually books the topology units the job gets
 * into `a->binding_to_use`, from where copy_strategy() moves them onto the
 * granted destination identifiers.
 *
 * @param[in,out] a            the assignment, receives the chosen binding
 * @param[in]     slots        number of slots to bind on this host
 * @param[in]     host         the execution host (`EH`)
 * @param[in,out] topo_in_use  topology units already taken; the units this
 *                             call books are added
 *
 * @return the number of slots a binding could be found for, which is `slots`
 *         when binding is not requested or has to be ignored
 */
int
ocs::BindingSchedd::apply_strategy(sge_assignment_t *a, int slots, const ocs::tom::ConstElement<ocs::tom::EH> host,
                                   TopologyString& topo_in_use) {
   DENTER(TOP_LAYER);

   // We can handle all slots (with respect to binding) if binding can or has to be ignored
   if (ignore_binding(a, host)) {
      DPRINTF("find_binding: binding ignored for host %s\n", host != nullptr ? host.get<EH_name>().c_str() : "unknown");
      DRETURN(slots);
   }

   // No units requested?
   const char *hostname = host.get<EH_name>();
   unsigned binding_amount = Job::binding_get_amount(a->job);
   if (binding_amount == 0) {
      DPRINTF("find_binding: no binding amount requested\n");
      DRETURN(slots);
   }

   // Early exit in the case of host binding when binding was already done. We know per definition that we can
   // handle all slots if the host binding was done once.
   BindingType::Type binding_type= Job::binding_get_type(a->job);
   ocs::tom::Element<ocs::tom::BN> binding_done =
         a->binding_to_use->find_first<BN_specific_hostname>(ocs::tom::Host(hostname));
   if (binding_type == BindingType::HOST && binding_done != nullptr) {
      DPRINTF("find_binding: host binding already done for host %s\n", hostname);
      DRETURN(slots);
   }

   // Reduce slots to available maximum (available or according to allocation rule)
   slots = slots_reduced_to_available_maximum(a, slots);

   // Use the given binding in use and apply additional filter based on context and do sort
   TopologyString topo_in_use_sorted;
   find_initial_in_use(a, host, topo_in_use);
   bool ret = find_final_in_use(a, topo_in_use, topo_in_use_sorted);
   if (!ret) {
      DPRINTF("find_binding: failed to find binding (filter cannot be applied) %s\n", hostname);
      DRETURN(0);
   }

#ifdef WITH_EXTENSIONS
#endif

   DPRINTF("find_binding: final binding in use on host %s is %s\n", hostname, topo_in_use.to_product_topology_string().c_str());
   DPRINTF("find_binding: sorted final binding in use is %s\n", topo_in_use_sorted.to_product_topology_string().c_str());

   // Adapt binding unit if topology does not provide that unit
   BindingUnit::Unit binding_unit = Job::binding_get_unit(a->job);
   binding_unit = topo_in_use.adapt_binding_unit(binding_unit);

   // Find host and slot-based binding
   BindingStart::Start binding_start = Job::binding_get_start(a->job);
   BindingStop::Stop binding_end = Job::binding_get_stop(a->job);
   if (binding_type == BindingType::HOST) {
      DPRINTF("Host based binding with %d slots requested\n", slots);

      // find the requested binding using the sorted topology string
      auto ids = topo_in_use_sorted.find_n_packed_units(binding_amount, binding_unit, binding_start, binding_end);
      if (ids.size() < binding_amount) {
         DPRINTF("find_binding: not enough units found for binding request (only %zu/%u)\n", ids.size(),
                 binding_amount);
         DRETURN(0); // host binding cannot be fulfilled
      }
      DPRINTF("find_binding: found units %s for slot %d on host %s\n", vector_to_string(ids).c_str(), slots, hostname);

      // create a binding mask that only contains those units that we will bind for this host binding
      TopologyString binding_to_use(topo_in_use.to_string(true, true, true, false, false, true));

      // mark the found units as used in the binding mask but do not update characteristics this is too costly and not needed
      bool handle_characteristics = false;

      binding_to_use.mark_units_as_used_or_unused(ids, binding_unit, true, handle_characteristics);
      DPRINTF("find_binding: host binding for this job will be %s\n", binding_to_use.to_product_topology_string().c_str());

      // store the binding decision in the assignment structure
      if (!a->binding_to_use) {
         a->binding_to_use = ocs::tom::ListPtr<ocs::tom::BN>::create("");
      }
      auto binding_done = a->binding_to_use->emplace_back<BN_specific_hostname>(ocs::tom::Host(hostname));
      binding_done.set<BN_specific_binding>(binding_to_use.to_string(true, true, true, false, false, false).c_str());
      binding_done.set<BN_specific_binding_list>(nullptr);
      DRETURN(slots);
   } else if (binding_type == BindingType::SLOT) {

      DPRINTF("Slots based binding with %d slots requested\n", slots);

      // Find the initial ID for the next task binding if there are already bindings otherwise start with 0
      uint32_t next_binding_id_for_task = 0;
      if (binding_done != nullptr) {
         next_binding_id_for_task =
               static_cast<uint32_t>(binding_done.get<BN_specific_binding_list>().size());
      }

      // ignore characteristics when handling binding masks.
      bool handle_characteristics = false;

      // Use the current binding on the host as a starting point for the binding decision
      // or continue binding at that position where it previously finished on that host (e.g. PE round_robin)
      TopologyString host_binding_to_use;
      if (binding_done == nullptr) {
         host_binding_to_use.reset_topology(topo_in_use.to_string(true, true, handle_characteristics, false, false, false));
      } else {
         host_binding_to_use.reset_topology(binding_done.get<BN_specific_binding>());
      }

      // find binding for each slot
      TopologyString task_binding_to_use;
      int max_slots;
      for (max_slots = 0; max_slots < slots; max_slots++) {

         // find the requested binding with the sorted topology string
         auto ids = topo_in_use_sorted.find_n_packed_units(binding_amount, binding_unit, binding_start, binding_end);
         if (ids.size() < binding_amount) {
            DPRINTF("find_binding: not enough units found for binding request (only %zu/%u)\n", ids.size(),
                    binding_amount);
            break;
         }
         DPRINTF("find_binding: found units %s for slot %d on host %s\n", vector_to_string(ids).c_str(), max_slots, hostname);

         // create a binding mask that only contains those units that we will bind for this task (slot)
         // and store it in the assignment structure for later use in the gdil element
         task_binding_to_use.reset_topology(topo_in_use.to_string(true, true, handle_characteristics, false, false, true));
         task_binding_to_use.mark_units_as_used_or_unused(ids, binding_unit, true, handle_characteristics);
         if (binding_done == nullptr) {
            if (!a->binding_to_use) {
               a->binding_to_use = ocs::tom::ListPtr<ocs::tom::BN>::create("");
            }
            binding_done = a->binding_to_use->emplace_back<BN_specific_hostname>(ocs::tom::Host(hostname));
         }
         ocs::tom::Element<ocs::tom::ST> binding_for_task =
            binding_done.emplace_back_in<BN_specific_binding_list, ST_id>(next_binding_id_for_task++);
         binding_for_task.set<ST_name>(task_binding_to_use.to_string(true, true, handle_characteristics, false, false,
                                                                     false).c_str());

         // add the task binding to the host binding mask
         host_binding_to_use.mark_units_as_used_or_unused(ids, binding_unit, true, handle_characteristics);

         // add the task binding to the actual binding lists (unsorted and sorted) so that we can continue
         // finding the next binding for the next task on the remaining units
         topo_in_use_sorted.mark_units_as_used_or_unused(ids, binding_unit, true);
      }

      // exit if no binding was found
      if (max_slots == 0) {
         DPRINTF("find_binding: no binding possible for all %d task(s)\n", slots);
         DRETURN(0);
      }

      // store the combined host binding decision in the assignment structure
      if (binding_done) {
         binding_done.set<BN_specific_binding>(host_binding_to_use.to_string(true, true, handle_characteristics, false,
                                                                             false, false).c_str());
         DPRINTF("find_binding: slot binding for all tasks on will give us binding %s\n", host_binding_to_use.to_product_topology_string().c_str());
      }

      DRETURN(max_slots);
   } else {
      // binding type isn't supported
      DRETURN(0);
   }

   // no binding was requested => job gets what it wants => return with success for all slots
   DRETURN(slots);
}

/**
 * @brief Copies the binding decision from the assignment onto the gdil
 *
 * apply_strategy() leaves the decision in the assignment; this writes it into
 * the granted destination identifier list, which is what is sent to qmaster
 * and ends up at the execution host.
 *
 * @param[in] a the assignment carrying the binding decision
 *
 * @return true on success, false if the decision could not be copied
 */
bool
ocs::BindingSchedd::copy_strategy(const sge_assignment_t *a) {
   DENTER(TOP_LAYER);
   bool host_specific_binding = false;
   bool task_specific_binding = false;

   // copy the host specific binding from the assignment to the gdil element
   for (auto jg_elem : *a->gdil) {
      const char *hostname = jg_elem.get<JG_qhostname>();

      // try to find a binding for the host
      ocs::tom::Element<ocs::tom::BN> binding_elem =
            a->binding_to_use->find_first<BN_specific_hostname>(ocs::tom::Host(hostname));
      if (binding_elem == nullptr) {
         DPRINTF("copy_binding: no binding found for host %s\n", hostname);
         DRETURN(true);
      }

      // check if the binding list for tasks is available
      ocs::tom::List<ocs::tom::ST> task_binding_list = binding_elem.get<BN_specific_binding_list>();
      if (task_binding_list == nullptr) {
         host_specific_binding = true;
      } else {
         task_specific_binding = true;
      }

      if (host_specific_binding) {
         DPRINTF("copy_binding: host specific binding for host %s\n", hostname);

         // copy the binding decision for the host (either for one task or for all tasks share the same binding)
         const char *binding_str = binding_elem.get<BN_specific_binding>();
         ocs::tom::Element<ocs::tom::ST> jg_to_use = jg_elem.emplace_back_in<JG_binding_to_use, ST_id>(0);
         jg_to_use.set<ST_name>(binding_str);
      } else if (task_specific_binding) {
         DPRINTF("copy_binding: task specific binding for host %s\n", hostname);

         uint32_t slots = jg_elem.get<JG_slots>();

         // create the binding list in the granted element that will hold all task bindings
         ocs::tom::List<ocs::tom::ST> jg_binding_list = jg_elem.get<JG_binding_to_use>();
         if (jg_binding_list == nullptr) {
            auto new_binding_list = ocs::tom::ListPtr<ocs::tom::ST>::create("binding_touse");
            jg_binding_list = *new_binding_list;
            jg_elem.set<JG_binding_to_use>(std::move(new_binding_list));
         }

         // copy the binding decision for the amount of tasks that where granted
         while (slots > 0) {

            // get the first binding for a task
            const auto task_binding_elem = task_binding_list.front();
            if (task_binding_elem == nullptr) {
               DPRINTF("copy_binding: something went wrong, no task binding found for slot %d\n", slots);
               DRETURN(false);
            }

            // move the element from the task binding list to the granted element
            ocs::TopologyString task_binding(task_binding_elem.get<ST_name>());
            DPRINTF("copy_binding: moved task binding %s for slot %d\n", task_binding.to_product_topology_string().c_str(), slots);
            jg_binding_list.push_back(task_binding_list.extract(task_binding_elem));

            // handle the next slot's binding
            slots--;
         }
      }
   }

   DRETURN(true);
}
