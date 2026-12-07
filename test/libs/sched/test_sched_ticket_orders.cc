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
 * @brief Unit tests for the format of the scheduler's ticket orders in `libs/sched` (CS-913)
 *
 * The ticket orders of a task (ORT_tickets, ORT_ptickets) carry the task tickets (OR_tickets, JTIX) instead of
 * a reduced job in the joker, ORT_tickets whether the execution daemons get the new tickets (OR_update_execd),
 * and no granted resources. The urgency of a job (OR_urgency, JUR) and the tickets of its template go once per
 * job and run in a job order, built by ocs::JobPriorityMerge over all splits of the job; the reset of an
 * enrolled task is ORT_clear_pri_info addressed to the task. The orders are built as the scheduler builds them
 * and sent through a pack buffer as the scheduler sends them to the qmaster worker; the checks compare the
 * packed bytes of the sub-objects with those of the job and the task. How qmaster takes them over
 * (sge_follow.cc) and which events it sends needs a running qmaster and is covered by the testsuite.
 */

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "sgeobj/ocs_PriorityData.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_order.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Pack.h"

#include "sched/ocs_JobPriorityMerge.h"
#include "sched/sge_job_schedd.h"
#include "sched/sge_orders.h"
#include "sched/sgeee.h"
#include "sgeobj/ocs_PriorityTake.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"

namespace {
   constexpr uint32_t JOB_ID = 4711;   ///< the job the orders are for

   /**
    * @brief The packed bytes of a copy of an element, for comparing two elements field by field
    * @tparam E the handle type, Element or ConstElement of any object type
    * @param element the element
    * @return the bytes
    */
   template <typename E>
   std::string
   ocs_test_bytes(const E &element) {
      const auto copy = element.clone();
      ocs::tom::PackBuffer buffer;
      copy->pack(buffer.raw());
      return {buffer.data(), buffer.size()};
   }

   /**
    * @brief A job with an urgency, a template and one running task with tickets and granted resources
    * @param with_urgency false for a job without the urgency sub-object
    * @return the job
    */
   ocs::tom::ElementPtr<ocs::tom::JB>
   ocs_test_job(const bool with_urgency) {
      auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
      job->set<JB_job_number>(JOB_ID);
      job->set<JB_version>(3);
      if (with_urgency) {
         ocs_job_set_urgency<JUR_urg>(*job, 1000.0);
         ocs_job_set_urgency<JUR_nurg>(*job, 0.25);
         ocs_job_set_urgency<JUR_rrcontr>(*job, 1001.0);
         ocs_job_set_urgency<JUR_dlcontr>(*job, 1002.0);
         ocs_job_set_urgency<JUR_wtcontr>(*job, 1003.0);
      }
      const auto template_task = job->get_or_create<JB_ja_template>().emplace_back<JAT_task_number>(7);
      ocs_ja_task_set_tickets<JTIX_tix>(template_task, 50.0);
      ocs_ja_task_set_tickets<JTIX_prio>(template_task, 0.5);

      const auto task = job->get_or_create<JB_ja_tasks>().emplace_back<JAT_task_number>(2);
      task.set<JAT_status>(JRUNNING);
      task.set<JAT_granted_pe>("mpi");
      ocs_ja_task_set_tickets<JTIX_tix>(task, 300.0);
      ocs_ja_task_set_tickets<JTIX_oticket>(task, 301.0);
      ocs_ja_task_set_tickets<JTIX_fticket>(task, 302.0);
      ocs_ja_task_set_tickets<JTIX_sticket>(task, 303.0);
      ocs_ja_task_set_tickets<JTIX_share>(task, 0.3);
      ocs_ja_task_set_tickets<JTIX_prio>(task, 0.03);
      ocs_ja_task_set_tickets<JTIX_ntix>(task, 0.003);
      task.get_or_create<JAT_granted_resources_list>().emplace_back<GRU_name>("gpu");
      return job;
   }

   /**
    * @brief Send an order list through a pack buffer, as the scheduler sends it to the qmaster worker
    * @param orders the order list
    * @return the list as the worker unpacks it
    */
   ocs::tom::ListPtr<ocs::tom::OR>
   ocs_test_round_trip(const ocs::tom::ListPtr<ocs::tom::OR> &orders) {
      ocs::tom::PackBuffer out;
      orders->pack(out.raw());
      ocs::tom::PackBuffer in = ocs::tom::PackBuffer::reading(out.data(), out.size());
      return ocs::tom::ListPtr<ocs::tom::OR>::unpack(in.raw());
   }
}

// ---------------------------------------------------------------------------

/**
 * @brief ORT_tickets carries copies of the sub-objects and the execd flag, no joker and no granted resources,
 *        also after a pack round trip [T01–T06]
 * @return nothing; CHECK records the results
 */
static void
test_tickets_order() {
   const auto job = ocs_test_job(true);
   const auto task = job->get<JB_ja_tasks>().front();
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   sge_create_orders(orders, ORT_tickets, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), true);
   const auto sent = ocs_test_round_trip(orders);
   const auto order = sent ? sent->front() : ocs::tom::Element<ocs::tom::OR>();

   CHECK(1, "one ORT_tickets order for the job and the task",
         order && order.get<OR_type>() == ORT_tickets && order.get<OR_job_number>() == JOB_ID &&
         order.get<OR_ja_task_number>() == 2 && order.get<OR_job_version>() == 3);
   CHECK(2, "the task order carries no urgency of the job", order && !order.get<OR_urgency>());
   CHECK(3, "OR_tickets holds the tickets of the task, field by field",
         order && order.get<OR_tickets>() &&
         ocs_test_bytes(order.get<OR_tickets>()) == ocs_test_bytes(task.get<JAT_tickets>()));
   CHECK(4, "OR_update_execd carries the request to pass the tickets on to the execution daemons",
         order && order.get<OR_update_execd>());
   CHECK(5, "the order carries no joker and no granted resources",
         order && !order.get<OR_joker>() && !order.get<OR_granted_resources_list>());

   // the same order without the execd update
   ocs::tom::ListPtr<ocs::tom::OR> quiet;
   sge_create_orders(quiet, ORT_tickets, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   const auto quiet_sent = ocs_test_round_trip(quiet);
   CHECK(6, "without the execd update OR_update_execd is false",
         quiet_sent && quiet_sent->front() && !quiet_sent->front().get<OR_update_execd>());
}

/**
 * @brief ORT_ptickets for an enrolled pending task carries the task tickets and no urgency [T07–T09]
 * @return nothing; CHECK records the results
 */
