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
 * @brief Strict numbers from the command line, the environment and the messages of the commlib test programs
 *
 * atoi() and atol() made a text that is no number 0 and "12x" 12, so a mistyped port, log level or count ran the
 * test with another value than the one given (CS-3464). ocs_test_cl_number() takes one decimal number only and
 * ends the program with a usage error otherwise.
 */

#include <cstdio>
#include <cstdlib>

#include "uti/ocs_parse_number.h"

/**
 * @brief Read a decimal number from a command line argument, an environment variable or a message
 *
 * @tparam T the number type the program uses, `int` or `long`
 * @param text the text; nullptr is no number
 * @param what what the text is, named in the error message, e.g. "argument 2" or "CL_PORT"
 * @return the number; does not return if @p text is no number of type @p T, the program exits with 1
 */
template <typename T>
inline T
ocs_test_cl_number(const char *const text, const char *const what) {
   T value{};
   if (text == nullptr || !ocs::uti::parse_number(text, value)) {
      fprintf(stderr, "error: %s \"%s\" is no decimal number\n", what, text != nullptr ? text : "");
      exit(1);
   }
   return value;
}
