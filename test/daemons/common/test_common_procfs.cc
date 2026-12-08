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
 * And of the supplementary groups in /proc/<pid>/status (CS-3204): pt_parse_groups() and
 * pt_read_status_groups() read all group IDs of the "Groups:" line, also when the line is longer
 * than 1023 characters.
 *
 * The test parses fixed lines and files it writes itself, it does not read /proc. The functions
 * exist on Linux only.
 */

#include <cstdio>
#include <string>
#include <vector>

#include "ocs_module_test.h"

#if defined(LINUX)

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
   // CS-3409: the values are parsed strictly, sscanf() took 7 out of "7x"
   std::string garbage = "1234 (sleep)" + stat_tail;
   garbage.replace(garbage.find(" 7 3 "), 5, " 7x 3 ");
   CHECK(15, "PSTAT: a usage value with text attached is rejected", parse_rejected(garbage.c_str()));
}

/** @brief Build the values of a "Groups:" line, as the kernel writes them
 * @param groups the group IDs
 * @return the IDs, each followed by a blank, and a newline
 */
static std::string
groups_values(const std::vector<gid_t> &groups) {
   std::string values;
   for (const gid_t group : groups) {
      values += std::to_string(group) + " ";
   }
   return values + "\n";
}

/** @brief Many supplementary groups with long IDs, the additional group ID of a job last
 *
 * 300 IDs of 10 digits give a "Groups:" line of more than 3300 characters.
 *
 * @return the group IDs, in ascending order
 */
static std::vector<gid_t>
many_groups() {
   std::vector<gid_t> groups;
   for (gid_t i = 0; i < 300; i++) {
      groups.push_back(1000000000 + i * 1000);
   }
   groups.push_back(2000000123);
   return groups;
}

/** @brief Parse the values of a "Groups:" line and compare them with the expected IDs
 * @param values the part of the line after the label
 * @param expected the group IDs the line holds
 * @return true if the values are parsed and give exactly the expected IDs
 */
static bool
groups_parsed(const std::string &values, const std::vector<gid_t> &expected) {
   std::vector<gid_t> groups{42};
   bool ret = pt_parse_groups(values.c_str(), groups);
   printf("   parsed %d, %zu group(s), expected %zu\n", ret, groups.size(), expected.size());
   return ret && groups == expected;
}

/** @brief Write a status file and read its supplementary groups
 * @param content the content of the status file
 * @param[out] groups receives the group IDs
 * @return what pt_read_status_groups() returns, false if the file cannot be written
 */
static bool
read_status(const std::string &content, std::vector<gid_t> &groups) {
   FILE *f = tmpfile();
   if (f == nullptr) {
      printf("   tmpfile() failed\n");
      return false;
   }
   fputs(content.c_str(), f);
   rewind(f);
   bool ret = pt_read_status_groups(f, groups);
   fclose(f);
   printf("   read %d, %zu group(s)\n", ret, groups.size());
   return ret;
}

/** @brief The beginning of a status file, up to the "Groups:" label */
static const std::string status_head = "Name:\tsleep\nUmask:\t0022\nState:\tS (sleeping)\n"
                                       "Uid:\t1000\t1000\t1000\t1000\n"
                                       "Gid:\t1000\t1000\t1000\t1000\nFDSize:\t64\n"
                                       "Groups:\t";
/** @brief The lines of a status file after the "Groups:" line */
static const std::string status_tail = "NStgid:\t1234\nNSpid:\t1234\nVmPeak:\t   8192 kB\n";

/**
 * @brief The values of a "Groups:" line are parsed completely
 * @return nothing; CHECK records the results
 */
static void
test_parse_groups() {
   printf("\n--- GROUPS: parse the group IDs ---\n");
   CHECK(21, "GROUPS: a few group IDs", groups_parsed("4 24 27 1000 \n", {4, 24, 27, 1000}));
   CHECK(22, "GROUPS: no group ID", groups_parsed("\n", {}));
   CHECK(23, "GROUPS: no blank after the last group ID", groups_parsed("4 24", {4, 24}));
   CHECK(24, "GROUPS: many long group IDs", groups_parsed(groups_values(many_groups()),
                                                         many_groups()));
   CHECK(25, "GROUPS: the largest group ID", groups_parsed("4294967294 \n", {4294967294U}));

   std::vector<gid_t> groups;
   CHECK(26, "GROUPS: a value that is not a number is rejected",
         !pt_parse_groups("4 24x 27\n", groups));
   CHECK(27, "GROUPS: a negative value is rejected", !pt_parse_groups("4 -24\n", groups));
   CHECK(28, "GROUPS: a value larger than a group ID is rejected",
         !pt_parse_groups("4294967296\n", groups));
}

/**
 * @brief The "Groups:" line of a status file is read completely
 * @return nothing; CHECK records the results
 */
static void
test_read_status_groups() {
   printf("\n--- GROUPS: read the groups from a status file ---\n");
   const std::vector<gid_t> expected = many_groups();
   const std::string line = groups_values(expected);
   printf("   the \"Groups:\" line has %zu characters\n", line.size() + 7);

   std::vector<gid_t> groups;
   CHECK(31, "GROUPS: a \"Groups:\" line longer than 1023 characters is read completely",
         line.size() > 1024 && read_status(status_head + line + status_tail, groups) &&
         groups == expected);
   CHECK(32, "GROUPS: the additional group ID at the end of a long line is found",
         read_status(status_head + line + status_tail, groups) && !groups.empty() &&
         groups.back() == 2000000123);
   CHECK(33, "GROUPS: a \"Groups:\" line with a few groups is read",
         read_status(status_head + "4 24 1000 \n" + status_tail, groups) &&
         groups == std::vector<gid_t>({4, 24, 1000}));
   CHECK(34, "GROUPS: an empty \"Groups:\" line is read",
         read_status(status_head + "\n" + status_tail, groups) && groups.empty());
   CHECK(35, "GROUPS: a long line before the \"Groups:\" line is skipped",
         read_status("Name:\t" + std::string(3000, 'x') + "\n" + status_head + "4 24 \n" +
                     status_tail, groups) && groups == std::vector<gid_t>({4, 24}));
   CHECK(36, "GROUPS: a status file without a \"Groups:\" line gives no groups",
         !read_status("Name:\tsleep\nUid:\t1000\t1000\t1000\t1000\n", groups) &&
         groups.empty());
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
       {}, {11, 12, 13, 14, 15}, test_invalid_lines},
      {"GROUPS-01", "parse the group IDs of the \"Groups:\" line (CS-3204)",
       "all supplementary groups of a process are known, however many there are",
       {"parse lists of group IDs of different lengths", "parse invalid values"},
       "all group IDs are parsed, invalid values are rejected",
       {}, {21, 22, 23, 24, 25, 26, 27, 28}, test_parse_groups},
      {"GROUPS-02", "read a \"Groups:\" line of any length from /proc/<pid>/status (CS-3204)",
       "a process is assigned to its job also when the job's additional group ID is behind the "
       "first 1023 characters of the \"Groups:\" line",
       {"write status files with short, long and missing \"Groups:\" lines", "read them"},
       "all group IDs are read, the additional group ID at the end of a long line included",
       {}, {31, 32, 33, 34, 35, 36}, test_read_status_groups},
   });
#else
   printf("pt_parse_proc_stat() and pt_read_status_groups() exist on Linux only, "
          "nothing to test\n");
   return 0;
#endif
}
