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

/**
 * @file test_uti_bootstrap_entries.cc
 * @brief Mandatory entries of the bootstrap file that occur more than once (CS-3497).
 *
 * sge_get_confval_array() counted the mandatory entries it found down from their number. An entry
 * that occurred twice was counted twice: the count went below 0, the file was refused with an empty
 * message, and a daemon ended with an empty CRITICAL line. With a mandatory entry twice and another
 * one missing, the count reached 0 and the missing entry went unnoticed.
 */

#include <cstdio>
#include <cstring>
#include <string>

#include <sys/wait.h>
#include <unistd.h>

#include "uti/ocs_Bootstrap.h"
#include "uti/sge_spool.h"

#include "ocs_module_test.h"
#include "ocs_test_cell.h"

namespace {
   /** @brief The cell of the test, created at the start of main() */
   const ocs::test::PrivateCell *s_cell = nullptr;

   /**
    * @brief The path of the bootstrap file of the private cell
    * @return the path
    */
   std::string
   bootstrap_path() {
      return s_cell->root() + "/default/common/bootstrap";
   }

   /**
    * @brief Append a line to a file
    * @param path the file
    * @param line the line, without the line feed
    * @return true on success
    */
   bool
   append_line(const std::string &path, const char *line) {
      FILE *fp = fopen(path.c_str(), "a");
      if (fp == nullptr) {
         return false;
      }
      fprintf(fp, "%s\n", line);
      return fclose(fp) == 0;
   }

   /**
    * @brief Write a file with the given content
    * @param path the file
    * @param content the content
    * @return true on success
    */
   bool
   write_file(const std::string &path, const char *content) {
      FILE *fp = fopen(path.c_str(), "w");
      if (fp == nullptr) {
         return false;
      }
      fputs(content, fp);
      return fclose(fp) == 0;
   }

   /** @brief The entries ocs::Bootstrap reads, the first nine of them mandatory */
   bootstrap_entry_t s_names[] = {
      {"admin_user", true},        {"default_domain", true},  {"ignore_fqdn", true},
      {"spooling_method", true},   {"spooling_lib", true},    {"spooling_params", true},
      {"binary_path", true},       {"qmaster_spool_dir", true}, {"security_mode", true},
      {"security_params", false},  {"listener_threads", false}, {"worker_threads", false},
      {"reader_threads", false},   {"scheduler_threads", false}, {"communication_params", false},
   };
   constexpr int s_num_names = sizeof(s_names) / sizeof(s_names[0]);
   constexpr int s_num_required = 9;

   /**
    * @brief A mandatory entry twice: the file is read, the last value counts
    * @return nothing
    */
   void
   test_duplicate() {
      const std::string path = bootstrap_path();
      CHECK(1, "setup: admin_user a second time", append_line(path, "admin_user        root"));

      char value[s_num_names][4097];
      std::string error;
      const int ret = sge_get_confval_array(path.c_str(), s_num_names, s_num_required, s_names, value, error);
      printf("      return %d, error: \"%s\"\n", ret, error.c_str());
      CHECK(2, "a mandatory entry twice is no missing entry", ret == 0);
      CHECK(3, "the last occurrence is used", strcmp(value[0], "root") == 0);
   }

   /**
    * @brief A mandatory entry twice and another one missing: the missing one is reported
    * @return nothing
    */
   void
   test_duplicate_and_missing() {
      const std::string path = s_cell->root() + "/duplicate_and_missing";
      CHECK(4, "setup: admin_user twice, spooling_lib missing",
            write_file(path, "admin_user none\nadmin_user none\ndefault_domain none\nignore_fqdn true\n"
                             "spooling_method classic\nspooling_params /tmp\nbinary_path /tmp\n"
                             "qmaster_spool_dir /tmp\nsecurity_mode none\n"));

      char value[s_num_names][4097];
      std::string error;
      const int ret = sge_get_confval_array(path.c_str(), s_num_names, s_num_required, s_names, value, error);
      printf("      return %d, error: \"%s\"\n", ret, error.c_str());
      CHECK(5, "the missing entry is not hidden by the duplicate", ret > 0);
      CHECK(6, "the error names the missing entry", error.find("spooling_lib") != std::string::npos);
   }

   /**
    * @brief A daemon reads a bootstrap file with a mandatory entry twice and goes on
    *
    * ocs::Bootstrap ends the process when it refuses the file, so it is read in a child. The second admin_user
    * line is appended here as well, so the scenario does not depend on BSE-01; after BSE-01 the file holds it
    * three times, and the last one is still root.
    *
    * @return nothing
    */
   void
   test_bootstrap_class() {
      CHECK(7, "setup: admin_user another time", append_line(bootstrap_path(), "admin_user        root"));

      const pid_t pid = fork();
      if (pid == 0) {
         const char *admin_user = ocs::Bootstrap::get_admin_user();
         _exit(admin_user != nullptr && strcmp(admin_user, "root") == 0 ? 0 : 2);
      }
      int status = 0;
      const bool waited = pid > 0 && waitpid(pid, &status, 0) == pid;
      printf("      child exit status %d\n", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
      CHECK(8, "ocs::Bootstrap accepts the file and uses the last admin_user",
            waited && WIFEXITED(status) && WEXITSTATUS(status) == 0);
   }
}

/**
 * @brief Run the scenarios of the duplicate bootstrap entries
 * @param argc number of arguments
 * @param argv the arguments; the module test frame takes its own options from them
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   const ocs::test::PrivateCell cell("test_uti_bootstrap_entries");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      return 1;
   }
   s_cell = &cell;

   return ocs::module_test::run(argc, argv, {
      {"BSE-01", "mandatory entry twice",
       "a bootstrap file with admin_user twice and every other mandatory entry once",
       {"append a second admin_user line to the bootstrap file", "read it with sge_get_confval_array()"},
       "the file is read without an error and the last admin_user is used",
       {}, {1, 2, 3}, test_duplicate},
      {"BSE-02", "mandatory entry twice, another missing",
       "a bootstrap file with admin_user twice and without spooling_lib",
       {"read it with sge_get_confval_array()"},
       "the file is refused, the error names spooling_lib",
       {}, {4, 5, 6}, test_duplicate_and_missing},
      {"BSE-03", "daemon start",
       "a bootstrap file with admin_user twice, read by ocs::Bootstrap",
       {"append a second admin_user line to the bootstrap file",
        "ask ocs::Bootstrap for the admin user in a child process"},
       "the child does not end in init_from_file() and gets the last admin_user",
       {}, {7, 8}, test_bootstrap_class},
   });
}
