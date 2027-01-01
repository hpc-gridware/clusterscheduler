/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *   Copyright: 2001 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Implementation of the resource quota matching
 */

#include <climits>
#include <string>

#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_advance_reservation.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_resource_quota.h"
#include "sgeobj/sge_resource_quota_service.h"
#include "sgeobj/sge_resource_utilization.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_RQL.h"
#include "sgeobj/tom/ocs_tom_RQR.h"
#include "sgeobj/tom/ocs_tom_RQRL.h"
#include "sgeobj/tom/ocs_tom_RQS.h"
#include "sgeobj/tom/ocs_tom_RUE.h"

#include "sched/schedd_message.h"
#include "sched/msg_schedd.h"

#include "sge_complex_schedd.h"
#include "sge_resource_utilization.h"
#include "sge_schedd_text.h"
#include "sge_select_queue.h"
#include "sge_select_queue_rqs.h"
#include "sort_hosts.h"

static void rqs_can_optimize(ocs::tom::ConstElement<ocs::tom::RQR> rule, bool *host, bool *queue, sge_assignment_t *a);
static void rqs_expand_cqueues(ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a);
static void rqs_expand_hosts(ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a);
static bool cqueue_shadowed(ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a);
static bool host_shadowed(ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a);
static void rqs_excluded_hosts(ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a);
static void rqs_excluded_cqueues(ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a);
static bool cqueue_shadowed_by(const char *cqname, ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a);
static bool host_shadowed_by(const char *host, ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a);
static bool rqs_set_dynamical_limit(ocs::tom::Element<ocs::tom::RQRL> limit,
                                    ocs::tom::ConstElement<ocs::tom::EH> global_host,
                                    ocs::tom::ConstElement<ocs::tom::EH> exec_host,
                                    ocs::tom::ConstList<ocs::tom::CE> centry);

/**
 * @brief Is the limitation reached for a queue instance
 *
 * The function verifies no limitation is reached for the specific job request
 * and queue instance
 *
 * The implicit slots request and a default request are kept in the assignment, see
 * ocs_assignment_implicit_slots_request() and #sge_assignment_t::default_request.
 *
 * @param[in,out] a     job info structure
 * @param[in]     rule  resource quota rule (RQR)
 * @param[in]     host  host name
 * @param[in]     queue queue name
 * @param[out]    start start time of job
 *
 * @return #DISPATCH_OK job can be scheduled, #DISPATCH_NEVER_CAT no jobs of this category will be scheduled,
 *         #DISPATCH_NOT_AT_TIME job can be scheduled later, #DISPATCH_MISSING_ATTR rule does not match the
 *         requested attributes
 *
 * @note MT-NOTE: rqs_limitation_reached() is MT safe as long as each thread uses its own assignment
 */
static dispatch_t rqs_limitation_reached(sge_assignment_t *a, const ocs::tom::Element<ocs::tom::RQR> rule,
                                         const char *host, const char *queue, uint64_t *start) {
   DENTER(TOP_LAYER);
   dispatch_t ret = DISPATCH_MISSING_ATTR;
   const auto exec_host = ocs::tom::ConstElement<ocs::tom::EH>::from_typed(host_list_locate(a->host_list, host));
   // kept per thread and reused: this runs per rule and queue instance, so it allocates only until the buffers are
   // large enough; nothing in here calls rqs_limitation_reached() again
   static thread_local std::string rue_name;
   static thread_local std::string reason;

   // the limits are changed: rqs_set_dynamical_limit() caches the evaluated value of a dynamic limit in RQRL_dvalue
   for (const auto limit : rule.get<RQR_limit>()) {
      bool       is_forced = false;
      const char *limit_name = limit.get<RQRL_name>();
      // the complex definition is read only: in qmaster a->centry_list is the master complex list
      const auto raw_centry = centry_list_locate(a->centry_list, limit_name);

      if (raw_centry == nullptr) {
         DPRINTF("ignoring limit %s because not defined", limit_name);
         continue;
      } else {
         DPRINTF("checking limit %s\n", raw_centry.get<CE_name>());
      }

      is_forced = raw_centry.get<CE_requestable>() == REQU_FORCED;
      const auto job_centry_list = job_get_hard_resource_listRW(a->job);
      // @todo CS-400: we only need job_centry. Have a function searching it in the 3 possible request lists
      ocs::tom::ConstElement<ocs::tom::CE> job_centry = centry_list_locate(job_centry_list, limit_name);

      /* check for implicit slot and default request */
      if (job_centry == nullptr) {
         if (strcmp(raw_centry.get<CE_name>(), SGE_ATTR_SLOTS) == 0) {
            job_centry = ocs_assignment_implicit_slots_request(a);
         } else if (raw_centry.get<CE_defaultval>() != nullptr && raw_centry.get<CE_consumable>()) {
            // CS-459: parsed once by qmaster, 0 if the default does not parse
            const double request = raw_centry.get<CE_default_doubleval>();

            /* default requests with zero value are ignored */
            if (request == 0.0 && raw_centry.get<CE_relop>() != CMPLXEXCL_OP) {
               continue;
            }
            // the request is built in the scratch element of the assignment, with the fields
            // ri_time_by_slots() reads of a request
            if (!a->default_request) {
               a->default_request = ocs::tom::ElementPtr<ocs::tom::CE>::create();
            }
            a->default_request->set<CE_name>(raw_centry.get<CE_name>());
            a->default_request->set<CE_valtype>(raw_centry.get<CE_valtype>());
            a->default_request->set<CE_relop>(raw_centry.get<CE_relop>());
            a->default_request->set<CE_stringval>(raw_centry.get<CE_defaultval>());
            a->default_request->set<CE_doubleval>(request);
            job_centry = *a->default_request;
            DPRINTF("using default request for %s!\n", raw_centry.get<CE_name>());
         } else if (is_forced) {
            schedd_mes_add(a->monitor_alpp, a->monitor_next_run, a->job_id,
                           SCHEDD_INFO_NOTREQFORCEDRES);
            ret = DISPATCH_NEVER_CAT;
            break;
         } else {
            /* ignoring because centry was not requested and is no consumable */
            DPRINTF("complex not requested!\n");
            continue;
         }
      }

      if (rqs_set_dynamical_limit(limit, ocs::tom::ConstElement<ocs::tom::EH>::from_typed(a->gep), exec_host,
                                  a->centry_list)) {
         const auto rue_list = limit.get<RQRL_usage>();
         uint64_t tmp_time = a->start;

         /* create tmp_centry_list */
         auto tmp_centry_list = ocs::tom::ListPtr<ocs::tom::CE>::create("");
         auto tmp_centry_elem = raw_centry.clone();
         tmp_centry_elem->set<CE_stringval>(limit.get<RQRL_value>());
         tmp_centry_elem->set<CE_doubleval>(limit.get<RQRL_dvalue>());
         tmp_centry_list->push_back(std::move(tmp_centry_elem));

         /* create tmp_rue_list */
         auto tmp_rue_list = ocs::tom::ListPtr<ocs::tom::RUE>::create("");
         ocs_rqs_rue_name(rue_name, rule, a->user, a->project, host, queue, nullptr);
         const auto rue = rue_list.find_first<RUE_name>(rue_name.c_str());
         auto tmp_rue_elem = rue != nullptr ? rue.clone() : ocs::tom::ElementPtr<ocs::tom::RUE>::create();
         tmp_rue_elem->set<RUE_name>(limit_name);
         tmp_rue_list->push_back(std::move(tmp_rue_elem));

         reason.clear();
         ocs::TopologyString binding_inuse;
         ret = ri_time_by_slots(a, job_centry, nullptr, tmp_centry_list.get(), tmp_rue_list.get(),
                                nullptr, nullptr, reason, false, 1,
                                DOMINANT_LAYER_RQS, 0.0, &tmp_time, SGE_RQS_NAME, binding_inuse);
         if (ret != DISPATCH_OK) {
            DPRINTF("denied because: %s\n", reason.c_str());
            break;
         }

         if (a->is_reservation && ret == DISPATCH_OK) {
            *start = tmp_time;
         }
      }
   }

   DRETURN(ret);
}

