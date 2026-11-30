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
 * The ticket orders (ORT_tickets, ORT_ptickets) carry the job urgency (OR_urgency, JUR) and the task tickets
 * (OR_tickets, JTIX) instead of a reduced job in the joker, ORT_tickets whether the execution daemons get the
 * new tickets (OR_update_execd), and no granted resources. The orders are built with sge_create_orders() and
 * sent through a pack buffer as the scheduler sends them to the qmaster worker; the checks compare the packed
 * bytes of the sub-objects with those of the job and the task. How qmaster takes them over (sge_follow.cc) and
 * which events it sends needs a running qmaster and is covered by the testsuite.
 */

#include <string>

#include "sgeobj/ocs_PriorityData.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_order.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Pack.h"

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
   CHECK(2, "OR_urgency holds the urgency of the job, field by field",
         order && order.get<OR_urgency>() &&
         ocs_test_bytes(order.get<OR_urgency>()) == ocs_test_bytes(job->get<JB_urgency>()));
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
 * @brief ORT_ptickets for the template of a job without urgency carries the template tickets and an urgency
 *        with the values 0 [T07–T09]
 * @return nothing; CHECK records the results
 */
static void
test_ptickets_order_template() {
   const auto job = ocs_test_job(false);
   const auto template_task = job->get<JB_ja_template>().front();
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   sge_create_orders(orders, ORT_ptickets, *job, template_task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   const auto sent = ocs_test_round_trip(orders);
   const auto order = sent ? sent->front() : ocs::tom::Element<ocs::tom::OR>();

   CHECK(7, "one ORT_ptickets order with the task number of the template",
         order && order.get<OR_type>() == ORT_ptickets && order.get<OR_ja_task_number>() == 7);
   CHECK(8, "OR_tickets holds the template tickets",
         order && order.get<OR_tickets>() &&
         ocs_test_bytes(order.get<OR_tickets>()) == ocs_test_bytes(template_task.get<JAT_tickets>()));
   const auto urgency = order ? order.get<OR_urgency>() : ocs::tom::Element<ocs::tom::JUR>();
   CHECK(9, "a job without urgency sends an urgency with the values 0, and no execd update",
         urgency && urgency.get<JUR_urg>() == 0.0 && urgency.get<JUR_nurg>() == 0.0 &&
         urgency.get<JUR_rrcontr>() == 0.0 && urgency.get<JUR_dlcontr>() == 0.0 &&
         urgency.get<JUR_wtcontr>() == 0.0 && !order.get<OR_update_execd>());
}

/**
 * @brief The sub-objects of an order are copies: changes to the job after the order was built do not reach
 *        it [T10]
 * @return nothing; CHECK records the results
 */
static void
test_order_holds_copies() {
   const auto job = ocs_test_job(true);
   const auto task = job->get<JB_ja_tasks>().front();
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   sge_create_orders(orders, ORT_tickets, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), false);
   ocs_job_clear_urgency(*job);
   ocs_ja_task_clear_tickets(task);

   const auto order = orders->front();
   CHECK(10, "the order keeps the values the job had when it was built",
         ocs_job_get_urgency<JUR_urg>(*job) == 0.0 && order.get<OR_urgency>().get<JUR_urg>() == 1000.0 &&
         order.get<OR_tickets>().get<JTIX_tix>() == 300.0);
}

/**
 * @brief The other job orders keep their format: the start order carries the granted resources and no
 *        sub-objects, the clear order no sub-objects [T11–T12]
 * @return nothing; CHECK records the results
 */
static void
test_other_orders_unchanged() {
   const auto job = ocs_test_job(true);
   const auto task = job->get<JB_ja_tasks>().front();
   ocs::tom::ListPtr<ocs::tom::OR> orders;
   sge_create_orders(orders, ORT_start_job, *job, task, ocs::tom::ConstList<ocs::tom::JG>(), true);
   sge_create_orders(orders, ORT_clear_pri_info, *job, ocs::tom::ConstElement<ocs::tom::JAT>(),
                     ocs::tom::ConstList<ocs::tom::JG>(), false);
   const auto sent = ocs_test_round_trip(orders);
   const auto start = sent ? sent->front() : ocs::tom::Element<ocs::tom::OR>();
   const auto clear = start ? start.next() : ocs::tom::Element<ocs::tom::OR>();

   CHECK(11, "the start order carries the granted resources and the tickets, no sub-objects",
         start && start.get<OR_type>() == ORT_start_job && start.get<OR_granted_resources_list>().size() == 1 &&
         start.get<OR_ticket>() == 300.0 && !start.get<OR_urgency>() && !start.get<OR_tickets>());
   CHECK(12, "the clear order carries no sub-objects and no task",
         clear && clear.get<OR_type>() == ORT_clear_pri_info && clear.get<OR_ja_task_number>() == 0 &&
         !clear.get<OR_urgency>() && !clear.get<OR_tickets>());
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
      {"TIXORD-01", "ORT_tickets carries the sub-objects (CS-913)",
       "the ticket order for a running task carries the job urgency and the task tickets as sub-objects, the "
       "execd flag, no joker and no granted resources",
       {"build a job with urgency and a running task", "create ORT_tickets with and without execd update",
        "send the orders through a pack buffer"},
       "the sub-objects equal those of the job and the task, the flag follows the request",
       {}, {1, 2, 3, 4, 5, 6}, test_tickets_order},
      {"TIXORD-02", "ORT_ptickets for the template (CS-913)",
       "the pending ticket order for the template carries the template tickets and, for a job without urgency, "
       "an urgency with the values 0",
       {"build a job without urgency", "create ORT_ptickets for the template", "send it through a pack buffer"},
       "the order addresses the template's task number and holds its tickets and a zero urgency",
       {}, {7, 8, 9}, test_ptickets_order_template},
      {"TIXORD-03", "the order holds copies (CS-913)",
       "the scheduler keeps working on its job copy after the order is built",
       {"create ORT_tickets", "clear the job's urgency and the task's tickets"},
       "the order keeps the values of the time it was built",
       {}, {10}, test_order_holds_copies},
      {"TIXORD-04", "the other job orders keep their format (CS-913)",
       "only the ticket orders changed their format",
       {"create ORT_start_job and ORT_clear_pri_info", "send them through a pack buffer"},
       "the start order still carries the granted resources, neither carries sub-objects",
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
   });
}
