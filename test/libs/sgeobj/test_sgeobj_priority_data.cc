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
 * @brief Unit tests for the job urgency (JB_urgency) and task tickets (JAT_tickets) sub-objects in `libs/sgeobj`
 *        and their accessors in ocs_PriorityData.h (CS-913)
 */

#include "sgeobj/ocs_PriorityData.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/ocs_Element.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"

// ---------------------------------------------------------------------------

/**
 * @brief A job and a task without sub-object read 0, clearing does not create the sub-object [T01–T04]
 * @return nothing; CHECK records the results
 */
static void
test_missing_sub_object() {
   const auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   const auto task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();

   CHECK(1, "a new job and a new task have no sub-object",
         !job->get<JB_urgency>() && !task->get<JAT_tickets>());
   CHECK(2, "every urgency value of a job without sub-object reads 0",
         ocs_job_get_urgency<JUR_urg>(*job) == 0.0 && ocs_job_get_urgency<JUR_nurg>(*job) == 0.0 &&
         ocs_job_get_urgency<JUR_rrcontr>(*job) == 0.0 && ocs_job_get_urgency<JUR_dlcontr>(*job) == 0.0 &&
         ocs_job_get_urgency<JUR_wtcontr>(*job) == 0.0);
   CHECK(3, "every ticket value of a task without sub-object reads 0",
         ocs_ja_task_get_tickets<JTIX_tix>(*task) == 0.0 && ocs_ja_task_get_tickets<JTIX_oticket>(*task) == 0.0 &&
         ocs_ja_task_get_tickets<JTIX_fticket>(*task) == 0.0 &&
         ocs_ja_task_get_tickets<JTIX_sticket>(*task) == 0.0 && ocs_ja_task_get_tickets<JTIX_share>(*task) == 0.0 &&
         ocs_ja_task_get_tickets<JTIX_prio>(*task) == 0.0 && ocs_ja_task_get_tickets<JTIX_ntix>(*task) == 0.0);

   ocs_job_clear_urgency(*job);
   ocs_ja_task_clear_tickets(*task);
   CHECK(4, "clearing a job and a task without sub-object creates none",
         !job->get<JB_urgency>() && !task->get<JAT_tickets>());
}

/**
 * @brief Setting creates the sub-object, clearing zeroes it and keeps it [T05–T08]
 * @return nothing; CHECK records the results
 */
static void
test_set_and_clear() {
   const auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   const auto task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();

   ocs_job_set_urgency<JUR_urg>(*job, 1500.0);
   ocs_job_set_urgency<JUR_nurg>(*job, 0.75);
   ocs_ja_task_set_tickets<JTIX_tix>(*task, 200.0);
   ocs_ja_task_set_tickets<JTIX_prio>(*task, 0.5);
   CHECK(5, "setting a value creates the sub-object",
         job->get<JB_urgency>() && task->get<JAT_tickets>());
   CHECK(6, "the values set read back, the others read 0",
         ocs_job_get_urgency<JUR_urg>(*job) == 1500.0 && ocs_job_get_urgency<JUR_nurg>(*job) == 0.75 &&
         ocs_job_get_urgency<JUR_wtcontr>(*job) == 0.0 && ocs_ja_task_get_tickets<JTIX_tix>(*task) == 200.0 &&
         ocs_ja_task_get_tickets<JTIX_prio>(*task) == 0.5 && ocs_ja_task_get_tickets<JTIX_share>(*task) == 0.0);

   ocs_job_clear_urgency(*job);
   ocs_ja_task_clear_tickets(*task);
   CHECK(7, "clearing keeps the sub-objects", job->get<JB_urgency>() && task->get<JAT_tickets>());
   CHECK(8, "clearing sets every value to 0",
         ocs_job_get_urgency<JUR_urg>(*job) == 0.0 && ocs_job_get_urgency<JUR_nurg>(*job) == 0.0 &&
         ocs_ja_task_get_tickets<JTIX_tix>(*task) == 0.0 && ocs_ja_task_get_tickets<JTIX_prio>(*task) == 0.0);
}

/**
 * @brief A copy of a job or task (lCopyElem, clone()) copies the sub-object deeply [T09–T11]
 * @return nothing; CHECK records the results
 */
static void
test_deep_copy() {
   const auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   ocs_job_set_urgency<JUR_urg>(*job, 100.0);
   const auto task = job->get_or_create<JB_ja_tasks>().emplace_back<JAT_task_number>(1);
   ocs_ja_task_set_tickets<JTIX_tix>(task, 10.0);

   const auto job_copy = job->clone();
   const auto task_copy = job_copy->get<JB_ja_tasks>().front();
   CHECK(9, "the copy holds its own sub-objects with the same values",
         job_copy->get<JB_urgency>() && job_copy->get<JB_urgency>() != job->get<JB_urgency>() &&
         task_copy.get<JAT_tickets>() != task.get<JAT_tickets>() &&
         ocs_job_get_urgency<JUR_urg>(*job_copy) == 100.0 && ocs_ja_task_get_tickets<JTIX_tix>(task_copy) == 10.0);

   ocs_job_set_urgency<JUR_urg>(*job_copy, 999.0);
   ocs_ja_task_set_tickets<JTIX_tix>(task_copy, 99.0);
   CHECK(10, "changing the copy leaves the original unchanged",
         ocs_job_get_urgency<JUR_urg>(*job) == 100.0 && ocs_ja_task_get_tickets<JTIX_tix>(task) == 10.0 &&
         ocs_job_get_urgency<JUR_urg>(*job_copy) == 999.0 && ocs_ja_task_get_tickets<JTIX_tix>(task_copy) == 99.0);

   const auto task_alone = task.clone();
   ocs_ja_task_clear_tickets(*task_alone);
   CHECK(11, "a copied task is independent of the task it was copied from",
         ocs_ja_task_get_tickets<JTIX_tix>(task) == 10.0 && ocs_ja_task_get_tickets<JTIX_tix>(*task_alone) == 0.0);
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
      {"PRIODATA-01", "a missing sub-object reads 0 (CS-913)",
       "the getters of ocs_PriorityData.h read 0 without JB_urgency or JAT_tickets, clearing creates none",
       {"create a job and a task", "read every value", "clear both"},
       "every value is 0, neither element has a sub-object afterwards",
       {}, {1, 2, 3, 4}, test_missing_sub_object},
      {"PRIODATA-02", "setting creates the sub-object, clearing zeroes it (CS-913)",
       "the setters create JB_urgency and JAT_tickets on demand, the clear functions zero them",
       {"set values of a job and a task", "read them back", "clear both"},
       "the sub-objects exist after the first set, hold the values, and are kept with 0 after clearing",
       {}, {5, 6, 7, 8}, test_set_and_clear},
      {"PRIODATA-03", "a copy copies the sub-objects deeply (CS-913)",
       "clone() of a job and of a task, the typed lCopyElem(), copies JB_urgency and JAT_tickets",
       {"copy a job with an enrolled task", "change the values of the copy", "copy and clear a task"},
       "the copy has its own sub-objects, the original keeps its values",
       {}, {9, 10, 11}, test_deep_copy},
   });
}