/**
 * @brief Rule out queues/hosts whenever possible
 *
 * This function tries to rule out hosts and cluster queues after a
 * quota exeeding was found for a limitation rule with specific queue
 * instance.
 * When a limitation was exeeded that applies to the entire
 * cluster 'true' is returned, 'false' otherwise.
 *
 * @param a Scheduler assignment type
 * @param rule The exeeded rule
 * @param rule_name Name of the rule (monitoring only)
 * @param queue_name Cluster queue name
 * @param host_name Host name
 *
 * @return True upon global limits exceeding
 *
 * @note MT-NOTE: rqs_exceeded_sort_out() is MT safe
 */
static bool rqs_exceeded_sort_out(sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::RQR> rule,
                                  const std::string &rule_name, const char *queue_name, const char *host_name) {
   DENTER(TOP_LAYER);

   bool cq_global = is_cqueue_global(rule);
   bool eh_global = is_host_global(rule);

   if ((!cq_global && !eh_global) || (cq_global && eh_global &&
         (is_cqueue_expand(rule) || is_host_expand(rule)))) { /* failure at queue instance limit */
      DPRINTF("QUEUE INSTANCE: resource quota set %s deny job execution on %s@%s\n",
              rule_name.c_str(), queue_name, host_name);
      DRETURN(false);
   }

   if (cq_global && eh_global) { /* failure at a global limit */
      bool host_shadowed, queue_shadowed;

      rqs_can_optimize(rule, &host_shadowed, &queue_shadowed, a);
      if (!host_shadowed && !queue_shadowed) {
         DPRINTF("GLOBAL: resource quota set %s deny job execution globally\n", rule_name.c_str());
         DRETURN(true);
      }

      if (host_shadowed && queue_shadowed) {
         rqs_excluded_cqueues(rule, a);
         rqs_excluded_hosts(rule, a);
         DPRINTF("QUEUE INSTANCE: resource quota set %s deny job execution on %s@%s\n", rule_name.c_str(), queue_name,
                 host_name);
         DRETURN(false);
      }

      if (queue_shadowed) {
         rqs_excluded_cqueues(rule, a);
         DPRINTF("QUEUE: resource quota set %s deny job execution in all its queues\n", rule_name.c_str());
      } else { /* must be host_shadowed */
         rqs_excluded_hosts(rule, a);
         DPRINTF("HOST: resource quota set %s deny job execution in all its queues\n", rule_name.c_str());
      }

      DRETURN(false);
   }

   if (!cq_global) { /* failure at a cluster queue limit */

      if (host_shadowed(rule, a)) {
         DPRINTF("QUEUE INSTANCE: resource quota set %s deny job execution on %s@%s\n", rule_name.c_str(), queue_name,
                 host_name);
         DRETURN(false);
      }

      if (rule.get<RQR_filter_queues>().get<RQRF_expand>()) {
         if (!a->skip_cqueue_list) {
            a->skip_cqueue_list = ocs::tom::ListPtr<ocs::tom::CTI>::create("");
         }
         a->skip_cqueue_list->emplace_back<CTI_name>(queue_name);
         DPRINTF("QUEUE: resource quota set %s deny job execution in queue %s\n", rule_name.c_str(), queue_name);
      } else {
         rqs_expand_cqueues(rule, a);
         DPRINTF("QUEUE: resource quota set %s deny job execution in all its queues\n", rule_name.c_str());
      }

      DRETURN(false);
   }

   /* must be (!eh_global) */
   { /* failure at a host limit */

      if (cqueue_shadowed(rule, a)) {
         DPRINTF("QUEUE INSTANCE: resource quota set %s deny job execution on %s@%s\n", rule_name.c_str(), queue_name,
                 host_name);
         DRETURN(false);
      }

      if (rule.get<RQR_filter_hosts>().get<RQRF_expand>()) {
         if (!a->skip_host_list) {
            a->skip_host_list = ocs::tom::ListPtr<ocs::tom::CTI>::create("");
         }
         a->skip_host_list->emplace_back<CTI_name>(host_name);
         DPRINTF("HOST: resource quota set %s deny job execution at host %s\n", rule_name.c_str(), host_name);
      } else {
         rqs_expand_hosts(rule, a);
         DPRINTF("HOST: resource quota set %s deny job execution at all its hosts\n", rule_name.c_str());
      }

      DRETURN(false);
   }
}

/**
 * @brief Rule out queues/hosts whenever possible
 *
 * Function wrapper around rqs_exceeded_sort_out() for parallel jobs.
 * In contrast to the sequential case global limit exeeding is handled
 * by adding all cluster queue names to the a->skip_cqueue_list.
 *
 * @param a Scheduler assignment type
 * @param rule The exeeded rule
 * @param rule_name Name of the rule (monitoring only)
 * @param queue_name Cluster queue name
 * @param host_name Host name
 *
 * @note MT-NOTE: rqs_exceeded_sort_out_par() is MT safe
 */
static void rqs_exceeded_sort_out_par(sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::RQR> rule,
                                      const std::string &rule_name, const char *queue_name, const char *host_name) {
   if (rqs_exceeded_sort_out(a, rule, rule_name, queue_name, host_name)) {
      rqs_expand_hosts(rule, a);
   }
}

// A parallel job books a HOST consumable once on every host it runs on, and qmaster debits each
// of these bookings in a resource quota limit (debit_job_from_rqs(), rqs_debit_consumable()). For
// the resource quota layer, ri_slots_by_time() returns INT_MAX slots for a HOST consumable as soon
// as the limit can be granted once, so the slot counting in a->limit_list alone does not see that
// every further host of the job books the limit once more (CS-3608). Two kinds of helper entries
// in a->limit_list (RQL) count the bookings per host:
//    H#<limit instance>          RQL_slots: how many more hosts may still book the limit instance
//    HB#<limit instance>@<host>  RQL_slots: slots debited on that host (the host booked the limit)
// A limit instance of a rule with a host filter (e.g. "hosts {*}") contains the host name, so only
// one host ever books it, and the counting has no effect there.

