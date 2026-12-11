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
 * @brief Long same= and id= values of a resource map request reach the scheduler whole (CS-3473)
 *
 * The parameters of a resource map request, "gpu=1[same=<characteristic>]" and
 * "gpu=1[id=<expression>]", are read back out of the request wherever the scheduler needs them.
 * Matching (ri_time_by_slots() for a reservation, rsmap_same_slots() via
 * parallel_rc_slots_by_time() at host level) and the selection of the instances
 * (select_granted_rsmap_instances()) read them into fixed buffers of 64 bytes for same= and 256
 * bytes for id=, and a longer value was cut short without a word. A shortened characteristic
 * name names no characteristic and a shortened id expression is a different expression, so a
 * job which can run was refused, or could have been granted the wrong instances.
 *
 * Every test uses a host with the resource map gpu of the instances gpu0 and gpu1, both carrying
 * a characteristic with a 100 character name. The id expression is 300 characters long, and only
 * its last alternative names an instance.
 *
 * Host names are hashed with the ignore_fqdn setting of the bootstrap file, so the test runs in a
 * cell made up in a temporary directory, with a bootstrap file and nothing else.
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_GRU.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_RESL.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "sched/sge_resource_utilization.h"
#include "sched/sge_select_queue.h"

#include "sge_sched_thread_rsmap.h"

#include "ocs_test_model.h"

static int failures = 0;

/**
 * @brief Record the outcome of one check
 * @param id   the test id, printed with the outcome
 * @param what what was checked
 * @param ok   whether it held
 */
static void
check(const char *id, const char *what, const bool ok) {
   if (ok) {
      printf("ok    [%s] %s\n", id, what);
   } else {
      printf("FAIL  [%s] %s\n", id, what);
      failures++;
   }
}

/**
 * @brief Make a cell with a bootstrap file in a temporary directory and point $SGE_ROOT and $SGE_CELL at it
 * @param root out: the temporary directory
 * @return true on success
 */
static bool
make_cell(std::string &root) {
   char tmpl[] = "/tmp/test_qmaster_rsmap_request_params.XXXXXX";
   if (mkdtemp(tmpl) == nullptr) {
      return false;
   }
   root = tmpl;
   const std::string cell = root + "/default";
   const std::string common = cell + "/common";
   if (mkdir(cell.c_str(), 0755) != 0 || mkdir(common.c_str(), 0755) != 0) {
      return false;
   }
   FILE *fp = fopen((common + "/bootstrap").c_str(), "w");
   if (fp == nullptr) {
      return false;
   }
   fprintf(fp, "admin_user none\ndefault_domain none\nignore_fqdn true\nspooling_method classic\n"
               "spooling_lib libspoolc\nspooling_params %s\nbinary_path %s\nqmaster_spool_dir %s\n"
               "security_mode none\n", root.c_str(), root.c_str(), root.c_str());
   fclose(fp);
   return setenv("SGE_ROOT", root.c_str(), 1) == 0 && setenv("SGE_CELL", "default", 1) == 0;
}

/**
 * @brief Remove what make_cell() made
 * @param root the temporary directory
 */
static void
remove_cell(const std::string &root) {
   unlink((root + "/default/common/bootstrap").c_str());
   rmdir((root + "/default/common").c_str());
   rmdir((root + "/default").c_str());
   rmdir(root.c_str());
}

/**
 * @brief The name of the characteristic the instances carry: 100 characters, longer than the 64 bytes
 *        the same= value was read into
 * @return the name
 */
static const std::string &
long_characteristic() {
   static const std::string name = "numa_" + std::string(95, 'n');
   return name;
}

/**
 * @brief An id expression of 300 characters, longer than the 256 bytes it was read into, whose only
 *        alternative that names an instance is the last one
 * @return the expression
 */
static const std::string &
long_id_expression() {
   static const std::string expr = std::string(295, 'x') + "|gpu1";
   return expr;
}

/// The data one test works on: the complexes, the host and the job
struct Setup {
   ocs::tom::ListPtr<ocs::tom::CE> centry_list; ///< the master complex list
   ocs::tom::ListPtr<ocs::tom::EH> host_list;   ///< the host h1 with the resource map
   ocs::tom::ElementPtr<ocs::tom::JB> job;      ///< the job with the one request
   ocs::tom::ElementPtr<ocs::tom::PE> pe;       ///< a parallel environment, which the host level match needs
};

/**
 * @brief Build the complexes, the host h1 and a job requesting gpu=1[<params>]
 *
 * gpu is a per slot consumable resource map. h1 configures it with the instances gpu0 and gpu1 of
 * amount 1, both carrying the characteristic long_characteristic() with the value numa0, and
 * nothing of it is in use now.
 *
 * @param params the bracketed parameters of the request, without the brackets
 * @return the setup
 */
