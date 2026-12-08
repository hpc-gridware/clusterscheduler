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
 * @brief Strict parsing of one number out of a string or out of a one-value file (CS-3409)
 *
 * The replacement for `sscanf(str, "%d", &value)` and `fscanf(fp, "%d", &value)`. Unlike the scanf family
 * the whole text must be the number: leading and trailing whitespace (including the newline) and one
 * optional `+` are accepted, anything else after the number is an error ("12abc" is not 12), an
 * out-of-range value is an error instead of undefined behaviour, and a `-` is an error for an unsigned
 * type instead of a wrapped value.
 */

#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

#include "uti/sge_io.h"

namespace ocs::uti {

   /** @brief Remove the whitespace on both ends of a view
    *
    * @param text the view
    * @return @p text without leading and trailing characters for which isspace() is true
    */
   [[nodiscard]] std::string_view trim_whitespace(std::string_view text) noexcept;

   /** @brief Parse a text that consists of exactly one number
    *
    * Integers are parsed in base 10 with std::from_chars(), floating point numbers with strtod() (which
    * follows the decimal point of the current locale, as `%lf` did).
    *
    * Accepted: leading and trailing whitespace (also a trailing newline) and one `+` in front of the
    * number. Rejected: an empty text, a text of only whitespace, any character after the number other
    * than whitespace, a value out of the range of @p T, a `-` for an unsigned @p T, two signs.
    *
    * @tparam T an arithmetic type
    * @param text the text
    * @param value receives the number; it is left unchanged if the text is not a number of type @p T
    * @return true if the text is a number of type @p T
    *
    * @note MT-NOTE: parse_number() is MT safe
    */
   template<typename T>
   [[nodiscard]] bool
   parse_number(const std::string_view text, T &value) {
      static_assert(std::is_arithmetic_v<T> && !std::is_same_v<T, bool>, "parse_number() needs a number type");

      std::string_view number = trim_whitespace(text);
      if (!number.empty() && number.front() == '+') {
         number.remove_prefix(1);
         // "+-5", "++5" and "+ 5" are no numbers
         if (number.empty() || number.front() == '+' || number.front() == '-' ||
             std::isspace(static_cast<unsigned char>(number.front())) != 0) {
            return false;
         }
      }
      if (number.empty()) {
         return false;
      }

      if constexpr (std::is_floating_point_v<T>) {
         // strtod() skips leading whitespace itself, which would accept "+ 5" - excluded above
         const std::string copy{number};
         char *end = nullptr;
         errno = 0;
         const long double parsed = strtold(copy.c_str(), &end);
         if (end != copy.c_str() + copy.size() || errno == ERANGE) {
            return false;
         }
         value = static_cast<T>(parsed);
         return true;
      } else {
         T parsed{};
         const char *const last = number.data() + number.size();
         const auto [ptr, ec] = std::from_chars(number.data(), last, parsed);
         if (ec != std::errc{} || ptr != last) {
            return false;
         }
         value = parsed;
         return true;
      }
   }

}

/** @brief Read a file that holds one number, like a pid file or the exit_status file of the shepherd
 *
 * The first line that is not empty is read with ocs_read_line() and parsed with ocs::uti::parse_number(),
 * so it can have any length. Different from `fscanf(fp, "%d", &value)`, text after the number on that line
 * is an error, and so is a number that does not fit into @p T. Lines after the first are not read.
 *
 * @tparam T an arithmetic type
 * @param fp the file, positioned at the start of the number's line
 * @param value receives the number; it is left unchanged if there is none
 * @return true if a number of type @p T was read
 *
 * @note MT-NOTE: ocs_read_number() is MT safe
 */
template<typename T>
[[nodiscard]] bool
ocs_read_number(FILE *const fp, T &value) {
   std::string line;
   return ocs_read_line(fp, line) && ocs::uti::parse_number(line, value);
}
