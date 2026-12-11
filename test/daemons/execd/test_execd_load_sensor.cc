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
 * @brief Module test for reading the output of a load sensor (CS-3209)
 *
 * The execution daemon read every line a load sensor wrote with `fscanf("%[^\n]\n")` into a stack buffer of
 * 10000 characters and split it with `sscanf("%[^:]:%[^:]:%[^\n]")` into three buffers of 1000 characters.
 * A longer line or a longer field overflowed the stack of sge_execd. The tests feed ocs_ls_read_line() the
 * output of a sensor through a temporary file that stands in for the pipe: normal output, lines longer than
 * 10000 characters, fields longer than 1000 characters, malformed lines and empty lines between the lines.
 *
 * A load sensor is started with HOST set to the name of the execution host. That was formatted into a buffer
 * of CL_MAXHOSTNAMELEN bytes (64 on Linux), so "HOST=" and a host name of 59 characters or more did not fit
 * and the sensor saw a shortened name (CS-3475). The tests build the environment for host names up to the
 * maximum length of 255 characters and start a shell with it, the way the execution daemon starts a sensor.
 */

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "uti/sge_stdio.h"

#include "ocs_LoadSensorEnvironment.h"
#include "ocs_load_sensor_line.h"

// ---------------------------------------------------------------------------
// Test infrastructure
// ---------------------------------------------------------------------------

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `ok`/`FAIL` with the test's id and label and counts the failure, so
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

/** @brief One line as ocs_ls_read_line() classified it */
struct ParsedLine {
   ocs_ls_line_type type;  ///< what the line is
   std::string line;       ///< the line as it was read
   std::string host;       ///< the host field of a VALUE line
   std::string name;       ///< the name field of a VALUE line
   std::string value;      ///< the value field of a VALUE line
};

/**
 * @brief Read everything a load sensor wrote
 *
 * The text is written to a temporary file, which is read with ocs_ls_read_line() until no line is left.
 *
 * @param text what the load sensor wrote
 * @return the lines in the order they were read
 */
static std::vector<ParsedLine>
read_all(const std::string &text) {
   std::vector<ParsedLine> lines;
   FILE *fp = tmpfile();
   if (fp == nullptr) {
      perror("tmpfile");
      return lines;
   }
   fputs(text.c_str(), fp);
   rewind(fp);

   ParsedLine parsed;
   while ((parsed.type = ocs_ls_read_line(fp, parsed.line, parsed.host, parsed.name, parsed.value)) !=
          ocs_ls_line_type::NONE) {
      lines.push_back(parsed);
      parsed = ParsedLine{};
   }
   fclose(fp);
   return lines;
}

/**
 * @brief Whether a line is a VALUE line with the expected fields
 * @param parsed the line
 * @param host the expected host
 * @param name the expected name
 * @param value the expected value
 * @return true if type and all three fields match
 */
static bool
is_value(const ParsedLine &parsed, const std::string &host, const std::string &name, const std::string &value) {
   return parsed.type == ocs_ls_line_type::VALUE && parsed.host == host && parsed.name == name &&
          parsed.value == value;
}

/**
 * @brief A text of 'length' characters that shows where it was cut
 * @param length the number of characters, at least 3
 * @return "0123456789" repeated, ending with "END"
 */
