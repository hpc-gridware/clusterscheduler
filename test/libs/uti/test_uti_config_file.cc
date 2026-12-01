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
 * @brief Module test of replace_params(), the `$variable` expansion of the shepherd's methods (CS-3282)
 */

#include <string>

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
   });
}
