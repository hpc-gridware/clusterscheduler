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
 * @brief Unit tests for the classic job spooling in `libs/spool/classic`
 *
 * CS-3120: a task is written to a dot file which is then renamed. When the
 * rename fails, or the daemon dies between the two, the dot file stays behind.
 * Reading the job back must skip it - before the fix the dot file was taken
 * for a task, its id parsed as 0, and the whole job was restored without any
 * of its enrolled tasks.
 *
 * CS-3335: the volatile sub-objects JB_urgency (JUR) and JAT_tickets (JTIX)
 * carry the flag NO_SPOOL. The classic writer keeps their place in the file
 * but writes them empty, so a job read back has neither, and a file of the
 * former format, which holds them, still reads.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>

#include "basis_types.h"
#include "uti/sge_spool.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "spool/classic/read_write_job.h"
#include "tom/ocs_DumpCore.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_PackCore.h"
#include "tom/ocs_Types.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_JTIX.h"
#include "sgeobj/tom/ocs_tom_JUR.h"

#include "ocs_test_model.h"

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

static constexpr uint32_t JOB_ID = 42;
static constexpr uint32_t BLOCKED_JOB_ID = 43;
static constexpr uint32_t VOLATILE_JOB_ID = 44;
static constexpr uint32_t PLAIN_JOB_ID = 45;

/**
 * @brief Build an array job with two enrolled tasks
 * @param job_id the job number
 * @return the job
 */
static ocs::tom::ElementPtr<ocs::tom::JB>
make_array_job(const uint32_t job_id) {
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_job_number>(job_id);
   job->set<JB_job_name>("cs3120");
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   ocs::tom::ListPtr<ocs::tom::RN> structure;
   range_list_parse_from_string(structure, &alp, "1-2", false, true, INF_NOT_ALLOWED);
   alp.reset();
   job->set<JB_ja_structure>(std::move(structure));
   auto tasks = ocs::tom::ListPtr<ocs::tom::JAT>::create("ja_tasks");
   for (uint32_t task_id = 1; task_id <= 2; task_id++) {
      auto task = ocs::tom::ElementPtr<ocs::tom::JAT>::create();
      task->set<JAT_task_number>(task_id);
      tasks->push_back(std::move(task));
   }
   job->set<JB_ja_tasks>(std::move(tasks));
   return job;
}

/**
 * @brief Copy a file
 * @param from the source
 * @param to the target
 * @return true when the copy was written
 */
static bool
copy_file(const char *from, const char *to) {
   std::ifstream in(from, std::ios::binary);
   std::ofstream out(to, std::ios::binary);
   out << in.rdbuf();
   return in.good() && out.good();
}

/**
 * @brief An urgency sub-object with distinct values
 * @param base the value of JUR_urg, the others are derived from it
 * @return the sub-object
 */
static ocs::tom::ElementPtr<ocs::tom::JUR>
ocs_test_urgency(const double base) {
   auto urgency = ocs::tom::ElementPtr<ocs::tom::JUR>::create();
   urgency->set<JUR_urg>(base);
   urgency->set<JUR_nurg>(base / 10000.0);
   urgency->set<JUR_rrcontr>(base + 1.0);
   urgency->set<JUR_dlcontr>(base + 2.0);
   urgency->set<JUR_wtcontr>(base + 3.0);
   return urgency;
}

/**
 * @brief A tickets sub-object with distinct values
 * @param base the value of JTIX_tix, the others are derived from it
 * @return the sub-object
 */
static ocs::tom::ElementPtr<ocs::tom::JTIX>
ocs_test_tickets(const double base) {
   auto tickets = ocs::tom::ElementPtr<ocs::tom::JTIX>::create();
   tickets->set<JTIX_tix>(base);
   tickets->set<JTIX_oticket>(base + 1.0);
   tickets->set<JTIX_share>(base / 1000.0);
   tickets->set<JTIX_prio>(base / 10000.0);
   return tickets;
}

/**
 * @brief Give a job, its template task and its tasks the volatile sub-objects, or take them away
 * @param job the job, built by make_array_job()
 * @param with true to set urgency and tickets, false to clear them
 */
