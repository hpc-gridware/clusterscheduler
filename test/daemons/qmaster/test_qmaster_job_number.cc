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
 * @brief qmaster never takes the job number of a submitted job from the client (CS-3387, CS-3388)
 *
 * qmaster hands out the job number itself and writes the job script under it, since CS-3388 before it takes the
 * global lock. A job number sent by a client would let it replace the script of another job. The submission
 * verification refuses a job that carries a number; this test submits such jobs through GDI, the way a modified
 * client would, and checks:
 * - a job with the number of an existing job is refused, and the existing job stays the only one with it,
 * - a job with a number no job holds is refused, and no job gets that number,
 * - a job with a script gets `job_scripts/<job id>` and its script can be read back by qmaster: `qresub` (a GDI
 *   COPY) copies the job with the script qmaster reads from its spool.
 *
 * The jobs are held and deleted at the end; they never run. Needs a running qmaster: registered DISABLED for
 * a plain ctest run, installed into testbin/ and driven by the testsuite check module_test_cluster.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

#include "uti/ocs_TerminationManager.h"
#include "uti/sge.h"
#include "uti/sge_bootstrap_files.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Select.h"

#include "gdi/ocs_gdi_Client.h"
#include "gdi/ocs_gdi_ClientBase.h"

#include "ocs_client_parse.h"
#include "ocs_parse_job.h"

#include "basis_types.h"

extern char **environ;

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `ok`/`FAIL` with the test's id and label and counts the failure, so a run reports every problem
 * rather than stopping at the first.
 *
 * @param id the test number, printed as `[Tnn]`
 * @param label what the check is about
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

/** @brief The job script of the test; also written to the script file, whose path qsub keeps as the script name */
static constexpr const char *SCRIPT = "#!/bin/sh\nexit 0\n";

/**
 * @brief Build a held job the way qsub does
 *
 * @param name the job name
 * @param script nullptr for a binary job (`-b y /bin/true`), else the path of a script file (`-b n`); the job
 *               then carries #SCRIPT as its script
 * @return the job, or an empty handle when parsing failed
 */
static ocs::tom::ElementPtr<ocs::tom::JB>
build_job(const char *name, const char *script) {
   std::vector<const char *> argv = {"-h", "-N", name};
   if (script == nullptr) {
      argv.insert(argv.end(), {"-b", "y", "/bin/true"});
   } else {
      argv.insert(argv.end(), {"-b", "n", script});
   }
   argv.push_back(nullptr);

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   ocs::tom::ListPtr<ocs::tom::SPA> opts;
   opt_list_append_opts_from_qsub_cmdline(QSUB, opts, &alp, argv.data(), environ);
   if (answer_list_has_error(&alp)) {
      answer_list_output(&alp);
      return {};
   }

   ocs::tom::ElementPtr<ocs::tom::JB> job;
   uint32_t sync_opt = SYNC_NO;
   alp = ocs_parse_job_parameter(component_get_uid(), component_get_username(), bootstrap_get_cell_root(),
                                 component_get_unqualified_hostname(), component_get_qualified_hostname(), *opts,
                                 job, &sync_opt);
   if (answer_list_has_error(&alp) || !job) {
      answer_list_output(&alp);
      return {};
   }

   // qsub reads the script itself after parsing the options, so does this test
   if (script != nullptr) {
      job->set<JB_script_ptr>(SCRIPT);
      job->set<JB_script_size>(strlen(SCRIPT));
   }
   return job;
}

/**
 * @brief Submit a job and return the version qmaster stored
 *
 * @param job the job to submit, taken over
 * @return the job as qmaster answers it, or an empty handle when the submission was refused
 */
static ocs::tom::ElementPtr<ocs::tom::JB>
submit(ocs::tom::ElementPtr<ocs::tom::JB> &&job) {
   auto lp = ocs::tom::ListPtr<ocs::tom::JB>::create("jobs");
   lp->push_back(std::move(job));

   /* the request list is replaced by the response: the new version of the job */
   auto alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::JB_LIST, ocs::gdi::Command::ADD,
                                        ocs::gdi::SubCommand::RETURN_NEW_VERSION, lp);
   if (answer_list_has_error(&alp)) {
      answer_list_output(&alp);
      return {};
   }
   const auto new_job = lp ? lp->front() : ocs::tom::ConstElement<ocs::tom::JB>();
   return new_job ? new_job.clone() : ocs::tom::ElementPtr<ocs::tom::JB>();
}

