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
 * @brief The exception net of the client context of a procedure (CS-3340)
 *
 * In client context the model, view and controller of a command run inside
 * the client. A view that reads a field its reduced element does not hold
 * throws an ocs::tom::FieldException; before CS-3340 that reached
 * std::terminate() and the client aborted with a core, while the server
 * context answers the same case with the message and exit status 1.
 *
 * The checks drive real controllers and views with elements reduced so that
 * a field they read is absent - the same element shape a too narrow snapshot
 * produces - and run them through ocs_procedure_client_net(), the net every
 * procedure client puts around its processing. Without the net the first such
 * check ends this binary with SIGABRT.
 */

#include <cstdio>
#include <sstream>
#include <stdexcept>
#include <string>

#include "uti/ocs_Exception.h"
#include "uti/ocs_OutputBuffer.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_AnswerException.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/tom/ocs_tom_AN.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_model.h"

#include "ocs_ProcedureController.h"
#include "ocs_test_model.h"
#include "qrstat/ocs_QRStatController.h"
#include "qrstat/ocs_QRStatModelClient.h"
#include "qrstat/ocs_QRStatParameterClient.h"
#include "qrstat/ocs_QRStatViewPlain.h"
#include "qstat/ocs_QStatParameterClient.h"
#include "qstat/job/ocs_QStatJobViewJSON.h"

static int s_fail = 0;

/** @def CHECK
 * @brief Count and print the outcome of one check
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
 * @brief The texts of the error entries of an answer list, one per line
 * @param answer_list the answer list
 * @return the texts, empty if the list has no error entry
 */
static std::string
ocs_test_error_texts(const ocs::tom::ListPtr<ocs::tom::AN> &answer_list) {
   std::string texts;
   if (answer_list) {
      for (const auto answer : *answer_list) {
         if (answer.get<AN_quality>() == ANSWER_QUALITY_ERROR) {
            const char *text = answer.get<AN_text>();
            texts += text != nullptr ? text : "";
            texts += "\n";
         }
      }
   }
   printf("      answer: %s", texts.empty() ? "<none>\n" : texts.c_str());
   return texts;
}

/**
 * @brief Whether a text contains another
 * @param haystack the text searched
 * @param needle the text looked for
 * @return true if @p needle occurs in @p haystack
 */
static bool
ocs_test_contains(const std::string &haystack, const std::string &needle) {
   return haystack.find(needle) != std::string::npos;
}

/**
 * @brief Run the checks
 * @param argc unused
 * @param argv unused
 * @return 0 if every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_procedure_client_net");
   int id = 1;

   // suppress ERROR-level sge_log output
   component_set_daemonized(true);
   // the field names in the messages come from the object model, which a client installs when it enrolls
   ocs::module_test::install_gcs_model();

   printf("\n--- a handler that ends normally ---\n");
   {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      bool ran = false;
      const bool ok = ocs_procedure_client_net(&answer_list, "qstat", [&] { ran = true; });
      CHECK(id, "the net returns true and runs the handler", ok && ran); id++;
      CHECK(id, "the net adds no error", ocs_test_error_texts(answer_list).empty()); id++;
   }

   printf("\n--- qrstat: the controller reads AR_name of an AR that holds only AR_id ---\n");
   {
      ocs::QRStatParameterClient parameter("qrstat");
      ocs::QRStatModelClient model;
      model.ar_list_ = ocs::tom::ListPtr<ocs::tom::AR>::create("ar", ocs::tom::what<AR_id>());
      model.ar_list_->push_back(ocs::tom::ElementPtr<ocs::tom::AR>::create(ocs::tom::what<AR_id>()));
      ocs::QRStatViewPlain view(parameter);
      std::ostringstream out;
      ocs::QRStatController controller(out);

      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      const bool ok = ocs_procedure_client_net(&answer_list, "qrstat", [&] {
         controller.process_request(parameter, model, view);
      });
      const std::string texts = ocs_test_error_texts(answer_list);
      CHECK(id, "the net returns false", !ok); id++;
      CHECK(id, "the error names the command", ocs_test_contains(texts, "qrstat failed with an internal error")); id++;
      CHECK(id, "the error names the absent field", ocs_test_contains(texts, "AR_name") &&
                                                    ocs_test_contains(texts, "absent")); id++;
      CHECK(id, "the error has status STATUS_EUNKNOWN",
            answer_list && answer_list->size() == 1 &&
            answer_list->front().get<AN_status>() == STATUS_EUNKNOWN); id++;
   }

   printf("\n--- qstat -j JSON: the usage of a running task that holds no JAT_scaled_usage_list ---\n");
   {
      ocs::QStatParameterClient parameter("qstat");
      ocs::QStatJobViewJSON view(parameter);
      const auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create(ocs::tom::what<JB_job_number>());
      const auto task = ocs::tom::ElementPtr<ocs::tom::JAT>::create(ocs::tom::what<JAT_status, JAT_task_number>());
      task->set<JAT_status>(JRUNNING);
      task->set<JAT_task_number>(1);
      ocs::OutputBuffer out;

      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      const bool ok = ocs_procedure_client_net(&answer_list, "qstat", [&] {
         view.report_task_usage(out, *job, *task);
      });
      const std::string texts = ocs_test_error_texts(answer_list);
      CHECK(id, "the net returns false", !ok); id++;
      CHECK(id, "the error names the absent field", ocs_test_contains(texts, "JAT_scaled_usage_list") &&
                                                    ocs_test_contains(texts, "absent")); id++;
   }

   printf("\n--- the other exceptions the server net catches ---\n");
   {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      const bool ok = ocs_procedure_client_net(&answer_list, "qhost", [] {
         ocs::tom::ListPtr<ocs::tom::AN> carried;
         answer_list_add(&carried, "carried answer", STATUS_ENOSUCHUSER, ANSWER_QUALITY_ERROR);
         throw ocs::AnswerException(&carried);
      });
      const std::string texts = ocs_test_error_texts(answer_list);
      CHECK(id, "ocs::AnswerException: its answers are passed on as they are",
            !ok && texts == "carried answer\n" && answer_list->front().get<AN_status>() == STATUS_ENOSUCHUSER); id++;
   }
   {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      const bool ok = ocs_procedure_client_net(&answer_list, "qquota", [] {
         throw ocs::RuntimeException("runtime problem");
      });
      CHECK(id, "ocs::RuntimeException: reported with its message",
            !ok && ocs_test_contains(ocs_test_error_texts(answer_list),
                                     "qquota failed with an internal error: runtime problem")); id++;
   }
   {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      const bool ok = ocs_procedure_client_net(&answer_list, "qconf", [] {
         throw std::out_of_range("index out of range");
      });
      CHECK(id, "std::exception: reported with its message",
            !ok && ocs_test_contains(ocs_test_error_texts(answer_list), "index out of range")); id++;
   }

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
