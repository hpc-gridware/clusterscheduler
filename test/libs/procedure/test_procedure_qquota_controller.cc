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

/*
 * qquota reports the limits of the resource quota sets through ocs::QQuotaController (CS-3494): a dynamic limit is
 * evaluated with scaled_mixed_load(), a static one taken from RQRL_dvalue. A negative limit was cast to uint64_t
 * undefined and shown as a huge number; the scheduler admits nothing for it, as for a limit of 0.
 *
 * The controller compares host names, which reads the bootstrap file, so this test needs SGE_ROOT.
 */

#include <cstdio>
#include <string>

#include "uti/ocs_OutputBuffer.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_CEntry.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_RQR.h"
#include "sgeobj/tom/ocs_tom_RQRL.h"
#include "sgeobj/tom/ocs_tom_RQS.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "qquota/ocs_QQuotaController.h"
#include "qquota/ocs_QQuotaModelBase.h"
#include "qquota/ocs_QQuotaParameterClient.h"
#include "qquota/ocs_QQuotaViewPlain.h"

#include <sge_log.h>

#include "ocs_test_model.h"
#include "ocs_test_cell.h"

using ocs::CEntry;

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `ok`/`FAIL` with the test's id and label and counts the failure, so
 * a run reports every problem rather than stopping at the first.
 *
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
 * @brief Does a text contain another one?
 * @param haystack the text searched
 * @param needle the text searched for
 * @return true if @p needle occurs in @p haystack
 */
static bool contains(const std::string &haystack, const std::string &needle) {
   return haystack.find(needle) != std::string::npos;
}

/**
 * @brief A qquota model filled by the test instead of from the qmaster
 *
 * One host, `host1`, with `num_proc` = 4, the consumable `slots` and the resource quota sets given.
 */
class TestQQuotaModel : public ocs::QQuotaModelBase {
public:
   /**
    * @brief Fill the model
    * @param rqs_list the resource quota sets to report (`RQS`)
    */
   explicit TestQQuotaModel(ocs::tom::ListPtr<ocs::tom::RQS> rqs_list) {
      centry_list_ = ocs::tom::ListPtr<ocs::tom::CE>::create("");
      auto slots = ocs::tom::ElementPtr<ocs::tom::CE>::create();
      slots->set<CE_name>("slots");
      slots->set<CE_shortcut>("s");
      slots->set<CE_valtype>(static_cast<uint32_t>(CEntry::Type::INT));
      slots->set<CE_consumable>(1);
      centry_list_->push_back(std::move(slots));
      auto num_proc = ocs::tom::ElementPtr<ocs::tom::CE>::create();
      num_proc->set<CE_name>("num_proc");
      num_proc->set<CE_shortcut>("p");
      num_proc->set<CE_valtype>(static_cast<uint32_t>(CEntry::Type::INT));
      num_proc->set<CE_stringval>("4");
      num_proc->set<CE_doubleval>(4);
      const auto num_proc_elem = centry_list_->push_back(std::move(num_proc));

      auto host_values = ocs::tom::ListPtr<ocs::tom::CE>::create("");
      host_values->push_back(num_proc_elem.clone());
      auto host = ocs::tom::ElementPtr<ocs::tom::EH>::create();
      host->set<EH_name>(ocs::tom::Host("host1"));
      host->set<EH_consumable_config_list>(std::move(host_values));
      exec_host_list_ = ocs::tom::ListPtr<ocs::tom::EH>::create("");
      exec_host_list_->push_back(std::move(host));

      user_set_list_ = ocs::tom::ListPtr<ocs::tom::US>::create("");
      hgroup_list_ = ocs::tom::ListPtr<ocs::tom::HGRP>::create("");
      job_load_adjustments_ = ocs::tom::ListPtr<ocs::tom::CE>::create("");
      rqs_list_ = std::move(rqs_list);
   }
};

/**
 * @brief A resource quota set with one rule that limits `slots` on host1
 * @param formula the limit: a dynamic one such as `$num_proc-10`, or a static number
 * @param dynamic whether the limit is dynamic; a static one is reported from its evaluated value (RQRL_dvalue)
 * @return the set (`RQS`), in a list of its own
 */
