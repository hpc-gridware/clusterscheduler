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
 * @brief Unit tests for jobs in `libs/sgeobj`
 *
 * CS-3123: job_get_smallest_unenrolled_task_id() and
 * job_get_biggest_unenrolled_task_id() look at the five hold lists of the
 * unenrolled tasks (n_h, u_h, o_h, s_h, a_h). The array dependency hold list
 * a_h had its condition inverted: its id replaced the result instead of being
 * compared with it, so qdel and the removal of an advance reservation left
 * tasks behind when tasks were held by -hold_jid_ad.
 *
 * CS-3134: ocs_job_exec_file_is_valid() and ocs_jobscript_key_is_valid() accept only the script file name
 * qmaster gives a job.
 *
 * CS-3677: job_parse_key() finds the ids in the database keys of the spooling, which right-align
 * them.
 */

#include <cstdio>
#include <cstring>
#include <string>

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_mailrec.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/tom/ocs_tom_ET.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_Raw.h"

#include "ocs_test_model.h"
#include "symbols.h"

// ---------------------------------------------------------------------------
// Test infrastructure
// ---------------------------------------------------------------------------

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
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
 * @brief Set a task id range list of a job
 * @tparam F the range list field, e.g. JB_ja_n_h_ids
 * @param job the job
 * @param ranges the ranges, e.g. "1-5"
 */
template <auto F>
static void
set_ranges(const ocs::tom::Element<ocs::tom::JB> job, const char *ranges) {
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   ocs::tom::ListPtr<ocs::tom::RN> list;
   range_list_parse_from_string(list, &alp, ranges, false, false, INF_NOT_ALLOWED);
   alp.reset();
   job.set<F>(std::move(list));
}

// ---------------------------------------------------------------------------
// job_get_smallest/biggest_unenrolled_task_id()
// ---------------------------------------------------------------------------

/**
 * @brief The extremes over all five hold lists, including a_h (CS-3123)
 */
static void
test_unenrolled_extremes() {
   printf("\n--- smallest/biggest unenrolled task id ---\n");

   // tasks 1-5 pending without hold, 6-10 held by an array dependency
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_ranges<JB_ja_n_h_ids>(*job, "1-5");
   set_ranges<JB_ja_a_h_ids>(*job, "6-10");
   CHECK(1, "smallest over n_h 1-5 and a_h 6-10 is 1", job_get_smallest_unenrolled_task_id(*job) == 1);
   CHECK(2, "biggest over n_h 1-5 and a_h 6-10 is 10", job_get_biggest_unenrolled_task_id(*job) == 10);

   // the other way round
   auto other = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_ranges<JB_ja_a_h_ids>(*other, "1-5");
   set_ranges<JB_ja_n_h_ids>(*other, "6-10");
   CHECK(3, "smallest over a_h 1-5 and n_h 6-10 is 1", job_get_smallest_unenrolled_task_id(*other) == 1);
   CHECK(4, "biggest over a_h 1-5 and n_h 6-10 is 10", job_get_biggest_unenrolled_task_id(*other) == 10);

   // a_h alone, and no unenrolled task at all
   auto only_a_h = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_ranges<JB_ja_a_h_ids>(*only_a_h, "3-7");
   CHECK(5, "smallest of a_h 3-7 alone is 3", job_get_smallest_unenrolled_task_id(*only_a_h) == 3);
   CHECK(6, "biggest of a_h 3-7 alone is 7", job_get_biggest_unenrolled_task_id(*only_a_h) == 7);
   auto none = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   CHECK(7, "no unenrolled task gives 0", job_get_smallest_unenrolled_task_id(*none) == 0 &&
                                          job_get_biggest_unenrolled_task_id(*none) == 0);
}

/**
 * @brief The mail list of a job is written for the shepherd in full
 *
 * The former mailrec_unparse() wrote into a buffer of the caller: an unbraced if with a DRETURN made it report
 * every list as too long, and its size check never counted what was already written, so a list longer than the
 * buffer overflowed it (CS-3560). ocs_mailrec_append() appends to a std::string and has no length limit
 * (CS-3559).
 *
 * @return nothing
 */
