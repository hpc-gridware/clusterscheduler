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
 * @brief The structure check of GDI requests, against a RUNNING qmaster (CS-3125)
 *
 * qmaster checks in its listener thread that the condition and the field
 * selection of a request fit the object type of its target before a worker
 * takes it. Both come from the client: a condition of another type made
 * lCompare() abort qmaster at the first object it compared, and a position
 * beyond the type was read unchecked.
 *
 * The requests are built by hand, the way a manipulated client could send
 * them, and each must be refused while qmaster keeps running: a GET of the
 * calendars with a condition built on the job type, with a condition whose
 * position lies beyond the calendar type, and with a selection of job fields.
 *
 * Not wired into a plain "ctest" run: it needs a cluster. Registered DISABLED
 * and installed into testbin/ so a testsuite check can drive it.
 */

#include <cstdio>
#include <cstring>

#include "uti/ocs_TerminationManager.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"

#include "cull/cull.h"
#include "cull/cull_whereP.h"

#include "sgeobj/cull/sge_all_listsL.h"
#include "sgeobj/sge_answer.h"

#include "gdi/ocs_gdi_Client.h"
#include "gdi/ocs_gdi_ClientBase.h"

#include "basis_types.h"

static const char *CAL_NAME = "test_cs3125_calendar";
static const char *WEEK = "mon-sun=0-24=on";

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 * @param id the test number, printed as `[Tnn]`
 * @param label what the check is about, printed on failure
 * @param expr the condition that must hold
 */
#define CHECK(id, label, expr) \
   do { \
      if (!(expr)) { \
         printf("FAIL  [T%02d] %s\n", (id), (label)); \
         ++s_fail; \
      } else { \
         printf("ok    [T%02d] %s\n", (id), (label)); \
      } \
   } while (0)

/**
 * @brief Add or delete the test calendar over plain GDI
 * @param command SGE_GDI_ADD or SGE_GDI_DEL
 * @return true when qmaster accepted it
 */
static bool
calendar_request(const ocs::gdi::Command::Cmd command) {
   lList *lp = lCreateList("calendars", CAL_Type);
   lListElem *ep = lAddElemStr(&lp, CAL_name, CAL_NAME, CAL_Type);
   if (command == ocs::gdi::Command::SGE_GDI_ADD) {
      lSetString(ep, CAL_week_calendar, WEEK);
   }
   lList *alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::SGE_CAL_LIST, command,
                                          ocs::gdi::SubCommand::SGE_GDI_SUB_NONE, &lp, nullptr, nullptr);
   const bool ok = answer_list_has_error(&alp) == false;
   if (!ok) {
      answer_list_output(&alp);
   }
   lFreeList(&alp);
   lFreeList(&lp);
   return ok;
}

/**
 * @brief Whether the test calendar can be read back - qmaster is alive and answers
 * @return true when the calendar is found
 */
static bool
calendar_readable() {
   lList *lp = nullptr;
   lCondition *where = lWhere("%T(%I==%s)", CAL_Type, CAL_name, CAL_NAME);
   lEnumeration *what = lWhat("%T(ALL)", CAL_Type);
   lList *alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::SGE_CAL_LIST, ocs::gdi::Command::SGE_GDI_GET,
                                          ocs::gdi::SubCommand::SGE_GDI_SUB_NONE, &lp, where, what);
   lFreeList(&alp);
   lFreeWhere(&where);
   lFreeWhat(&what);
   const bool found = lGetElemStr(lp, CAL_name, CAL_NAME) != nullptr;
   lFreeList(&lp);
   return found;
}

/**
 * @brief Send a GET of the calendars with a condition and a selection, and report whether qmaster refused it as
 *        a syntax error
 *
 * @param where the condition, as a client may send it; freed
 * @param what the selection, as a client may send it; freed
 * @return true when the answer holds an error of status STATUS_ESYNTAX
 */
static bool
calendar_get_refused(lCondition *where, lEnumeration *what) {
   lList *lp = nullptr;
   lList *alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::SGE_CAL_LIST, ocs::gdi::Command::SGE_GDI_GET,
                                          ocs::gdi::SubCommand::SGE_GDI_SUB_NONE, &lp, where, what);
   bool error = false;
   const lListElem *aep;
   for_each_ep(aep, alp) {
      if (lGetUlong(aep, AN_quality) == ANSWER_QUALITY_ERROR && lGetUlong(aep, AN_status) == STATUS_ESYNTAX) {
         error = true;
      }
   }
   if (!error) {
      answer_list_output(&alp);
   }
   lFreeList(&alp);
   lFreeList(&lp);
   lFreeWhere(&where);
   lFreeWhat(&what);
   return error;
}

/**
 * @brief Entry point
 * @param argc unused
 * @param argv unused
 * @return 0 when every check passed, 1 on a failure, 99 when no cluster is reachable
 */
int
main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_qmaster_request_structure");
   lList *alp = nullptr;

   ocs::TerminationManager::install_signal_handler();
   ocs::TerminationManager::install_terminate_handler();

   if (ocs::gdi::ClientBase::setup_and_enroll(QCONF, MAIN_THREAD, &alp) != ocs::gdi::ErrorValue::AE_OK) {
      answer_list_output(&alp);
      printf("\nSKIP - no cluster reachable (this test needs a running qmaster)\n");
      DRETURN(99);
   }

   calendar_request(ocs::gdi::Command::SGE_GDI_DEL);   // in case an earlier run was interrupted
   CHECK(1, "the test calendar is added", calendar_request(ocs::gdi::Command::SGE_GDI_ADD));
   CHECK(2, "a well-typed GET finds it", calendar_readable());

   // T03: a condition built on the job type - JB_job_number, a number, at the position of CAL_name, a string;
   // lCompare() aborted qmaster at the first calendar (the test calendar exists)
   CHECK(3, "a condition of another type is refused",
         calendar_get_refused(lWhere("%T(%I==%u)", JB_Type, JB_job_number, 1U), lWhat("%T(ALL)", CAL_Type)));

   // T04: a condition on CAL_name whose position lies beyond the calendar type - it was read unchecked
   {
      lCondition *where = lWhere("%T(%I==%s)", CAL_Type, CAL_name, CAL_NAME);
      where->operand.cmp.pos = 1000;
      CHECK(4, "a condition with a position beyond the type is refused",
            calendar_get_refused(where, lWhat("%T(ALL)", CAL_Type)));
   }

   // T05: a selection of job fields
   CHECK(5, "a field selection of another type is refused",
         calendar_get_refused(nullptr, lWhat("%T(%I)", JB_Type, JB_job_number)));

   CHECK(6, "qmaster still answers after the refused requests", calendar_readable());
   CHECK(7, "the test calendar could be removed again", calendar_request(ocs::gdi::Command::SGE_GDI_DEL));

   ocs::gdi::ClientBase::shutdown();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