static ocs::tom::ListPtr<ocs::tom::RQS>
make_slots_rqs(const char *const formula, const bool dynamic) {
   auto usage = ocs::tom::ListPtr<ocs::tom::RUE>::create("");
   auto rue = ocs::tom::ElementPtr<ocs::tom::RUE>::create();
   rue->set<RUE_name>("-/-/-/-/host1/");
   rue->set<RUE_utilized_now>(0.0);
   usage->push_back(std::move(rue));

   auto limits = ocs::tom::ListPtr<ocs::tom::RQRL>::create("");
   auto limit = ocs::tom::ElementPtr<ocs::tom::RQRL>::create();
   limit->set<RQRL_name>("slots");
   limit->set<RQRL_value>(formula);
   limit->set<RQRL_dynamic>(dynamic);
   if (!dynamic) {
      limit->set<RQRL_dvalue>(std::stod(formula));
   }
   limit->set<RQRL_usage>(std::move(usage));
   limits->push_back(std::move(limit));

   auto rules = ocs::tom::ListPtr<ocs::tom::RQR>::create("");
   auto rule = ocs::tom::ElementPtr<ocs::tom::RQR>::create();
   rule->set<RQR_name>("r1");
   rule->set<RQR_limit>(std::move(limits));
   rules->push_back(std::move(rule));

   auto rqs = ocs::tom::ElementPtr<ocs::tom::RQS>::create();
   rqs->set<RQS_name>("rqs1");
   rqs->set<RQS_enabled>(true);
   rqs->set<RQS_rule>(std::move(rules));
   auto rqs_list = ocs::tom::ListPtr<ocs::tom::RQS>::create("");
   rqs_list->push_back(std::move(rqs));
   return rqs_list;
}

/**
 * @brief Run qquota over one limit of `slots` and return the plain output
 * @param parameter the qquota parameters
 * @param formula the limit, see make_slots_rqs()
 * @param dynamic whether the limit is dynamic
 * @return what the plain view printed
 */
static std::string
run_slots_limit(ocs::QQuotaParameterClient &parameter, const char *const formula, const bool dynamic = true) {
   TestQQuotaModel model(make_slots_rqs(formula, dynamic));
   ocs::QQuotaViewPlain view(parameter);
   ocs::OutputBuffer os;
   ocs::QQuotaController controller(os);
   controller.process_request(parameter, model, view);
   const std::string out(os.view());
   printf("      %s: %s", formula, out.c_str());
   return out;
}

/**
 * @brief Run the checks of this module test
 * @param argc unused
 * @param argv unused
 * @return 0 if every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_procedure_qquota_controller");

   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_procedure_qquota_controller");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      DRETURN(1);
   }

   component_set_daemonized(true);
   ocs::module_test::install_gcs_model();

   ocs::QQuotaParameterClient parameter("qquota");
   int id = 1;

   printf("\n--- QQUOTA-CTRL: dynamic limits through the controller (CS-3494) ---\n");
   {
      // 4 - 10 = -6: the scheduler admits nothing, as for a limit of 0; the cast to uint64_t was undefined
      std::string out = run_slots_limit(parameter, "$num_proc-10");
      CHECK(id++, "QQUOTA-CTRL: negative dynamic limit -> slots=0", contains(out, "slots=0"));
      CHECK(id++, "QQUOTA-CTRL: negative dynamic limit is no huge number", !contains(out, "1844674407"));
   }
   {
      // 4 * 10^9 >= 2^31: reported in full
      std::string out = run_slots_limit(parameter, "$num_proc*1000000000");
      CHECK(id++, "QQUOTA-CTRL: dynamic limit >= 2^31 -> slots=4000000000", contains(out, "slots=4000000000"));
   }
   {
      // a limit that cannot be evaluated has the error value 9999, as in the scheduler
      std::string out = run_slots_limit(parameter, "$num_proc/0");
      CHECK(id++, "QQUOTA-CTRL: dynamic limit that cannot be evaluated -> slots=9999", contains(out, "slots=9999"));
   }
   {
      // a static negative limit of a consumable went through the same undefined cast in the dominant value of a
      // resource, now ocs_centry_dominant_value_append()
      std::string out = run_slots_limit(parameter, "-5", false);
      CHECK(id++, "QQUOTA-CTRL: negative static limit -> slots=0", contains(out, "slots=0"));
      CHECK(id++, "QQUOTA-CTRL: negative static limit is no huge number", !contains(out, "1844674407"));
   }

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
