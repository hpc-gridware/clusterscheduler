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
 * @brief Unit tests for the event payload copies of the event master in `libs/evm` (CS-913)
 *
 * A modify event of a job leaves out the array tasks and the job urgency, a modify event of an array task its
 * parallel tasks and its tickets: they have events of their own. The template of a job keeps its tickets in the
 * job modify event. The fields are taken out of the master object for the copy and put back afterwards; the
 * checks compare the packed bytes of the object before and after, so a lost or exchanged field would show.
 *
 * Not covered: the put-back after a failed copy. The copy fails only when there is no memory, which a module test
 * cannot provoke; the put-back on that path is the same call as on the normal path.
 */

#include <string>

#include "sgeobj/ocs_PriorityData.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Pack.h"

#include "evm/ocs_EventPayload.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"

namespace {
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
    * @brief A job with an urgency, a template with tickets and two enrolled tasks with tickets; task 2 runs in
    *        two granted queue instances, the first of them with tickets (CS-3330)
    * @return the job
    */
   ocs::tom::ElementPtr<ocs::tom::JB>
   ocs_test_job() {
      auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
      job->set<JB_job_number>(4711);
      job->set<JB_job_name>("payload");
      ocs_job_set_urgency<JUR_urg>(*job, 1000.0);
      ocs_job_set_urgency<JUR_nurg>(*job, 0.5);
      const auto template_task = job->get_or_create<JB_ja_template>().emplace_back<JAT_task_number>(3);
      ocs_ja_task_set_tickets<JTIX_tix>(template_task, 30.0);
      for (const uint32_t task_id : {1u, 2u}) {
         const auto task = job->get_or_create<JB_ja_tasks>().emplace_back<JAT_task_number>(task_id);
         ocs_ja_task_set_tickets<JTIX_tix>(task, 10.0 * task_id);
         task.get_or_create<JAT_task_list>().emplace_back<PET_id>("pe-task");
      }
      const auto running = job->get<JB_ja_tasks>().find_first<JAT_task_number>(2);
      const auto first = running.get_or_create<JAT_granted_destin_identifier_list>().emplace_back<JG_qname>(
         "all.q@host1");
      ocs_granted_queue_set_tickets<JTIX_tix>(first, 15.0);
      ocs_granted_queue_set_tickets<JTIX_oticket>(first, 5.0);
      running.get<JAT_granted_destin_identifier_list>().emplace_back<JG_qname>("all.q@host2");
      return job;
   }
}

// ---------------------------------------------------------------------------

/**
 * @brief The job modify payload lacks the tasks and the urgency, keeps the template tickets; the job is
 *        unchanged [T01–T03]
 * @return nothing; CHECK records the results
 */
static void
test_job_mod_payload() {
   const auto job = ocs_test_job();
   const std::string before = ocs_test_bytes(*job);
   const auto payload = ocs_event_payload_copy<ocs::tom::JB>(sgeE_JOB_MOD, *job);

   CHECK(1, "the job modify payload holds neither the array tasks nor the urgency",
         payload && payload->has<JB_ja_tasks>() && !payload->get<JB_ja_tasks>() &&
         payload->has<JB_urgency>() && !payload->get<JB_urgency>() && payload->get<JB_job_number>() == 4711);
   CHECK(2, "the template in the payload keeps its tickets",
         payload && ocs_ja_task_get_tickets<JTIX_tix>(payload->get<JB_ja_template>().front()) == 30.0);
   CHECK(3, "the job is byte-identical afterwards: tasks and urgency were put back",
         ocs_test_bytes(*job) == before && ocs_job_get_urgency<JUR_urg>(*job) == 1000.0 &&
         job->get<JB_ja_tasks>().size() == 2);
}

/**
 * @brief The task modify payload lacks the parallel tasks and the tickets; the task is unchanged [T04–T05]
 * @return nothing; CHECK records the results
 */
static void
test_jatask_mod_payload() {
   const auto job = ocs_test_job();
   const auto task = job->get<JB_ja_tasks>().find_first<JAT_task_number>(2);
   const std::string before = ocs_test_bytes(task);
   const auto payload = ocs_event_payload_copy<ocs::tom::JAT>(sgeE_JATASK_MOD, task);

   CHECK(4, "the task modify payload holds neither the parallel tasks nor the tickets",
         payload && !payload->get<JAT_task_list>() && !payload->get<JAT_tickets>() &&
         payload->get<JAT_task_number>() == 2);
   CHECK(5, "the task is byte-identical afterwards: parallel tasks and tickets were put back",
         ocs_test_bytes(task) == before && ocs_ja_task_get_tickets<JTIX_tix>(task) == 20.0 &&
         task.get<JAT_task_list>().size() == 1);
}

/**
 * @brief The add events carry the whole object [T06]
 * @return nothing; CHECK records the results
 */