/**
 * @brief Name of the helper entry holding the number of hosts that may still book a limit instance
 *
 * @param[out] buffer     the buffer the name is built in
 * @param[in]  limit_name the name of the limit instance, as used for its entry in a->limit_list
 * @return the name of the helper entry, valid until the buffer is written again
 */
static const char *
rqs_host_budget_name(std::string &buffer, const char *limit_name) {
   buffer.assign("H#").append(limit_name);
   return buffer.c_str();
}

/**
 * @brief Name of the helper entry recording that a host has booked a limit instance
 *
 * @param[out] buffer     the buffer the name is built in
 * @param[in]  limit_name the name of the limit instance, as used for its entry in a->limit_list
 * @param[in]  host       the host name
 * @return the name of the helper entry, valid until the buffer is written again
 */
static const char *
rqs_host_booking_name(std::string &buffer, const char *limit_name, const char *host) {
   buffer.assign("HB#").append(limit_name).append(1, '@').append(host);
   return buffer.c_str();
}

/**
 * @brief Number of hosts on which a parallel job can still book a HOST consumable limit
 *
 * Every host of the job books the amount the job requests globally or for its slave tasks once.
 * A request for the master task only (-scope master) is booked once per job, on the master host,
 * so it is not counted per host. The amount used is taken the same way ri_slots_by_time() takes
 * it: the current utilization, or the maximum utilization over the time frame of the job for
 * resource reservation and when reservations are scheduled.
 *
 * @param[in] a          the assignment
 * @param[in] raw_centry the complex definition of the limit
 * @param[in] limit      the limit, RQRL_dvalue is already evaluated
 * @param[in] rue_name   name of the usage entry of the limit instance in RQRL_usage
 * @return the number of hosts, INT_MAX if the job does not request the complex globally or for its
 *         slave tasks
 */
static int
rqs_host_budget(sge_assignment_t *a, const ocs::tom::ConstElement<ocs::tom::CE> raw_centry,
                const ocs::tom::ConstElement<ocs::tom::RQRL> limit, const char *rue_name) {
   DENTER(TOP_LAYER);

   const char *name = raw_centry.get<CE_name>();
   double request = 0.0;
   for (uint32_t scope : {JRS_SCOPE_GLOBAL, JRS_SCOPE_SLAVE}) {
      double value = 0.0;
      if (job_get_contribution_by_scope(a->job, name, &value, raw_centry, scope)) {
         request = std::max(request, value);
      }
   }
   if (request <= 0.0) {
      DRETURN(INT_MAX);
   }

   double total = limit.get<RQRL_dvalue>();
   double used = 0.0;
   const auto rue = limit.get<RQRL_usage>().find_first<RUE_name>(rue_name);
   if (rue != nullptr) {
      if (a->is_reservation || a->is_advance_reservation || a->is_schedule_based ||
          !rue.get<RUE_utilized>().empty()) {
         uint64_t start = a->is_reservation ? a->start : a->now;
         ocs::TopologyString binding_inuse;
         used = utilization_max(a, nullptr, rue, start, a->duration, total, request, 1, false,
                                binding_inuse);
      } else {
         used = rue.get<RUE_utilized_now>();
      }
   }

   double hosts = (total - used) / request;
   int ret;
   if (hosts <= 0.0) {
      ret = 0;
   } else if (hosts >= INT_MAX) {
      ret = INT_MAX;
   } else {
      ret = static_cast<int>(hosts);
   }
   DPRINTF("rqs_host_budget(%s, %s): limit %f, used %f, request %f -> %d hosts\n", name, rue_name,
           total, used, request, ret);

   DRETURN(ret);
}

/**
 * @brief Dertermine number of slots avail within
 *
 * This function iterates for a queue instance over all resource quota sets
 * and evaluates the number of slots available.
 *
 * @param a job info structure (in)
 * @param slots out: # free slots
 * @param qep queue instance (`QU`)
 * @param need_master a master task still has to be placed
 * @param is_master_queue this queue instance already carries the master task
 *
 * @return #DISPATCH_OK when an assignment was found, #DISPATCH_NEVER_CAT when
 *         no job of that category can ever get one
 *
 * @note MT-NOTE: parallel_rqs_slots_by_time() is not MT safe
 *
 * @see ri_time_by_slots()
 */