/**
 * @brief Resubmit a job as qresub does, with a GDI COPY of a request that holds the job number only
 *
 * @param job_id the job number of the job to copy
 * @return true if qmaster accepted the copy
 */
static bool
resubmit(const uint32_t job_id) {
   auto request = ocs::tom::ElementPtr<ocs::tom::JB>::create(ocs::tom::what<JB_job_number>());
   request->set<JB_job_number>(job_id);
   auto lp = ocs::tom::ListPtr<ocs::tom::JB>::create_like("jobs", *request);
   lp->push_back(std::move(request));

   auto alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::JB_LIST, ocs::gdi::Command::COPY,
                                        ocs::gdi::SubCommand::NONE, lp);
   if (answer_list_has_error(&alp)) {
      answer_list_output(&alp);
      return false;
   }
   return true;
}

/**
 * @brief The numbers of the jobs with a name
 *
 * @param name the job name
 * @return the job numbers, empty when there is no such job
 */
static std::vector<uint32_t>
jobs_named(const char *name) {
   ocs::tom::ListPtr<ocs::tom::JB> lp;
   const auto what = ocs::tom::what<JB_job_number, JB_job_name>();
   auto alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::JB_LIST, ocs::gdi::Command::GET,
                                        ocs::gdi::SubCommand::NONE, lp, ocs::tom::Where<ocs::tom::JB>(), what);
   alp.reset();
   std::vector<uint32_t> numbers;
   if (lp) {
      for (const auto job : *lp) {
         const char *job_name = job.get<JB_job_name>();
         if (job_name != nullptr && strcmp(job_name, name) == 0) {
            numbers.push_back(job.get<JB_job_number>());
         }
      }
   }
   return numbers;
}

/**
 * @brief Read a job back from qmaster
 *
 * @param job_id the job number
 * @return a copy of the job, or an empty handle when it is absent
 */
static ocs::tom::ElementPtr<ocs::tom::JB>
fetch(const uint32_t job_id) {
   ocs::tom::ListPtr<ocs::tom::JB> lp;
   const auto where = ocs::tom::field<JB_job_number>() == job_id;
   const auto what = ocs::tom::what<JB_job_number, JB_job_name, JB_exec_file>();

   auto alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::JB_LIST, ocs::gdi::Command::GET,
                                        ocs::gdi::SubCommand::NONE, lp, where, what);
   alp.reset();
   const auto found = lp ? lp->front() : ocs::tom::ConstElement<ocs::tom::JB>();
   return found ? found.clone() : ocs::tom::ElementPtr<ocs::tom::JB>();
}

/**
 * @brief Delete a job; errors are ignored, the job may already be gone
 *
 * @param job_id the job number, 0 does nothing
 */
static void
remove_job(const uint32_t job_id) {
   if (job_id == 0) {
      return;
   }
   const std::string id = std::to_string(job_id);
   auto idlp = ocs::tom::ListPtr<ocs::tom::ID>::create("job id list");
   idlp->emplace_back<ID_str>(id.c_str());
   auto alp = ocs::gdi::Client::sge_gdi(ocs::gdi::Target::JB_LIST, ocs::gdi::Command::DEL,
                                        ocs::gdi::SubCommand::NONE, idlp);
   alp.reset();
}

/**
 * @brief Write a small job script to a temporary file
 *
 * @param path receives the path of the file
 * @return true on success
 */
static bool
write_script_file(std::string &path) {
   char name[] = "/tmp/test_qmaster_job_number.XXXXXX";
   const int fd = mkstemp(name);
   if (fd < 0) {
      return false;
   }
   const bool written = write(fd, SCRIPT, strlen(SCRIPT)) == static_cast<ssize_t>(strlen(SCRIPT));
   close(fd);
   path = name;
   return written;
}

// ---------------------------------------------------------------------------

/**
 * @brief Run the checks against a running qmaster
 * @param argc unused
 * @param argv unused
 * @return 0 if all checks pass, 1 otherwise, 99 without a cluster
 */