static void
ocs_test_set_volatile(const ocs::tom::Element<ocs::tom::JB> job, const bool with) {
   job.set<JB_urgency>(with ? ocs_test_urgency(100.0) : ocs::tom::ElementPtr<ocs::tom::JUR>());
   for (const auto task : job.get<JB_ja_template>()) {
      task.set<JAT_tickets>(with ? ocs_test_tickets(10.0) : ocs::tom::ElementPtr<ocs::tom::JTIX>());
   }
   for (const auto task : job.get<JB_ja_tasks>()) {
      task.set<JAT_tickets>(with ? ocs_test_tickets(20.0 + task.get<JAT_task_number>())
                                 : ocs::tom::ElementPtr<ocs::tom::JTIX>());
   }
}

/**
 * @brief The contents of a file
 * @param path the file
 * @return its bytes, empty if it cannot be read
 */
static std::string
ocs_test_file_bytes(const char *path) {
   std::ifstream in(path, std::ios::binary);
   return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/**
 * @brief The paths of the common file of a job and of the file of its task 1
 * @param job_id the job
 * @param common receives the path of the common file, SGE_PATH_MAX bytes
 * @param task receives the path of the file of task 1, SGE_PATH_MAX bytes
 */
static void
ocs_test_spool_paths(const uint32_t job_id, char *common, char *task) {
   sge_get_file_path(common, SGE_PATH_MAX, JOB_SPOOL_FILE, FORMAT_DEFAULT, SPOOL_DEFAULT, job_id, 0, nullptr);
   sge_get_file_path(task, SGE_PATH_MAX, TASK_SPOOL_DIR_AS_FILE, FORMAT_DEFAULT, SPOOL_DEFAULT, job_id, 1, nullptr);
}

// ---------------------------------------------------------------------------
// NO_SPOOL (CS-3335)
// ---------------------------------------------------------------------------

/**
 * @brief The flag NO_SPOOL is set on JB_urgency and JAT_tickets, and on no other field of the model
 */
static void
test_no_spool_flag_in_descriptors() {
   printf("\n--- classic job spooling: NO_SPOOL in the descriptors ---\n");

   std::string marked;
   for (const auto &table : ocs::tom::gcs_model().types) {
      for (std::size_t i = 0; i < table.size; i++) {
         if ((table.descr[i].mt & MT_NO_SPOOL) != 0) {
            marked += std::string(marked.empty() ? "" : " ") + table.fields[i].name;
         }
         if (ocs::tom::has_flag(table.fields[i].flags, ocs::tom::Flag::NoSpool) !=
             ((table.descr[i].mt & MT_NO_SPOOL) != 0)) {
            marked += std::string(" mismatch:") + table.fields[i].name;
         }
      }
   }
   printf("      fields with NO_SPOOL: %s\n", marked.c_str());
   CHECK(6, "NO_SPOOL is set exactly on JB_urgency and JAT_tickets, in field tables and descriptors alike",
         marked == "JAT_tickets JB_urgency" || marked == "JB_urgency JAT_tickets");
   CHECK(7, "the field traits of JB_urgency and JAT_tickets carry NoSpool, without a spool flag",
         ocs::tom::FieldTraits<JB_urgency>::info.flags == ocs::tom::Flag::NoSpool &&
         ocs::tom::FieldTraits<JAT_tickets>::info.flags == ocs::tom::Flag::NoSpool);
}

/**
 * @brief A job with urgency and tickets is spooled without them, in the layout of a job that has none (CS-3335)
 *
 * The files of the job with the sub-objects are byte for byte those of the same job without them: the fields
 * keep their place and are written empty. Read back, the job has neither sub-object, the rest is unchanged,
 * and the job in memory still has both.
 */
static void
test_volatile_fields_not_spooled() {
   printf("\n--- classic job spooling: volatile sub-objects ---\n");

   char common[SGE_PATH_MAX];
   char task[SGE_PATH_MAX];
   ocs_test_spool_paths(VOLATILE_JOB_ID, common, task);

   auto job = make_array_job(VOLATILE_JOB_ID);
   job->set<JB_ja_template>(ocs::tom::ListPtr<ocs::tom::JAT>::create("template"));
   job->get<JB_ja_template>().push_back(ocs::tom::ElementPtr<ocs::tom::JAT>::create());

   // the files of the job without the sub-objects
   const int written_plain = job_write_spool_file(*job, 0, nullptr, SPOOL_DEFAULT);
   const std::string common_plain = ocs_test_file_bytes(common);
   const std::string task_plain = ocs_test_file_bytes(task);

   // the files of the job with them
   ocs_test_set_volatile(*job, true);
   const int written = job_write_spool_file(*job, 0, nullptr, SPOOL_DEFAULT);
   const std::string common_volatile = ocs_test_file_bytes(common);
   const std::string task_volatile = ocs_test_file_bytes(task);
   printf("      common file %zu bytes, task file %zu bytes, with and without the sub-objects\n",
          common_volatile.size(), task_volatile.size());
   CHECK(8, "the job is spooled with and without the sub-objects", written_plain == 0 && written == 0);
   CHECK(9, "the files of the job with urgency and tickets equal those of the job without them",
         !common_plain.empty() && !task_plain.empty() && common_plain == common_volatile &&
         task_plain == task_volatile);
   CHECK(10, "spooling leaves urgency and tickets of the job in memory as they were",
         job->get<JB_urgency>() && job->get<JB_urgency>().get<JUR_urg>() == 100.0 &&
         job->get<JB_ja_template>().front().get<JAT_tickets>() &&
         job->get<JB_ja_tasks>().find_first<JAT_task_number>(2).get<JAT_tickets>().get<JTIX_tix>() == 22.0);

   ocs::tom::ListData *jobs_raw = nullptr;
   job_list_read_from_disk(&jobs_raw, "jobs", 0, SPOOL_DEFAULT, nullptr);
   auto jobs = ocs::tom::ListPtr<ocs::tom::JB>::from_typed(jobs_raw);
   const auto read = jobs->find_first<JB_job_number>(VOLATILE_JOB_ID);
   bool no_tickets = static_cast<bool>(read) && read.get<JB_ja_tasks>().size() == 2 &&
                     read.get<JB_ja_template>().size() == 1;
   if (no_tickets) {
      for (const auto t : read.get<JB_ja_template>()) {
         no_tickets = no_tickets && !t.get<JAT_tickets>();
      }
      for (const auto t : read.get<JB_ja_tasks>()) {
         no_tickets = no_tickets && !t.get<JAT_tickets>();
      }
   }
   CHECK(11, "the job read back has no urgency, its template and its tasks no tickets",
         read && !read.get<JB_urgency>() && no_tickets);
   CHECK(12, "the job read back keeps its name and both of its tasks",
         read && std::strcmp(read.get<JB_job_name>(), "cs3120") == 0 &&
         read.get<JB_ja_tasks>().find_first<JAT_task_number>(1) &&
         read.get<JB_ja_tasks>().find_first<JAT_task_number>(2));
   jobs.reset();
}

/**
 * @brief A job that never had urgency or tickets is read back unchanged (CS-3335)
 */
static void
test_plain_job_round_trip() {
   printf("\n--- classic job spooling: job without volatile sub-objects ---\n");

   auto job = make_array_job(PLAIN_JOB_ID);
   const int written = job_write_spool_file(*job, 0, nullptr, SPOOL_DEFAULT);

   ocs::tom::ListData *jobs_raw = nullptr;
   job_list_read_from_disk(&jobs_raw, "jobs", 0, SPOOL_DEFAULT, nullptr);
   auto jobs = ocs::tom::ListPtr<ocs::tom::JB>::from_typed(jobs_raw);
   const auto read = jobs->find_first<JB_job_number>(PLAIN_JOB_ID);
   CHECK(13, "a job without urgency and tickets is read back with its name and both tasks, still without them",
         written == 0 && read && std::strcmp(read.get<JB_job_name>(), "cs3120") == 0 &&
         read.get<JB_ja_tasks>().size() == 2 && !read.get<JB_urgency>() &&
         !read.get<JB_ja_tasks>().front().get<JAT_tickets>());
   jobs.reset();
}

/**
 * @brief A spool file of the former format, which holds urgency and tickets, still reads (CS-3335)
 *
 * The file is packed as write_elem_to_disk() did before NO_SPOOL: all fields with their values. It is written by
 * the current code, so a descriptor written field by field would carry the new bit; the reader takes only the
 * field types from the file (prefix_type(), unpack_descr()), so that makes no difference. The values come back,
 * and the file is larger than one written now by the size of the sub-objects.
 */
static void
test_former_file_still_reads() {
   printf("\n--- classic job spooling: file of the former format ---\n");

   auto job = make_array_job(PLAIN_JOB_ID);
   ocs_test_set_volatile(*job, true);
   const char *dir = ".";

   // the former format: every field with its value
   sge_pack_buffer pb{};
   ocs::tom::init_buffer(&pb, 8192, false, false);
   ocs::tom::pack_elem(&pb, job->raw(), nullptr, 0);
   {
      std::ofstream out("former_job", std::ios::binary);
      out.write(pb.bytes.data(), static_cast<std::streamsize>(pb.bytes_used));
   }
   const std::size_t former_size = pb.bytes_used;
   ocs::tom::clear_buffer(&pb);

   ocs::tom::write_elem_to_disk(job->raw(), dir, "current_job", "job");
   const std::size_t current_size = ocs_test_file_bytes("current_job").size();
   printf("      former format %zu bytes, current format %zu bytes\n", former_size, current_size);

   auto former = ocs::tom::ElementPtr<ocs::tom::JB>::read_from_disk(dir, "former_job", "job");
   auto current = ocs::tom::ElementPtr<ocs::tom::JB>::read_from_disk(dir, "current_job", "job");
   CHECK(14, "a file packed with every value, as before NO_SPOOL, reads with urgency and tickets",
         former && former->get<JB_urgency>() && former->get<JB_urgency>().get<JUR_urg>() == 100.0 &&
         former->get<JB_ja_tasks>().find_first<JAT_task_number>(1).get<JAT_tickets>().get<JTIX_tix>() == 21.0);
   CHECK(15, "the same job written now reads without them, and its file is smaller",
         current && !current->get<JB_urgency>() && !current->get<JB_ja_tasks>().front().get<JAT_tickets>() &&
         current_size < former_size);
   unlink("former_job");
   unlink("current_job");
}

// ---------------------------------------------------------------------------
// job_list_read_from_disk()
// ---------------------------------------------------------------------------

/**
 * @brief A dot file left behind in the task directory does not cost the job its tasks (CS-3120)
 */
static void
test_leftover_dot_file() {
   printf("\n--- classic job spooling: leftover dot file ---\n");

   auto job = make_array_job(JOB_ID);
   const int written = job_write_spool_file(*job, 0, nullptr, SPOOL_DEFAULT);
   CHECK(1, "the job with its tasks is spooled", written == 0);

   // the dot file of task 2, as a failed rename or a crash before it leaves it
   char task_file[SGE_PATH_MAX];
   char dot_file[SGE_PATH_MAX];
   sge_get_file_path(task_file, sizeof(task_file), TASK_SPOOL_DIR_AS_FILE, FORMAT_DEFAULT, SPOOL_DEFAULT,
                     JOB_ID, 2, nullptr);
   sge_get_file_path(dot_file, sizeof(dot_file), TASK_SPOOL_DIR_AS_FILE, FORMAT_DOT_FILENAME, SPOOL_DEFAULT,
                     JOB_ID, 2, nullptr);
   CHECK(2, "the dot file is created", copy_file(task_file, dot_file));

   ocs::tom::ListData *jobs_raw = nullptr;
   job_list_read_from_disk(&jobs_raw, "jobs", 0, SPOOL_DEFAULT, nullptr);
   auto jobs = ocs::tom::ListPtr<ocs::tom::JB>::from_typed(jobs_raw);
   const auto read = jobs->find_first<JB_job_number>(JOB_ID);
   CHECK(3, "the job is read back", static_cast<bool>(read));
   CHECK(4, "the job keeps both of its tasks", read && read.get<JB_ja_tasks>().size() == 2);
   jobs.reset();
}

/**
 * @brief An entry of the job spool directory whose name is no job id is skipped (CS-3464)
 *
 * A foreign directory beside the one of job #JOB_ID and a directory path that spells a job id beyond 32 bit are
 * skipped with a warning; strtol() made the first job 0 and cut the second to another job's id.
 */
static void
test_foreign_entries_are_skipped() {
   printf("\n--- classic job spooling: foreign entries in the job spool directory ---\n");

   char job_dir[SGE_PATH_MAX];
   sge_get_file_path(job_dir, sizeof(job_dir), JOB_SPOOL_DIR, FORMAT_DEFAULT, SPOOL_DEFAULT, JOB_ID, 0, nullptr);
   const std::filesystem::path third_level = std::filesystem::path(job_dir).parent_path();
   const std::filesystem::path first_level = third_level.parent_path().parent_path();
   std::error_code error;
   std::filesystem::create_directories(third_level / "abcd", error);
   std::filesystem::create_directories(first_level / "99" / "9999" / "9999", error);
   CHECK(16, "the foreign entries are created", std::filesystem::is_directory(third_level / "abcd") &&
                                                std::filesystem::is_directory(first_level / "99" / "9999" / "9999"));

   ocs::tom::ListData *jobs_raw = nullptr;
   job_list_read_from_disk(&jobs_raw, "jobs", 0, SPOOL_DEFAULT, nullptr);
   auto jobs = ocs::tom::ListPtr<ocs::tom::JB>::from_typed(jobs_raw);
   CHECK(17, "the job beside the foreign entries is read", jobs && jobs->find_first<JB_job_number>(JOB_ID));
   CHECK(18, "no job 0 is read", !jobs || !jobs->find_first<JB_job_number>(0U));
   CHECK(19, "only the job is read", jobs && jobs->size() == 1);
   jobs.reset();

   std::filesystem::remove_all(third_level / "abcd", error);
   std::filesystem::remove_all(first_level / "99", error);
}

/**
 * @brief A task file that cannot be renamed into place is reported as a failure (CS-3120)
 *
 * A non-empty directory where the file of task 2 belongs makes the rename fail.
 */
static void
test_failed_rename_is_reported() {
   printf("\n--- classic job spooling: failed rename ---\n");

   char task_file[SGE_PATH_MAX];
   sge_get_file_path(task_file, sizeof(task_file), TASK_SPOOL_DIR_AS_FILE, FORMAT_DEFAULT, SPOOL_DEFAULT,
                     BLOCKED_JOB_ID, 2, nullptr);
   std::error_code error;
   std::filesystem::create_directories(task_file, error);
   std::ofstream(std::string(task_file) + "/blocker") << "x";

   auto job = make_array_job(BLOCKED_JOB_ID);
   const int written = job_write_spool_file(*job, 0, nullptr, SPOOL_DEFAULT);
   CHECK(5, "a task that cannot be renamed into place is reported", written != 0);
}

/**
 * @brief Entry point: works in a fresh temporary directory, the spool tree is created relative to it
 * @param argc unused
 * @param argv unused
 * @return 0 when every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   ocs::module_test::install_gcs_model();

   // one task per file, so the tasks are spooled in task files of their own
   setenv("SGE_MAX_TASKS_PER_FILE", "1", 1);

   char dir_template[] = "/tmp/test_spool_classic_job.XXXXXX";
   const char *dir = mkdtemp(dir_template);
   if (dir == nullptr || chdir(dir) != 0) {
      printf("FAIL - cannot create the temporary spool directory\n");
      return 1;
   }

   test_leftover_dot_file();
   test_foreign_entries_are_skipped();
   test_no_spool_flag_in_descriptors();
   test_volatile_fields_not_spooled();
   test_plain_job_round_trip();
   test_former_file_still_reads();
   test_failed_rename_is_reported();

   std::error_code error;
   if (chdir("/") != 0 || std::filesystem::remove_all(dir, error) == 0) {
      printf("note: the temporary spool directory %s was not removed\n", dir);
   }

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