static std::string
long_text(const size_t length) {
   std::string text;
   while (text.size() < length - 3) {
      text.push_back(static_cast<char>('0' + text.size() % 10));
   }
   return text + "END";
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

/**
 * @brief A normal load report is read as before
 */
static void
test_normal_output() {
   printf("\n--- normal load sensor output ---\n");
   const auto lines = read_all("begin\nhost1:arch_load:0.5\nglobal:license:a:b\nend\nstart\nend\n");
   CHECK(1, "six lines are read", lines.size() == 6);
   if (lines.size() == 6) {
      CHECK(2, "begin", lines[0].type == ocs_ls_line_type::BEGIN);
      CHECK(3, "host:name:value", is_value(lines[1], "host1", "arch_load", "0.5"));
      CHECK(4, "the value can contain a colon", is_value(lines[2], "global", "license", "a:b"));
      CHECK(5, "end", lines[3].type == ocs_ls_line_type::END);
      CHECK(6, "start is a begin", lines[4].type == ocs_ls_line_type::BEGIN);
      CHECK(7, "the second end", lines[5].type == ocs_ls_line_type::END);
   }
}

/**
 * @brief Lines that are not `host:name:value` are format errors, as before
 */
static void
test_format_errors() {
   printf("\n--- malformed lines ---\n");
   const auto lines = read_all("no colon\n:name:value\nhost::value\nhost:name:\nhost:name\nbegin x\n");
   CHECK(8, "six lines are read", lines.size() == 6);
   bool all_errors = lines.size() == 6;
   for (const auto &parsed : lines) {
      all_errors = all_errors && parsed.type == ocs_ls_line_type::FORMAT_ERROR;
   }
   CHECK(9, "every line is a format error", all_errors);
   CHECK(10, "the line is returned as it was read", !lines.empty() && lines[0].line == "no colon");
}

/**
 * @brief Empty lines and the indentation between lines are skipped, as before
 */
static void
test_line_separation() {
   printf("\n--- empty lines and whitespace ---\n");
   const auto lines = read_all("\n\nbegin\n\n  host:n:v\n \t\n\tend\n\n");
   CHECK(11, "three lines are read", lines.size() == 3);
   if (lines.size() == 3) {
      CHECK(12, "begin after empty lines", lines[0].type == ocs_ls_line_type::BEGIN);
      CHECK(13, "indented value line", is_value(lines[1], "host", "n", "v"));
      CHECK(14, "indented end", lines[2].type == ocs_ls_line_type::END);
   }
}

/**
 * @brief Lines longer than the former 10000 character buffer arrive complete (CS-3209)
 */
static void
test_long_lines() {
   printf("\n--- lines longer than 10000 characters ---\n");
   const std::string value = long_text(20000);
   const std::string garbage = long_text(30000);
   const auto lines = read_all("begin\nhost:name:" + value + "\n" + garbage + "\nend\n");
   CHECK(15, "four lines are read", lines.size() == 4);
   if (lines.size() == 4) {
      printf("      value: %zu characters, garbage line: %zu characters\n", lines[1].value.size(),
             lines[2].line.size());
      CHECK(16, "the long value arrives complete", is_value(lines[1], "host", "name", value));
      CHECK(17, "the long line without colons is one format error",
            lines[2].type == ocs_ls_line_type::FORMAT_ERROR && lines[2].line == garbage);
      CHECK(18, "the line after the long ones is read", lines[3].type == ocs_ls_line_type::END);
   }
}

/**
 * @brief Each field can be longer than the former 1000 character buffers (CS-3209)
 */
static void
test_long_fields() {
   printf("\n--- fields longer than 1000 characters ---\n");
   const std::string host = "h" + long_text(2000);
   const std::string name = "n" + long_text(3000);
   const std::string value = "v" + long_text(4000);
   const auto lines = read_all(host + ":short:1\nhost:" + name + ":2\nhost:short:" + value + "\n" + host + ":" + name +
                               ":" + value + "\nend\n");
   CHECK(19, "five lines are read", lines.size() == 5);
   if (lines.size() == 5) {
      CHECK(20, "long host", is_value(lines[0], host, "short", "1"));
      CHECK(21, "long name", is_value(lines[1], "host", name, "2"));
      CHECK(22, "long value", is_value(lines[2], "host", "short", value));
      CHECK(23, "all three fields long", is_value(lines[3], host, name, value));
      CHECK(24, "the line after the long ones is read", lines[4].type == ocs_ls_line_type::END);
   }
}

/**
 * @brief What a shell started with the environment of a load sensor sees in one variable
 *
 * The shell is started through sge_peopen() with the environment's envp(), as sge_ls_start_ls() starts a
 * load sensor, and prints the variable.
 *
 * @param environment the environment
 * @param variable    the name of the variable
 * @return what the shell printed
 */
static std::string
seen_by_child(ocs::LoadSensorEnvironment &environment, const char *variable) {
   const std::string command = std::string("printf '%s' \"$") + variable + "\"";
   FILE *fp_in = nullptr;
   FILE *fp_out = nullptr;
   FILE *fp_err = nullptr;
   const pid_t pid =
      sge_peopen("/bin/sh", 0, command.c_str(), nullptr, environment.envp(), &fp_in, &fp_out, &fp_err, true);
   if (pid <= 0) {
      return "<sge_peopen failed>";
   }
   std::string output;
   int c;
   while ((c = fgetc(fp_out)) != EOF) {
      output.push_back(static_cast<char>(c));
   }
   sge_peclose(pid, fp_in, fp_out, fp_err, nullptr);
   return output;
}

/**
 * @brief HOST holds a host name of any length up to the maximum, whole (CS-3475)
 */
static void
test_environment() {
   printf("\n--- the environment of a load sensor ---\n");

   {
      ocs::LoadSensorEnvironment environment("host1.example.com", "/var/spool/execd/host1", false);
      const auto &entries = environment.get_entries();
      CHECK(31, "HOST and SGE_JOB_SPOOL_DIR, no XAUTHORITY", entries.size() == 2);
      CHECK(32, "HOST holds the host name", entries.size() > 0 && entries[0] == "HOST=host1.example.com");
      CHECK(33, "SGE_JOB_SPOOL_DIR holds the directory of the running jobs",
            entries.size() > 1 && entries[1] == "SGE_JOB_SPOOL_DIR=/var/spool/execd/host1/active_jobs");
      CHECK(34, "envp() ends with nullptr", environment.envp()[entries.size()] == nullptr);
   }

   {
      ocs::LoadSensorEnvironment environment("host1", "/spool", true);
      const auto &entries = environment.get_entries();
      CHECK(35, "the qidle sensor gets XAUTHORITY as well",
            entries.size() == 3 && entries[2] == "XAUTHORITY=/tmp/.xauthority");
   }

   // 59 characters: "HOST=" and the name are 64 characters, one more than a buffer of 64 bytes holds
   const std::string name59 = std::string(51, 'a') + ".example";
   // 255 characters, the longest name DNS allows
   std::string name255;
   while (name255.size() < 255) {
      name255 += name255.empty() ? "" : ".";
      name255 += std::string(std::min<size_t>(62, 255 - name255.size()), 'b');
   }

   {
      ocs::LoadSensorEnvironment environment(name59.c_str(), "/spool", false);
      CHECK(36, "a host name of 59 characters is in HOST whole",
            environment.get_entries()[0] == "HOST=" + name59);
      CHECK(37, "and a load sensor sees it whole", seen_by_child(environment, "HOST") == name59);
   }
   {
      ocs::LoadSensorEnvironment environment(name255.c_str(), "/spool", false);
      CHECK(38, "a host name of 255 characters is in HOST whole", environment.get_entries()[0] == "HOST=" + name255);
      CHECK(39, "and a load sensor sees it whole", seen_by_child(environment, "HOST") == name255);
      CHECK(40, "SGE_JOB_SPOOL_DIR reaches the load sensor too",
            seen_by_child(environment, "SGE_JOB_SPOOL_DIR") == "/spool/active_jobs");
   }
}

/**
 * @brief Entry point
 * @return 0 when every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   test_normal_output();
   test_format_errors();
   test_line_separation();
   test_long_lines();
   test_long_fields();
   test_environment();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
