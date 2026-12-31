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
 * @brief Unit tests for the access lists of an advance reservation in `libs/sched`
 *
 * A job that requests an advance reservation is matched against the allowed and the excluded users of the
 * reservation, sequential jobs in sge_sequential_assignment() and parallel jobs in
 * sge_select_parallel_environment(). Both looked an access list up by its name and used the result unchecked, so a
 * reservation naming a deleted access list ended sge_qmaster (CS-3785).
 *
 * qconf refuses to delete an access list that a reservation uses, so only a module test reaches the case: the
 * reservation names the access list `gone`, which is not defined. The tests pin that a missing list of allowed users
 * allows nobody, that without a list of excluded users no job starts, and the reasons given for it.
 *
 * The userset `dept` exists, but is only a department. The scheduler gets the usersets of type ACL only, so the list
 * is as good as missing there. A job verification gets all usersets and has to come to the same result.
 *
 * ar_validate() refuses a missing userset and such a department for a new reservation. A reservation read from the
 * spool area has to pass, it would be lost otherwise.
 */

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_advance_reservation.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_AN.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_ARA.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_CK.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_UE.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "sge_select_queue.h"

#include "ocs_test_model.h"

static int failures = 0;

/** The reasons that tell how far a job got */
static constexpr char NO_PERMISSION[] = "Job 17 has no permission for advance_reservation \"42\"";
static constexpr char LIST_MISSING[] =
   "Job 17 userset \"gone\" of AR 42 is missing or not of type ACL";
static constexpr char LIST_NO_ACL[] =
   "Job 17 userset \"dept\" of AR 42 is missing or not of type ACL";
static constexpr char PASSED_SEQUENTIAL[] =
   "Job 17 cannot run on host \"global\" because it was not reserved by advance reservation 42";
static constexpr char PASSED_PARALLEL[] = "Job 17 no matching pe found";

/** @brief A reservation, a job owner and what the access check has to say */
struct AccessCase {
   const char *what;                          ///< what the case is about
   std::initializer_list<const char *> allowed;    ///< the allowed users of the reservation
   std::initializer_list<const char *> excluded;   ///< the excluded users of the reservation
   const char *owner;                         ///< the job owner
   const char *reason;                        ///< the expected refusal, nullptr when the owner has access
};

/**
 * @brief Record the outcome of one check
 * @param id   the test id, printed with the outcome
 * @param what what was checked
 * @param ok   whether it held
 */
static void
check(const std::string &id, const std::string &what, const bool ok) {
   if (ok) {
      printf("ok    [%s] %s\n", id.c_str(), what.c_str());
   } else {
      printf("FAIL  [%s] %s\n", id.c_str(), what.c_str());
      failures++;
   }
}

/**
 * @brief The texts of an answer list
 * @param answers the answer list
 * @return the texts, one per line without a newline at the end
 */
static std::string
all_texts(const ocs::tom::ListPtr<ocs::tom::AN> &answers) {
   std::string texts;
   if (answers) {
      for (const auto answer : *answers) {
         if (!texts.empty()) {
            texts.push_back('\n');
         }
         if (const char *text = answer.get<AN_text>(); text != nullptr) {
            texts.append(text);
         }
      }
   }
   return texts;
}

/**
 * @brief Match one job against a running reservation and check the outcome
 *
 * The assignment has no parallel environment and no reserved host, so a job that passes the access check is refused
 * right after it, with a reason that shows it got there.
 *
 * @param id       the test id
 * @param c        the case
 * @param parallel match a parallel job instead of a sequential one
 * @param verify   match as a job verification does, which skips the state of the reservation
 */