static void
test_mailrec_append() {
   printf("\n--- ocs_mailrec_append ---\n");

   auto [rc, list] = mailrec_parse("user@host.example.com,other");
   CHECK(8, "two recipients are parsed", rc == 0 && list->size() == 2);
   std::string text = "> ";
   CHECK(9, "the content of the string is kept",
         ocs_mailrec_append(text, *list) == "> user@host.example.com,other");
   std::string plain;
   CHECK(10, "the recipients are written comma separated",
         ocs_mailrec_append(plain, *list) == "user@host.example.com,other");
   std::string none;
   CHECK(11, "an empty handle is written as none (MSG_NONE)",
         ocs_mailrec_append(none, ocs::tom::ConstList<ocs::tom::MR>()) == "none");

   // a list longer than the 1024 bytes the execution daemon had for it comes back complete
   std::string long_list;
   for (int i = 0; i < 100; i++) {
      if (i > 0) {
         long_list.push_back(',');
      }
      long_list += "user" + std::to_string(i) + "@host.example.com";
   }
   auto [rc_many, many] = mailrec_parse(long_list.c_str());
   std::string many_text;
   ocs_mailrec_append(many_text, *many);
   CHECK(49, "a list of more than 1024 bytes is parsed", rc_many == 0 && long_list.size() > 1024);
   CHECK(50, "and written complete", many_text == long_list);
}

/**
 * @brief Job and task ids from the command line ("<job>", "<job>.<range>", names) are split as before
 *
 * sge_parse_jobtasks() splits at the first '.' into the job id and the task range; a job id must be a whole
 * number of at least 1, a name is accepted only with include_names, and "\"*\"" always.
 */
static void
test_parse_jobtasks() {
   printf("\n--- sge_parse_jobtasks ---\n");

   ocs::tom::ListPtr<ocs::tom::ID> ids;
   auto [plain_ret, plain] = sge_parse_jobtasks(ids, "123", nullptr, false, nullptr);
   CHECK(12, "a job id alone: accepted, stored as given, no task range",
         plain_ret == 1 && plain && strcmp(plain.get<ID_str>(), "123") == 0 && !plain.get<ID_ja_structure>());

   auto [range_ret, ranged] = sge_parse_jobtasks(ids, "42.1-5:2", nullptr, false, nullptr);
   const auto range = ranged ? ranged.get<ID_ja_structure>().front() : ocs::tom::ConstElement<ocs::tom::RN>();
   CHECK(13, "job id and task range: split at the '.', the range parsed",
         range_ret == 1 && ranged && strcmp(ranged.get<ID_str>(), "42") == 0 && range &&
            range.get<RN_min>() == 1 && range.get<RN_max>() == 5 && range.get<RN_step>() == 2);

   CHECK(14, "two elements are in the id list", ids && ids->size() == 2);

   auto [empty_ret, empty] = sge_parse_jobtasks(ids, "", nullptr, false, nullptr);
   auto [frac_ret, frac] = sge_parse_jobtasks(ids, "1.5x", nullptr, false, nullptr);
   auto [zero_ret, zero] = sge_parse_jobtasks(ids, "0", nullptr, false, nullptr);
   CHECK(15, "an empty string, a bad task range and job id 0 are refused without an element",
         empty_ret == -1 && !empty && frac_ret == -1 && !frac && zero_ret == -1 && !zero);

   auto [name_ret, name] = sge_parse_jobtasks(ids, "myjob", nullptr, false, nullptr);
   auto [named_ret, named] = sge_parse_jobtasks(ids, "myjob", nullptr, true, nullptr);
   auto [all_ret, all] = sge_parse_jobtasks(ids, "\"*\"", nullptr, false, nullptr);
   CHECK(16, "a name only with include_names, \"*\" always",
         name_ret == -1 && !name && named_ret == 1 && named && strcmp(named.get<ID_str>(), "myjob") == 0 &&
            all_ret == 1 && all);
}

/**
 * @brief Only the script file name qmaster gives a job is accepted (CS-3134)
 *
 * ocs_job_exec_file_is_valid() accepts exactly `job_scripts/<job id>`; ocs_jobscript_key_is_valid() takes the
 * job id from the spooling key `JOBSCRIPT:<job id>`. Everything else is a name a client could have sent.
 */
