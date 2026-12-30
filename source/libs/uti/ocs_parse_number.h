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
 * type instead of a wrapped value. For floating point types `nan` and `inf` are errors unless the caller
 * allows them (CS-3438), an underflow is 0.
 */

#include <cctype>
#include <cerrno>
#include <cfloat>
#include <charconv>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>

#include "uti/sge_io.h"

namespace ocs::uti {

   /** @brief Which non-finite floating point values parse_number() accepts (CS-3438) */
   enum class NonFinite {
      Reject,          ///< only finite numbers (default)
      AllowInfinity,   ///< also "inf"/"infinity", with sign
      AllowAll         ///< also "nan"
   };

   /** @brief Remove the whitespace on both ends of a view
    *
    * @param text the view
    * @return @p text without leading and trailing characters for which isspace() is true
    */
   [[nodiscard]] std::string_view trim_whitespace(std::string_view text) noexcept;

   /** @brief Parse an unsigned number at the start of a string
    *
    * Reads the leading number and ignores what follows (prefix, CS-3423): the XML parser of the commlib hands in
    * fields that still carry a part of the closing tag, e.g. "123</d" for `<dl>123</dl>`. Leading whitespace is
    * skipped as `%lu` did. Different from sscanf(), a sign or a value out of range give 0 (`%lu` wrapped "-1"
    * around and overflowed silently).
    *
    * @param text the text to parse, a field of a commlib message or an environment variable; may be nullptr
    * @return the value, 0 when the text is nullptr or does not start with a number
    *
    * @note MT-NOTE: parse_ulong_prefix() is MT safe
    */
   [[nodiscard]] unsigned long parse_ulong_prefix(const char *text) noexcept;

   /** @brief Parse a text that consists of exactly one number
    *
    * Integers are parsed in base 10 with std::from_chars(), floating point numbers with strtold() (which
    * follows the decimal point of the current locale, as `%lf` did, and also reads hexadecimal floating point
    * like `0x1p3`).
    *
    * Accepted: leading and trailing whitespace (also a trailing newline) and one `+` in front of the
    * number. Rejected: an empty text, a text of only whitespace, any character after the number other
    * than whitespace, a value out of the range of @p T, a `-` for an unsigned @p T, two signs.
    *
    * For a floating point @p T (CS-3438): `nan`, `inf` and `infinity` (any case, with sign) are rejected unless
    * @p non_finite allows them; a finite value beyond the range of @p T (`1e999`) stays an error; an underflow
    * (`1e-5000`) is accepted and gives 0, as sscanf() and atof() did.
    *
    * @tparam T an arithmetic type
    * @param text the text
    * @param value receives the number; it is left unchanged if the text is not a number of type @p T
    * @param non_finite which non-finite values a floating point @p T accepts; an integer @p T ignores it
    * @return true if the text is a number of type @p T
    *
    * @note MT-NOTE: parse_number() is MT safe
    */
   template<typename T>
   [[nodiscard]] bool
   parse_number(const std::string_view text, T &value,
                [[maybe_unused]] const NonFinite non_finite = NonFinite::Reject) {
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
         const bool range_error = errno == ERANGE;
         if (end != copy.c_str() + copy.size()) {
            return false;
         }
         if (std::isnan(parsed)) {
            if (non_finite != NonFinite::AllowAll) {
               return false;
            }
            value = std::numeric_limits<T>::quiet_NaN();
            return true;
         }
         if (std::isinf(parsed)) {
            // an overflow gives HUGE_VALL with ERANGE, "inf" gives it without
            if (range_error || non_finite == NonFinite::Reject) {
               return false;
            }
            value = parsed > 0 ? std::numeric_limits<T>::infinity() : -std::numeric_limits<T>::infinity();
            return true;
         }
         if (range_error) {
            // an underflow gives 0 or a denormal number with ERANGE: it is 0 (CS-3438), an overflow is an error
            if (std::fabs(parsed) > LDBL_MIN) {
               return false;
            }
            value = T{0};
            return true;
         }
         // strtold() has a wider range than double and float: "1e999" is finite as long double (CS-3423)
         if (std::fabs(parsed) > static_cast<long double>(std::numeric_limits<T>::max())) {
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

   /** @brief Parse the next whitespace-separated word of a text as a number and remove it from the text
    *
    * @tparam T an arithmetic type
    * @param text the text; on success the word and the whitespace in front of it are removed
    * @param value receives the number; it is left unchanged if the word is not a number of type @p T
    * @param non_finite which non-finite values a floating point @p T accepts, see parse_number()
    * @return true if there was a word and it is a number of type @p T
    *
    * @note MT-NOTE: parse_next_number() is MT safe
    */
   template<typename T>
   [[nodiscard]] bool
   parse_next_number(std::string_view &text, T &value, const NonFinite non_finite = NonFinite::Reject) {
      const auto is_space = [](const char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
      std::string_view rest = text;
      while (!rest.empty() && is_space(rest.front())) {
         rest.remove_prefix(1);
      }
      size_t length = 0;
      while (length < rest.size() && !is_space(rest[length])) {
         length++;
      }
      if (length == 0 || !parse_number(rest.substr(0, length), value, non_finite)) {
         return false;
      }
      text = rest.substr(length);
      return true;
   }

   /** @brief Parse a text that consists of exactly as many whitespace-separated numbers as values are given
    *
    * The replacement for `sscanf(text, "%d %d", &a, &b) == 2`: each word is parsed strictly with
    * parse_number(), a missing word, an additional word or a word that is no number is an error.
    *
    * @tparam T the arithmetic types of the values
    * @param text the text
    * @param non_finite which non-finite values the floating point values accept, see parse_number(); it
    *        stands in front of the values because a parameter pack must be last
    * @param values receive the numbers; all of them are left unchanged if the text does not parse
    * @return true if the text is exactly one number of the matching type for each value
    *
    * @note MT-NOTE: parse_numbers() is MT safe
    */
   template<typename... T>
   requires (!(std::is_same_v<T, NonFinite> || ...))
   [[nodiscard]] bool
   parse_numbers(std::string_view text, const NonFinite non_finite, T &...values) {
      std::tuple<T...> parsed{values...};
      const bool ok = std::apply(
            [&text, non_finite](auto &...value) { return (parse_next_number(text, value, non_finite) && ...); },
            parsed);
      if (!ok || !trim_whitespace(text).empty()) {
         return false;
      }
      std::tie(values...) = parsed;
      return true;
   }

   /** @brief parse_numbers() with the default NonFinite::Reject: nan and inf are errors
    *
    * @tparam T the arithmetic types of the values
    * @param text the text
    * @param values receive the numbers; all of them are left unchanged if the text does not parse
    * @return true if the text is exactly one number of the matching type for each value
    *
    * @note MT-NOTE: parse_numbers() is MT safe
    */
   template<typename... T>
   requires (!(std::is_same_v<T, NonFinite> || ...))
   [[nodiscard]] bool
   parse_numbers(std::string_view text, T &...values) {
      return parse_numbers(text, NonFinite::Reject, values...);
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
 * @param non_finite which non-finite values a floating point @p T accepts, see ocs::uti::parse_number()
 * @return true if a number of type @p T was read
 *
 * @note MT-NOTE: ocs_read_number() is MT safe
 */
template<typename T>
[[nodiscard]] bool
ocs_read_number(FILE *const fp, T &value, const ocs::uti::NonFinite non_finite = ocs::uti::NonFinite::Reject) {
   std::string line;
   return ocs_read_line(fp, line) && ocs::uti::parse_number(line, value, non_finite);
}