dispatch_t
parallel_rqs_slots_by_time(sge_assignment_t *a, int *slots, const ocs::tom::Element<ocs::tom::QU> qep, bool need_master,
                           bool is_master_queue) {
   DENTER(TOP_LAYER);

   dispatch_t result = DISPATCH_OK;
   int tslots = INT_MAX;
   const char* queue = qep.get<QU_qname>();
   const char* host = qep.get<QU_qhostname>();

   if (!a->rqs_list.empty()) {
      const char* user = a->user;
      const char* group = a->group;
      const auto grp_list = a->grp_list;
      const char* project = a->project;
      const char* pe = a->pe_name;
      ocs::tom::Element<ocs::tom::RQL> rql;
      // kept per thread and reused: this runs per queue instance, so it allocates only until the buffers are large
      // enough; nothing in here calls parallel_rqs_slots_by_time() again
      static thread_local std::string rule_name;
      static thread_local std::string rue_string;
      static thread_local std::string limit_name_buffer;
      const auto exec_host = ocs::tom::ConstElement<ocs::tom::EH>::from_typed(host_list_locate(a->host_list, host));

      SCHED_PROF_INC(a->pi, par_rqs);

      for (const auto rqs : ocs::tom::ConstList<ocs::tom::RQS>(a->rqs_list)) {
         /* ignore disabled rule sets */
         if (!rqs.get<RQS_enabled>()) {
            continue;
         }
         rule_name.clear();
         const auto rule = ocs_rqs_matching_rule(rqs, user, group, grp_list, project, pe, host, queue, a->acl_list,
                                                 a->hgrp_list, rule_name);
         if (rule != nullptr) {
            ocs_rqs_rue_name(rue_string, rule, user, project, host, queue, pe);
            limit_name_buffer.assign(rule_name).append(1, '=').append(rue_string);
            // stays valid for this rule: limit_name_buffer is not written again before the next rule
            const char *limit_s = limit_name_buffer.c_str();

            /* reuse earlier result */
            if ((rql=a->limit_list->find_first<RQL_name>(limit_s))) {
               result = (dispatch_t)rql.get<RQL_result>();
               tslots = std::min(tslots, rql.get<RQL_slots>());

               // build the minimum
               qep.and_bits<QU_tagged4schedule>(rql.get<RQL_tagged4schedule>());

               DPRINTF("parallel_rqs_slots_by_time(%s@%s) result %d slots %d for " SFQ " (cache)\n",
                       queue, host, result, tslots, limit_s);
            } else {
               int ttslots = INT_MAX;
               // hosts that may still book the HOST consumable limits of the rule, -1: none
               int host_budget = -1;

               /* default value or set in match_static_queue() */
               uint32_t tagged_for_schedule_old = qep.get<QU_tagged4schedule>();
               qep.set<QU_tagged4schedule>(TAG4SCHED_ALL);

               for (const auto limit : rule.get<RQR_limit>()) {
                  const char *limit_name = limit.get<RQRL_name>();

                  const auto raw_centry = centry_list_locate(a->centry_list, limit_name);
                  if (raw_centry == nullptr) {
                     DPRINTF("ignoring limit %s because not defined", limit_name);
                     continue;
                  } else {
                     DPRINTF("checking limit %s\n", raw_centry.get<CE_name>());
                  }

                  // @todo CS-400 need to check all request lists
                  const auto job_centry_list =
                     job_get_hard_resource_listRW(a->job);
                  // @todo do we really need to pass the whole job_centry_list info functions below,
                  //       or could we create a sub-list with just the one job_entry element?
                  //       And would we have to copy-back info like CE_tagged?
                  const auto job_centry = ocs::tom::Element<ocs::tom::CE>::from_typed(centry_list_locate(job_centry_list, limit_name));

                  /* found a rule, now check limit */
                  if (raw_centry.get<CE_consumable>()) {

                     ocs_rqs_rue_name(rue_string, rule, user, project, host, queue, pe);

                     if (rqs_set_dynamical_limit(limit, ocs::tom::ConstElement<ocs::tom::EH>::from_typed(a->gep), exec_host,
                                                 a->centry_list)) {
                        int tttslots = INT_MAX;
                        result = parallel_limit_slots_by_time(a, &tttslots, raw_centry,
                                                              limit, rue_string, qep,
                                                              need_master, is_master_queue);
                        ttslots = std::min(ttslots, tttslots);
                        if (result == DISPATCH_NOT_AT_TIME) {
                           /* can still be interesting for reservation and as slave task for per_job_consumables */
                           result = DISPATCH_OK;
                        } else if (result != DISPATCH_OK) {
                           break;
                        }

                        // every host of the job books a HOST consumable once (CS-3608)
                        if (raw_centry.get<CE_consumable>() == CONSUMABLE_HOST &&
                            raw_centry.get<CE_relop>() != CMPLXEXCL_OP) {
                           int budget = rqs_host_budget(a, raw_centry, limit, rue_string.c_str());
                           if (budget != INT_MAX) {
                              host_budget = host_budget < 0 ? budget
                                                            : std::min(host_budget, budget);
                           }
                        }
                     } else {
                        result = DISPATCH_NEVER_CAT;
                        break;
                     }
                  } else if (job_centry != nullptr) {
                     char availability_text[2048];

                     // A dynamic limit carries a load formula rather than a number, and
                     // RQRL_dvalue is filled in only by rqs_set_dynamical_limit(), which
                     // evaluates the formula against the host under consideration. Without
                     // this call the value read below is 0 for a dynamic limit that nothing
                     // else has evaluated in this scheduling run, or one computed for a
                     // different host if something has - and a dynamic limit is host
                     // dependent by definition, so both are wrong (CS-2740). The consumable
                     // branch above and the sequential path in rqs_limitation_reached() both
                     // evaluate the limit before using it.
                     if (!rqs_set_dynamical_limit(limit, ocs::tom::ConstElement<ocs::tom::EH>::from_typed(a->gep), exec_host,
                                                  a->centry_list)) {
                        result = DISPATCH_NEVER_CAT;
                        break;
                     }

                     // compare_complexes() takes the relation operator from its second
                     // argument. Passing the job request there took it from an element which
                     // never carries one - centry_list_fill_request() copies CE_name,
                     // CE_valtype and CE_consumable into a request and nothing else - so the
                     // operator was 0, resource_cmp() fell through to its default of "no match"
                     // and every parallel job requesting a non consumable limited complex was
                     // rejected, whatever the values (CS-2739). raw_centry is the complex
                     // definition and does carry the operator, so it belongs in the second
                     // position, which is also the order every other caller uses.
                     //
                     // Both values have to be set: compare_complexes() compares against
                     // CE_pj_doubleval and against CE_doubleval and ANDs the two results.
                     // The offer is built in the scratch element a->limit_offer: in qmaster
                     // raw_centry is an element of the master complex list, which is read only
                     // (CS-3196). It gets exactly the fields compare_complexes() reads of an offer.
                     if (!a->limit_offer) {
                        a->limit_offer = ocs::tom::ElementPtr<ocs::tom::CE>::create();
                     }
                     a->limit_offer->set<CE_name>(raw_centry.get<CE_name>());
                     a->limit_offer->set<CE_valtype>(raw_centry.get<CE_valtype>());
                     a->limit_offer->set<CE_relop>(raw_centry.get<CE_relop>());
                     a->limit_offer->set<CE_dominant>(raw_centry.get<CE_dominant>());
                     a->limit_offer->set<CE_pj_dominant>(raw_centry.get<CE_pj_dominant>());
                     a->limit_offer->set<CE_stringval>(limit.get<RQRL_value>());
                     a->limit_offer->set<CE_doubleval>(limit.get<RQRL_dvalue>());
                     a->limit_offer->set<CE_pj_doubleval>(limit.get<RQRL_dvalue>());
                     if (compare_complexes(1, job_centry, *a->limit_offer, availability_text, false, false) != 1) {
                        result = DISPATCH_NEVER_CAT;
                        break;
                     }
                  }

               }

               DPRINTF("parallel_rqs_slots_by_time(%s@%s) result %d slots %d for " SFQ " (fresh)\n",
                       queue, host, result, ttslots, limit_s);

               /* store result for reuse */
               if (!a->limit_list) {
                  a->limit_list = ocs::tom::ListPtr<ocs::tom::RQL>::create("");
               }
               rql = a->limit_list->emplace_back<RQL_name>(limit_s);
               rql.set<RQL_result>(result);
               rql.set<RQL_slots>(ttslots);
               rql.set<RQL_tagged4schedule>(qep.get<QU_tagged4schedule>());

               // store how many hosts may still book the limit instance, see rqs_host_budget()
               if (host_budget >= 0) {
                  static thread_local std::string budget_name;
                  const char *budget = rqs_host_budget_name(budget_name, limit_s);
                  const auto budget_ep = a->limit_list->emplace_back<RQL_name>(budget);
                  budget_ep.set<RQL_slots>(host_budget);
               }

               /* reset QU_tagged4schedule if necessary */
               qep.and_bits<QU_tagged4schedule>(tagged_for_schedule_old);

               tslots = std::min(tslots, ttslots);
            }

            if (result != DISPATCH_OK || tslots == 0) {
               DPRINTF("RQS PARALLEL SORT OUT\n");
               schedd_mes_add(a->monitor_alpp, a->monitor_next_run, a->job_id,
                              SCHEDD_INFO_CANNOTRUNRQSGLOBAL_SS,
                              rue_string.c_str(), rule_name.c_str());
               rqs_exceeded_sort_out_par(a, rule, rule_name, queue, host);
            }

            if (result != DISPATCH_OK || tslots == 0) {
               break;
            }
         }
      }
   }

   *slots = tslots;

   DPRINTF("parallel_rqs_slots_by_time(%s@%s) final result %d slots %d\n", queue, host, result, *slots);

   DRETURN(result);
}