static Setup
make_setup(const std::string &params) {
   Setup s;

   s.centry_list = ocs::tom::ListPtr<ocs::tom::CE>::create("complexes");
   auto gpu = s.centry_list->emplace_back<CE_name>("gpu");
   gpu.set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP));
   gpu.set<CE_relop>(CMPLXLE_OP);
   gpu.set<CE_requestable>(REQU_YES);
   gpu.set<CE_consumable>(CONSUMABLE_YES);
   gpu.set<CE_defaultval>("0");
   ocs_centry_fill_default(gpu);
   auto numa = s.centry_list->emplace_back<CE_name>(long_characteristic().c_str());
   numa.set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::STR));
   numa.set<CE_relop>(CMPLXEQ_OP);
   numa.set<CE_requestable>(REQU_YES);
   numa.set<CE_consumable>(CONSUMABLE_NO);

   // the configuration of the map on h1
   auto definition = ocs::tom::ElementPtr<ocs::tom::CE>::create();
   definition->set<CE_name>("gpu");
   definition->set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP));
   definition->set<CE_doubleval>(2.0);
   definition->set<CE_stringval>("2(gpu0 gpu1)");
   for (const char *id : {"gpu0", "gpu1"}) {
      auto resl = definition->emplace_back_in<CE_resource_map_list, RESL_value>(id);
      resl.set<RESL_amount>(1);
      auto prop = ocs::tom::ElementPtr<ocs::tom::CE>::create();
      prop->set<CE_name>(long_characteristic().c_str());
      prop->set<CE_stringval>("numa0");
      resl.get_or_create<RESL_properties>("properties").push_back(std::move(prop));
   }

   s.host_list = ocs::tom::ListPtr<ocs::tom::EH>::create("hosts");
   auto host = s.host_list->emplace_back<EH_name>(ocs::tom::Host("h1"));
   auto configs = ocs::tom::ListPtr<ocs::tom::CE>::create("");
   configs->push_back(std::move(definition));
   host.set<EH_consumable_config_list>(std::move(configs));
   auto utilization = ocs::tom::ListPtr<ocs::tom::RUE>::create("");
   auto rue = utilization->emplace_back<RUE_name>("gpu");
   rue.set<RUE_utilized_now>(0.0);
   // gpu0 is booked by another job later on, from 5000 to 5100. Nothing overlaps the window the
   // job is matched for, but a reservation looks at the instances only when there is a booking.
   auto booked = ocs::tom::ListPtr<ocs::tom::RESL>::create("rsmap");
   booked->emplace_back<RESL_value>("gpu0").set<RESL_amount>(1);
   utilization_add(rue, 5000, 100, 1.0, 2, 1, HOST_TAG, "h1", "RESERVING", false, false,
                   ocs::tom::ConstList<ocs::tom::ST>(), *booked);
   host.set<EH_resource_utilization>(std::move(utilization));

   // the job requests gpu=1[<params>], as centry_list_fill_request() leaves the request
   auto requests = ocs::tom::ListPtr<ocs::tom::CE>::create("");
   auto request = requests->emplace_back<CE_name>("gpu");
   request.set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP));
   request.set<CE_relop>(CMPLXLE_OP);
   request.set<CE_consumable>(CONSUMABLE_YES);
   request.set<CE_doubleval>(1.0);
   request.set<CE_stringval>(("1[" + params + "]").c_str());

   s.job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   s.job->set<JB_job_number>(1);
   job_set_hard_resource_list(*s.job, std::move(requests));

   s.pe = ocs::tom::ElementPtr<ocs::tom::PE>::create();
   s.pe->set<PE_name>("test_pe");

   return s;
}

/**
 * @brief Fill in an assignment for the job of a setup
 * @param a the assignment, value initialized by the caller
 * @param s the setup
 */
static void
init_assignment(sge_assignment_t &a, const Setup &s) {
   a.job = *s.job;
   a.pe = *s.pe;
   a.pe_name = "test_pe";
   a.centry_list = *s.centry_list;
   a.host_list = *s.host_list;
   a.now = 1000;
   a.start = DISPATCH_TIME_NOW;
   a.duration = 60;
}

/**
 * @brief Matching for a reservation: ri_time_by_slots() with DISPATCH_TIME_QUEUE_END
 * @param s the setup
 * @return the dispatch result
 */
