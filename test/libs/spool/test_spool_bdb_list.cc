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
 * @brief Listing the keys of a large Berkeley DB spool (CS-3395)
 *
 * `spooledit list` lists the keys of a Berkeley DB spool with spool_read_keys() inside a transaction. That walk
 * used to keep a read lock on every database page it passed until the transaction ended, so a spool with about
 * 43,000 jobs with their scripts exhausted the lock table of the environment (BDB2055 "lock table out of entries",
 * ENOMEM) and the command listed nothing.
 *
 * This test creates a Berkeley DB spool in a fresh temporary directory, the way spoolinit does it, writes jobs
 * with their job scripts (100,000 by default, or the number given as the first argument) and lists the keys
 * through the same code path as `spooledit list`: spool_read_keys() between spool_transaction() begin and commit.
 * It also lists below a key prefix and without a transaction, as qmaster does when it removes orphaned scripts.
 *
 * Environment: no qmaster and no installed SGE_ROOT. Hashing a host field consults ocs::Bootstrap, so a
 * throwaway bootstrap is installed below the temporary directory, as test_spool_bdb_roundtrip does.
 */

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <unistd.h>

#include "uti/ocs_Bootstrap.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_object.h"

#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "spool/sge_spooling.h"
#include "spool/berkeleydb/sge_spooling_berkeleydb.h"

#include "ocs_test_model.h"

namespace tom = ocs::tom;