/**
 * @brief Check whether a resource quota rule applies to the job of an assignment
 *
 * Only the filters that depend on the job alone are tested: users, projects and parallel environments. A rule
 * that does not match them applies to none of the queue instances, whatever its queue and host filters are.
 * The parallel environment is the one of the assignment (`a->pe_name`), `nullptr` for a sequential job, which is
 * also what the scheduler passes when it searches the matching rule of a queue instance.
 *
 * @param rule the resource quota rule (`RQR`)
 * @param a the scheduler assignment holding the job
 *
 * @return true if the rule applies to the job, false if one of its users, projects or pes filters excludes it
 *
 * @note MT-NOTE: rqs_match_assignment() is MT safe
 */
static bool rqs_match_assignment(const ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a) {
   // typed empty handles: a bare nullptr would be ambiguous with the untyped rqs_filter_match()
   const ocs::tom::ConstList<ocs::tom::US> no_usersets;
   const ocs::tom::ConstList<ocs::tom::HGRP> no_hgroups;
   const ocs::tom::ConstList<ocs::tom::ST> no_groups;
   return (rqs_filter_match(rule.get<RQR_filter_projects>(), FILTER_PROJECTS, a->project, no_usersets,
                            no_hgroups, nullptr, no_groups) &&
           rqs_filter_match(rule.get<RQR_filter_users>(), FILTER_USERS, a->user, a->acl_list, no_hgroups,
                            a->group, a->grp_list) &&
           rqs_filter_match(rule.get<RQR_filter_pes>(), FILTER_PES, a->pe_name, no_usersets, no_hgroups,
                            nullptr, no_groups));
}

/**
 * @brief Poke whether a queue/host negation can be made
 *
 * A global limit was hit with 'rule'. This function helps to determine to what extent we can profit from that
 * situation. If no previous rule of the same rule set applies to the job and has a host or queue filter, any
 * other queue instance can be skipped. Previous rules that do not apply to the job (users, projects, pes) are
 * ignored, the job never reaches them.
 *
 * @param rule the rule whose global limit was hit (`RQR`)
 * @param[out] host true if a previous rule applying to the job has a host filter
 * @param[out] queue true if a previous rule applying to the job has a queue filter
 * @param a the scheduler assignment
 *
 * @note MT-NOTE: rqs_can_optimize() is MT safe
 */
static void rqs_can_optimize(const ocs::tom::ConstElement<ocs::tom::RQR> rule, bool *host, bool *queue,
                             sge_assignment_t *a) {
   bool host_shadowed = false, queue_shadowed = false;

   for (auto prev = rule.prev(); prev != nullptr; prev = prev.prev()) {
      if (!rqs_match_assignment(prev, a)) {
         continue;
      }
      if (!is_host_global(prev))
         host_shadowed = true;
      if (!is_cqueue_global(prev))
         queue_shadowed = true;
   }

   *host = host_shadowed;
   *queue = queue_shadowed;

   return;
}

/**
 * @brief Determine RQS limit slot amount and debit
 *
 * The function determines the final slot amount due
 * to all resource quota limitations that apply for the queue instance.
 * Both slot amounts get debited from the a->limit_list to keep track
 * of still available amounts per resource quota limit.
 *
 * @param a Assignment data structure
 * @param host hostname
 * @param queue queuename
 * @param slots needed/available slots
 * @param rule_name caller maintained buffer
 * @param rue_name caller maintained buffer
 * @param limit_name caller maintained buffer
 *
 * @note MT-NOTE: check_and_debit_rqs_slots() is MT safe
 */
void
parallel_check_and_debit_rqs_slots(sge_assignment_t *a, const char *host, const char *queue, int *slots,
                                   std::string &rule_name, std::string &rue_name, std::string &limit_name) {
   DENTER(TOP_LAYER);
   // names of the helper entries counting the host bookings, see rqs_host_budget()
   static thread_local std::string budget_name;
   static thread_local std::string booking_name;
   const char* user = a->user;
   const char* group = a->group;
   const auto grp_list = a->grp_list;
   const char* project = a->project;
   const char* pe = a->pe_name;

   /* first step - see how many slots are left */
   for (const auto rqs : ocs::tom::ConstList<ocs::tom::RQS>(a->rqs_list)) {

      /* ignore disabled rule sets */
      if (!rqs.get<RQS_enabled>()) {
         continue;
      }
      rule_name.clear();
      const ocs::tom::ConstElement<ocs::tom::RQR> rule =
         ocs_rqs_matching_rule(rqs, user, group, grp_list, project, pe, host, queue, a->acl_list, a->hgrp_list,
                               rule_name);
      if (rule != nullptr) {
         ocs_rqs_rue_name(rue_name, rule, user, project, host, queue, pe);
         limit_name.assign(rule_name).append(1, '=').append(rue_name);
         if (const auto rql = a->limit_list->find_first<RQL_name>(limit_name.c_str());
             rql != nullptr) {
            // A limit that was found exceeded is cached with its result, but its slot count can
            // still be the initial INT_MAX. A queue instance that was not sorted out itself, e.g.
            // because its host is still visited for another queue instance, must not pass such a
            // limit (CS-3621).
            if (rql.get<RQL_result>() != DISPATCH_OK) {
               *slots = 0;
            } else {
               *slots = std::min(*slots, rql.get<RQL_slots>());
            }
         } else {
            *slots = 0;
         }

         // a host which did not book a HOST consumable limit yet needs one of the remaining hosts
         const char *lname = limit_name.c_str();
         const char *budget = rqs_host_budget_name(budget_name, lname);
         const auto budget_ep = a->limit_list->find_first<RQL_name>(budget);
         if (budget_ep != nullptr && budget_ep.get<RQL_slots>() <= 0) {
            const char *booking = rqs_host_booking_name(booking_name, lname, host);
            if (a->limit_list->find_first<RQL_name>(booking) == nullptr) {
               DPRINTF("check_and_debit_rqs_slots(%s@%s): no host left to book %s\n", queue, host,
                       lname);
               *slots = 0;
            }
         }
      }

      // The current rqs did not match - cannot use the given host / cqueue.
      if (*slots == 0) {
         break;
      }
   }

   // All matching RQSes had enough resources free.
   // Second step - do the booking - reduce the number of remaining slots.
   if (*slots != 0) {
      for (const auto rqs : ocs::tom::ConstList<ocs::tom::RQS>(a->rqs_list)) {

         // ignore disabled rule sets
         if (!rqs.get<RQS_enabled>()) {
            continue;
         }

         rule_name.clear();
         const ocs::tom::ConstElement<ocs::tom::RQR> rule =
            ocs_rqs_matching_rule(rqs, user, group, grp_list, project, pe, host, queue, a->acl_list, a->hgrp_list,
                                  rule_name);
         if (rule != nullptr) {
            ocs_rqs_rue_name(rue_name, rule, user, project, host, queue, pe);
            limit_name.assign(rule_name).append(1, '=').append(rue_name);
            const auto rql =
                  a->limit_list->find_first<RQL_name>(limit_name.c_str());
            rql.set<RQL_slots>(rql.get<RQL_slots>() - *slots);

            // the first booking of a host takes one of the remaining hosts
            const char *lname = limit_name.c_str();
            const char *budget = rqs_host_budget_name(budget_name, lname);
            const auto budget_ep = a->limit_list->find_first<RQL_name>(budget);
            if (budget_ep != nullptr) {
               const char *booking = rqs_host_booking_name(booking_name, lname, host);
               auto booking_ep = a->limit_list->find_first<RQL_name>(booking);
               if (booking_ep == nullptr) {
                  booking_ep = a->limit_list->emplace_back<RQL_name>(booking);
                  budget_ep.set<RQL_slots>(budget_ep.get<RQL_slots>() - 1);
               }
               booking_ep.set<RQL_slots>(booking_ep.get<RQL_slots>() + *slots);
            }
         }
      }
   }

   DPRINTF("check_and_debit_rqs_slots(%s@%s) slots: %d\n", queue, host, *slots);

   DRETURN_VOID;
}

