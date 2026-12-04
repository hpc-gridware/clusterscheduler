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
 * Module test of the parsing of /proc/<pid>/stat by the data collector (CS-3205):
 * pt_parse_proc_stat() reads the usage values of a process also when its command name contains
 * whitespace or ')', and rejects lines it cannot parse.
 *
 * The test parses fixed lines, it does not read /proc. pt_parse_proc_stat() exists on Linux only.
 */

#include <cstdio>
#include <string>

#include "ocs_module_test.h"

#if defined(LINUX)

#include "cull/cull.h"

#include "basis_types.h"
#include "exec_ifm.h"
#include "pdc.h"
#include "procfs.h"

// fields 3 to 44 of a stat line: utime 7, stime 3, vsize 8192000, rss 200, iow 9
static const std::string stat_tail = " S 1 1234 1234 0 -1 4194304 100 0 0 0 7 3 0 0 20 0 1 0 12345 "
                                     "8192000 200 18446744073709551615 1 1 0 0 0 0 0 0 0 0 0 0 "
                                     "17 2 0 0 9 0 0\n";

/** @brief Parse a stat line of pid 1234 with the given command name
 * @param comm the command name, written between the parentheses
 * @return true if the line was parsed and all usage values are the expected ones
 */
static bool
parse_ok(const char *comm) {
   std::string line = std::string("1234 (") + comm + ")" + stat_tail;
   unsigned long pid{}, utime{}, stime{}, vsize{};
   long rss{};
   unsigned long long iow{};

   bool ret = pt_parse_proc_stat(line.c_str(), pid, utime, stime, vsize, rss, iow);
   printf("   (%s): parsed %d pid %lu utime %lu stime %lu vsize %lu rss %ld iow %llu\n", comm,
          ret, pid, utime, stime, vsize, rss, iow);
   return ret && pid == 1234 && utime == 7 && stime == 3 && vsize == 8192000 && rss == 200 &&
          iow == 9;
}

/** @brief Tell whether pt_parse_proc_stat() rejects a line
 * @param line the line to parse
 * @return true if the line is rejected
 */
static bool
parse_rejected(const char *line) {
   unsigned long pid{}, utime{}, stime{}, vsize{};
   long rss{};
   unsigned long long iow{};

   return !pt_parse_proc_stat(line, pid, utime, stime, vsize, rss, iow);
}

/**
 * @brief Command names with and without whitespace and parentheses
 * @return nothing; CHECK records the results
 */
static void
test_command_names() {
   printf("\n--- PSTAT: command names ---\n");
   CHECK(1, "PSTAT: command name without whitespace", parse_ok("sleep"));
   CHECK(2, "PSTAT: command name with a space", parse_ok("my sleep"));
   CHECK(3, "PSTAT: command name with a colon and a space", parse_ok("tmux: server"));
   CHECK(4, "PSTAT: command name with \") \"", parse_ok("a) b"));
   CHECK(5, "PSTAT: command name with \"(\" and \")\"", parse_ok("(x) (y)"));
   CHECK(6, "PSTAT: empty command name", parse_ok(""));
}

/**
 * @brief Lines which cannot be parsed are rejected
 * @return nothing; CHECK records the results
 */
static void
test_invalid_lines() {
   printf("\n--- PSTAT: invalid lines ---\n");
   CHECK(11, "PSTAT: empty line is rejected", parse_rejected(""));
   CHECK(12, "PSTAT: line without \")\" is rejected", parse_rejected("1234 (sleep S 1 1234"));
   CHECK(13, "PSTAT: line ending after field 20 is rejected",
         parse_rejected("1234 (sleep) S 1 1234 1234 0 -1 4194304 100 0 0 0 7 3 0 0 20 0 1"));
   CHECK(14, "PSTAT: line without a pid is rejected",
         parse_rejected((std::string("(sleep)") + stat_tail).c_str()));
}

#endif

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
#if defined(LINUX)
   return ocs::module_test::run(argc, argv, {
      {"PSTAT-01", "parse /proc/<pid>/stat with any command name (CS-3205)",
       "the usage values of a process are read also when its command name contains whitespace "
       "or parentheses",
       {"build stat lines with different command names", "parse them"},
       "all lines are parsed and give the expected usage values",
       {}, {1, 2, 3, 4, 5, 6}, test_command_names},
      {"PSTAT-02", "reject stat lines which cannot be parsed (CS-3205)",
       "incomplete lines are not taken as usage of a process",
       {"parse empty, truncated and malformed stat lines"},
       "all lines are rejected",
       {}, {11, 12, 13, 14}, test_invalid_lines},
   });
#else
   printf("pt_parse_proc_stat() exists on Linux only, nothing to test\n");
   return 0;
#endif
}
