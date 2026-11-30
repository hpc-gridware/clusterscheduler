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

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "sgeobj/ocs_PriorityData.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_order.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Pack.h"

#include "sched/ocs_JobPriorityMerge.h"
#include "sched/sge_orders.h"

#include "ocs_module_test.h"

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
         order.get<OR_ja_task_number>() == 2 && order.get<OR_job_version>() == 3 &&
         order.get<OR_ticket>() == 300.0);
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
 * @brief The start order keeps its format, the clear order addresses the task: the start order carries the
 *        granted resources and no sub-objects, the clear order the task number, no sub-objects and no granted
 *        resources [T11–T12]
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

   CHECK(11, "the start order carries the granted resources and the tickets, no sub-objects",
         start && start.get<OR_type>() == ORT_start_job && start.get<OR_granted_resources_list>().size() == 1 &&
         start.get<OR_ticket>() == 300.0 && !start.get<OR_urgency>() && !start.get<OR_tickets>());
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
 *        job values that are 0, JobOnly leaves the tasks alone, Always resets everything [T27–T31]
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
   // JobOnly: no task resets, the job reset goes out although its values are 0
   {
      const auto hold = ocs_test_held_split(true);
      order_t orders = ORDER_INIT;
      ocs::JobPriorityMerge merge;
      ocs_sched_add_priority_reset(&orders, *hold, ocs::PriorityReset::JobOnly, &merge);
      ocs::tom::ListPtr<ocs::tom::OR> job_orders;
      merge.create_orders(job_orders, nullptr);
      CHECK(30, "JobOnly: no clear order, the job reset goes out in any case",
            !orders.pendingOrderList && job_orders && job_orders->size() == 1 &&
            ocs_test_order_urgency_is(job_orders->front(), {}) && ocs_test_order_tickets_zero(job_orders->front()));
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

// ---------------------------------------------------------------------------

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int
main(int argc, char *argv[]) {
   ocs::tom::install_model(ocs::tom::gcs_model());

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
      {"TIXORD-04", "start order unchanged, clear order per task (CS-913)",
       "the start order keeps its format, the reset addresses one enrolled task",
       {"create ORT_start_job and ORT_clear_pri_info", "send them through a pack buffer"},
       "the start order still carries the granted resources, the clear order the task, neither sub-objects",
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
       {"reset held splits with IfSet, JobOnly and Always", "build the job orders"},
       "IfSet skips zero tasks and zero job values, JobOnly leaves the tasks alone, Always resets everything",
       {}, {27, 28, 29, 30, 31}, test_priority_reset_modes},
   });
}
