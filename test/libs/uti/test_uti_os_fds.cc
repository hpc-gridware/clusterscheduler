/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2025-2026 HPC-Gridware GmbH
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
 * @brief Unit tests for os fds in `libs/uti`
 */

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "uti/ocs_strerror.h"
#include "uti/sge_os.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `PASS`/`FAIL` with the test's id and label and counts the failure, so
 * a run reports every problem rather than stopping at the first.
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

// Open /dev/null then close all fds except {stdin, stdout, stderr}; verify only those three remain.
static void
test_close_stdin(int *id) {
   printf("\n--- close_all_fds keeps {stdin, stdout, stderr} ---\n");

   // open something that sge_close_all_fds must close
   int extra_fd = open("/dev/null", O_WRONLY);

   int keep_open[3]{STDOUT_FILENO, STDERR_FILENO, STDIN_FILENO};
   uint64_t start = sge_get_gmt64();
   sge_close_all_fds(keep_open, 3);
   uint64_t end = sge_get_gmt64();
   printf("      sge_close_all_fds took %" PRIu64 " µs\n", end - start);
   (void)extra_fd; // was closed by sge_close_all_fds

#if defined(LINUX) || defined(SOLARIS)
   std::set open_fds = get_all_fds();
   CHECK(*id, "exactly 3 fds open after close_all_fds", open_fds.size() == 3); (*id)++;
   CHECK(*id, "stdin still open", open_fds.find(STDIN_FILENO) != open_fds.end()); (*id)++;
   CHECK(*id, "stdout still open", open_fds.find(STDOUT_FILENO) != open_fds.end()); (*id)++;
   CHECK(*id, "stderr still open", open_fds.find(STDERR_FILENO) != open_fds.end()); (*id)++;
#endif
}

/**
 * @brief Close many fds but a few and verify that exactly those stay open
 *
 * Opens @p num_fds files in @p test_dir, keeps every (num_fds/10)th one plus stdin, stdout and stderr, and
 * checks after sge_close_all_fds() that the kept fds are open and no others. A file that cannot be opened is
 * a failure of its own, so a missing directory cannot make the test check fewer fds than it claims.
 *
 * @param id the number of the next check, advanced by every check
 * @param test_dir the directory the files are created in, owned by this run
 * @param num_fds the number of files to open, at least 10
 */
static void
test_close_many_fds(int *id, const std::filesystem::path &test_dir, const int num_fds) {
   printf("\n--- close_all_fds with %d open fds ---\n", num_fds);

   std::vector<int> keep_list{STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO};
   const int modulo = num_fds / 10;
   int open_failures = 0;

   for (int i = 0; i < num_fds; ++i) {
      const std::filesystem::path file_path = test_dir / std::to_string(i);
      const int fd = open(file_path.c_str(), O_RDWR | O_CREAT, S_IRUSR | S_IWUSR);
      if (fd < 0) {
         ++open_failures;
      } else if (i % modulo == 0) {
         keep_list.push_back(fd);
      }
   }
   CHECK(*id, "all files in the test directory could be opened", open_failures == 0); (*id)++;

   // sge_close_all_fds takes a raw array
   int keep_open[20];
   int keep_count = 0;
   for (auto fd : keep_list) {
      keep_open[keep_count++] = fd;
   }

   uint64_t start = sge_get_gmt64();
   sge_close_all_fds(keep_open, keep_count);
   uint64_t end = sge_get_gmt64();
   printf("      sge_close_all_fds took %" PRIu64 " µs\n", end - start);

#if defined(LINUX) || defined(SOLARIS)
   std::set still_open = get_all_fds();
   // all fds in keep_list are still open
   bool all_kept = true;
   for (auto fd : keep_list) {
      if (still_open.find(fd) == still_open.end()) {
         all_kept = false;
      }
   }
   CHECK(*id, "all kept fds still open after close_all_fds", all_kept); (*id)++;
   // no extra fds snuck in (exactly keep_count fds are open)
   CHECK(*id, "no extra fds open after close_all_fds", still_open.size() == static_cast<size_t>(keep_count)); (*id)++;

   // close the kept non-standard fds
   for (auto fd : still_open) {
      if (fd != STDIN_FILENO && fd != STDOUT_FILENO && fd != STDERR_FILENO) {
         close(fd);
      }
   }
#else
   // on other platforms we can only verify the call did not crash
   CHECK(*id, "sge_close_all_fds completes without crash", true); (*id)++;
   for (int i = 0; i < keep_count; ++i) {
      int fd = keep_open[i];
      if (fd != STDIN_FILENO && fd != STDOUT_FILENO && fd != STDERR_FILENO) {
         close(fd);
      }
   }
#endif
}

/**
 * @brief Run the fd tests
 *
 * Without an argument the files go into a directory of their own, made by mkdtemp() under the temp
 * directory, so that concurrent runs on one host (gates of several workspaces) cannot remove each
 * other's files.
 *
 * @param argc number of arguments
 * @param argv argv[1], if given, is an existing directory to create the files in; it is not removed
 * @return 0 if every check passed, else 1
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_os_fds");
   int id = 1;

   printf("\n--- sge_get_max_fd ---\n");
   // T01: max fd is at least large enough to cover the standard file descriptors
   CHECK(id, "sge_get_max_fd() > STDERR_FILENO", sge_get_max_fd() > STDERR_FILENO); id++;

   // T02–T05: close_all_fds keeps only the specified fds
   test_close_stdin(&id);

   // create a temp directory for the many-fds test
   std::filesystem::path test_dir;
   if (argc > 1) {
      test_dir = std::filesystem::path(argv[1]);
   } else {
      std::error_code ec;
      std::string pattern = (std::filesystem::temp_directory_path(ec) / "test_uti_os_fds.XXXXXX").string();
      if (ec || mkdtemp(pattern.data()) == nullptr) {
         printf("FAIL  cannot create a temporary directory from %s: %s\n", pattern.c_str(),
                ec ? ec.message().c_str() : ocs_strerror(errno));
         DRETURN(1);
      }
      test_dir = pattern;
   }

   // close_all_fds with many open fds
   test_close_many_fds(&id, test_dir, 1000);

   if (argc <= 1) {
      std::error_code ec;
      std::filesystem::remove_all(test_dir, ec);
      if (ec) {
         printf("FAIL  cannot remove %s: %s\n", test_dir.c_str(), ec.message().c_str());
         ++s_fail;
      }
   }

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