static void
test_exec_file_is_valid() {
   printf("\n--- ocs_job_exec_file_is_valid ---\n");

   CHECK(17, "job_scripts/<job id> of the job is accepted", ocs_job_exec_file_is_valid("job_scripts/42", 42));
   CHECK(18, "the name of another job is refused", !ocs_job_exec_file_is_valid("job_scripts/43", 42) &&
                                                    !ocs_job_exec_file_is_valid("job_scripts/420", 42) &&
                                                    !ocs_job_exec_file_is_valid("job_scripts/042", 42));
   CHECK(19, "absolute paths and path tricks are refused",
         !ocs_job_exec_file_is_valid("/etc/passwd", 42) &&
            !ocs_job_exec_file_is_valid("/tmp/job_scripts/42", 42) &&
            !ocs_job_exec_file_is_valid("job_scripts/../42", 42) &&
            !ocs_job_exec_file_is_valid("job_scripts/42/x", 42) &&
            !ocs_job_exec_file_is_valid("job_scripts/42/", 42) &&
            !ocs_job_exec_file_is_valid("./job_scripts/42", 42));
   CHECK(20, "an empty name, nullptr and job id 0 are refused",
         !ocs_job_exec_file_is_valid("", 42) && !ocs_job_exec_file_is_valid(nullptr, 42) &&
            !ocs_job_exec_file_is_valid("job_scripts/0", 0));

   CHECK(21, "a spooling key with the job's own script is accepted",
         ocs_jobscript_key_is_valid("JOBSCRIPT:42", "job_scripts/42"));
   CHECK(22, "a spooling key with a forged script or a bad job id is refused",
         !ocs_jobscript_key_is_valid("JOBSCRIPT:42", "/etc/passwd") &&
            !ocs_jobscript_key_is_valid("JOBSCRIPT:41", "job_scripts/42") &&
            !ocs_jobscript_key_is_valid("JOBSCRIPT:", "job_scripts/42") &&
            !ocs_jobscript_key_is_valid("JOBSCRIPT:42x", "job_scripts/42") &&
            !ocs_jobscript_key_is_valid("JOBSCRIPT42", "job_scripts/42") &&
            !ocs_jobscript_key_is_valid(nullptr, "job_scripts/42") &&
            !ocs_jobscript_key_is_valid("JOBSCRIPT:42", nullptr));
}

/**
 * @brief -suspend_remote is a job attribute (CS-2194)
 *
 * A job nobody set it on means "not specified", whatever client created it; yes and no survive the round
 * trip, and the effective submit command line names the option only when it was specified.
 */
static void
test_suspend_remote() {
   printf("\n--- -suspend_remote job attribute ---\n");

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   CHECK(23, "a new job has -suspend_remote not specified",
         ocs_job_get_suspend_remote(*job) == ocs::Ternary::Unset);

   CHECK(24, "the command line of a job without the option does not name it",
         ocs_job_effective_command_line(*job, "qrsh").find("-suspend_remote") == std::string::npos);

   ocs_job_set_suspend_remote(*job, ocs::Ternary::Yes);
   const bool yes = ocs_job_get_suspend_remote(*job) == ocs::Ternary::Yes;
   CHECK(25, "yes is stored and shown as -suspend_remote yes",
         yes && ocs_job_effective_command_line(*job, "qrsh").find(" -suspend_remote yes") != std::string::npos);

   ocs_job_set_suspend_remote(*job, ocs::Ternary::No);
   const bool no = ocs_job_get_suspend_remote(*job) == ocs::Ternary::No;
   CHECK(26, "no is stored and shown as -suspend_remote no",
         no && ocs_job_effective_command_line(*job, "qrsh").find(" -suspend_remote no") != std::string::npos);

   ocs_job_set_suspend_remote(*job, ocs::Ternary::Unset);
   CHECK(27, "unset is stored as 0, the value of a job that never had the option",
         ocs_job_get_suspend_remote(*job) == ocs::Ternary::Unset && job->get<JB_suspend_remote>() == 0);
}

/**
 * @brief The id strings and spooling keys of jobs and tasks (CS-3463)
 *
 * The expectations are those of the former dstring implementations job_get_id_string(), job_get_key(),
 * job_get_job_key() and jobscript_get_key(): an id string is empty for job id 0, a key prints the ids with `%d`.
 */
