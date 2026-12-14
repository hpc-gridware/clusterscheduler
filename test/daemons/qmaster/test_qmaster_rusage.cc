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

#include <cmath>
#include <cstdio>
#include <string>

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_usage.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_UA.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_PET.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JR.h"

#include "sge_rusage.h"

#include "basis_types.h"

#include "ocs_test_model.h"

// usage of the master task and of each of the two pe tasks. The values are kept
// apart so a wrong sum is recognisable in the failure output.
#define WALLCLOCK_MASTER 100.0
#define WALLCLOCK_SLAVE   50.0
#define CPU_MASTER        10.0
#define CPU_SLAVE         20.0
#define NUM_PE_TASKS      2

/**
 * @brief Write one JSONL acct record for a tightly integrated job and read back its wallclock and cpu
 *
 * Builds a job with a master task and NUM_PE_TASKS pe tasks and lets sge_write_rusage() write the record. The
 * pe object is put into the data store because sge_write_rusage() looks up the granted pe there to decide
 * whether it has to aggregate over the pe tasks.
 *
 * @param accounting_summary the accounting_summary setting of the pe
 * @param intermediate true for an intermediate record, false for the final one
 * @param[out] wallclock receives the wallclock of the record
 * @param[out] cpu receives the cpu of the record
 * @return true if the record was written and parsed
 */
static bool
write_acct_record(bool accounting_summary, bool intermediate, double *wallclock, double *cpu) {
   // the parallel environment - accounting_summary is only honoured for a
   // tightly integrated one, so control_slaves has to be set as well
   // a fresh pe list, created with the pe as the free emplace_back() on the emptied slot did
   ocs::DataStore::replace_master_list<SGE_TYPE_PE>(ocs::tom::ListPtr<ocs::tom::PE>()).reset();
   const auto pe = ocs::DataStore::master_list_create<SGE_TYPE_PE>("").emplace_back<PE_name>("testpe");
   pe.set<PE_control_slaves>(true);
   pe.set<PE_accounting_summary>(accounting_summary);

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_job_number>(4711);
   job->set<JB_owner>("testuser");
   job->set<JB_group>("testgroup");

   auto ja_task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();
   ja_task->set<JAT_task_number>(1);
   ja_task->set<JAT_granted_pe>("testpe");
   ocs::tom::List<ocs::tom::UA> usage = ja_task->get_or_create<JAT_scaled_usage_list>("usage");
   usage_list_set_double_usage(usage, USAGE_ATTR_WALLCLOCK, WALLCLOCK_MASTER);
   usage_list_set_double_usage(usage, USAGE_ATTR_CPU, CPU_MASTER);
   usage_list_set_double_usage(usage, USAGE_ATTR_CPU_ACCT, CPU_MASTER);

   for (int i = 0; i < NUM_PE_TASKS; i++) {
      char pe_task_id[64];
      snprintf(pe_task_id, sizeof(pe_task_id), "%d.testhost", i + 1);
      ocs::tom::Element<ocs::tom::PET> pe_task = ja_task->emplace_back_in<JAT_task_list, PET_id>(pe_task_id);
      ocs::tom::List<ocs::tom::UA> pe_usage = pe_task.get_or_create<PET_scaled_usage>("usage");
      usage_list_set_double_usage(pe_usage, USAGE_ATTR_WALLCLOCK, WALLCLOCK_SLAVE);
      usage_list_set_double_usage(pe_usage, USAGE_ATTR_CPU, CPU_SLAVE);
      usage_list_set_double_usage(pe_usage, USAGE_ATTR_CPU_ACCT, CPU_SLAVE);
   }

   // a job report of the master task - a pe task's report would carry JR_pe_task_id_str
   auto jr = ocs::tom::ElementPtr<ocs::tom::JR>::create();
   jr->set<JR_job_number>(4711);

   rapidjson::StringBuffer json_buffer;
   rapidjson::Writer<rapidjson::StringBuffer> writer(json_buffer);
   bool ret = sge_write_rusage(nullptr, &writer, *jr, *job, *ja_task, "category", nullptr, 0,
                               intermediate, true);

   if (ret) {
      rapidjson::Document doc;
      if (doc.Parse(json_buffer.GetString()).HasParseError() ||
          !doc.HasMember("usage") || !doc["usage"].HasMember("eusage")) {
         printf("   the record is not a JSON object with usage/eusage:\n   %s\n",
                json_buffer.GetString());
         ret = false;
      } else {
         const rapidjson::Value &eusage = doc["usage"]["eusage"];
         if (!eusage.HasMember(USAGE_ATTR_WALLCLOCK) || !eusage.HasMember(USAGE_ATTR_CPU)) {
            printf("   the record has no wallclock or no cpu:\n   %s\n", json_buffer.GetString());
            ret = false;
         } else {
            *wallclock = eusage[USAGE_ATTR_WALLCLOCK].GetDouble();
            *cpu = eusage[USAGE_ATTR_CPU].GetDouble();
         }
      }
   } else {
      printf("   sge_write_rusage() did not write a record\n");
   }

   jr.reset();
   ja_task.reset();
   job.reset();
   // the pe list is freed again, the slot holds nullptr afterwards
   ocs::DataStore::replace_master_list<SGE_TYPE_PE>(ocs::tom::ListPtr<ocs::tom::PE>()).reset();

   return ret;
}

/**
 * @brief Write one final acct record of a sequential job in the delimiter separated (classic) format
 *
 * The values are fixed and the record is final, so no field depends on the current time and the text can be
 * compared byte for byte against the record the former dstring based writer produced.
 *
 * @param[out] record receives the record text, replacing its content
 * @return true if sge_write_rusage() wrote a record
 */