static void
run_case(const std::string &id, const AccessCase &c, const bool parallel, const bool verify) {
   // alice is in the list "team" by name, carol by her primary group
   auto userset_list = ocs::tom::ListPtr<ocs::tom::US>::create("");
   const auto team = userset_list->emplace_back<US_name>("team");
   team.set<US_type>(US_ACL);
   team.emplace_back_in<US_entries, UE_name>("alice");
   team.emplace_back_in<US_entries, UE_name>("@staff");

   // the scheduler does not get a userset that is only a department, a job verification does
   if (verify) {
      const auto dept = userset_list->emplace_back<US_name>("dept");
      dept.set<US_type>(US_DEPT);
      dept.emplace_back_in<US_entries, UE_name>("alice");
   }

   auto ar_list = ocs::tom::ListPtr<ocs::tom::AR>::create("");
   const auto ar = ar_list->emplace_back<AR_id>(42);
   ar.set<AR_state>(AR_RUNNING);
   ar.set<AR_granted_pe>("test_pe");
   for (const char *name : c.allowed) {
      ar.emplace_back_in<AR_acl_list, ARA_name>(name);
   }
   for (const char *name : c.excluded) {
      ar.emplace_back_in<AR_xacl_list, ARA_name>(name);
   }

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_job_number>(17);
   job->set<JB_owner>(c.owner);
   job->set<JB_group>(strcmp(c.owner, "carol") == 0 ? "staff" : "users");
   job->set<JB_ar>(42);

   auto global_host = ocs::tom::ElementPtr<ocs::tom::EH>::create();
   global_host->set<EH_name>(ocs::tom::Host("global"));

   ocs::tom::ListPtr<ocs::tom::AN> answers;
   sge_assignment_t a{};
   a.job = *job;
   a.job_id = 17;
   a.user = job->get<JB_owner>();
   a.group = job->get<JB_group>();
   a.ar_id = 42;
   a.ar = ar;
   a.gep = *global_host;
   a.acl_list = *userset_list;
   a.start = DISPATCH_TIME_NOW;
   a.now = 1000;
   a.duration = 60;
   a.is_job_verify = verify;
   a.monitor_alpp = &answers;

   const auto result = parallel ? sge_select_parallel_environment(&a, ocs::tom::List<ocs::tom::PE>())
                                : sge_sequential_assignment(&a);

   const std::string expected = c.reason != nullptr ? c.reason : (parallel ? PASSED_PARALLEL : PASSED_SEQUENTIAL);
   const std::string got = all_texts(answers);
   const bool ok = result == DISPATCH_NEVER_CAT && got == expected;
   check(id, c.what, ok);
   if (!ok) {
      printf("      expected \"%s\"\n      got      \"%s\", result %d\n", expected.c_str(), got.c_str(),
             static_cast<int>(result));
   }

   assignment_release(&a);
}

/**
 * @brief Run every case for one kind of job
 * @param first    the number of the first test
 * @param parallel match parallel jobs instead of sequential ones
 * @param verify   match as a job verification does
 */
static void
test_access(const int first, const bool parallel, const bool verify) {
   printf("\n--- %s job%s ---\n", parallel ? "parallel" : "sequential", verify ? ", verification" : "");

   const AccessCase cases[] = {
      // the lists exist
      {"no list: everybody has access", {}, {}, "bob", nullptr},
      {"allowed by name in the access list", {"@team"}, {}, "alice", nullptr},
      {"allowed by primary group in the access list", {"@team"}, {}, "carol", nullptr},
      {"not in the access list of the allowed users", {"@team"}, {}, "bob", NO_PERMISSION},
      {"in the access list of the excluded users", {}, {"@team"}, "alice", NO_PERMISSION},
      {"not in the access list of the excluded users", {}, {"@team"}, "bob", nullptr},
      // the list of allowed users is missing
      {"a missing list of allowed users allows nobody", {"@gone"}, {}, "alice", LIST_MISSING},
      {"a user named next to the missing list has access", {"@gone", "alice"}, {}, "alice", nullptr},
      {"a member of an access list next to the missing one has access", {"@gone", "@team"}, {}, "alice", nullptr},
      {"a user in neither entry is refused because of the missing list", {"@team", "@gone"}, {}, "bob", LIST_MISSING},
      // the list of excluded users is missing
      {"without the list of excluded users no job starts", {}, {"@gone"}, "alice", LIST_MISSING},
      {"without the list of excluded users not even an allowed user's job starts", {"alice"}, {"@gone"}, "alice",
       LIST_MISSING},
      {"an excluded user is refused as such next to the missing list", {}, {"@gone", "alice"}, "alice",
       NO_PERMISSION},
      // the userset is only a department
      {"a department as list of allowed users allows nobody", {"@dept"}, {}, "alice", LIST_NO_ACL},
      {"a member of an access list next to the department has access", {"@dept", "@team"}, {}, "alice", nullptr},
      {"with a department as list of excluded users no job starts", {}, {"@dept"}, "bob", LIST_NO_ACL},
   };

   int number = first;
   for (const AccessCase &c : cases) {
      char id[16];
      snprintf(id, sizeof(id), "T%02d", number++);
      run_case(id, c, parallel, verify);
   }
}