static void
test_ptickets_order_task() {
   const auto job = ocs_test_job(false);
   const auto task = job->get<JB_ja_tasks>().emplace_back<JAT_task_number>(3);
   task.set<JAT_status>(JIDLE);
   ocs_ja_task_set_tickets<JTIX_tix>(task, 40.0);
   ocs_ja_task_set_tickets<JTIX_prio>(task, 0.4);
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   sge_create_orders(orders, ORT_ptickets, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   const auto sent = ocs_test_round_trip(orders);
   const auto order = sent ? sent->front() : ocs::tom::Element<ocs::tom::OR>();

   CHECK(7, "one ORT_ptickets order with the task number of the enrolled pending task",
         order && order.get<OR_type>() == ORT_ptickets && order.get<OR_ja_task_number>() == 3);
   CHECK(8, "OR_tickets holds the task tickets",
         order && order.get<OR_tickets>() &&
         ocs_test_bytes(order.get<OR_tickets>()) == ocs_test_bytes(task.get<JAT_tickets>()));
   CHECK(9, "the task order carries no urgency and no execd update",
         order && !order.get<OR_urgency>() && !order.get<OR_update_execd>());
}

/**
 * @brief The sub-object of an order is a copy: changes to the task after the order was built do not reach
 *        it [T10]
 * @return nothing; CHECK records the results
 */
static void
test_order_holds_copies() {
   const auto job = ocs_test_job(true);
   const auto task = job->get<JB_ja_tasks>().front();
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   sge_create_orders(orders, ORT_tickets, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   ocs_ja_task_clear_tickets(task);

   const auto order = orders->front();
   CHECK(10, "the order keeps the values the task had when it was built",
         ocs_ja_task_get_tickets<JTIX_tix>(task) == 0.0 && order.get<OR_tickets>().get<JTIX_tix>() == 300.0);
}

/**
 * @brief The start order carries the granted resources and the tickets of the task, no urgency; the clear order
 *        addresses the task and carries no sub-objects and no granted resources [T11–T12]
 * @return nothing; CHECK records the results
 */
static void
test_other_orders_unchanged() {
   const auto job = ocs_test_job(true);
   const auto task = job->get<JB_ja_tasks>().front();
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   sge_create_orders(orders, ORT_start_job, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), true);
   sge_create_orders(orders, ORT_clear_pri_info, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   const auto sent = ocs_test_round_trip(orders);
   const auto start = sent ? sent->front() : ocs::tom::Element<ocs::tom::OR>();
   const auto clear = start ? start.next() : ocs::tom::Element<ocs::tom::OR>();

   CHECK(11, "the start order carries the granted resources and the tickets of the task, no urgency",
         start && start.get<OR_type>() == ORT_start_job && start.get<OR_granted_resources_list>().size() == 1 &&
         !start.get<OR_urgency>() && start.get<OR_tickets>() &&
         ocs_test_bytes(start.get<OR_tickets>()) == ocs_test_bytes(task.get<JAT_tickets>()));
   CHECK(12, "the clear order addresses the task and carries no sub-objects and no granted resources",
         clear && clear.get<OR_type>() == ORT_clear_pri_info && clear.get<OR_ja_task_number>() == 2 &&
         !clear.get<OR_urgency>() && !clear.get<OR_tickets>() && !clear.get<OR_granted_resources_list>());
}

/**
 * @brief The structure check of the listener accepts the ticket orders (CS-3125) [T13]
 * @return nothing; CHECK records the results
 */
static void
test_orders_well_typed() {
   const auto job = ocs_test_job(true);
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   sge_create_orders(orders, ORT_tickets, *job, job->get<JB_ja_tasks>().front(),
                     ocs::tom::ConstList<ocs::tom::JG>(), true);
   sge_create_orders(orders, ORT_ptickets, *job, job->get<JB_ja_template>().front(),
                     ocs::tom::ConstList<ocs::tom::JG>(), false);
   const auto sent = ocs_test_round_trip(orders);
   CHECK(13, "the unpacked ticket orders have the structure an ORDER_LIST add expects",
         sent && ocs_object_list_verify_type(ocs::tom::ConstRawList((*sent).raw()), ocs::tom::OR::descriptor.e));
}

/**
 * @brief A task without the tickets sub-object sends tickets with the values 0 [T14]
 * @return nothing; CHECK records the results
 */
static void
test_task_without_tickets() {
   const auto job = ocs_test_job(true);
   // an enrolled pending task that never got tickets: JAT_tickets holds no sub-object
   const auto task = job->get<JB_ja_tasks>().emplace_back<JAT_task_number>(3);
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   sge_create_orders(orders, ORT_ptickets, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   const auto sent = ocs_test_round_trip(orders);
   const auto tickets = sent && sent->front() ? sent->front().get<OR_tickets>() : ocs::tom::Element<ocs::tom::JTIX>();

   CHECK(14, "the order carries a tickets sub-object with the values 0",
         !task.get<JAT_tickets>() && tickets && tickets.get<JTIX_tix>() == 0.0 &&
         tickets.get<JTIX_oticket>() == 0.0 && tickets.get<JTIX_fticket>() == 0.0 &&
         tickets.get<JTIX_sticket>() == 0.0 && tickets.get<JTIX_share>() == 0.0 &&
         tickets.get<JTIX_prio>() == 0.0 && tickets.get<JTIX_ntix>() == 0.0);
}

/**
 * @brief Whether the urgency of an order has the values of a job copy, or all values 0 for an empty job
 * @param order the order
 * @param job the job copy whose urgency is expected; empty to expect the values 0
 * @return true if the order carries the expected urgency
 */
static bool
ocs_test_order_urgency_is(const ocs::tom::ConstElement<ocs::tom::OR> order,
                          const ocs::tom::ConstElement<ocs::tom::JB> job) {
   const auto urgency = order ? order.get<OR_urgency>() : ocs::tom::ConstElement<ocs::tom::JUR>();
   if (!urgency) {
      return false;
   }
   if (!job) {
      return urgency.get<JUR_urg>() == 0.0 && urgency.get<JUR_nurg>() == 0.0 && urgency.get<JUR_rrcontr>() == 0.0 &&
             urgency.get<JUR_dlcontr>() == 0.0 && urgency.get<JUR_wtcontr>() == 0.0;
   }
   return urgency.get<JUR_urg>() == ocs_job_get_urgency<JUR_urg>(job) &&
          urgency.get<JUR_nurg>() == ocs_job_get_urgency<JUR_nurg>(job) &&
          urgency.get<JUR_rrcontr>() == ocs_job_get_urgency<JUR_rrcontr>(job) &&
          urgency.get<JUR_dlcontr>() == ocs_job_get_urgency<JUR_dlcontr>(job) &&
          urgency.get<JUR_wtcontr>() == ocs_job_get_urgency<JUR_wtcontr>(job);
}

/**
 * @brief Whether the tickets of an order are all 0
 * @param order the order
 * @return true if the order carries a tickets sub-object with all values 0
 */
static bool
ocs_test_order_tickets_zero(const ocs::tom::ConstElement<ocs::tom::OR> order) {
   const auto tickets = order ? order.get<OR_tickets>() : ocs::tom::ConstElement<ocs::tom::JTIX>();
   return tickets && tickets.get<JTIX_tix>() == 0.0 && tickets.get<JTIX_oticket>() == 0.0 &&
          tickets.get<JTIX_fticket>() == 0.0 && tickets.get<JTIX_sticket>() == 0.0 &&
          tickets.get<JTIX_share>() == 0.0 && tickets.get<JTIX_prio>() == 0.0 && tickets.get<JTIX_ntix>() == 0.0;
}

/**
 * @brief The job order carries the urgency and optionally the template tickets; a reset sends zeros with
 *        task number 0; the kinds of the priority orders are told apart [T15–T18]
 * @return nothing; CHECK records the results
 */
static void
test_job_order_format() {
   const auto job = ocs_test_job(true);
   const auto template_task = job->get<JB_ja_template>().front();
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   ocs_order_create_job_priority(orders, *job, job->get<JB_urgency>(), std::nullopt);
   ocs_order_create_job_priority(orders, *job, job->get<JB_urgency>(), template_task);
   ocs_order_create_job_priority(orders, *job, ocs::tom::ConstElement<ocs::tom::JUR>(),
                                 ocs::tom::ConstElement<ocs::tom::JAT>());
   const auto sent = ocs_test_round_trip(orders);
   const auto urgency_only = sent ? sent->front() : ocs::tom::Element<ocs::tom::OR>();
   const auto with_template = urgency_only ? urgency_only.next() : ocs::tom::Element<ocs::tom::OR>();
   const auto reset = with_template ? with_template.next() : ocs::tom::Element<ocs::tom::OR>();

   CHECK(15, "a job order with only the urgency addresses the job with task number 0 and carries no tickets",
         urgency_only && urgency_only.get<OR_type>() == ORT_ptickets && urgency_only.get<OR_job_number>() == JOB_ID &&
         urgency_only.get<OR_job_version>() == 3 && urgency_only.get<OR_ja_task_number>() == 0 &&
         !urgency_only.get<OR_tickets>() &&
         ocs_test_bytes(urgency_only.get<OR_urgency>()) == ocs_test_bytes(job->get<JB_urgency>()));
   CHECK(16, "a job order with the template addresses its task number and carries its tickets and the urgency",
         with_template && with_template.get<OR_ja_task_number>() == 7 &&
         ocs_test_bytes(with_template.get<OR_tickets>()) == ocs_test_bytes(template_task.get<JAT_tickets>()) &&
         ocs_test_bytes(with_template.get<OR_urgency>()) == ocs_test_bytes(job->get<JB_urgency>()));
   CHECK(17, "a reset job order carries the values 0 for urgency and template, with task number 0",
         reset && reset.get<OR_ja_task_number>() == 0 && ocs_test_order_urgency_is(reset, {}) &&
         ocs_test_order_tickets_zero(reset));

   ocs::tom::ListPtr<ocs::tom::OR> others;
   const auto task = job->get<JB_ja_tasks>().front();
   sge_create_orders(others, ORT_tickets, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   sge_create_orders(others, ORT_ptickets, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   sge_create_orders(others, ORT_clear_pri_info, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   sge_create_orders(others, ORT_start_job, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   std::array<std::uint32_t, ocs::PRIORITY_ORDER_KINDS> counted{};
   ocs_order_count_priority(counted, ocs::tom::ConstList<ocs::tom::OR>(*others));
   ocs_order_count_priority(counted, ocs::tom::ConstList<ocs::tom::OR>(*orders));
   const auto at = [&counted](const ocs::PriorityOrder kind) { return counted[static_cast<std::size_t>(kind)]; };
   CHECK(18, "the counters tell task tickets, pending task tickets, job orders and resets apart, start not",
         at(ocs::PriorityOrder::Tickets) == 1 && at(ocs::PriorityOrder::PendingTickets) == 1 &&
         at(ocs::PriorityOrder::Job) == 3 && at(ocs::PriorityOrder::Clear) == 1 &&
         !ocs_order_priority_kind(others->back()));
}

/**
 * @brief A split copy of the test job with its own urgency
 * @param urg the value of JUR_urg of the copy, the other urgency values as in ocs_test_job()
 * @return the copy
 */
static ocs::tom::ElementPtr<ocs::tom::JB>
ocs_test_split_copy(const double urg) {
   auto job = ocs_test_job(true);
   ocs_job_set_urgency<JUR_urg>(*job, urg);
   return job;
}

/**
 * @brief The merge over the splits of a job: a computed value wins, the reset applies only without one, the
 *        pending urgency wins over the running one, and every job gets one order [T19–T24]
 * @return nothing; CHECK records the results
 */
static void
test_merge_over_splits() {
   // a running array job with held tasks: the running split computed the urgency, the hold split asks for
   // the reset; the job urgency must not be zeroed, the template is reset
   {
      const auto running = ocs_test_split_copy(1000.0);
      const auto hold = ocs_test_split_copy(5.0);
      ocs::JobPriorityMerge merge;
      merge.add_urgency(*running, ocs::JobPriorityMerge::UrgencySource::Running);
      merge.add_reset(*hold, true);
      ocs::tom::ListPtr<ocs::tom::OR> orders;
      ocs::PriorityOrderCounters counters;
      merge.create_orders(orders, &counters);
      const auto sent = ocs_test_round_trip(orders);
      const auto order = sent ? sent->front() : ocs::tom::Element<ocs::tom::OR>();
      CHECK(19, "running and held: one order with the running urgency, the template reset with task number 0",
            sent && sent->size() == 1 && ocs_test_order_urgency_is(order, *running) &&
            order.get<OR_ja_task_number>() == 0 && ocs_test_order_tickets_zero(order) &&
            counters.built[static_cast<std::size_t>(ocs::PriorityOrder::Job)] == 1);
   }

   // running, pending and held: the pending urgency and template win, also when the running one comes last
   {
      const auto pending = ocs_test_split_copy(2000.0);
      const auto running = ocs_test_split_copy(1000.0);
      const auto hold = ocs_test_split_copy(5.0);
      ocs::JobPriorityMerge merge;
      merge.add_reset(*hold, true);
      merge.add_urgency(*pending, ocs::JobPriorityMerge::UrgencySource::Pending);
      merge.add_template(*pending, pending->get<JB_ja_template>().front());
      merge.add_urgency(*running, ocs::JobPriorityMerge::UrgencySource::Running);
      ocs::tom::ListPtr<ocs::tom::OR> orders;
      merge.create_orders(orders, nullptr);
      const auto order = orders ? orders->front() : ocs::tom::Element<ocs::tom::OR>();
      CHECK(20, "running, pending and held: the pending urgency and the computed template win",
            orders && orders->size() == 1 && ocs_test_order_urgency_is(order, *pending) &&
            order.get<OR_ja_task_number>() == 7 && order.get<OR_tickets>().get<JTIX_tix>() == 50.0);
   }

   // only held: urgency and template are reset
   {
      const auto hold = ocs_test_split_copy(5.0);
      ocs::JobPriorityMerge merge;
      merge.add_reset(*hold, true);
      ocs::tom::ListPtr<ocs::tom::OR> orders;
      merge.create_orders(orders, nullptr);
      const auto order = orders ? orders->front() : ocs::tom::Element<ocs::tom::OR>();
      CHECK(21, "only held: one order with urgency and template reset to 0",
            orders && orders->size() == 1 && ocs_test_order_urgency_is(order, {}) &&
            ocs_test_order_tickets_zero(order) && order.get<OR_ja_task_number>() == 0);
   }

   // only running: the urgency, the template is not touched
   {
      const auto running = ocs_test_split_copy(1000.0);
      ocs::JobPriorityMerge merge;
      merge.add_urgency(*running, ocs::JobPriorityMerge::UrgencySource::Running);
      ocs::tom::ListPtr<ocs::tom::OR> orders;
      merge.create_orders(orders, nullptr);
      const auto order = orders ? orders->front() : ocs::tom::Element<ocs::tom::OR>();
      CHECK(22, "only running: one order with the urgency and without tickets",
            orders && orders->size() == 1 && ocs_test_order_urgency_is(order, *running) &&
            !order.get<OR_tickets>());
   }

   // two jobs: one order each, in the order they were first seen; an empty merge builds nothing
   {
      const auto first = ocs_test_split_copy(1.0);
      auto second = ocs_test_split_copy(2.0);
      second->set<JB_job_number>(JOB_ID + 1);
      ocs::JobPriorityMerge merge;
      merge.add_urgency(*first, ocs::JobPriorityMerge::UrgencySource::Running);
      merge.add_reset(*second, true);
      merge.add_urgency(*first, ocs::JobPriorityMerge::UrgencySource::Pending);
      ocs::tom::ListPtr<ocs::tom::OR> orders;
      merge.create_orders(orders, nullptr);
      ocs::JobPriorityMerge empty;
      ocs::tom::ListPtr<ocs::tom::OR> none;
      empty.create_orders(none, nullptr);
      CHECK(23, "two jobs: two orders in the order the jobs were first seen",
            merge.size() == 2 && orders && orders->size() == 2 && orders->front().get<OR_job_number>() == JOB_ID &&
            orders->back().get<OR_job_number>() == JOB_ID + 1);
      CHECK(24, "an empty merge builds no order", empty.size() == 0 && (!none || none->empty()));
   }
}

/**
 * @brief The reset of a split addresses every enrolled task that is not running and records the job reset in
 *        the merge [T25–T26]
 * @return nothing; CHECK records the results
 */
static void
test_priority_reset() {
   const auto hold = ocs_test_split_copy(5.0);
   // the test job has a running task 2; add a held task 3 that is idle
   const auto held_task = hold->get<JB_ja_tasks>().emplace_back<JAT_task_number>(3);
   held_task.set<JAT_status>(JIDLE);
   ocs_ja_task_set_tickets<JTIX_tix>(held_task, 77.0);

   order_t orders = ORDER_INIT;
   ocs::JobPriorityMerge merge;
   ocs_sched_add_priority_reset(&orders, *hold, ocs::PriorityReset::IfSet, &merge);
   const auto order = orders.pendingOrderList ? orders.pendingOrderList->front() : ocs::tom::Element<ocs::tom::OR>();
   CHECK(25, "one ORT_clear_pri_info for the idle task, none for the running one, counted as built",
         orders.pendingOrderList && orders.pendingOrderList->size() == 1 &&
         order.get<OR_type>() == ORT_clear_pri_info && order.get<OR_ja_task_number>() == 3 &&
         orders.priorityOrders.built[static_cast<std::size_t>(ocs::PriorityOrder::Clear)] == 1);

   ocs::tom::ListPtr<ocs::tom::OR> job_orders;
   merge.create_orders(job_orders, nullptr);
   CHECK(26, "the merge resets the urgency and the template of the job",
         job_orders && job_orders->size() == 1 && ocs_test_order_urgency_is(job_orders->front(), {}) &&
         ocs_test_order_tickets_zero(job_orders->front()));
}

/**
 * @brief A held split copy with an idle task 3 without tickets and an idle task 4 with tickets
 * @param zero_job true for a job whose urgency and template tickets are 0 already
 * @return the copy; it also has the running task 2 of ocs_test_job()
 */
static ocs::tom::ElementPtr<ocs::tom::JB>
ocs_test_held_split(const bool zero_job) {
   auto hold = ocs_test_split_copy(5.0);
   hold->get<JB_ja_tasks>().emplace_back<JAT_task_number>(3).set<JAT_status>(JIDLE);
   const auto with_tickets = hold->get<JB_ja_tasks>().emplace_back<JAT_task_number>(4);
   with_tickets.set<JAT_status>(JIDLE);
   ocs_ja_task_set_tickets<JTIX_ntix>(with_tickets, 0.5);
   if (zero_job) {
      ocs_job_clear_urgency(*hold);
      ocs_ja_task_clear_tickets(hold->get<JB_ja_template>().front());
   }
   return hold;
}

/**
 * @brief The task numbers of the clear orders of a run
 * @param orders the orders of the run
 * @return the task numbers, in order
 */
static std::vector<std::uint32_t>
ocs_test_clear_tasks(const order_t &orders) {
   std::vector<std::uint32_t> tasks;
   for (const auto order : ocs::tom::ConstList<ocs::tom::OR>(*orders.pendingOrderList)) {
      if (order.get<OR_type>() == ORT_clear_pri_info) {
         tasks.push_back(order.get<OR_ja_task_number>());
      }
   }
   return tasks;
}

/**
 * @brief A reset of values that are 0 already goes out only where the mode asks for it: IfSet skips tasks and
 *        job values that are 0, Always resets everything [T27–T31]
 * @return nothing; CHECK records the results
 */
static void
test_priority_reset_modes() {
   // IfSet: only the task with tickets; the job values are set, so the job is reset
   {
      const auto hold = ocs_test_held_split(false);
      order_t orders = ORDER_INIT;
      ocs::JobPriorityMerge merge;
      ocs_sched_add_priority_reset(&orders, *hold, ocs::PriorityReset::IfSet, &merge);
      CHECK(27, "IfSet: a clear order for the task with tickets, none for the task without",
            orders.pendingOrderList && ocs_test_clear_tasks(orders) == std::vector<std::uint32_t>{4});
   }
   // IfSet: the urgency and the template tickets are 0 already, no job order
   {
      const auto hold = ocs_test_held_split(true);
      order_t orders = ORDER_INIT;
      ocs::JobPriorityMerge merge;
      ocs_sched_add_priority_reset(&orders, *hold, ocs::PriorityReset::IfSet, &merge);
      ocs::tom::ListPtr<ocs::tom::OR> job_orders;
      merge.create_orders(job_orders, nullptr);
      CHECK(28, "IfSet: a job whose urgency and template are 0 already gets no job order",
            !job_orders || job_orders->empty());
   }
   // IfSet: the urgency is 0, the template tickets are not: only the template is reset
   {
      const auto hold = ocs_test_held_split(true);
      ocs_ja_task_set_tickets<JTIX_tix>(hold->get<JB_ja_template>().front(), 9.0);
      ocs::JobPriorityMerge merge;
      merge.add_reset(*hold, true);
      ocs::tom::ListPtr<ocs::tom::OR> job_orders;
      merge.create_orders(job_orders, nullptr);
      const auto order = job_orders ? job_orders->front() : ocs::tom::Element<ocs::tom::OR>();
      CHECK(29, "IfSet: only the template is reset when only it is set, with task number 0",
            order && !order.get<OR_urgency>() && ocs_test_order_tickets_zero(order) &&
            order.get<OR_ja_task_number>() == 0);
   }
   // IfSet: idle tasks, urgency and template all 0 already: no order at all
   {
      const auto hold = ocs_test_held_split(true);
      ocs_ja_task_clear_tickets(hold->get<JB_ja_tasks>().find_first<JAT_task_number>(4));
      order_t orders = ORDER_INIT;
      ocs::JobPriorityMerge merge;
      ocs_sched_add_priority_reset(&orders, *hold, ocs::PriorityReset::IfSet, &merge);
      ocs::tom::ListPtr<ocs::tom::OR> job_orders;
      merge.create_orders(job_orders, nullptr);
      CHECK(30, "IfSet: a split whose idle tasks, urgency and template are all 0 already builds no order",
            !orders.pendingOrderList && (!job_orders || job_orders->empty()));
   }
   // Always: every idle task and the job, also values that are 0
   {
      const auto hold = ocs_test_held_split(true);
      order_t orders = ORDER_INIT;
      ocs::JobPriorityMerge merge;
      ocs_sched_add_priority_reset(&orders, *hold, ocs::PriorityReset::Always, &merge);
      ocs::tom::ListPtr<ocs::tom::OR> job_orders;
      merge.create_orders(job_orders, nullptr);
      CHECK(31, "Always: clear orders for both idle tasks and a job reset, also for values that are 0",
            (orders.pendingOrderList && ocs_test_clear_tasks(orders) == std::vector<std::uint32_t>{3, 4} &&
             job_orders && job_orders->size() == 1 && ocs_test_order_urgency_is(job_orders->front(), {})));
   }
}

/**
 * @brief A job urgency sub-object with the given values
 * @param urg the urgency; rrcontr, dlcontr and wtcontr get the same value, nurg a tenth of a thousandth of it
 * @return the sub-object
 */
static ocs::tom::ElementPtr<ocs::tom::JUR>
ocs_test_urgency(const double urg) {
   auto urgency = ocs::tom::ElementPtr<ocs::tom::JUR>::create();
   urgency->set<JUR_urg>(urg);
   urgency->set<JUR_rrcontr>(urg);
   urgency->set<JUR_dlcontr>(urg);
   urgency->set<JUR_wtcontr>(urg);
   urgency->set<JUR_nurg>(urg / 10000.0);
   return urgency;
}

/**
 * @brief A task tickets sub-object with the given ticket count
 * @param tix the tickets; oticket, fticket and sticket get the same value, share, prio and ntix fixed values
 * @return the sub-object
 */
static ocs::tom::ElementPtr<ocs::tom::JTIX>
ocs_test_tickets(const double tix) {
   auto tickets = ocs::tom::ElementPtr<ocs::tom::JTIX>::create();
   tickets->set<JTIX_tix>(tix);
   tickets->set<JTIX_oticket>(tix);
   tickets->set<JTIX_fticket>(tix);
   tickets->set<JTIX_sticket>(tix);
   tickets->set<JTIX_share>(0.25);
   tickets->set<JTIX_prio>(0.5);
   tickets->set<JTIX_ntix>(0.125);
   return tickets;
}

/**
 * @brief A remainder below the shown digits is no 0: the scheduler resets it once, qmaster takes the reset over
 *        and sends the events, and the next run orders no reset again [T45–T47]
 *
 * A task had tickets 10, then 0.4, which shows as 0; qmaster took 0.4 over (a visible change). Then the job was
 * held. The scheduler resets with IfSet what is not exactly 0. qmaster must take the reset over although 0.4 and
 * 0 show the same digits, or the scheduler's mirror would keep 0.4 and the reset would be ordered in every run.
 *
 * @return nothing; CHECK records the results
 */
static void
test_priority_reset_invisible_remainder() {
   // the split copy of the run holds what qmaster holds
   const auto hold = ocs_test_held_split(true);
   const auto task = hold->get<JB_ja_tasks>().find_first<JAT_task_number>(4);
   ocs_ja_task_clear_tickets(task);
   ocs_ja_task_set_tickets<JTIX_tix>(task, 0.4);
   ocs_job_set_urgency<JUR_wtcontr>(*hold, 0.3);
   const auto template_task = hold->get<JB_ja_template>().front();
   ocs_ja_task_set_tickets<JTIX_tix>(template_task, 0.2);

   // first run: one reset of the task, one job order resetting the urgency and the template
   order_t first = ORDER_INIT;
   ocs::JobPriorityMerge first_merge;
   ocs_sched_add_priority_reset(&first, *hold, ocs::PriorityReset::IfSet, &first_merge);
   ocs::tom::ListPtr<ocs::tom::OR> first_job_orders;
   first_merge.create_orders(first_job_orders, nullptr);
   const auto job_order = first_job_orders ? first_job_orders->front() : ocs::tom::Element<ocs::tom::OR>();
   CHECK(45, "the first run resets the remainders: a clear order for the task, a job order with zeros",
         first.pendingOrderList && ocs_test_clear_tasks(first) == std::vector<std::uint32_t>{4} && job_order &&
         ocs_test_order_urgency_is(job_order, {}) && ocs_test_order_tickets_zero(job_order));

   // qmaster takes the resets over and sends the events, although the values show the same digits
   const bool task_event = ocs_priority_take_tickets(task, ocs::tom::ElementPtr<ocs::tom::JTIX>());
   const bool urgency_event = ocs_priority_take_urgency(*hold, ocs::tom::ElementPtr<ocs::tom::JUR>());
   const bool template_event = ocs_priority_take_tickets(template_task, ocs::tom::ElementPtr<ocs::tom::JTIX>());
   CHECK(46, "qmaster takes the resets of the remainders over and sends the events; it holds exact zeros",
         task_event && urgency_event && template_event && ocs_tickets_are_zero(task.get<JAT_tickets>()) &&
         ocs_urgency_is_zero(hold->get<JB_urgency>()) && ocs_tickets_are_zero(template_task.get<JAT_tickets>()));

   // the next run sees the exact zeros the events brought into the mirror: no reset any more
   order_t second = ORDER_INIT;
   ocs::JobPriorityMerge second_merge;
   ocs_sched_add_priority_reset(&second, *hold, ocs::PriorityReset::IfSet, &second_merge);
   ocs::tom::ListPtr<ocs::tom::OR> second_job_orders;
   second_merge.create_orders(second_job_orders, nullptr);
   CHECK(47, "the next run orders no reset again",
         (!second.pendingOrderList || ocs_test_clear_tasks(second).empty()) &&
         (!second_job_orders || second_job_orders->empty()));
}

/**
 * @brief qmaster takes the urgency of an order over, and sends its event, only on a visible change: the same
 *        urgency twice sends no second event, a changed one does, a change below the shown digits does not and
 *        leaves the held values; a missing urgency equals one with the values 0 [T32–T36]
 *
 * ocs_priority_take_urgency() returning false is exactly the case in which sge_follow sends no
 * sgeE_JOB_URGENCY_MOD.
 *
 * @return nothing; CHECK records the results
 */
static void
test_take_urgency_on_change() {
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_job_number>(JOB_ID);

   const bool first = ocs_priority_take_urgency(*job, ocs_test_urgency(1000.0));
   const bool second = ocs_priority_take_urgency(*job, ocs_test_urgency(1000.0));
   CHECK(32, "the first urgency sends the event, the same urgency again sends none",
         first && !second && ocs_job_get_urgency<JUR_urg>(*job) == 1000.0);

   const bool changed = ocs_priority_take_urgency(*job, ocs_test_urgency(1001.0));
   CHECK(33, "a changed urgency sends the event and is taken over",
         changed && ocs_job_get_urgency<JUR_urg>(*job) == 1001.0 && ocs_job_get_urgency<JUR_wtcontr>(*job) == 1001.0);

   // 1001.2 shows as 1001, nurg 0.10012 as 0.10012 - so change only the contributions below the shown digits
   auto invisible = ocs_test_urgency(1001.0);
   invisible->set<JUR_wtcontr>(1001.2);
   const bool hidden = ocs_priority_take_urgency(*job, std::move(invisible));
   CHECK(34, "a change below the shown digits sends no event and keeps the values held",
         !hidden && ocs_job_get_urgency<JUR_wtcontr>(*job) == 1001.0);

   auto bare = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   const bool zero_on_missing = ocs_priority_take_urgency(*bare, ocs::tom::ElementPtr<ocs::tom::JUR>::create());
   const bool empty_on_missing = ocs_priority_take_urgency(*bare, ocs::tom::ElementPtr<ocs::tom::JUR>());
   CHECK(35, "an urgency with the values 0, or none, on a job without one sends no event and adds none",
         !zero_on_missing && !empty_on_missing && !bare->get<JB_urgency>());

   const bool reset = ocs_priority_take_urgency(*job, ocs::tom::ElementPtr<ocs::tom::JUR>());
   const bool reset_again = ocs_priority_take_urgency(*job, ocs::tom::ElementPtr<ocs::tom::JUR>::create());
   CHECK(36, "a reset of a set urgency sends the event once, the values 0 again send none",
         reset && !reset_again && job->get<JB_urgency>() && ocs_job_get_urgency<JUR_urg>(*job) == 0.0 &&
         ocs_job_get_urgency<JUR_nurg>(*job) == 0.0);
}

/**
 * @brief qmaster takes the tickets of an order over, for an enrolled task and for the template, and sends their
 *        event, only on a visible change; missing tickets equal tickets with the values 0 [T37–T41]
 *
 * ocs_priority_take_tickets() returning false is exactly the case in which sge_follow sends no
 * sgeE_JOB_TICKETS_MOD.
 *
 * @return nothing; CHECK records the results
 */
static void
test_take_tickets_on_change() {
   const auto job = ocs_test_job(true);
   const auto task = job->get<JB_ja_tasks>().front();
   const auto template_task = job->get<JB_ja_template>().front();

   const bool task_new = ocs_priority_take_tickets(task, ocs_test_tickets(400.0));
   const bool task_same = ocs_priority_take_tickets(task, ocs_test_tickets(400.0));
   const bool task_fraction = ocs_priority_take_tickets(task, ocs_test_tickets(400.7));
   CHECK(37, "a task: new tickets send the event, the same ones and a change of the fraction send none",
         task_new && !task_same && !task_fraction && ocs_ja_task_get_tickets<JTIX_tix>(task) == 400.0);

   auto share_changed = ocs_test_tickets(400.0);
   share_changed->set<JTIX_share>(0.26);
   auto prio_changed = ocs_test_tickets(400.0);
   prio_changed->set<JTIX_prio>(0.50001);
   const bool share_sends = ocs_priority_take_tickets(task, std::move(share_changed));
   const bool prio_sends = ocs_priority_take_tickets(task, std::move(prio_changed));
   CHECK(38, "a task: a changed share and a changed priority send the event",
         share_sends && prio_sends && ocs_ja_task_get_tickets<JTIX_prio>(task) == 0.50001);

   const bool template_new = ocs_priority_take_tickets(template_task, ocs_test_tickets(60.0));
   const bool template_same = ocs_priority_take_tickets(template_task, ocs_test_tickets(60.0));
   const bool template_changed = ocs_priority_take_tickets(template_task, ocs_test_tickets(61.0));
   CHECK(39, "the template: new tickets send the event, the same ones none, changed ones again",
         template_new && !template_same && template_changed &&
         ocs_ja_task_get_tickets<JTIX_tix>(template_task) == 61.0);

   const auto bare = job->get<JB_ja_tasks>().emplace_back<JAT_task_number>(9);
   const bool zero_on_missing = ocs_priority_take_tickets(bare, ocs::tom::ElementPtr<ocs::tom::JTIX>::create());
   const bool empty_on_missing = ocs_priority_take_tickets(bare, ocs::tom::ElementPtr<ocs::tom::JTIX>());
   CHECK(40, "tickets with the values 0, or none, on a task without tickets send no event and add none",
         !zero_on_missing && !empty_on_missing && !bare.get<JAT_tickets>());

   const bool clear = ocs_priority_take_tickets(task, ocs::tom::ElementPtr<ocs::tom::JTIX>());
   const bool clear_again = ocs_priority_take_tickets(task, ocs::tom::ElementPtr<ocs::tom::JTIX>());
   CHECK(41, "a reset of set tickets sends the event once, a second reset none",
         clear && !clear_again && ocs_ja_task_get_tickets<JTIX_tix>(task) == 0.0 &&
         ocs_ja_task_get_tickets<JTIX_share>(task) == 0.0);
}

/**
 * @brief The ticket orders carry the granted queues only when the tickets go to the execution daemons, and
 *        that happens only with a reprioritize interval greater than 0 [T42–T44]
 * @return nothing; CHECK records the results
 */
static void
test_granted_queues_only_with_interval() {
   constexpr uint64_t interval = 60'000'000;
   constexpr uint64_t last = 1'000'000'000;
   CHECK(42, "with the interval 0 the tickets never go to the execution daemons",
         !ocs_sched_execd_tickets_due(0, last, last) && !ocs_sched_execd_tickets_due(0, last + interval, last));
   CHECK(43, "with an interval the tickets go once it has passed",
         !ocs_sched_execd_tickets_due(interval, last + interval - 1, last) &&
         ocs_sched_execd_tickets_due(interval, last + interval, last));

   const auto job = ocs_test_job(true);
   const auto task = job->get<JB_ja_tasks>().front();
   auto granted = ocs::tom::ListPtr<ocs::tom::JG>::create("granted");
   const auto queue = granted->emplace_back<JG_qname>("all.q@host1");
   queue.set<JG_slots>(2);
   ocs_granted_queue_set_tickets<JTIX_tix>(queue, 150.0);
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   sge_create_orders(orders, ORT_tickets, *job, task, *granted, false);
   sge_create_orders(orders, ORT_tickets, *job, task, *granted, true);
   const auto sent = ocs_test_round_trip(orders);
   const auto quiet = sent ? sent->front() : ocs::tom::Element<ocs::tom::OR>();
   const auto due = quiet ? quiet.next() : ocs::tom::Element<ocs::tom::OR>();
   CHECK(44, "the granted queues go only with the update of the execution daemons",
         quiet && !quiet.get<OR_queuelist>() && !quiet.get<OR_update_execd>() && due &&
         due.get<OR_update_execd>() && due.get<OR_queuelist>().size() == 1 &&
         ocs_order_queue_get_tickets<JTIX_tix>(due.get<OR_queuelist>().front()) == 150.0);
}

/**
 * @brief A split copy of a pending array job with computed values: urgency, template tickets, an enrolled idle
 *        task 2 with tickets and two tasks 8 and 9 not enrolled yet
 * @param job_number the job number of the copy
 * @param urg the value of JUR_urg of the copy
 * @return the copy
 */
static ocs::tom::ElementPtr<ocs::tom::JB>
ocs_test_pending_split(const uint32_t job_number, const double urg) {
   auto job = ocs_test_split_copy(urg);
   job->set<JB_job_number>(job_number);
   job->get<JB_ja_tasks>().front().set<JAT_status>(JIDLE);
   ocs::tom::ListPtr<ocs::tom::RN> not_enrolled;
   range_list_insert_id(not_enrolled, nullptr, 8);
   range_list_insert_id(not_enrolled, nullptr, 9);
   job->set<JB_ja_n_h_ids>(std::move(not_enrolled));
   return job;
}

/**
 * @brief The split lists of a test run in the form ocs_sched_build_priority_orders() takes them, all empty at first
 */
class OcsTestSplits {
public:
   /**
    * @brief Point every split entry to its own empty list
    */
   OcsTestSplits() {
      for (int split = SPLIT_FIRST; split < SPLIT_LAST; split++) {
         lists_[split] = &storage_[split];
      }
   }

   OcsTestSplits(const OcsTestSplits &) = delete;
   OcsTestSplits &operator=(const OcsTestSplits &) = delete;

   /**
    * @brief Add a copy of a job to a split list
    * @param split the split, one of the SPLIT_* values
    * @param job the job; the split list gets a copy of it
    * @return the copy in the split list
    */
   ocs::tom::Element<ocs::tom::JB>
   add(const int split, const ocs::tom::ElementPtr<ocs::tom::JB> &job) {
      if (!storage_[split]) {
         storage_[split] = ocs::tom::ListPtr<ocs::tom::JB>::create_like("split", *job);
      }
      return storage_[split]->push_back(job->clone());
   }

   /**
    * @brief Build the priority orders of one run over the split lists
    * @param lists all the lists of the run; only the queue list is read
    * @return the orders of the run
    */
   order_t
   build(scheduler_all_data_t &lists) {
      order_t orders = ORDER_INIT;
      ocs_sched_build_priority_orders(&lists, lists_.data(), &orders);
      return orders;
   }

private:
   std::array<ocs::tom::ListPtr<ocs::tom::JB>, SPLIT_LAST> storage_;   ///< the split lists
   std::array<ocs::tom::ListPtr<ocs::tom::JB> *, SPLIT_LAST> lists_{}; ///< the split lists by SPLIT_* value
};

/**
 * @brief The type and task number of every order of one job, in the order of the list
 * @param orders the orders of a run
 * @param job_number the job
 * @return the pairs of type and task number
 */
static std::vector<std::pair<std::uint32_t, std::uint32_t>>
ocs_test_order_shape(const order_t &orders, const uint32_t job_number) {
   std::vector<std::pair<std::uint32_t, std::uint32_t>> shape;
   if (orders.pendingOrderList) {
      for (const auto order : ocs::tom::ConstList<ocs::tom::OR>(*orders.pendingOrderList)) {
         if (order.get<OR_job_number>() == job_number) {
            shape.emplace_back(order.get<OR_type>(), order.get<OR_ja_task_number>());
         }
      }
   }
   return shape;
}

/**
 * @brief The job order of one job in the orders of a run: the ORT_ptickets order that carries the urgency
 * @param orders the orders of a run
 * @param job_number the job
 * @return the order; empty if the job has none
 */
static ocs::tom::ConstElement<ocs::tom::OR>
ocs_test_job_order(const order_t &orders, const uint32_t job_number) {
   if (orders.pendingOrderList) {
      for (const auto order : ocs::tom::ConstList<ocs::tom::OR>(*orders.pendingOrderList)) {
         if (order.get<OR_job_number>() == job_number && order.get<OR_type>() == ORT_ptickets &&
             order.get<OR_urgency>()) {
            return order;
         }
      }
   }
   return {};
}

/**
 * @brief Whether the orders of a job in a run are the reset of a job with the enrolled idle task 2: a clear
 *        order for the task and a job order with the urgency and the template tickets 0
 * @param orders the orders of a run
 * @param job_number the job
 * @return true if the job got exactly these orders
 */
static bool
ocs_test_is_reset_of_task_2(const order_t &orders, const uint32_t job_number) {
   const std::vector<std::pair<std::uint32_t, std::uint32_t>> expected{{ORT_clear_pri_info, 2}, {ORT_ptickets, 0}};
   const auto job_order = ocs_test_job_order(orders, job_number);
   return ocs_test_order_shape(orders, job_number) == expected && ocs_test_order_urgency_is(job_order, {}) &&
          ocs_test_order_tickets_zero(job_order);
}

/**
 * @brief The orders of a run for the splits of a maxujobs-excluded job and a max_aj_instances-excluded job: both
 *        are reset, the maxujobs-excluded one also when its copy shows 0 [T48–T52, T57]
 *
 * A job excluded by maxujobs is not dispatched; as in 9.1 its urgency and template tickets are reset to 0
 * although the run computed them. Its enrolled idle tasks are reset as well, like those of a held job (CS-3279).
 * The job is split off after the ticket and urgency calculation, so its copy holds computed values and not the
 * qmaster state: the reset goes out in every run. A job excluded by max_aj_instances was not computed in this run,
 * its copy holds the qmaster state.
 *
 * @return nothing; CHECK records the results
 */
static void
test_excluded_splits() {
   scheduler_all_data_t lists;
   lists.queue_list = ocs::tom::ListPtr<ocs::tom::QU>::create("queues");

   OcsTestSplits splits;
   splits.add(SPLIT_PENDING_EXCLUDED, ocs_test_pending_split(JOB_ID, 2000.0));
   splits.add(SPLIT_PENDING_EXCLUDED_INSTANCES, ocs_test_pending_split(JOB_ID + 1, 3000.0));
   const auto orders = splits.build(lists);

   const auto excluded_shape = ocs_test_order_shape(orders, JOB_ID);
   CHECK(48, "the maxujobs-excluded job gets no pending tickets for its enrolled task",
         std::none_of(excluded_shape.begin(), excluded_shape.end(),
                      [](const auto &order) { return order.first == ORT_ptickets && order.second == 2; }));
   const auto excluded_job_order = ocs_test_job_order(orders, JOB_ID);
   CHECK(49, "the maxujobs-excluded job gets one job order with the urgency 0",
         excluded_job_order && ocs_test_order_urgency_is(excluded_job_order, {}));
   CHECK(50, "the job order of the maxujobs-excluded job resets the template tickets, with task number 0",
         excluded_job_order && excluded_job_order.get<OR_ja_task_number>() == 0 &&
         ocs_test_order_tickets_zero(excluded_job_order));
   CHECK(51, "the enrolled idle task of the maxujobs-excluded job gets a clear order, as a held one does",
         ocs_test_is_reset_of_task_2(orders, JOB_ID));
   CHECK(52, "the max_aj_instances-excluded job is reset: a clear order for its task, urgency and template 0",
         ocs_test_is_reset_of_task_2(orders, JOB_ID + 1));

   // the copy shows 0, which says nothing about the values qmaster holds
   OcsTestSplits zero_splits;
   const auto zero = ocs_test_pending_split(JOB_ID, 2000.0);
   ocs_job_clear_urgency(*zero);
   ocs_ja_task_clear_tickets(zero->get<JB_ja_template>().front());
   ocs_ja_task_clear_tickets(zero->get<JB_ja_tasks>().front());
   zero_splits.add(SPLIT_PENDING_EXCLUDED, zero);
   CHECK(57, "a maxujobs-excluded job whose copy shows 0 is reset all the same",
         ocs_test_is_reset_of_task_2(zero_splits.build(lists), JOB_ID));
}

/**
 * @brief Install a scheduler configuration with the defaults and the given `report_pjob_tickets`
 * @param report_pjob_tickets the value of `report_pjob_tickets`
 * @return true if the configuration was accepted; it is a new configuration then
 */
static bool
ocs_test_set_report_pjob_tickets(const bool report_pjob_tickets) {
   auto config = ocs::tom::ListPtr<ocs::tom::SC>::create("schedd config list");
   config->push_back(sconf_create_default()).set<SC_report_pjob_tickets>(report_pjob_tickets);
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   return sconf_set_config(config, &answer_list) && sconf_get_report_pjob_tickets() == report_pjob_tickets;
}

/**
 * @brief The orders of a run for the split of a maxujobs-excluded job with `report_pjob_tickets` false: the reset
 *        in every run, while a pending job is reset once after the configuration change [T53–T56]
 *
 * With `report_pjob_tickets` false the pending tickets and the urgency of queued jobs are not reported; the run
 * right after the configuration change resets them once. A job excluded by maxujobs is reset in every run as with
 * `report_pjob_tickets` true, as in 9.1; qmaster sends events only for values that change.
 *
 * @return nothing; CHECK records the results
 */
static void
test_excluded_split_without_pjob_tickets() {
   constexpr uint32_t PENDING_JOB_ID = JOB_ID + 2;

   const bool configured = ocs_test_set_report_pjob_tickets(false);
   CHECK(53, "a scheduler configuration with report_pjob_tickets false is installed as a new configuration",
         configured && sconf_is_new_config());

   scheduler_all_data_t lists;
   lists.queue_list = ocs::tom::ListPtr<ocs::tom::QU>::create("queues");

   OcsTestSplits splits;
   splits.add(SPLIT_PENDING_EXCLUDED, ocs_test_pending_split(JOB_ID, 2000.0));
   splits.add(SPLIT_PENDING, ocs_test_pending_split(PENDING_JOB_ID, 2000.0));

   // the run right after the configuration change
   const auto reset_orders = splits.build(lists);
   CHECK(54, "after the change the pending job is reset: a clear order for the task, urgency and template 0",
         ocs_test_is_reset_of_task_2(reset_orders, PENDING_JOB_ID));
   CHECK(55, "after the change the maxujobs-excluded job is reset the same way",
         ocs_test_is_reset_of_task_2(reset_orders, JOB_ID));

   // a later run with the same configuration
   sconf_reset_new_config();
   const auto later_orders = splits.build(lists);
   CHECK(56, "a later run orders nothing for the pending job and the reset again for the maxujobs-excluded job",
         ocs_test_order_shape(later_orders, PENDING_JOB_ID).empty() &&
         ocs_test_is_reset_of_task_2(later_orders, JOB_ID));

   // the other scenarios rely on the default configuration
   ocs_test_set_report_pjob_tickets(true);
   sconf_reset_new_config();
}

/**
 * @brief A rescheduled job put on hold: the stale tickets of its enrolled task are reset, not only the urgency
 *        and the template (CS-3279) [T58–T59]
 *
 * After `qmod -rj` the task of the job stays enrolled, idle and with the tickets it had while running. 9.1 reset
 * only the urgency and the template of a held job and left these tickets in place, so `qstat -ext` showed them.
 *
 * @return nothing; CHECK records the results
 */
static void
test_rescheduled_held_task() {
   scheduler_all_data_t lists;
   lists.queue_list = ocs::tom::ListPtr<ocs::tom::QU>::create("queues");

   // a job that is not an array job: task 2 only, rescheduled, with the tickets it had while running
   const auto held = ocs_test_split_copy(1000.0);
   const auto task = held->get<JB_ja_tasks>().front();
   task.set<JAT_status>(JIDLE);
   ocs_ja_task_set_tickets<JTIX_tix>(task, 1000.0);
   ocs_ja_task_set_tickets<JTIX_ntix>(task, 1.0);
   ocs_ja_task_set_tickets<JTIX_prio>(task, 0.56);

   OcsTestSplits splits;
   splits.add(SPLIT_HOLD, held);
   const auto orders = splits.build(lists);
   const auto shape = ocs_test_order_shape(orders, JOB_ID);
   CHECK(58, "the enrolled task of the held job gets a clear order",
         std::find(shape.begin(), shape.end(), std::pair<std::uint32_t, std::uint32_t>(ORT_clear_pri_info, 2)) !=
                 shape.end());
   CHECK(59, "the held job is reset: the clear order for its task, urgency and template 0",
         ocs_test_is_reset_of_task_2(orders, JOB_ID));
}

/**
 * @brief An array job with one running task and the other tasks held back by maxujobs or on hold: the job keeps
 *        the urgency computed for the running task (CS-3280) [T60–T61]
 *
 * The urgency belongs to the job. 9.1 reset it for a job with any held back or held task, so `qstat -urg` showed
 * 0 also for the running task. The template, from which the held back tasks are enrolled later, is reset.
 *
 * @return nothing; CHECK records the results
 */
static void
test_running_task_keeps_urgency() {
   scheduler_all_data_t lists;
   lists.queue_list = ocs::tom::ListPtr<ocs::tom::QU>::create("queues");

   // the split of the running task 2, and the split of the tasks 8 and 9 that are not enrolled yet
   const auto running = ocs_test_split_copy(1000.0);
   const auto rest = ocs_test_pending_split(JOB_ID, 2000.0);
   rest->get<JB_ja_tasks>().erase(rest->get<JB_ja_tasks>().front());

   for (const int split : {SPLIT_PENDING_EXCLUDED, SPLIT_HOLD}) {
      OcsTestSplits splits;
      const auto running_copy = splits.add(SPLIT_RUNNING, running);
      splits.add(split, rest);
      const auto orders = splits.build(lists);
      const auto job_order = ocs_test_job_order(orders, JOB_ID);
      const std::vector<std::pair<std::uint32_t, std::uint32_t>> only_job_order{{ORT_ptickets, 0}};
      const bool kept = ocs_test_order_shape(orders, JOB_ID) == only_job_order &&
                        ocs_test_order_urgency_is(job_order, running_copy) &&
                        ocs_job_get_urgency<JUR_urg>(running_copy) == 1000.0 && ocs_test_order_tickets_zero(job_order);
      if (split == SPLIT_PENDING_EXCLUDED) {
         CHECK(60, "running task and tasks held back by maxujobs: one job order with the running urgency, the "
                   "template reset", kept);
      } else {
         CHECK(61, "running task and held tasks: one job order with the running urgency, the template reset", kept);
      }
   }
}

// ---------------------------------------------------------------------------

/**
 * @brief The scheduler thread learns how long it may wait until the tickets are due for the execution daemons
 *        again; with the interval 0 never; a run without events keeps the schedule interval [T62–T64]
 * @return nothing; CHECK records the results
 */
static void
test_execd_tickets_due_in() {
   constexpr uint64_t interval = 10'000'000;
   constexpr uint64_t last = 1'000'000'000;
   CHECK(62, "with the interval 0 no run is due ever",
         !ocs_sched_execd_tickets_due_in(0, last, last) && !ocs_sched_execd_tickets_due_in(0, last + interval, last));
   CHECK(63, "with an interval the remaining time, 0 once it passed or when the clock went back",
         ocs_sched_execd_tickets_due_in(interval, last, last) == interval &&
         ocs_sched_execd_tickets_due_in(interval, last + interval - 1, last) == 1U &&
         ocs_sched_execd_tickets_due_in(interval, last + interval, last) == 0U &&
         ocs_sched_execd_tickets_due_in(interval, last + 3 * interval, last) == 0U &&
         ocs_sched_execd_tickets_due_in(interval, last - 1, last) == 0U);

   constexpr uint64_t schedule_interval = 15'000'000;
   constexpr uint64_t run = last + 2'000'000;
   CHECK(64, "a run without events waits for the schedule interval after the last run, and only for that",
         ocs_sched_run_without_events_in(0, run + 1'000'000, run, schedule_interval) == schedule_interval - 1'000'000 &&
         ocs_sched_run_without_events_in(0, run + schedule_interval, run, schedule_interval) == 0U &&
         ocs_sched_run_without_events_in(3'000'000, run + schedule_interval, run, schedule_interval) == 3'000'000U &&
         ocs_sched_run_without_events_in(20'000'000, run + 1'000'000, run, schedule_interval) == 20'000'000U &&
         ocs_sched_run_without_events_in(0, run - 1, run, schedule_interval) == 0U &&
         ocs_sched_run_without_events_in(0, 1'000'000, 0, schedule_interval) == 0U);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int
main(int argc, char *argv[]) {
   ocs::module_test::install_gcs_model();

   return ocs::module_test::run(argc, argv, {
      {"TIXORD-01", "ORT_tickets carries the task tickets (CS-913)",
       "the ticket order for a running task carries the task tickets as sub-object, the execd flag, no urgency, "
       "no joker and no granted resources",
       {"build a job with urgency and a running task", "create ORT_tickets with and without execd update",
        "send the orders through a pack buffer"},
       "the tickets equal those of the task, there is no urgency, the flag follows the request",
       {}, {1, 2, 3, 4, 5, 6}, test_tickets_order},
      {"TIXORD-02", "ORT_ptickets for an enrolled pending task (CS-913)",
       "the pending ticket order of an enrolled task carries only the task tickets",
       {"build a job with an enrolled pending task", "create ORT_ptickets for it", "send it through a pack "
        "buffer"},
       "the order addresses the task's number and holds its tickets, no urgency",
       {}, {7, 8, 9}, test_ptickets_order_task},
      {"TIXORD-03", "the order holds copies (CS-913)",
       "the scheduler keeps working on its job copy after the order is built",
       {"create ORT_tickets", "clear the task's tickets"},
       "the order keeps the values of the time it was built",
       {}, {10}, test_order_holds_copies},
      {"TIXORD-04", "start order with the task tickets, clear order per task (CS-913)",
       "the start order carries the tickets of the task as sub-object, the reset addresses one enrolled task",
       {"create ORT_start_job and ORT_clear_pri_info", "send them through a pack buffer"},
       "the start order carries the granted resources and the task tickets, the clear order the task and no "
       "sub-objects",
       {}, {11, 12}, test_other_orders_unchanged},
      {"TIXORD-05", "the listener accepts the ticket orders (CS-3125, CS-913)",
       "qmaster's listener checks the structure of the request data before a worker sees it",
       {"create ORT_tickets and ORT_ptickets", "send them through a pack buffer", "check the structure"},
       "ocs_object_list_verify_type() accepts the list as OR",
       {}, {13}, test_orders_well_typed},
      {"TIXORD-06", "a task without tickets sends zeros (CS-913)",
       "a task without the tickets sub-object has the values 0; the ticket order carries them explicitly",
       {"build a job with an enrolled task without JAT_tickets", "create ORT_ptickets for it",
        "send it through a pack buffer"},
       "the order carries a tickets sub-object with all values 0",
       {}, {14}, test_task_without_tickets},
      {"TIXORD-07", "the job order (CS-913)",
       "the urgency of a job and the tickets of its template go in one order per job; a reset sends zeros",
       {"create job orders with the urgency, with urgency and template, and a reset", "send them through a "
        "pack buffer", "count all priority order kinds"},
       "the orders address the job or the template and carry the expected values; the counters split the kinds",
       {}, {15, 16, 17, 18}, test_job_order_format},
      {"TIXORD-08", "the merge over the splits of a job (CS-913)",
       "a value computed in any split wins, the reset to 0 applies only without one, once per job",
       {"merge running and held splits", "merge running, pending and held splits", "merge only held, only "
        "running, two jobs and nothing"},
       "the urgency of a running job with held tasks is not zeroed; each job gets exactly one order",
       {}, {19, 20, 21, 22, 23, 24}, test_merge_over_splits},
      {"TIXORD-09", "the reset of a split (CS-913)",
       "enrolled tasks of hold, wait and error splits get a task-addressed reset, running ones never",
       {"build a held split with an idle and a running task", "reset the split", "build the job order"},
       "one clear order for the idle task, the job's urgency and template reset",
       {}, {25, 26}, test_priority_reset},
      {"TIXORD-10", "a reset only where it changes something (CS-913)",
       "hold, wait and error splits hold the qmaster state; values that are 0 already are not reset again",
       {"reset held splits with IfSet and Always", "build the job orders"},
       "IfSet skips zero tasks and zero job values and builds nothing if all are 0, Always resets everything",
       {}, {27, 28, 29, 30, 31}, test_priority_reset_modes},
      {"TIXORD-11", "qmaster sends the urgency event only on a visible change (CS-913)",
       "the worker takes the urgency of an order over and sends sgeE_JOB_URGENCY_MOD only if a shown digit changes",
       {"take the same urgency twice", "take a changed urgency", "take a change below the shown digits",
        "take zeros and nothing on a job without urgency", "reset a set urgency twice"},
       "only the first and the changed urgency and the first reset send the event; the held values stay otherwise",
       {}, {32, 33, 34, 35, 36}, test_take_urgency_on_change},
      {"TIXORD-12", "qmaster sends the tickets event only on a visible change (CS-913)",
       "the worker takes the tickets of an order over and sends sgeE_JOB_TICKETS_MOD only if a shown digit "
       "changes, for an enrolled task and for the template",
       {"take the same tickets twice for a task and the template", "take changed tickets, share and priority",
        "take zeros and nothing on a task without tickets", "reset set tickets twice"},
       "only new and changed tickets and the first reset send the event; a missing sub-object equals zeros",
       {}, {37, 38, 39, 40, 41}, test_take_tickets_on_change},
      {"TIXORD-13", "granted queues only with a reprioritize interval (CS-913)",
       "the ticket orders carry the granted queues only in the runs that pass the tickets to the execds",
       {"ask whether the execds are due with the interval 0 and with an interval",
        "create ORT_tickets with and without the execd update", "send them through a pack buffer"},
       "never due with the interval 0; the granted queues only with the execd update",
       {}, {42, 43, 44}, test_granted_queues_only_with_interval},
      {"TIXORD-14", "a remainder below the shown digits is reset exactly once (CS-913)",
       "a change to or from exact zero always goes to qmaster's state and to the event clients, so the scheduler "
       "does not order the reset of a remainder that shows as 0 in every run",
       {"build a held split whose task tickets, urgency and template show as 0 but are not 0",
        "reset the split with IfSet", "take the resets over as qmaster does", "reset the split again"},
       "one clear order and one job order, all three events, then no reset any more",
       {}, {45, 46, 47}, test_priority_reset_invisible_remainder},
      {"TIXORD-15", "jobs excluded by maxujobs are reset (CS-913, CS-3279)",
       "a job excluded by maxujobs is reset as in 9.1, its enrolled idle tasks as those of a held job, in every "
       "run; a job excluded by max_aj_instances was not computed and is reset",
       {"build the split lists of a run with a maxujobs-excluded and a max_aj_instances-excluded job",
        "build the priority orders of the run", "build them for a maxujobs-excluded job whose copy shows 0"},
       "both jobs get a clear order for the enrolled task and a job order with urgency and template 0, also when "
       "the copy shows 0",
       {}, {48, 49, 50, 51, 52, 57}, test_excluded_splits},
      {"TIXORD-16", "jobs excluded by maxujobs without reported pending tickets (CS-913)",
       "with report_pjob_tickets false a pending job is reset once after the configuration change, a job excluded "
       "by maxujobs in every run",
       {"install a scheduler configuration with report_pjob_tickets false",
        "build the priority orders of a run with a maxujobs-excluded and a pending job",
        "build them again in a later run"},
       "both jobs are reset after the change; later only the maxujobs-excluded job",
       {}, {53, 54, 55, 56}, test_excluded_split_without_pjob_tickets},
      {"TIXORD-17", "a rescheduled and held job loses the tickets of its task (CS-3279)",
       "qmod -rj leaves the task enrolled with the tickets it had while running; qhold must reset them",
       {"build a held split of a job whose idle task has tickets", "build the priority orders of the run"},
       "a clear order for the task and a job order with urgency and template 0",
       {}, {58, 59}, test_rescheduled_held_task},
      {"TIXORD-18", "a running task keeps the urgency of its array job (CS-3280)",
       "the other tasks of the array job held back by maxujobs or on hold do not reset the job's urgency",
       {"build a running split and a maxujobs-excluded split of one array job, build the orders",
        "the same with a hold split"},
       "one job order with the running urgency and the template reset, no other order",
       {}, {60, 61}, test_running_task_keeps_urgency},
      {"TIXORD-19", "the wait until the execds are due (CS-3393)",
       "the scheduler thread wakes up for the run that passes the tickets on also without events",
       {"ask for the time until the execds are due with the interval 0, before, at and after it passed, and "
        "after the clock went back", "ask for the time until a run without events may start"},
       "no time with the interval 0; the remaining time before, 0 once it passed and after the clock went back; "
       "a run without events not earlier than the schedule interval after the last run",
       {}, {62, 63, 64}, test_execd_tickets_due_in},
   });
}
