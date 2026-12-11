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
 * Module test of the shepherd's error reporting (CS-3487): a '%' in the text of an error, e.g. from a path or a
 * value of the job, is written to the trace and the error file as it is. shepherd_error() used to pass its
 * formatted message to shepherd_trace() as a format, and shepherd_error_ptr(), the error callback of the
 * configuration file functions, used the text as the format of shepherd_error().
 *
 * The functions write the files "trace", "error" and "exit_status" into the current directory, and
 * shepherd_error_ptr() ends the process, so every case runs in a child process in a directory of its own.
 */

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

#include <sys/wait.h>
#include <unistd.h>

#include "err_trace.h"

static int failures = 0; ///< number of failed checks

/**
 * @brief Report the result of one check and count a failure
 * @param id the number of the check
 * @param label what the check verifies
 * @param ok whether it passed
 */
static void
check(const int id, const char *label, const bool ok) {
   printf("%s  [T%02d] %s\n", ok ? "ok  " : "FAIL", id, label);
   if (!ok) {
      failures++;
   }
}

#define CHECK(id, label, expr) check((id), (label), static_cast<bool>(expr))

// defined by sge_shepherd, which err_trace.cc is a part of
bool g_new_interactive_job_support = true; ///< no old style qrsh, shepherd_error() writes nothing to qrsh

/**
 * @brief Read a whole file
 * @param path the file
 * @return its content, empty if it cannot be read
 */
static std::string
read_file(const std::string &path) {
   std::ifstream in(path);
   std::stringstream content;
   content << in.rdbuf();
   return content.str();
}

/**
 * @brief Remove the files the shepherd functions write into a directory, and the directory
 * @param dir the directory
 */
static void
remove_dir(const std::string &dir) {
   for (const char *name : {"trace", "error", "exit_status"}) {
      unlink((dir + "/" + name).c_str());
   }
   rmdir(dir.c_str());
}

/**
 * @brief Run an action in a child process inside a new temporary directory
 *
 * The child changes into the directory, switches the output to stdout off and runs the action, then ends with
 * exit status 0 unless the action ended it before.
 *
 * @tparam F the type of the action, callable without arguments
 * @param action the action of the child
 * @return the directory, empty if it could not be created or the child did not end normally; in the latter case
 *         the directory is removed again
 */
template <typename F>
static std::string
run_in_child(F action) {
   char dir[] = "/tmp/test_common_err_trace.XXXXXX";
   if (mkdtemp(dir) == nullptr) {
      return {};
   }
   // nothing buffered may be written twice, by the parent and by the exit() of the child
   fflush(stdout);
   const pid_t pid = fork();
   if (pid < 0) {
      rmdir(dir);
      return {};
   }
   if (pid == 0) {
      if (chdir(dir) != 0) {
         _exit(99);
      }
      foreground = false;
      action();
      exit(0);
   }
   int status = 0;
   if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)) {
      remove_dir(dir);
      return {};
   }
   return dir;
}

/**
 * @brief SHEPERR-01: shepherd_error() writes a '%' of its message to both files as it is
 */
static void
test_shepherd_error() {
   const std::string dir = run_in_child([] {
      shepherd_error(0, "%s", "job value 50%% done");
   });
   CHECK(1, "the child ended normally", !dir.empty());
   if (dir.empty()) {
      return;
   }
   const std::string trace = read_file(dir + "/trace");
   const std::string error = read_file(dir + "/error");
   printf("   trace: %s   error: %s", trace.c_str(), error.c_str());
   CHECK(2, "the trace file holds the text as it is", trace.find("job value 50%% done") != std::string::npos);
   CHECK(3, "the error file holds the text as it is", error.find("job value 50%% done") != std::string::npos);
   remove_dir(dir);
}

/**
 * @brief SHEPERR-02: shepherd_error_ptr() writes a text with '%' to both files as it is
 */
static void
test_shepherd_error_ptr() {
   const std::string dir = run_in_child([] {
      // only "%%" pairs, so that the old double formatting gives a defined result: "%%%%" became "%%", then "%"
      shepherd_error_ptr("config value 100%%%% of /tmp/x");
   });
   CHECK(11, "the child ended normally", !dir.empty());
   if (dir.empty()) {
      return;
   }
   const std::string trace = read_file(dir + "/trace");
   const std::string error = read_file(dir + "/error");
   printf("   trace: %s   error: %s", trace.c_str(), error.c_str());
   CHECK(12, "the trace file holds the text as it is",
         trace.find("config value 100%%%% of /tmp/x") != std::string::npos);
   CHECK(13, "the error file holds the text as it is",
         error.find("config value 100%%%% of /tmp/x") != std::string::npos);
   remove_dir(dir);
}

/**
 * @brief Run the checks of the shepherd's error reporting
 * @param argc unused
 * @param argv unused
 * @return 0 if all checks pass, 1 otherwise
 */
int main([[maybe_unused]] int argc, [[maybe_unused]] char *argv[]) {
   test_shepherd_error();
   test_shepherd_error_ptr();
   printf("%s - %d failure(s)\n", failures == 0 ? "PASS" : "FAIL", failures);
   return failures == 0 ? 0 : 1;
}
