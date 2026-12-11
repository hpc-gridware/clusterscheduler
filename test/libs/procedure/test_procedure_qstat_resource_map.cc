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
 * @brief Unit test of the `resource_map` line of `qstat -j` in plain text (CS-3463)
 *
 * QStatJobViewPlain::report_task_resource_map() lists the granted RSMAP ids of a task as
 * `name=host=(ids)`, separated by commas, and prints `NONE` when the task holds none. The ids are
 * rendered by granted_res_get_id_string(), which the expected texts are built from.
 */

#include <cstdio>
#include <initializer_list>
#include <string>

#include "uti/ocs_OutputBuffer.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_GrantedResources.h"
#include "sgeobj/sge_grantedres.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_RESL.h"
#include "sgeobj/tom/ocs_tom_model.h"

#include "qstat/ocs_QStatParameterClient.h"
#include "qstat/job/ocs_QStatJobViewPlain.h"

namespace {

   int s_fail = 0;   ///< number of failed checks
   int s_id = 1;     ///< number of the next check

   /** @brief Record the result of one check and print it, with both texts on a mismatch
    *
    * @param label what the check is about
    * @param actual the text the view rendered
    * @param expected the expected text
    */
   void
   check_equal(const char *const label, const std::string &actual, const std::string &expected) {
      const auto ok = actual == expected;
      printf("%s [T%02d] %s\n", ok ? "ok   " : "FAIL ", s_id++, label);
      if (!ok) {
         printf("      expected \"%s\"\n      actual   \"%s\"\n", expected.c_str(), actual.c_str());
         ++s_fail;
      }
   }

   /** @brief Add a granted resource to a task
    *
    * @param task the task
    * @param type the type of the grant, ocs::GrantedResources::Type
    * @param name the name of the resource, nullptr leaves it unset
    * @param host the host, nullptr leaves it unset
    * @param ids the RSMAP ids, each with amount 1; empty leaves the id list unset
    */
   void
   add_grant(const ocs::tom::Element<ocs::tom::JAT> task, const ocs::GrantedResources::Type type,
             const char *const name, const char *const host, const std::initializer_list<const char *> ids) {
      auto gru = ocs::tom::ElementPtr<ocs::tom::GRU>::create();
      gru->set<GRU_type>(static_cast<uint32_t>(type));
      if (name != nullptr) {
         gru->set<GRU_name>(name);
      }
      if (host != nullptr) {
         gru->set<GRU_host>(ocs::tom::Host(host));
      }
      for (const auto id : ids) {
         auto resl = ocs::tom::ElementPtr<ocs::tom::RESL>::create();
         resl->set<RESL_value>(id);
         resl->set<RESL_amount>(1);
         gru->get_or_create<GRU_resource_map_list>("resource_map_list").push_back(std::move(resl));
      }
      task.get_or_create<JAT_granted_resources_list>("granted_resources").push_back(std::move(gru));
   }

   /** @brief The text granted_res_get_id_string() gives for the ids of the n-th grant of a task
    *
    * @param task the task
    * @param index the position of the grant in JAT_granted_resources_list
    * @return the ids as the view prints them between the parentheses
    */
   std::string
   ids_of(const ocs::tom::ConstElement<ocs::tom::JAT> task, const size_t index) {
      size_t i = 0;
      for (const auto gru : task.get<JAT_granted_resources_list>()) {
         if (i++ == index) {
            std::string buffer;
            return granted_res_get_id_string(buffer, gru.get<GRU_resource_map_list>());
         }
      }
      return {};
   }

   /** @brief Render the resource_map line of a task
    *
    * @param view the view
    * @param job the job
    * @param task the task
    * @return the rendered line
    */
   std::string
   render(ocs::QStatJobViewPlain &view, const ocs::tom::ConstElement<ocs::tom::JB> job,
          const ocs::tom::ConstElement<ocs::tom::JAT> task) {
      ocs::OutputBuffer out;
      view.report_task_resource_map(out, job, task);
      return std::string(out.view());
   }

   /** @brief The expected line for a value
    *
    * @param value what follows the colon
    * @return the line, laid out as the view does it for task 7
    */
   std::string
   line(const std::string &value) {
      // "resource_map" left aligned in 19 columns, the task number right aligned in 11
      return "resource_map                  7: " + value + "\n";
   }

}

/** @brief Run every test
 *
 * @return 0 if every check passed, 1 otherwise
 */
int
main() {
   DENTER_MAIN(TOP_LAYER, "test_procedure_qstat_resource_map");
   component_set_daemonized(true);

   ocs::QStatParameterClient parameter("qstat");
   ocs::QStatJobViewPlain view(parameter);
   const auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();

   printf("\n--- qstat -j: resource_map of a task ---\n");
   {
      const auto task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();
      task->set<JAT_task_number>(7);
      check_equal("a task without granted resources prints NONE", render(view, *job, *task), line("NONE"));
   }
   {
      const auto task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();
      task->set<JAT_task_number>(7);
      add_grant(*task, ocs::GrantedResources::Type::GRU_HARD_REQUEST_TYPE, "slots", "host1", {});
      check_equal("a grant that is no resource map prints NONE", render(view, *job, *task), line("NONE"));
   }
   {
      const auto task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();
      task->set<JAT_task_number>(7);
      add_grant(*task, ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE, "gpu", nullptr, {"0"});
      add_grant(*task, ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE, nullptr, "host1", {"0"});
      add_grant(*task, ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE, "gpu", "host1", {});
      check_equal("resource maps without host, name or ids print NONE", render(view, *job, *task), line("NONE"));
   }
   {
      const auto task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();
      task->set<JAT_task_number>(7);
      add_grant(*task, ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE, "gpu", "host1", {"0", "1"});
      check_equal("one resource map", render(view, *job, *task), line("gpu=host1=(" + ids_of(*task, 0) + ")"));
      check_equal("the ids are separated by blanks", ids_of(*task, 0), "0 1");
   }
   {
      const auto task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();
      task->set<JAT_task_number>(7);
      add_grant(*task, ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE, "gpu", "host1", {"0"});
      add_grant(*task, ocs::GrantedResources::Type::GRU_HARD_REQUEST_TYPE, "slots", "host1", {});
      add_grant(*task, ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE, "fpga", "host2", {"a", "b", "c"});
      check_equal("two resource maps around a grant of another type", render(view, *job, *task),
                  line("gpu=host1=(" + ids_of(*task, 0) + "),fpga=host2=(" + ids_of(*task, 2) + ")"));
      check_equal("the second map has its own ids", ids_of(*task, 2), "a b c");
   }

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