/**
 * @brief Check which usersets a reservation may name, when it is created and when it is read from the spool area
 * @param first the number of the first test
 */
static void
test_validate(const int first) {
   printf("\n--- creating and reading a reservation ---\n");

   auto userset_list = ocs::tom::ListPtr<ocs::tom::US>::create("");
   userset_list->emplace_back<US_name>("team").set<US_type>(US_ACL);
   userset_list->emplace_back<US_name>("dept").set<US_type>(US_DEPT);
   userset_list->emplace_back<US_name>("both").set<US_type>(US_ACL | US_DEPT);

   const struct {
      const char *what;       ///< what the case is about
      const char *name;       ///< the entry of the access list
      bool is_spool;          ///< the reservation is read from the spool area
      const char *message;    ///< the expected refusal, nullptr when the reservation is accepted
   } cases[] = {
      {"new, access list", "@team", false, nullptr},
      {"new, access list and department", "@both", false, nullptr},
      {"new, user with the name of a department", "dept", false, nullptr},
      {"new, department", "@dept", false,
       "userset \"dept\" is not of type ACL, an advance reservation cannot use it as access list"},
      {"new, missing userset", "@gone", false, "Userset \"gone\" does not exist"},
      {"read, access list", "@team", true, nullptr},
      {"read, department", "@dept", true, nullptr},
      {"read, missing userset", "@gone", true, nullptr},
   };

   int number = first;
   for (const bool excluded : {false, true}) {
      for (const auto &c : cases) {
         auto ar = ocs::tom::ElementPtr<ocs::tom::AR>::create();
         ar->set<AR_duration>(3600);
         if (excluded) {
            ar->emplace_back_in<AR_xacl_list, ARA_name>(c.name);
         } else {
            ar->emplace_back_in<AR_acl_list, ARA_name>(c.name);
         }

         ocs::tom::ListPtr<ocs::tom::AN> answers;
         const bool accepted = ar_validate(*ar, &answers, true, c.is_spool, ocs::tom::ConstList<ocs::tom::CQ>(),
                                           ocs::tom::ConstList<ocs::tom::HGRP>(), ocs::tom::ConstList<ocs::tom::CE>(),
                                           ocs::tom::ConstList<ocs::tom::CK>(), ocs::tom::ConstList<ocs::tom::PE>(),
                                           *userset_list);
         const std::string expected = c.message != nullptr ? c.message : "";
         const std::string got = all_texts(answers);
         const bool ok = accepted == (c.message == nullptr) && got == expected;

         char id[16];
         snprintf(id, sizeof(id), "T%02d", number++);
         check(id, std::string(excluded ? "excluded users: " : "allowed users: ") + c.what, ok);
         if (!ok) {
            printf("      expected \"%s\"\n      got      \"%s\", accepted %d\n", expected.c_str(), got.c_str(),
                   accepted ? 1 : 0);
         }
      }
   }
}

/**
 * @brief Run the tests
 * @return 0 if all checks held, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_sched_ar_access");

   ocs::module_test::install_gcs_model();

   // no queues are matched, so there is nothing to sort
   sconf_set_qs_state(QS_STATE_EMPTY);

   test_access(1, false, false);
   test_access(21, true, false);
   // qsub -w and qalter -w match in a worker thread of sge_qmaster, not in the scheduler thread
   test_access(41, false, true);
   test_access(61, true, true);
   test_validate(81);

   printf("\n%s: %d failure(s)\n", failures == 0 ? "PASSED" : "FAILED", failures);
   DRETURN(failures == 0 ? 0 : 1);
}
