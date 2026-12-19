#pragma once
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
 * @brief SGEEE - the ticket policies and the orders they produce
 *
 * sgeee_scheduler() is the entry point: it computes the tickets of the
 * running and pending jobs from the share tree, functional and override
 * policies, sorts the pending jobs by the result and builds the orders that
 * tell qmaster about it. The rest of this header exposes the share tree
 * primitives so that the qmaster side can recompute the node fields without
 * a `scheduler_all_data_t`.
 */

#include <cstdint>
#include <optional>

#include "sgeobj/tom/ocs_tom_boundaries.h"
#include "tom/ocs_Types.h"
#include "sge_orders.h"

#include "ocs_JobPriorityMerge.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "sge_sched_process_events.h"

int sgeee_scheduler(scheduler_all_data_t *lists,
                    ocs::tom::List<ocs::tom::JB> running_jobs,
                    ocs::tom::List<ocs::tom::JB> finished_jobs,
                    ocs::tom::List<ocs::tom::JB> pending_jobs,
                    order_t *orders);

void sgeee_resort_pending_jobs(ocs::tom::List<ocs::tom::JB> job_list);
 
void sge_clear_job(ocs::tom::Element<ocs::tom::JB> job);

bool
ocs_sched_execd_tickets_due(uint64_t reprioritize_interval, uint64_t now, uint64_t last);

std::optional<uint64_t>
ocs_sched_execd_tickets_due_in(uint64_t reprioritize_interval, uint64_t now, uint64_t last);

std::optional<uint64_t>
ocs_sched_execd_tickets_next_due_in(uint64_t reprioritize_interval, uint64_t now);

uint64_t
ocs_sched_run_without_events_in(uint64_t due_in, uint64_t now, uint64_t last_run, uint64_t schedule_interval);

void
sge_build_sgeee_orders(scheduler_all_data_t *lists, ocs::tom::List<ocs::tom::JB> running_jobs,
                       ocs::tom::List<ocs::tom::JB> queued_jobs, ocs::tom::List<ocs::tom::JB> finished_jobs,
                       order_t *orders, bool update_usage_and_configuration, int seqno, bool update_execd,
                       ocs::JobPriorityMerge *merge);

void
ocs_sched_build_priority_orders(scheduler_all_data_t *lists, ocs::tom::ListPtr<ocs::tom::JB> *splitted_job_lists[],
                                order_t *orders);

/* Share tree compute primitives exposed so the share tree reports (sge_share_mon, sharelog) can compute the
 * node fields on their copy of the tree without a scheduler_all_data_t (CS-3513). The scheduler itself uses
 * them on its mirror data store. */
int  sge_init_share_tree_nodes(ocs::tom::Element<ocs::tom::STN> root);
void calculate_m_shares(ocs::tom::Element<ocs::tom::STN> parent_node);
u_long update_job_ref_count(ocs::tom::Element<ocs::tom::STN> node);
u_long update_active_job_ref_count(ocs::tom::Element<ocs::tom::STN> node);
int  sge_calc_node_targets(ocs::tom::ConstElement<ocs::tom::STN> root, ocs::tom::Element<ocs::tom::STN> node);

void
ocs_calc_node_targets(ocs::tom::ConstElement<ocs::tom::STN> root, ocs::tom::Element<ocs::tom::STN> node,
                      double compensation_factor);

