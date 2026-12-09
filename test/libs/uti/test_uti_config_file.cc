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
 * @brief Module test of replace_params(), the `$variable` expansion of the shepherd's methods (CS-3282),
 *        and of read_config() (CS-347)
 */

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <unistd.h>

#include "uti/config_file.h"

#include "ocs_module_test.h"

namespace {

   /** @brief Number of errors reported through config_errfunc since the last reset */
   int reported_errors = 0;

   /**
    * @brief Error function installed as config_errfunc, counts the reports
    * @param message the error text, not used
    */
   void
   count_error([[maybe_unused]] const char *message) {
      ++reported_errors;
   }

   /** @brief The variables a method of the tests may use */
   const char *test_variables[] = {"job_id", "stdout_path", "missing", nullptr};

} // namespace

/**
 * @brief Expansion of plain text and of variables
 */
static void
test_expand() {
   delete_config();
   add_config_entry("job_id", "4711");
   add_config_entry("stdout_path", "/tmp/out");

   std::string result;
   int ret = replace_params("/bin/prolog $job_id $stdout_path.x", &result, test_variables);
   CHECK(1, "variables are replaced by their values", ret == 0 && result == "/bin/prolog 4711 /tmp/out.x");

   ret = replace_params("no variables", &result, test_variables);
   CHECK(2, "a string without variables is copied, the former content is replaced",
         ret == 0 && result == "no variables");

   ret = replace_params(nullptr, &result, test_variables);
   CHECK(3, "nullptr expands to an empty string", ret == 0 && result.empty());

   ret = replace_params("$job_id", &result, nullptr);
   CHECK(4, "without a list of allowed names every configured variable is accepted",
         ret == 0 && result == "4711");
}

/**
 * @brief Expansion that is longer than the fixed buffers the shepherd used before
 */
static void
test_expand_long() {
   delete_config();
   const std::string long_path = "/tmp/" + std::string(5000, 'p');
   add_config_entry("stdout_path", long_path.c_str());

   std::string result;
   const int ret = replace_params("$stdout_path $stdout_path $stdout_path", &result, test_variables);
   const std::string expected = long_path + " " + long_path + " " + long_path;
   CHECK(10, "an expansion of more than 10000 characters is complete", ret == 0 && result == expected);
   CHECK(11, "the expansion is longer than the former 10000 byte buffer", result.size() > 10000);
}

/**
 * @brief Errors leave the result empty and are reported
 */
static void
test_errors() {
   delete_config();
   add_config_entry("job_id", "4711");
   config_errfunc = count_error;

   std::string result = "old";
   reported_errors = 0;
   int ret = replace_params("x $job_name y", &result, test_variables);
   CHECK(20, "a variable that is not allowed gives 1", ret == 1);
   CHECK(21, "the result is empty after an error", result.empty());
   CHECK(22, "the error is reported", reported_errors == 1);

   result = "old";
   reported_errors = 0;
   ret = replace_params("x $missing y", &result, test_variables);
   CHECK(23, "an allowed variable missing from the configuration gives -1 and is reported",
         ret == -1 && result.empty() && reported_errors == 1);

   result = "old";
   reported_errors = 0;
   ret = replace_params("x $ y", &result, test_variables);
   CHECK(24, "a '$' without a name gives 1", ret == 1 && result.empty() && reported_errors == 1);

   result = "old";
   reported_errors = 0;
   const std::string long_name = "$" + std::string(256, 'n');
   ret = replace_params(long_name.c_str(), &result, nullptr);
   CHECK(25, "a variable name longer than 255 characters gives 1 and is reported",
         ret == 1 && result.empty() && reported_errors == 1);

   result = "old";
   reported_errors = 0;
   ret = replace_params("x $", &result, test_variables);
   CHECK(26, "a '$' at the end of the string gives 1", ret == 1 && result.empty() && reported_errors == 1);

   config_errfunc = nullptr;
}

/**
 * @brief The validate-only mode does not need the configuration
 */
static void
test_validate() {
   delete_config();
   config_errfunc = count_error;
   reported_errors = 0;

   CHECK(30, "allowed variables validate without a configuration",
         replace_params("$job_id $missing", nullptr, test_variables) == 0);
   CHECK(31, "a variable that is not allowed fails validation",
         replace_params("$job_name", nullptr, test_variables) == 1 && reported_errors == 1);

   config_errfunc = nullptr;
}

/**
 * @brief read_config() reads lines of any length, skips empty lines and leading whitespace
 */