namespace {

int g_failures = 0;   ///< number of failed checks

constexpr uint32_t DEFAULT_JOBS = 100000;   ///< the number of jobs written when no argument is given
constexpr uint32_t FIRST_JOB = 1;           ///< the number of the first job written
constexpr uint32_t WRITE_BATCH = 500;       ///< the number of jobs written in one transaction
constexpr size_t SCRIPT_SIZE = 1024;        ///< the size of every job script in bytes

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * @param id the test number, printed as `[SPOOL-BDB-LIST-nn]`
 * @param label what the check is about
 * @param expr the condition that must hold
 */
#define CHECK(id, label, expr) \
   do { \
      if (!(expr)) { \
         printf("FAIL  [SPOOL-BDB-LIST-%02d] %s\n", (id), (label)); \
         ++g_failures; \
      } else { \
         printf("ok    [SPOOL-BDB-LIST-%02d] %s\n", (id), (label)); \
      } \
      fflush(stdout); \
   } while (0)

/**
 * @brief Print the error messages of an answer list and tell whether it holds an error
 * @param alp the answer list, emptied afterwards
 * @param what the call the answers are about
 * @return true when the list holds no error
 */
bool answers_ok(tom::ListPtr<tom::AN> &alp, const char *what) {
   const bool ok = !answer_list_has_error(&alp);
   if (!ok) {
      for (const auto an : *alp) {
         const char *text = an.get<AN_text>();
         printf("      %s: %s\n", what, text != nullptr ? text : "");
      }
   }
   alp.reset();
   return ok;
}

/**
 * @brief The object validation callback of the rule: accepts every object
 *
 * The default one needs the master lists of a running qmaster.
 *
 * @param answer_list unused
 * @param type unused
 * @param rule unused
 * @param object unused
 * @param object_type unused
 * @return true
 */
bool accept_validate([[maybe_unused]] tom::ListPtr<tom::AN> *answer_list,
                     [[maybe_unused]] const tom::ConstElement<tom::SPT> type,
                     [[maybe_unused]] const tom::ConstElement<tom::SPR> rule,
                     [[maybe_unused]] const tom::RawElement object,
                     [[maybe_unused]] const sge_object_type object_type) {
   return true;
}

/**
 * @brief The list validation callback of the rule: accepts every list
 * @param answer_list unused
 * @param type unused
 * @param rule unused
 * @param object_type unused
 * @return true
 */
bool accept_validate_list([[maybe_unused]] tom::ListPtr<tom::AN> *answer_list,
                          [[maybe_unused]] const tom::ConstElement<tom::SPT> type,
                          [[maybe_unused]] const tom::ConstElement<tom::SPR> rule,
                          [[maybe_unused]] const sge_object_type object_type) {
   return true;
}

/**
 * @brief Begin or end a transaction of the spooling context
 * @param context the spooling context
 * @param command STC_begin, STC_commit or STC_rollback
 * @param what the call the answers are about
 * @return true when the call succeeded without an error answer
 */
bool transaction(const tom::ConstElement<tom::SPC> context, const spooling_transaction_command command,
                 const char *what) {
   tom::ListPtr<tom::AN> alp;
   const bool ok = spool_transaction(&alp, context, command);
   return answers_ok(alp, what) && ok;
}

/**
 * @brief Write the jobs and their job scripts, a batch of jobs per transaction
 *
 * Every job is written as `qsub` makes qmaster write it: the job record, and its script under the key that
 * ocs_jobscript_key() builds, which the backend stores as the record `JOBSCRIPT:<job number>`.
 *
 * @param context the spooling context
 * @param jobs the number of jobs to write, numbered from #FIRST_JOB
 * @return true when every job and every script was written
 */
bool write_jobs(const tom::ConstElement<tom::SPC> context, const uint32_t jobs) {
   const std::string script = "#!/bin/sh\n" + std::string(SCRIPT_SIZE - 20, '#') + "\nsleep 1\n";
   auto job = tom::ElementPtr<tom::JB>::create();
   job->set<JB_job_name>("bdb_list");
   job->set<JB_owner>("bdbuser");
   job->set<JB_uid>(1234);
   job->set<JB_submission_time>(static_cast<uint64_t>(1767225600000000));
   job->set<JB_script_ptr>(script.c_str());
   job->set<JB_script_size>(static_cast<uint32_t>(script.size()));

   bool ok = true;
   for (uint32_t first = 0; ok && first < jobs; first += WRITE_BATCH) {
      ok = transaction(context, STC_begin, "begin write");
      for (uint32_t i = first; ok && i < jobs && i < first + WRITE_BATCH; i++) {
         const uint32_t job_number = FIRST_JOB + i;
         const std::string number = std::to_string(job_number);
         const std::string exec_file = "job_scripts/" + number;
         job->set<JB_job_number>(job_number);
         job->set<JB_exec_file>(exec_file.c_str());

         tom::ListPtr<tom::AN> alp;
         ok = spool_write_object(&alp, context, *job, number.c_str(), SGE_TYPE_JOB);
         ok = answers_ok(alp, "write job") && ok;
         if (ok) {
            const std::string script_key = ocs_jobscript_key(*job);
            ok = spool_write_object(&alp, context, *job, script_key.c_str(), SGE_TYPE_JOBSCRIPT);
            ok = answers_ok(alp, "write job script") && ok;
         }
      }
      ok = transaction(context, ok ? STC_commit : STC_rollback, "end write") && ok;
   }
   return ok;
}

/**
 * @brief List the keys below a prefix through spool_read_keys(), the call `spooledit list` makes
 * @param context the spooling context
 * @param prefix the key prefix, empty for every key
 * @param[out] keys receives the keys in database order
 * @return true when the listing succeeded without an error answer
 */
bool list_keys(const tom::ConstElement<tom::SPC> context, const char *prefix, std::vector<std::string> &keys) {
   tom::ListPtr<tom::AN> alp;
   tom::ListData *raw = nullptr;
   const bool read = spool_read_keys(&alp, context, &raw, prefix);
   const auto list = tom::ListPtr<tom::STU>::from_typed(raw);
   keys.clear();
   if (list) {
      keys.reserve(list->size());
      for (const auto key : *list) {
         keys.emplace_back(key.get<STU_name>());
      }
   }
   return answers_ok(alp, "spool_read_keys") && read;
}

/**
 * @brief Count the keys that start with a prefix
 * @param keys the keys
 * @param prefix the prefix
 * @return the number of keys starting with @p prefix
 */
size_t count_prefix(const std::vector<std::string> &keys, const char *prefix) {
   const size_t length = strlen(prefix);
   size_t count = 0;
   for (const auto &key : keys) {
      if (key.compare(0, length, prefix) == 0) {
         ++count;
      }
   }
   return count;
}

/**
 * @brief Every job has exactly one script key, and the script keys are those qmaster writes
 * @param keys the keys listed below `JOBSCRIPT:`
 * @param jobs the number of jobs written
 * @return true when the keys are `JOBSCRIPT:<n>` for every job number exactly once
 */
bool script_keys_complete(const std::vector<std::string> &keys, const uint32_t jobs) {
   if (keys.size() != jobs) {
      return false;
   }
   std::vector<bool> seen(jobs, false);
   for (const auto &key : keys) {
      const uint32_t job_number = static_cast<uint32_t>(strtoul(key.c_str() + strlen("JOBSCRIPT:"), nullptr, 10));
      if (job_number < FIRST_JOB || job_number >= FIRST_JOB + jobs || seen[job_number - FIRST_JOB]) {
         return false;
      }
      if (key != "JOBSCRIPT:" + std::to_string(job_number)) {
         return false;
      }
      seen[job_number - FIRST_JOB] = true;
   }
   return true;
}

/**
 * @brief Install a throwaway bootstrap file and point SGE_ROOT/SGE_CELL at it
 * @param root the directory to create it in
 * @return true when it was created
 */
bool setup_bootstrap(const std::string &root) {
   std::error_code error;
   std::filesystem::create_directories(root + "/default/common", error);
   std::ofstream out(root + "/default/common/bootstrap");
   out << "admin_user        none\n"
          "default_domain    none\n"
          "ignore_fqdn       true\n"
          "spooling_method   berkeleydb\n"
          "spooling_lib      none\n"
          "spooling_params   none\n"
          "binary_path       none\n"
          "qmaster_spool_dir none\n"
          "security_mode     none\n";
   if (!out.good()) {
      return false;
   }
   setenv("SGE_ROOT", root.c_str(), 1);
   setenv("SGE_CELL", "default", 1);
   return true;
}

/**
 * @brief The seconds passed since a point in time
 * @param start the point in time
 * @return the seconds
 */
double seconds_since(const std::chrono::steady_clock::time_point start) {
   return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

/**
 * @brief Write the jobs and list the keys in every way the product does
 * @param context the spooling context
 * @param jobs the number of jobs to write
 */
void test_list(const tom::ConstElement<tom::SPC> context, const uint32_t jobs) {
   auto start = std::chrono::steady_clock::now();
   const bool written = write_jobs(context, jobs);
   printf("      writing %u jobs with their scripts took %.1f s\n", jobs, seconds_since(start));
   CHECK(4, "every job and every job script is written", written);
   if (!written) {
      return;
   }

   // spooledit list: every key, inside a transaction
   std::vector<std::string> keys;
   start = std::chrono::steady_clock::now();
   bool ok = transaction(context, STC_begin, "begin list");
   const bool listed = ok && list_keys(context, "", keys);
   ok = transaction(context, listed ? STC_commit : STC_rollback, "end list") && ok;
   printf("      listing %zu keys took %.1f s\n", keys.size(), seconds_since(start));
   CHECK(5, "spooledit list: every key is listed inside a transaction without an error", ok && listed);
   CHECK(6, "spooledit list: the listing holds one job key and one script key per job",
         count_prefix(keys, "JOB:") == jobs && count_prefix(keys, "JOBSCRIPT:") == jobs);

   // spooledit list JOBSCRIPT: every key below a prefix, inside a transaction
   ok = transaction(context, STC_begin, "begin list prefix");
   const bool listed_prefix = ok && list_keys(context, "JOBSCRIPT:", keys);
   ok = transaction(context, listed_prefix ? STC_commit : STC_rollback, "end list prefix") && ok;
   CHECK(7, "spooledit list JOBSCRIPT: the keys below a prefix are listed inside a transaction",
         ok && listed_prefix);
   CHECK(8, "spooledit list JOBSCRIPT: every job script key is listed exactly once", script_keys_complete(keys, jobs));

   // qmaster at start (orphaned scripts): below a prefix, without a transaction
   const bool listed_plain = list_keys(context, "JOBSCRIPT:", keys);
   CHECK(9, "the keys below a prefix are listed without a transaction", listed_plain);
   CHECK(10, "without a transaction every job script key is listed exactly once", script_keys_complete(keys, jobs));

   // the transaction of the listing stays usable: a write after the listing commits
   ok = transaction(context, STC_begin, "begin list and write");
   ok = ok && list_keys(context, "JOB:", keys);
   const size_t before = keys.size();
   if (ok) {
      tom::ListPtr<tom::AN> alp;
      ok = spool_delete_object(&alp, context, SGE_TYPE_JOBSCRIPT, "JOBSCRIPT:1.job_scripts/1");
      ok = answers_ok(alp, "delete job script") && ok;
   }
   ok = transaction(context, ok ? STC_commit : STC_rollback, "end list and write") && ok;
   CHECK(11, "a write in the transaction of a listing commits", ok && before == jobs);
   CHECK(12, "the write is visible afterwards",
         list_keys(context, "JOBSCRIPT:", keys) && keys.size() == jobs - 1);
}

} // namespace

/**
 * @brief Entry point: runs every check in a fresh temporary directory, which is removed at the end
 * @param argc the number of arguments
 * @param argv argv[1] is the number of jobs to write, #DEFAULT_JOBS if not given
 * @return 0 when every check passed, 1 otherwise
 */
int main(const int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_spool_bdb_list");

   const uint32_t jobs = argc > 1 ? static_cast<uint32_t>(strtoul(argv[1], nullptr, 10)) : DEFAULT_JOBS;
   if (jobs < 2) {
      printf("usage: test_spool_bdb_list [number of jobs, at least 2, default %u]\n", DEFAULT_JOBS);
      DRETURN(1);
   }

   char scratch_template[] = "/tmp/test_spool_bdb_list.XXXXXX";
   const char *scratch = mkdtemp(scratch_template);
   if (scratch == nullptr) {
      printf("FAIL - cannot create a temporary directory: %s\n", ocs_strerror(errno));
      DRETURN(1);
   }
   if (!setup_bootstrap(std::string(scratch) + "/sge_root")) {
      printf("FAIL - cannot create the throwaway bootstrap\n");
      std::error_code cleanup_error;
      std::filesystem::remove_all(scratch, cleanup_error);
      DRETURN(1);
   }
   // read the bootstrap while errors still reach stderr
   ocs::Bootstrap::get_ignore_fqdn();
   component_set_daemonized(true);
   ocs::module_test::install_gcs_model();

   const std::string db_dir = std::string(scratch) + "/bdb";
   std::error_code error;
   std::filesystem::create_directories(db_dir, error);

   // the context as spoolinit sets it up: startup without a check, then the init command creates the databases
   tom::ListPtr<tom::AN> alp;
   auto context = tom::ElementPtr<tom::SPC>::from_typed(spool_berkeleydb_create_context(&alp, db_dir.c_str()));
   CHECK(1, "a Berkeley DB spooling context is created", answers_ok(alp, "create context") && context);
   if (!context) {
      std::filesystem::remove_all(scratch, error);
      DRETURN(1);
   }
   const auto ctx = context.get();
   const auto rule = context->get<SPC_rules>().front();
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
   // the typed pointers fail to compile if a callback no longer matches its typedef
   const spooling_validate_func validate = accept_validate;
   const spooling_validate_list_func validate_list = accept_validate_list;
   rule.set<SPR_validate_func>(reinterpret_cast<void *>(validate));
   rule.set<SPR_validate_list_func>(reinterpret_cast<void *>(validate_list));
#pragma GCC diagnostic pop

   const bool started = spool_startup_context(&alp, ctx, false);
   CHECK(2, "the context starts up in the temporary directory", answers_ok(alp, "startup") && started);
   const bool initialised = spool_maintain_context(&alp, ctx, SPM_init, nullptr);
   CHECK(3, "the databases are created", answers_ok(alp, "init") && initialised);

   if (started && initialised) {
      test_list(ctx, jobs);
   }

   spool_free_context(&alp, std::move(context));
   alp.reset();
   if (std::filesystem::remove_all(scratch, error) == 0) {
      printf("note: the temporary directory %s was not removed\n", scratch);
   }

   printf("\n%s - %d failure(s)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures);
   DRETURN(g_failures == 0 ? 0 : 1);
}