static void
test_id_strings_and_keys() {
   printf("\n--- job id strings and spooling keys ---\n");

   CHECK(28, "id string of a job", ocs_job_id_string(5, 0, "ignored") == "5");
   CHECK(29, "id string of an array task", ocs_job_id_string(5, 3, nullptr) == "5.3");
   CHECK(30, "id string of a pe task", ocs_job_id_string(5, 3, "1.host") == "5.3 task 1.host");
   CHECK(31, "id string of job id 0 is empty", ocs_job_id_string(0, 3, "x").empty());
   std::string out = "job ";
   CHECK(32, "ocs_job_id_string_append() keeps the content",
         ocs_job_id_string_append(out, 4294967295U, 1, nullptr) == "job 4294967295.1");
   std::string unchanged = "job ";
   CHECK(33, "ocs_job_id_string_append() appends nothing for job id 0",
         ocs_job_id_string_append(unchanged, 0, 3, "x") == "job ");

   CHECK(34, "key of a job", ocs_job_key(5, 0, "ignored") == "5" && ocs_job_job_key(5) == "5");
   CHECK(35, "key of an array task and of a pe task",
         ocs_job_key(5, 3, nullptr) == "5.3" && ocs_job_key(5, 3, "1.host") == "5.3 1.host");
   CHECK(36, "a key prints an id above INT_MAX as a negative number, as %d did",
         ocs_job_key(2147483648U, 4294967295U, nullptr) == "-2147483648.-1" &&
            ocs_job_job_key(4294967295U) == "-1");
   std::string key = "key ";
   CHECK(37, "ocs_job_key_append() and ocs_job_job_key_append() keep the content",
         ocs_job_key_append(key, 5, 3, "x") == "key 5.3 x" && ocs_job_job_key_append(key, 7) == "key 5.3 x7");

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_job_number>(123);
   job->set<JB_exec_file>("job_scripts/123");
   CHECK(38, "key of a job script", ocs_jobscript_key(*job) == "JOBSCRIPT:123.job_scripts/123");
   std::string script_key = "> ";
   CHECK(39, "ocs_jobscript_key_append() keeps the content",
         ocs_jobscript_key_append(script_key, *job) == "> JOBSCRIPT:123.job_scripts/123");

   std::string letters;
   ocs_job_verify_attr_append(letters, ERROR_VERIFY);
   ocs_job_verify_attr_append(letters, WARNING_VERIFY);
   ocs_job_verify_attr_append(letters, JUST_VERIFY);
   ocs_job_verify_attr_append(letters, POKE_VERIFY);
   ocs_job_verify_attr_append(letters, 4711);
   CHECK(40, "verification levels are the letters e, w, v, p, and n for anything else", letters == "ewvpn");

   // the pe task id was printed with SFN, which cuts at 100 characters
   const std::string long_pe_task_id(150, 'p');
   CHECK(48, "the pe task id of an id string is cut at 100 characters, as SFN did",
         ocs_job_id_string(5, 3, long_pe_task_id.c_str()) == "5.3 task " + std::string(100, 'p'));
}

/**
 * @brief Parse a key with job_parse_key() and compare its components
 *
 * @param key the key, it is copied because job_parse_key() terminates the pe task id in it
 * @param job_id the expected job id
 * @param ja_task_id the expected array task id
 * @param pe_task_id the expected pe task id, nullptr if the key has none
 * @param only_job the expected only_job flag
 * @return true if all components are as expected
 */
static bool
parse_key_is(const char *key, const uint32_t job_id, const uint32_t ja_task_id,
             const char *pe_task_id, const bool only_job) {
   std::string dup{key};
   uint32_t parsed_job_id = 4711;
   uint32_t parsed_ja_task_id = 4711;
   char *parsed_pe_task_id = nullptr;
   bool parsed_only_job = !only_job;
   job_parse_key(dup.data(), &parsed_job_id, &parsed_ja_task_id, &parsed_pe_task_id,
                 &parsed_only_job);
   bool same_pe_task_id;
   if (pe_task_id == nullptr) {
      same_pe_task_id = parsed_pe_task_id == nullptr;
   } else {
      same_pe_task_id = parsed_pe_task_id != nullptr && strcmp(parsed_pe_task_id, pe_task_id) == 0;
   }
   return parsed_job_id == job_id && parsed_ja_task_id == ja_task_id && same_pe_task_id &&
          parsed_only_job == only_job;
}

/**
 * @brief job_parse_key() with the keys of sge_qmaster and the database keys (CS-3677)
 *
 * sge_qmaster passes keys written by ocs_job_key_append(). The Berkeley DB and PostgreSQL spooling
 * write their database keys with the ids right-aligned in 10 columns, and spooledit passes these
 * keys, e.g. to delete a job. The ids have to be found in both.
 */
static void
test_parse_key() {
   printf("\n--- job_parse_key() ---\n");

   CHECK(51, "key of a job", parse_key_is("41", 41, 0, nullptr, true));
   CHECK(52, "key of an array task and of a pe task",
         parse_key_is("41.3", 41, 3, nullptr, false) &&
            parse_key_is("41.3 1.host", 41, 3, "1.host", false));
   CHECK(53, "database key of a job, the id right-aligned in 10 columns",
         parse_key_is("        41", 41, 0, nullptr, true));
   CHECK(54, "database keys of an array task and of a pe task",
         parse_key_is("        41.         3", 41, 3, nullptr, false) &&
            parse_key_is("        41.         3 1.host", 41, 3, "1.host", false));
   CHECK(55, "a negative id is an id above INT_MAX, as atoi() and %d did",
         parse_key_is("-1.-2147483648", 4294967295U, 2147483648U, nullptr, false) &&
            parse_key_is("        -1", 4294967295U, 0, nullptr, true));
   CHECK(56, "a key without a number gives the id 0",
         parse_key_is("", 0, 0, nullptr, true) && parse_key_is("          ", 0, 0, nullptr, true) &&
            parse_key_is("x.y", 0, 0, nullptr, false));
}

