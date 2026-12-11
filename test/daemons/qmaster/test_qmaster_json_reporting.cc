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
 * @brief The queue records of the JSON reporting file carry the full queue state (CS-3474)
 *
 * JsonReportingFileWriter::create_queue_record() and create_queue_consumable_record() wrote the
 * state letters of the queue instance through a 10 byte buffer, so a queue instance in more than
 * nine states at once was reported with the first nine letters only.
 *
 * The writer is built for a cell in a temporary directory; nothing is written to a file, the test
 * reads the records from the writer's buffer.
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_qinstance_state.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "sgeobj/tom/ocs_tom_STU.h"
#include "tom/ocs_Element.h"

#include "ocs_JsonReportingFileWriter.h"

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

/// The writer under test, with access to the records it has buffered
class ProbeWriter : public ocs::JsonReportingFileWriter {
public:
   /**
    * @brief The records written so far, and forget them
    * @return the records, one JSON object per line
    */
   std::string
   take_records() {
      std::string records;
      records.swap(buffer);
      return records;
   }
};

/**
 * @brief Make $SGE_ROOT/default/common in a temporary directory and point $SGE_ROOT and $SGE_CELL at it
 *
 * The writer takes the name of its file from the cell's paths, and those are only known for a
 * cell directory which exists.
 *
 * @param root out: the temporary directory
 * @return true on success
 */
static bool
make_cell(std::string &root) {
   char tmpl[] = "/tmp/test_qmaster_json_reporting.XXXXXX";
   if (mkdtemp(tmpl) == nullptr) {
      return false;
   }
   root = tmpl;
   const std::string cell = root + "/default";
   const std::string common = cell + "/common";
   if (mkdir(cell.c_str(), 0755) != 0 || mkdir(common.c_str(), 0755) != 0) {
      return false;
   }
   return setenv("SGE_ROOT", root.c_str(), 1) == 0 && setenv("SGE_CELL", "default", 1) == 0;
}

/**
 * @brief Remove what make_cell() made
 * @param root the temporary directory
 */
static void
remove_cell(const std::string &root) {
   rmdir((root + "/default/common").c_str());
   rmdir((root + "/default").c_str());
   rmdir(root.c_str());
}

/**
 * @brief The "state" member of the first record in a set of records
 * @param records the records
 * @return the value, or "<none>" if the first record has no state member
 */
static std::string
state_of(const std::string &records) {
   static const std::string key = "\"state\":\"";
   const auto start = records.find(key);
   if (start == std::string::npos) {
      return "<none>";
   }
   const auto end = records.find('"', start + key.size());
   return records.substr(start + key.size(), end - start - key.size());
}

/**
 * @brief Run the tests
 * @return 0 if all checks held, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_qmaster_json_reporting");

   ocs::module_test::install_gcs_model();

   std::string root;
   if (!make_cell(root)) {
      if (!root.empty()) {
         remove_cell(root);
      }
      printf("FAIL  cannot create a cell directory\n");
      DRETURN(1);
   }

   {
      ProbeWriter writer;

      // all eleven states qstat knows, the letters "aACDduESsco"
      auto queue = ocs::tom::ElementPtr<ocs::tom::QU>::create();
      queue->set<QU_qname>("all.q");
      queue->set<QU_qhostname>(ocs::tom::Host("host1"));
      qinstance_state_set_alarm(*queue, true);
      qinstance_state_set_suspend_alarm(*queue, true);
      qinstance_state_set_cal_suspended(*queue, true);
      qinstance_state_set_cal_disabled(*queue, true);
      qinstance_state_set_manual_disabled(*queue, true);
      qinstance_state_set_unknown(*queue, true);
      qinstance_state_set_error(*queue, true);
      qinstance_state_set_susp_on_sub(*queue, true);
      qinstance_state_set_manual_suspended(*queue, true);
      qinstance_state_set_ambiguous(*queue, true);
      qinstance_state_set_orphaned(*queue, true);

      check("T01", "a queue record is written", writer.create_queue_record(nullptr, *queue, 1000));
      const std::string all_states = state_of(writer.take_records());
      check("T02", "the queue record carries all eleven state letters", all_states == "aACDduESsco");
      if (all_states != "aACDduESsco") {
         printf("      got \"%s\"\n", all_states.c_str());
      }

      // the consumable record is written only when there is a consumable to log: mem is a reporting
      // variable of the host
      auto host = ocs::tom::ElementPtr<ocs::tom::EH>::create();
      host->set<EH_name>(ocs::tom::Host("host1"));
      host->get_or_create<EH_merged_report_variables>("").emplace_back<STU_name>("mem");
      auto config = queue->get_or_create<QU_consumable_config_list>("");
      auto mem = config.emplace_back<CE_name>("mem");
      mem.set<CE_doubleval>(100.0);
      mem.set<CE_stringval>("100");
      auto rue = queue->get_or_create<QU_resource_utilization>("").emplace_back<RUE_name>("mem");
      rue.set<RUE_utilized_now>(10.0);
      writer.create_queue_consumable_record(nullptr, *host, *queue, ocs::tom::ConstElement<ocs::tom::JB>(), 1000);
      const std::string records = writer.take_records();
      check("T03", "the queue_consumable record carries all eleven state letters",
            state_of(records) == "aACDduESsco");
      if (state_of(records) != "aACDduESsco") {
         printf("      got \"%s\"\n", state_of(records).c_str());
      }

      // a queue instance in no state has an empty state, as before
      auto idle = ocs::tom::ElementPtr<ocs::tom::QU>::create();
      idle->set<QU_qname>("all.q");
      idle->set<QU_qhostname>(ocs::tom::Host("host2"));
      writer.create_queue_record(nullptr, *idle, 1000);
      check("T04", "a queue instance in no state is written with an empty state",
            state_of(writer.take_records()).empty());
   }

   remove_cell(root);

   printf("\n%s: %d failure(s)\n", failures == 0 ? "PASSED" : "FAILED", failures);
   DRETURN(failures == 0 ? 0 : 1);
}
