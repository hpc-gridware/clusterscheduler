#pragma once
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
 * @brief Strict numbers from the command line, the environment and the data of the module tests
 *
 * atoi() and atol() made a text that is no number 0 and "12x" 12, so a mistyped count ran a test with another value
 * than the one given (CS-3464). ocs_test_number() takes one decimal number only and ends the test with a usage
 * error otherwise.
 */

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <system_error>

#include "uti/ocs_parse_number.h"

/**
 * @brief Read a decimal number from a command line argument, an environment variable or test data
 *
 * @tparam T the number type the test uses
 * @param text the text; nullptr is no number
 * @param what what the text is, named in the error message, e.g. "argument 2" or "OCS_TEST_LOG_LIST_SECONDS"
 * @return the number; does not return if @p text is no number of type @p T, the test exits with 1
 */
template <typename T>
inline T
ocs_test_number(const char *const text, const char *const what) {
   T value{};
   if (text == nullptr || !ocs::uti::parse_number(text, value)) {
      fprintf(stderr, "error: %s \"%s\" is no decimal number\n", what, text != nullptr ? text : "");
      exit(1);
   }
   return value;
}

/**
 * @brief Read the decimal number at the start of a text that goes on with a separator, e.g. "1-10:2"
 *
 * @tparam T the number type the test uses
 * @param text the text; nullptr is no number
 * @param[out] value receives the number
 * @return true if @p text starts with a decimal number in the range of @p T, false otherwise
 */
template <typename T>
inline bool
ocs_test_number_prefix(const char *const text, T &value) {
   if (text == nullptr) {
      return false;
   }
   const char *const last = text + strlen(text);
   const auto [ptr, ec] = std::from_chars(text, last, value);
   return ec == std::errc{} && ptr != text;
}