static void
test_read_config() {
   delete_config();
   config_errfunc = count_error;
   reported_errors = 0;

   char path[] = "/tmp/test_uti_config_file_XXXXXX";
   const int fd = mkstemp(path);
   const std::string long_value(150000, 'x');
   const std::string content = "first=1\n"
                               "\n"
                               "\tindented=tab\n"
                               "bare\n"
                               "empty=\n"
                               "long=" + long_value + "\n"
                               "  = =\n"
                               "last=2";
   const bool written = fd >= 0 && write(fd, content.data(), content.size()) ==
                                   static_cast<ssize_t>(content.size());
   if (fd >= 0) {
      close(fd);
   }
   CHECK(40, "the configuration file is written", written);

   CHECK(41, "read_config() returns 0", read_config(path) == 0);
   const char *value = get_conf_val("first");
   CHECK(42, "the first line is read", value != nullptr && strcmp(value, "1") == 0);
   value = get_conf_val("last");
   CHECK(43, "an empty line does not end the file, the last line without newline is read",
         value != nullptr && strcmp(value, "2") == 0);
   value = get_conf_val("indented");
   CHECK(44, "a tab-indented line gives its name without the tab", value != nullptr && strcmp(value, "tab") == 0);
   CHECK(45, "a name without value is an entry with nullptr value",
         get_conf_val("bare") == nullptr && get_conf_val("empty") == nullptr && reported_errors == 0);
   value = get_conf_val("long");
   CHECK(46, "a line of more than 100000 characters is read in full",
         value != nullptr && value == long_value);
   // the former 100000 byte buffer ended the first part after 99999 characters, the rest including its newline
   // became the name of a second entry
   const std::string split_rest =
      std::string(content.find("\n  =") - content.find("long=") - (100000 - 1), 'x') + "\n";
   CHECK(47, "the long line is not split into a second entry", search_conf_val(split_rest.c_str()) == nullptr);

   unlink(path);
   delete_config();
   CHECK(48, "a missing file gives 1", read_config(path) == 1);
   config_errfunc = nullptr;
}

/**
 * @brief get_conf_number() parses strictly and reports a missing entry and a value that is no number
 */
static void
test_get_conf_number() {
   delete_config();
   add_config_entry("njob_args", "3");
   add_config_entry("notify", " 60\n");
   add_config_entry("pty", "1x");
   add_config_entry("min_gid", "-1");
   add_config_entry("empty", "");
   config_errfunc = count_error;

   reported_errors = 0;
   CHECK(50, "a number is returned", get_conf_number<int>("njob_args") == 3 && reported_errors == 0);
   CHECK(51, "whitespace around the number is accepted", get_conf_number<int>("notify") == 60 && reported_errors == 0);
   CHECK(52, "a number with text attached gives the fallback and is reported",
         get_conf_number<int>("pty", 2) == 2 && reported_errors == 1);
   reported_errors = 0;
   CHECK(53, "a negative number is accepted for a signed type",
         get_conf_number<int>("min_gid") == -1 && reported_errors == 0);
   CHECK(54, "a negative number gives the fallback for an unsigned type and is reported",
         get_conf_number<uint32_t>("min_gid", 7U) == 7U && reported_errors == 1);
   reported_errors = 0;
   CHECK(55, "an empty value gives the fallback and is reported",
         get_conf_number<int>("empty", 5) == 5 && reported_errors == 1);
   reported_errors = 0;
   CHECK(56, "a missing entry gives the fallback and is reported once",
         get_conf_number<int>("missing", 9) == 9 && reported_errors == 1);

   config_errfunc = nullptr;
   delete_config();
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"CONFIG-01", "replace_params() expands variables (CS-3282)",
       "text is copied and every $variable is replaced by its value from the configuration",
       {"expand a method with two variables", "expand a string without variables into a used result",
        "expand nullptr", "expand without a list of allowed names"},
       "the results are the expected strings, the return value is 0",
       {}, {1, 2, 3, 4}, test_expand},
      {"CONFIG-02", "replace_params() has no length limit (CS-3282)",
       "an expansion longer than the shepherd's former 10000 byte buffers is complete",
       {"configure a stdout_path of 5005 characters", "expand a method that uses it three times"},
       "the result holds the three paths in full, more than 10000 characters",
       {}, {10, 11}, test_expand_long},
      {"CONFIG-03", "replace_params() errors (CS-3282)",
       "a forbidden, a missing, an empty, a trailing and an overlong variable name are errors",
       {"expand a variable that is not allowed", "expand an allowed one missing from the configuration",
        "expand a '$' without a name", "expand a name of 256 characters", "expand a '$' at the end"},
       "the return value is 1 or -1, the result is empty, errors are reported through config_errfunc",
       {}, {20, 21, 22, 23, 24, 25, 26}, test_errors},
      {"CONFIG-04", "replace_params() validates without a configuration (CS-3282)",
       "the validate-only mode checks the names against the allowed list only",
       {"validate allowed names with an empty configuration", "validate a name that is not allowed"},
       "allowed names pass, others fail and are reported",
       {}, {30, 31}, test_validate},
      {"CONFIG-05", "read_config() reads lines of any length (CS-347)",
       "lines have no length limit, empty lines and leading whitespace are skipped",
       {"write a file with an empty line in the middle, a tab-indented line, names without value, "
        "a line of 150005 characters and a last line without newline", "read it", "read a missing file"},
       "every entry is there with its value, the long line is one entry, a missing file gives 1",
       {}, {40, 41, 42, 43, 44, 45, 46, 47, 48}, test_read_config},
      {"CONFIG-06", "get_conf_number() parses strictly (CS-3438)",
       "a configuration value read as a number must be exactly one number of the type",
       {"configure a number, a number with whitespace, a number with text attached, a negative number and an "
        "empty value", "read each of them and a missing entry"},
       "numbers are returned, every other case gives the fallback and is reported through config_errfunc once",
       {}, {50, 51, 52, 53, 54, 55, 56}, test_get_conf_number},
   });
}