int
main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_qmaster_job_number");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   ocs::TerminationManager::install_signal_handler();
   ocs::TerminationManager::install_terminate_handler();

   if (ocs::gdi::ClientBase::setup_and_enroll(QSUB, MAIN_THREAD, &alp) != ocs::gdi::AE_OK) {
      answer_list_output(&alp);
      printf("\nSKIP - no cluster reachable (this test needs a running qmaster)\n");
      DRETURN(99);
   }

   const std::string suffix = std::to_string(getpid());
   const std::string name_a = "jobnum_a_" + suffix;
   const std::string name_b = "jobnum_b_" + suffix;
   const std::string name_c = "jobnum_c_" + suffix;
   const std::string name_s = "jobnum_s_" + suffix;

   /* ---- the job whose number a client claims --------------------------------- */
   uint32_t job_a = 0;
   {
      auto job = build_job(name_a.c_str(), nullptr);
      auto stored = job ? submit(std::move(job)) : ocs::tom::ElementPtr<ocs::tom::JB>();
      CHECK(1, "a job is submitted and gets a number", stored != nullptr && stored->get<JB_job_number>() != 0);
      if (stored) {
         job_a = stored->get<JB_job_number>();
      }
   }

   /* ---- a job that carries the number of the existing job ------------------- */
   {
      auto job = build_job(name_b.c_str(), nullptr);
      if (job) {
         job->set<JB_job_number>(job_a);
      }
      auto stored = job ? submit(std::move(job)) : ocs::tom::ElementPtr<ocs::tom::JB>();
      CHECK(2, "a job carrying the number of an existing job is refused", stored == nullptr);
      if (stored) {
         remove_job(stored->get<JB_job_number>());
      }
      const auto holder = fetch(job_a);
      const char *holder_name = holder ? holder->get<JB_job_name>() : nullptr;
      CHECK(3, "the existing job keeps its number", holder_name != nullptr && name_a == holder_name);
      CHECK(4, "no job of the refused submission exists", jobs_named(name_b.c_str()).empty());
   }

   /* ---- a job that carries a number no job holds ----------------------------- */
   {
      const uint32_t free_number = job_a + 1000000;
      auto job = build_job(name_c.c_str(), nullptr);
      if (job) {
         job->set<JB_job_number>(free_number);
      }
      auto stored = job ? submit(std::move(job)) : ocs::tom::ElementPtr<ocs::tom::JB>();
      CHECK(5, "a job carrying a free number is refused", stored == nullptr);
      if (stored) {
         remove_job(stored->get<JB_job_number>());
      }
      CHECK(6, "no job got the number the client sent", fetch(free_number) == nullptr);
      CHECK(7, "no job of the refused submission exists", jobs_named(name_c.c_str()).empty());
   }

   /* ---- a job with a script: written under the number qmaster handed out ---- */
   uint32_t job_s = 0;
   std::string script_path;
   const bool have_script = write_script_file(script_path);
   CHECK(8, "a job script file is written", have_script);
   if (have_script) {
      auto job = build_job(name_s.c_str(), script_path.c_str());
      auto stored = job ? submit(std::move(job)) : ocs::tom::ElementPtr<ocs::tom::JB>();
      CHECK(9, "a job with a script is accepted", stored != nullptr && stored->get<JB_job_number>() != 0);
      if (stored) {
         job_s = stored->get<JB_job_number>();
      }
      const auto fetched = fetch(job_s);
      const std::string expected = std::string(EXEC_DIR) + "/" + std::to_string(job_s);
      const char *exec_file = fetched ? fetched->get<JB_exec_file>() : nullptr;
      CHECK(10, "the stored job carries job_scripts/<job id>", exec_file != nullptr && expected == exec_file);

      // qresub reads the script back from the spool; without it the copy is refused
      CHECK(11, "qresub of the job is accepted, so qmaster reads its script", job_s != 0 && resubmit(job_s));
      const auto copies = jobs_named(name_s.c_str());
      CHECK(12, "the copy is a second job with another number", copies.size() == 2);
      for (const uint32_t number : copies) {
         remove_job(number);
      }
      unlink(script_path.c_str());
   }

   remove_job(job_a);
   // a deletion may be finished after its answer, so the jobs get some time to go
   bool deleted = false;
   for (int i = 0; i < 30 && !deleted; ++i) {
      deleted = fetch(job_a) == nullptr && jobs_named(name_s.c_str()).empty();
      if (!deleted) {
         sleep(1);
      }
   }
   CHECK(13, "the jobs are deleted", deleted);

   ocs::gdi::ClientBase::shutdown();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