static void
test_add_payload_whole() {
   const auto job = ocs_test_job();
   const auto job_payload = ocs_event_payload_copy<ocs::tom::JB>(sgeE_JOB_ADD, *job);
   const auto task = job->get<JB_ja_tasks>().front();
   const auto task_payload = ocs_event_payload_copy<ocs::tom::JAT>(sgeE_JATASK_ADD, task);

   CHECK(6, "the job and task add payloads equal the objects, urgency and tickets included",
         job_payload && ocs_test_bytes(*job_payload) == ocs_test_bytes(*job) && task_payload &&
         ocs_test_bytes(*task_payload) == ocs_test_bytes(task));
}

/**
 * @brief A reduced job without the urgency field is copied without it; the job is unchanged [T07]
 * @return nothing; CHECK records the results
 */
static void
test_reduced_without_urgency() {
   const auto layout = ocs::tom::layout<JB_job_number, JB_ja_tasks, JB_ja_template>();
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create(layout);
   job->set<JB_job_number>(42);
   job->get_or_create<JB_ja_tasks>().emplace_back<JAT_task_number>(1);
   const std::string before = ocs_test_bytes(*job);
   const auto payload = ocs_event_payload_clone_without<JB_ja_tasks, JB_urgency>(*job);

   CHECK(7, "a reduced job without JB_urgency is copied without the tasks and stays unchanged",
         payload && !payload->has<JB_urgency>() && !payload->get<JB_ja_tasks>() &&
         payload->get<JB_job_number>() == 42 && ocs_test_bytes(*job) == before);
}

/**
 * @brief The task modify payload lacks the tickets of the granted queue instances, the add payload carries them;
 *        the task is unchanged [T08–T09]
 * @return nothing; CHECK records the results
 */
static void
test_jatask_mod_queue_tickets() {
   const auto job = ocs_test_job();
   const auto task = job->get<JB_ja_tasks>().find_first<JAT_task_number>(2);
   const std::string before = ocs_test_bytes(task);
   const auto payload = ocs_event_payload_copy<ocs::tom::JAT>(sgeE_JATASK_MOD, task);
   const auto add_payload = ocs_event_payload_copy<ocs::tom::JAT>(sgeE_JATASK_ADD, task);

   const auto granted = payload ? payload->get<JAT_granted_destin_identifier_list>() : ocs::tom::List<ocs::tom::JG>();
   CHECK(8, "the task modify payload keeps the granted queue instances, but none holds tickets",
         granted && granted.size() == 2 && !granted.front().get<JG_tickets>() &&
         !granted.find_first<JG_qname>("all.q@host2").get<JG_tickets>());
   const auto first = task.get<JAT_granted_destin_identifier_list>().front();
   const auto add_first = add_payload ? add_payload->get<JAT_granted_destin_identifier_list>().front()
                                      : ocs::tom::Element<ocs::tom::JG>();
   CHECK(9, "the task keeps its queue instance tickets, the add payload carries them",
         ocs_test_bytes(task) == before && ocs_granted_queue_get_tickets<JTIX_tix>(first) == 15.0 && add_first &&
         ocs_granted_queue_get_tickets<JTIX_oticket>(add_first) == 5.0);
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
   ocs::module_test::install_gcs_model();

   return ocs::module_test::run(argc, argv, {
      {"EVPAY-01", "the job modify payload leaves out tasks and urgency (CS-913)",
       "sgeE_JOB_MOD carries the job without JB_ja_tasks and JB_urgency, the template with its tickets",
       {"build a job with tasks, urgency and template tickets", "copy it for sgeE_JOB_MOD"},
       "the copy lacks tasks and urgency, keeps the template tickets; the job is unchanged",
       {}, {1, 2, 3}, test_job_mod_payload},
      {"EVPAY-02", "the task modify payload leaves out parallel tasks and tickets (CS-913)",
       "sgeE_JATASK_MOD carries the task without JAT_task_list and JAT_tickets",
       {"build a task with parallel tasks and tickets", "copy it for sgeE_JATASK_MOD"},
       "the copy lacks both fields; the task is unchanged",
       {}, {4, 5}, test_jatask_mod_payload},
      {"EVPAY-03", "the add payloads carry the whole object (CS-913)",
       "sgeE_JOB_ADD and sgeE_JATASK_ADD deliver the start state of urgency and tickets",
       {"build a job", "copy it and a task for the add events"},
       "the copies equal the objects",
       {}, {6}, test_add_payload_whole},
      {"EVPAY-04", "a reduced object without the object field (CS-913)",
       "an object field the reduced layout lacks has nothing to leave out",
       {"build a job without JB_urgency in its layout", "copy it without JB_ja_tasks and JB_urgency"},
       "the copy has no JB_urgency and no tasks; the job is unchanged",
       {}, {7}, test_reduced_without_urgency},
      {"EVPAY-05", "the task modify payload leaves out the queue instance tickets (CS-3330)",
       "sgeE_JATASK_MOD carries the granted queue instances without JG_tickets, sgeE_JATASK_ADD with them",
       {"build a task with two granted queue instances, one with tickets", "copy it for both events"},
       "the modify copy has no JG_tickets, the add copy has them; the task is unchanged",
       {}, {8, 9}, test_jatask_mod_queue_tickets},
   });
}