static dispatch_t
match_for_reservation(const Setup &s) {
   sge_assignment_t a{};
   init_assignment(a, s);
   a.is_schedule_based = true;

   const auto host = s.host_list->front();
   const auto request = job_get_hard_resource_list(*s.job).front();
   DSTRING_STATIC(reason, 1024);
   uint64_t start_time = DISPATCH_TIME_QUEUE_END;
   ocs::TopologyString binding_inuse;
   const dispatch_t result =
      ri_time_by_slots(&a, request, ocs::tom::ConstList<ocs::tom::HL>(), host.get<EH_consumable_config_list>(),
                       host.get<EH_resource_utilization>(), host, ocs::tom::ConstElement<ocs::tom::QU>(), &reason,
                       false, 1, DOMINANT_LAYER_HOST, 0.0, &start_time, "h1", binding_inuse);
   if (result != DISPATCH_OK) {
      printf("      ri_time_by_slots: %d, %s\n", result, sge_dstring_get_string(&reason));
   }

   assignment_release(&a);
   return result;
}

/**
 * @brief Matching at host level: parallel_rc_slots_by_time(), which asks rsmap_same_slots()
 * @param s     the setup
 * @param slots out: the slots the host offers
 * @return the dispatch result
 */
static dispatch_t
match_at_host(const Setup &s, int &slots) {
   sge_assignment_t a{};
   init_assignment(a, s);

   const auto host = s.host_list->front();
   bool found_master_host = false;
   slots = 0;
   const dispatch_t result =
      parallel_rc_slots_by_time(&a, &slots, host.get<EH_consumable_config_list>(), host.get<EH_resource_utilization>(),
                                ocs::tom::ConstList<ocs::tom::HL>(), false, host, ocs::tom::Element<ocs::tom::QU>(),
                                DOMINANT_LAYER_HOST, 0.0, HOST_TAG, false, false, found_master_host, false, "h1",
                                false);

   assignment_release(&a);
   return result;
}

/**
 * @brief The selection of the instances: select_granted_rsmap_instances() for one slot on h1
 * @param s        the setup
 * @param selected out: the ids selected, blank separated
 * @return what select_granted_rsmap_instances() returned
 */
static bool
select_instances(const Setup &s, std::string &selected) {
   sge_assignment_t a{};
   init_assignment(a, s);
   a.gdil = ocs::tom::ListPtr<ocs::tom::JG>::create("gdil");
   auto gdil_ep = a.gdil->emplace_back<JG_qhostname>(ocs::tom::Host("h1"));
   gdil_ep.set<JG_slots>(1);

   auto ja_task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();
   ja_task->set<JAT_task_number>(1);

   const bool ok = select_granted_rsmap_instances(&a, *ja_task, *s.job, *s.host_list);

   selected.clear();
   if (a.granted_rsmaps) {
      for (const auto gru : *a.granted_rsmaps) {
         for (const auto resl : gru.get<GRU_resource_map_list>()) {
            if (!selected.empty()) {
               selected += ' ';
            }
            selected += resl.get<RESL_value>();
         }
      }
   }

   assignment_release(&a);
   return ok;
}

/**
 * @brief A same= naming a characteristic with a name longer than 64 characters
 */
static void
test_long_same() {
   const Setup s = make_setup("same=" + long_characteristic());

   check("T01", "a reservation finds the instances that agree in the characteristic",
         match_for_reservation(s) == DISPATCH_OK);
   int slots = 0;
   check("T02", "the host level match finds them", match_at_host(s, slots) == DISPATCH_OK);
   check("T03", "and offers a slot for them", slots >= 1);
   std::string selected;
   check("T04", "the selection grants one of them", select_instances(s, selected) && selected.size() == 4);
}

/**
 * @brief An id= expression longer than 256 characters
 */
static void
test_long_id() {
   const Setup s = make_setup("id=" + long_id_expression());

   check("T11", "a reservation finds the instance the last alternative names",
         match_for_reservation(s) == DISPATCH_OK);
   int slots = 0;
   check("T12", "the host level match finds it", match_at_host(s, slots) == DISPATCH_OK);
   check("T13", "and offers a slot for it", slots >= 1);
   std::string selected;
   check("T14", "the selection grants exactly that instance", select_instances(s, selected) && selected == "gpu1");
}

/**
 * @brief Run the tests
 * @return 0 if all checks held, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_qmaster_rsmap_request_params");

   std::string root;
   if (!make_cell(root)) {
      if (!root.empty()) {
         remove_cell(root);
      }
      printf("FAIL  cannot create a cell directory\n");
      DRETURN(1);
   }

   ocs::module_test::install_gcs_model();

   test_long_same();
   test_long_id();

   remove_cell(root);

   printf("\n%s: %d failure(s)\n", failures == 0 ? "PASSED" : "FAILED", failures);
   DRETURN(failures == 0 ? 0 : 1);
}