static bool
write_classic_acct_record(std::string &record) {
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_job_number>(4711);
   job->set<JB_job_name>("sleeper");
   job->set<JB_owner>("testuser");
   job->set<JB_group>("testgroup");
   job->set<JB_account>("sge");
   job->set<JB_project>("testproject");

   auto ja_task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();
   ja_task->set<JAT_task_number>(1);
   ocs::tom::List<ocs::tom::UA> usage = ja_task->get_or_create<JAT_scaled_usage_list>("usage");
   usage_list_set_ulong64_usage(usage, "submission_time", 1700000000000000ULL);
   usage_list_set_ulong64_usage(usage, "start_time", 1700000010000000ULL);
   usage_list_set_ulong64_usage(usage, "end_time", 1700000070500000ULL);
   usage_list_set_double_usage(usage, "exit_status", 3);
   usage_list_set_double_usage(usage, "ru_wallclock", 60);
   usage_list_set_double_usage(usage, "ru_utime", 12.25);
   usage_list_set_double_usage(usage, "ru_stime", 0.5);
   usage_list_set_double_usage(usage, "ru_maxrss", 2048);
   usage_list_set_double_usage(usage, "ru_minflt", 77);
   usage_list_set_double_usage(usage, USAGE_ATTR_CPU_ACCT, 12.75);
   usage_list_set_double_usage(usage, USAGE_ATTR_MEM_ACCT, 1.5);
   usage_list_set_double_usage(usage, USAGE_ATTR_IO_ACCT, 0.125);
   usage_list_set_double_usage(usage, USAGE_ATTR_IOW_ACCT, 0.0625);
   usage_list_set_double_usage(usage, USAGE_ATTR_MAXVMEM_ACCT, 1048576);

   auto jr = ocs::tom::ElementPtr<ocs::tom::JR>::create();
   jr->set<JR_job_number>(4711);
   jr->set<JR_queue_name>("all.q@testhost");

   // sge_write_rusage() appends, the record replaces what record held before
   record.clear();
   return sge_write_rusage(&record, nullptr, *jr, *job, *ja_task, "-l h_rt=100", nullptr, ':', false, false);
}

/**
 * Compares one value of the acct record against what it has to be.
 */
static int
check_value(const char *test, const char *attribute, double is, double should) {
   if (fabs(is - should) > 0.001) {
      printf("FAILED: %s: %s is %.3f, expected %.3f\n", test, attribute, is, should);
      return 1;
   }
   printf("   %s is %.3f\n", attribute, is);
   return 0;
}

/**
 * @brief Run the checks of the usage aggregation of the accounting records
 * @param argc unused
 * @param argv unused
 * @return the number of failed checks
 */
int
main(int argc, char *argv[]) {
   int failed = 0;

   ocs::module_test::install_gcs_model();

   // The usage of the pe tasks of a job with accounting_summary has to be
   // aggregated into the master task's record - but wallclock is elapsed time
   // and the pe tasks run concurrently, so it is the only attribute that must
   // not be added up (CS-2616). cpu is checked next to it: it is a consumable
   // and has to keep being summed, so the two together pin the behaviour from
   // both sides.
   printf("accounting_summary TRUE, intermediate record\n");
   {
      double wallclock = 0.0, cpu = 0.0;
      if (write_acct_record(true, true, &wallclock, &cpu)) {
         failed += check_value("accounting_summary TRUE", USAGE_ATTR_WALLCLOCK,
                               wallclock, WALLCLOCK_MASTER);
         failed += check_value("accounting_summary TRUE", USAGE_ATTR_CPU,
                               cpu, CPU_MASTER + NUM_PE_TASKS * CPU_SLAVE);
      } else {
         failed++;
      }
   }

   // Without accounting_summary the pe tasks get their own records, so nothing
   // is aggregated at all and both attributes stay at the master task's value.
   printf("accounting_summary FALSE, intermediate record\n");
   {
      double wallclock = 0.0, cpu = 0.0;
      if (write_acct_record(false, true, &wallclock, &cpu)) {
         failed += check_value("accounting_summary FALSE", USAGE_ATTR_WALLCLOCK,
                               wallclock, WALLCLOCK_MASTER);
         failed += check_value("accounting_summary FALSE", USAGE_ATTR_CPU,
                               cpu, CPU_MASTER);
      } else {
         failed++;
      }
   }

   // The classic accounting record is parsed by qacct and by customer scripts, so its text is pinned byte for
   // byte: the expected line is the one the former dstring based writer produced.
   printf("classic accounting record\n");
   {
      static constexpr const char *expected =
         "all.q:testhost:testgroup:testuser:sleeper:4711:sge:0:1700000000:1700000010:1700000070:0:3:60:12.250000:"
         "0.500000:2048.000000:0:0:0:0:77:0:0:0.000000:0:0:0:0:0:0:testproject:NONE:NONE:0:0:12.750000:1.500000:"
         "0.125000:-l h_rt=100:0.062500:NONE:1048576.000000:0:0\n";
      std::string record;
      if (!write_classic_acct_record(record)) {
         printf("FAILED: sge_write_rusage() did not write a classic record\n");
         failed++;
      } else if (record != expected) {
         printf("FAILED: classic record differs\n   is:       \"%s\"\n   expected: \"%s\"\n", record.c_str(),
                expected);
         failed++;
      } else {
         printf("   %s\n", record.c_str());
      }
   }

   if (failed == 0) {
      printf("PASS: test solved!\n");
   } else {
      printf("FAILED: %d test(s) NOT solved!\n", failed);
   }

   return failed;
}