/**
 * @brief Gives back slots that were tentatively debited on the resource quotas
 *
 * The parallel matching debits the quotas as it goes so that the next queue
 * instance sees the reduced limit. When the attempt fails the bookings have
 * to be undone, which is what this does.
 *
 * @param[in,out] a          the assignment carrying the limit list
 * @param[in]     host       the host the slots were debited for
 * @param[in]     queue      the queue instance the slots were debited for
 * @param[in]     slots      number of slots to give back
 * @param[in,out] rule_name  scratch buffer for the rule name
 * @param[in,out] rue_name   scratch buffer for the usage name
 * @param[in,out] limit_name scratch buffer for the combined limit name
 */
void
parallel_revert_rqs_slot_debitation(sge_assignment_t *a, const char *host, const char *queue,
                                    int slots, std::string &rule_name, std::string &rue_name,
                                    std::string &limit_name) {
   DENTER(TOP_LAYER);
   // names of the helper entries counting the host bookings, see rqs_host_budget()
   static thread_local std::string budget_name;
   static thread_local std::string booking_name;

   for (const auto rqs : ocs::tom::ConstList<ocs::tom::RQS>(a->rqs_list)) {

      // ignore disabled rule sets
      if (!rqs.get<RQS_enabled>()) {
         continue;
      }

      // find the rule
      rule_name.clear();
      const char* user = a->user;
      const char* group = a->group;
      const auto grp_list = a->grp_list;
      const char* project = a->project;
      const char* pe = a->pe_name;
      const ocs::tom::ConstElement<ocs::tom::RQR> rule =
         ocs_rqs_matching_rule(rqs, user, group, grp_list, project, pe, host, queue, a->acl_list, a->hgrp_list,
                               rule_name);
      if (rule != nullptr) {
         ocs_rqs_rue_name(rue_name, rule, user, project, host, queue, pe);
         limit_name.assign(rule_name).append(1, '=').append(rue_name);
         const auto rql = a->limit_list->find_first<RQL_name>(limit_name.c_str());
         DPRINTF("limit: %s %d <--- %d\n", limit_name.c_str(), rql.get<RQL_slots>(),
                 rql.get<RQL_slots>()+slots);
         rql.set<RQL_slots>(rql.get<RQL_slots>() + slots);

         // a host without any slots left gives its host booking back
         const char *lname = limit_name.c_str();
         const char *budget = rqs_host_budget_name(budget_name, lname);
         const auto budget_ep = a->limit_list->find_first<RQL_name>(budget);
         if (budget_ep != nullptr) {
            const char *booking = rqs_host_booking_name(booking_name, lname, host);
            const auto booking_ep = a->limit_list->find_first<RQL_name>(booking);
            if (booking_ep != nullptr) {
               booking_ep.set<RQL_slots>(booking_ep.get<RQL_slots>() - slots);
               if (booking_ep.get<RQL_slots>() <= 0) {
                  a->limit_list->erase(booking_ep);
                  budget_ep.set<RQL_slots>(budget_ep.get<RQL_slots>() + 1);
               }
            }
         }
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Check queue instance suitability due to RQS
 *
 * Checks (or determines earliest time) queue instance suitability
 * according to resource quota set limits.
 * For performance reasons RQS verification results are cached in
 * a->limit_list. In addition unsuited queues and hosts are collected
 * in a->skip_cqueue_list and a->skip_host_list so that ruling out
 * chunks of queue instance becomes quite cheap.
 *
 * @param a assignment
 * @param queue cluster queue name
 * @param host host name
 * @param tt_rqs_all returns earliest time over all resource quotas
 * @param is_global returns true if result is valid for any other queue
 * @param rue_string caller maintained buffer
 * @param limit_name caller maintained buffer
 * @param rule_name caller maintained buffer
 * @param tt_best time of best solution found so far
 *
 * @return usual return values
 *
 * @note MT-NOTE: rqs_by_slots() is MT safe
 */
dispatch_t rqs_by_slots(sge_assignment_t *a, const char *queue, const char *host,
                        uint64_t *tt_rqs_all, bool *is_global, std::string &rue_string, std::string &limit_name,
                        std::string &rule_name, uint64_t tt_best) {
   DENTER(TOP_LAYER);

   dispatch_t result = DISPATCH_OK;

   *is_global = false;

   if (!a->rqs_list.empty()) {
      SCHED_PROF_INC(a->pi, seq_rqs);
   }

   bool stopped = false;   // the walk stopped at a rule set that denies the job
   for (const auto rqs : ocs::tom::ConstList<ocs::tom::RQS>(a->rqs_list)) {
      uint64_t tt_rqs = a->start;
      const char *user = a->user;
      const char *group = a->group;
      const auto grp_list = a->grp_list;
      const char *project = a->project;

      if (!rqs.get<RQS_enabled>()) {
         continue;
      }

      rule_name.clear();
      const auto rule = ocs_rqs_matching_rule(rqs, user, group, grp_list, project, nullptr, host, queue, a->acl_list,
                                              a->hgrp_list, rule_name);
      if (rule != nullptr) {
         const char *limit;
         ocs::tom::Element<ocs::tom::RQL> rql;

         /* need unique identifier for cache */
         ocs_rqs_rue_name(rue_string, rule, user, project, host, queue, nullptr);
         limit_name.assign(rule_name).append(1, '=').append(rue_string);
         limit = limit_name.c_str();

         /* check limit or reuse earlier results */
         if ((rql=a->limit_list->find_first<RQL_name>(limit))) {
            tt_rqs = rql.get<RQL_time>();
            result = (dispatch_t)rql.get<RQL_result>();
         } else {
            /* Check booked usage */
            result = rqs_limitation_reached(a, rule, host, queue, &tt_rqs);

            if (!a->limit_list) {
               a->limit_list = ocs::tom::ListPtr<ocs::tom::RQL>::create("");
            }
            rql = a->limit_list->emplace_back<RQL_name>(limit);
            rql.set<RQL_result>(result);
            rql.set<RQL_time>(tt_rqs);
            /* init with same value as QU_tagged4schedule */
            rql.set<RQL_tagged4schedule>(2);

            if (result != DISPATCH_OK && result != DISPATCH_MISSING_ATTR) {
               schedd_mes_add(a->monitor_alpp, a->monitor_next_run, a->job_id,
                              SCHEDD_INFO_CANNOTRUNRQSGLOBAL_SS,
                     rue_string.c_str(), rule_name.c_str());
               if (rqs_exceeded_sort_out(a, rule, rule_name, queue, host)) {
                  *is_global = true;
               }
            }
         }

         if (result == DISPATCH_MISSING_ATTR) {
            result = DISPATCH_OK;
            continue;
         }
         if (result != DISPATCH_OK) {
            stopped = true;
            break;
         }

         if (a->is_reservation && tt_rqs >= tt_best) {
            /* no need to further investigate these ones */
            if (rqs_exceeded_sort_out(a, rule, rule_name, queue, host))
               *is_global = true;
         }

         *tt_rqs_all = std::max(*tt_rqs_all, tt_rqs);
      }
   }

   if (!stopped) {
      result = DISPATCH_OK;
   }

   if (result == DISPATCH_OK || result == DISPATCH_MISSING_ATTR) {
      DPRINTF("rqs_by_slots(%s@%s) returns <at specified time> %s (" sge_u64 ")\n", queue, host,
              ocs_ctime64(*tt_rqs_all).c_str(), *tt_rqs_all);
   } else {
      DPRINTF("rqs_by_slots(%s@%s) returns <later> %s (" sge_u64 ") (%s)\n", queue, host,
              ocs_ctime64(*tt_rqs_all).c_str(), *tt_rqs_all, *is_global?"global":"not global");
   }

   DRETURN(result);
}

/**
 * @brief Add all matching cqueues to the list
 *
 * The names of all cluster queues that match the rule are added to
 * the skip list without duplicates.
 *
 * @param rule the rule (`RQR`)
 * @param a the assignment whose `skip_cqueue_list` is extended
 *
 * @note MT-NOTE: rqs_expand_cqueues() is not MT safe
 */
static void rqs_expand_cqueues(const ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a) {
   DENTER(TOP_LAYER);

   const auto qfilter = rule.get<RQR_filter_queues>();

   for (const auto cq : ocs::DataStore::master_list<SGE_TYPE_CQUEUE>()) {
      const char *cqname = cq.get<CQ_name>();
      if (a->skip_cqueue_list->find_first<CTI_name>(cqname))
         continue;
      if (rqs_filter_match(qfilter, FILTER_QUEUES, cqname, ocs::tom::ConstList<ocs::tom::US>(),
                           ocs::tom::ConstList<ocs::tom::HGRP>(), nullptr, ocs::tom::ConstList<ocs::tom::ST>()) &&
          !cqueue_shadowed_by(cqname, rule, a)) {
         if (!a->skip_cqueue_list) {
            a->skip_cqueue_list = ocs::tom::ListPtr<ocs::tom::CTI>::create("");
         }
         a->skip_cqueue_list->emplace_back<CTI_name>(cqname);
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Add all matching hosts to the list
 *
 * The names of all hosts that match the rule are added to
 * the skip list without duplicates.
 *
 * @param rule the rule (`RQR`)
 * @param a the assignment whose `skip_host_list` is extended
 *
 * @note MT-NOTE: rqs_expand_hosts() is MT safe
 */
static void rqs_expand_hosts(const ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a) {
   DENTER(TOP_LAYER);
   const auto hfilter = rule.get<RQR_filter_hosts>();

   for (const auto eh : ocs::tom::ConstList<ocs::tom::EH>(a->host_list)) {
      const char *hname = eh.get<EH_name>();
      if (a->skip_host_list->find_first<CTI_name>(hname))
         continue;
      if (rqs_filter_match(hfilter, FILTER_HOSTS, hname, ocs::tom::ConstList<ocs::tom::US>(), a->hgrp_list, nullptr,
                           ocs::tom::ConstList<ocs::tom::ST>()) &&
          !host_shadowed_by(hname, rule, a)) {
         if (!a->skip_host_list) {
            a->skip_host_list = ocs::tom::ListPtr<ocs::tom::CTI>::create("");
         }
         a->skip_host_list->emplace_back<CTI_name>(hname);
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Check for cluster queue rule before current rule
 *
 * Check whether there is any cluster queue specific rule before the
 * current rule.
 *
 * @code
 * limit queue Q001 to F001=1
 * limit host gridware to F001=0  (--> returns 'true' due to 'Q001' meaning
 *                           that gridware can't be generelly ruled out )
 * @endcode
 *
 * @param rule Current rule
 * @param a Scheduler assignment
 *
 * @return True if shadowed
 *
 * @note MT-NOTE: cqueue_shadowed() is MT safe
 */
static bool cqueue_shadowed(const ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a) {
   for (auto prev = rule.prev(); prev != nullptr; prev = prev.prev()) {
      if (rqs_match_assignment(prev, a) && !is_cqueue_global(prev)) {
         return true;
      }
   }
   return false;
}

/**
 * @brief Check for host rule before current rule
 *
 * Check whether there is any host specific rule before the
 * current rule.
 *
 * @code
 * limit host gridware to F001=1
 * limit queue Q001 to F001=0  (--> returns 'true' due to 'gridware' meaning
 *                           that Q001 can't be generelly ruled out )
 * @endcode
 *
 * @param rule Current rule
 * @param a Scheduler assignment
 *
 * @return True if shadowed
 *
 * @note MT-NOTE: host_shadowed() is MT safe
 */
static bool host_shadowed(const ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a) {
   for (auto prev = rule.prev(); prev != nullptr; prev = prev.prev()) {
      if (rqs_match_assignment(prev, a) && !is_host_global(prev)) {
         return true;
      }
   }
   return false;
}

/**
 * @brief Find excluded queues
 *
 * Adds every cluster queue to `a->skip_cqueue_list` that is matched by the queue filter of none of the previous
 * rules applying to the job: in such a queue the exceeded rule is the one the job meets. Previous rules that do
 * not apply to the job (users, projects, pes) do not keep a queue.
 *
 * @code
 *  limit        projects {*} queues !Q001 to F001=1
 *  limit        to F001=0   ( ---> returns Q001 in a->skip_cqueue_list for a job with a project)
 * @endcode
 *
 * @param rule the exceeded rule (`RQR`)
 * @param a the scheduler assignment whose `skip_cqueue_list` is extended
 *
 * @note MT-NOTE: rqs_excluded_cqueues() is MT safe
 */
static void rqs_excluded_cqueues(const ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a) {
   DENTER(TOP_LAYER);

   int ignored = 0, excluded = 0;

   for (const auto cq : ocs::DataStore::master_list<SGE_TYPE_CQUEUE>()) {
      const char *cqname = cq.get<CQ_name>();
      bool exclude = true;

      if (a->skip_cqueue_list->find_first<CTI_name>(cqname)) {
         ignored++;
         continue;
      }

      for (auto prev = rule.prev(); prev != nullptr; prev = prev.prev()) {
         if (!rqs_match_assignment(prev, a)) {
            continue;
         }

         if (rqs_filter_match(prev.get<RQR_filter_queues>(), FILTER_QUEUES, cqname,
                              ocs::tom::ConstList<ocs::tom::US>(), ocs::tom::ConstList<ocs::tom::HGRP>(), nullptr,
                              ocs::tom::ConstList<ocs::tom::ST>())) {
            exclude = false;
            break;
         }
      }
      if (exclude) {
         if (!a->skip_cqueue_list) {
            a->skip_cqueue_list = ocs::tom::ListPtr<ocs::tom::CTI>::create("");
         }
         a->skip_cqueue_list->emplace_back<CTI_name>(cqname);
         excluded++;
      }
   }

   if (ignored + excluded == 0) {
      CRITICAL("not a single queue excluded in rqs_excluded_cqueues()\n");
   }

   DRETURN_VOID;
}

/**
 * @brief Find excluded hosts
 *
 * Adds every host to `a->skip_host_list` that is matched by the host filter of none of the previous rules
 * applying to the job: on such a host the exceeded rule is the one the job meets. Previous rules that do not
 * apply to the job (users, projects, pes) do not keep a host.
 *
 * @code
 *  limit        projects {*} hosts !gridware to F001=1
 *  limit        to F001=0   ( ---> returns gridware in skip_host_list for a job with a project)
 * @endcode
 *
 * @param rule the exceeded rule (`RQR`)
 * @param a the scheduler assignment whose `skip_host_list` is extended
 *
 * @note MT-NOTE: rqs_excluded_hosts() is MT safe
 */
static void rqs_excluded_hosts(const ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a) {
   DENTER(TOP_LAYER);

   int ignored = 0, excluded = 0;

   for (const auto eh : ocs::tom::ConstList<ocs::tom::EH>(a->host_list)) {
      const char *hname = eh.get<EH_name>();
      bool exclude = true;

      if (a->skip_host_list->find_first<CTI_name>(hname)) {
         ignored++;
         continue;
      }

      for (auto prev = rule.prev(); prev != nullptr; prev = prev.prev()) {
         if (!rqs_match_assignment(prev, a)) {
            continue;
         }

         if (rqs_filter_match(prev.get<RQR_filter_hosts>(), FILTER_HOSTS, hname,
                              ocs::tom::ConstList<ocs::tom::US>(), a->hgrp_list, nullptr,
                              ocs::tom::ConstList<ocs::tom::ST>())) {
            exclude = false;
            break;
         }
      }
      if (exclude) {
         if (!a->skip_host_list) {
            a->skip_host_list = ocs::tom::ListPtr<ocs::tom::CTI>::create("");
         }
         a->skip_host_list->emplace_back<CTI_name>(hname);
         excluded++;
      }
   }

   if (ignored + excluded == 0) {
      CRITICAL("not a single host excluded in rqs_excluded_hosts()\n");
   }

   DRETURN_VOID;
}

/**
 * @brief Check rules shadowing current cluster queue rule
 *
 * Check if cluster queue in current rule is shadowed.
 *
 * @code
 * limits queues Q001,Q002 to F001=1
 * limits queues Q002,Q003 to F001=1 (--> returns 'true' for Q002 and 'false' for Q003)
 * @endcode
 *
 * @param cqname Cluster queue name to check
 * @param rule Current rule
 * @param a Assignment
 *
 * @return True if shadowed
 *
 * @note MT-NOTE: cqueue_shadowed_by() is MT safe
 */
static bool cqueue_shadowed_by(const char *cqname, const ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a) {
   for (auto prev = rule.prev(); prev != nullptr; prev = prev.prev()) {
      if (rqs_match_assignment(prev, a) &&
          rqs_filter_match(prev.get<RQR_filter_queues>(), FILTER_QUEUES, cqname,
                           ocs::tom::ConstList<ocs::tom::US>(), ocs::tom::ConstList<ocs::tom::HGRP>(), nullptr,
                           ocs::tom::ConstList<ocs::tom::ST>())) {
         return true;
      }
   }

   return false;
}

/**
 * @brief Check if host in current rule is shadowed
 *
 * Check if host in current rule is shadowed.
 *
 * @code
 * limits hosts host1,host2 to F001=1
 * limits hosts host2,host3 to F001=1 (--> returns 'true' for host2 and 'false' for host3)
 * @endcode
 *
 * @param host Host name to check
 * @param rule Current rule
 * @param a Assignment
 *
 * @return True if shadowed
 *
 * @note MT-NOTE: host_shadowed_by() is MT safe
 */
static bool host_shadowed_by(const char *host, const ocs::tom::ConstElement<ocs::tom::RQR> rule, sge_assignment_t *a) {
   for (auto prev = rule.prev(); prev != nullptr; prev = prev.prev()) {
      if (rqs_match_assignment(prev, a) &&
          rqs_filter_match(prev.get<RQR_filter_hosts>(), FILTER_HOSTS, host,
                           ocs::tom::ConstList<ocs::tom::US>(), a->hgrp_list, nullptr,
                           ocs::tom::ConstList<ocs::tom::ST>())) {
         return true;
      }
   }

   return false;
}

/**
 * @brief Evaluate dynamical limit
 *
 * The function evaluates if neccessary the dynamical limit for a host and
 * sets the evaluated double value in the given limitation element (RQRL_dvalue).
 * A evaluation is neccessary if the limit boolean RQRL_dynamic is true. This
 * field is set by qmaster during the rule set verification
 *
 * @param limit limitation (RQRL)
 * @param global_host global host (EH)
 * @param exec_host exec host (EH)
 * @param centry consumable resource list (CE)
 *
 * @return always true
 *
 * @note MT-NOTE: rqs_set_dynamical_limit() is MT safe
 */
static bool
rqs_set_dynamical_limit(const ocs::tom::Element<ocs::tom::RQRL> limit, const ocs::tom::ConstElement<ocs::tom::EH> global_host,
                        const ocs::tom::ConstElement<ocs::tom::EH> exec_host, const ocs::tom::ConstList<ocs::tom::CE> centry) {
   DENTER(TOP_LAYER);

   if (limit.get<RQRL_dynamic>()) {
      double dynamic_limit = scaled_mixed_load(limit.get<RQRL_value>(), global_host, exec_host, centry,
                                                 ocs::tom::ConstList<ocs::tom::CE>());
      DPRINTF("found a dynamic limit for host %s with value %d\n", exec_host.get<EH_name>().c_str(),
              (int)dynamic_limit);
      limit.set<RQRL_dvalue>(dynamic_limit);
   }

   DRETURN(true);
}