/**
 * @brief The effective submit command line of a job with many attributes (CS-3463)
 *
 * The expectation follows the former dstring implementation option by option: the order of the options, the
 * quoting of words with whitespace, the priority offset and the 63 character limit of the pe range.
 */
static void
test_effective_command_line() {
   printf("\n--- effective command line ---\n");

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_account>("acct");
   job->set<JB_ar>(7);
   job->set<JB_checkpoint_name>("ck");
   job->set<JB_checkpoint_attr>(CHECKPOINT_AT_SHUTDOWN);
   job->set<JB_checkpoint_interval>(60);
   job->set<JB_mail_options>(MAIL_AT_ABORT | MAIL_AT_EXIT);
   auto [rc, mail_list] = mailrec_parse("user@host");
   job->set<JB_mail_list>(std::move(mail_list));
   job->set<JB_job_name>("my job");
   job->set<JB_project>("prj");
   job->set<JB_pe>("mpi");
   set_ranges<JB_pe_range>(*job, "2-4");
   job->set<JB_sync_options>(SYNC_NO);
   job->set<JB_script_file>("script.sh");
   auto args = ocs::tom::ListPtr<ocs::tom::ST>::create("args");
   args->emplace_back<ST_name>("a b");
   args->emplace_back<ST_name>("c");
   job->set<JB_job_args>(std::move(args));

   const char *expected = "qsub -A acct -ar 7 -ckpt ck -c s60 -m ae -M user@host -N 'my job' -P prj -p -1024 "
                          "-pe mpi 2-4 -pty no -r yes script.sh 'a b' c";
   const std::string line = ocs_job_effective_command_line(*job, "qsub");
   CHECK(41, "the command line names every attribute in the order of the dstring implementation",
         rc == 0 && line == expected);
   if (line != expected) {
      printf("      got <%s>\n", line.c_str());
   }
   std::string out = "> ";
   CHECK(42, "ocs_job_effective_command_line_append() keeps the content",
         ocs_job_effective_command_line_append(out, *job, "qsub") == std::string("> ") + expected);
   CHECK(43, "without a client name the command line starts with the first option",
         ocs_job_effective_command_line(*job, nullptr) == std::string(expected).substr(4));
}

/**
 * @brief The text of an event (CS-3463)
 *
 * The expectations are those of the former dstring implementation of event_text().
 */
static void
test_event_text() {
   printf("\n--- event text ---\n");

   auto event = ocs::tom::ElementPtr<ocs::tom::ET>::create();
   event->set<ET_unique_id>(9);
   event->set<ET_number>(3);
   event->set<ET_type>(sgeE_JOB_ADD);
   event->set<ET_intkey>(5);
   event->set<ET_intkey2>(2);
   CHECK(44, "a job event names the task id and the unique id", ocs_event_text(*event) == "3. EVENT ADD JOB 5.2 (# 9)");

   event->set<ET_type>(sgeE_PETASK_ADD);
   event->set<ET_strkey>("1.host");
   CHECK(45, "a pe task event names the pe task",
         ocs_event_text(*event) == "3. EVENT ADD PETASK 5.2 task 1.host (# 9)");

   event->set<ET_type>(sgeE_QINSTANCE_ADD);
   event->set<ET_strkey2>("host1");
   std::string out = "> ";
   CHECK(46, "ocs_event_text_append() keeps the content",
         ocs_event_text_append(out, *event) == "> 3. EVENT ADD QUEUE INSTANCE 1.host@host1 (# 9)");

   event->set<ET_type>(sgeE_EVENTSIZE);
   CHECK(47, "an unknown event type is ????????", ocs_event_text(*event) == "3. EVENT ???????? (# 9)");
}

/**
 * @brief Entry point
 * @param argc unused
 * @param argv unused
 * @return 0 when every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   ocs::module_test::install_gcs_model();

   test_unenrolled_extremes();
   test_mailrec_append();
   test_parse_jobtasks();
   test_exec_file_is_valid();
   test_suspend_remote();
   test_id_strings_and_keys();
   test_parse_key();
   test_effective_command_line();
   test_event_text();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
