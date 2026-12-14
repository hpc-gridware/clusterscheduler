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
 * @brief Formatting into a std::string, the replacement for the sge_dstring_sprintf() family (CS-3463)
 *
 * sprintf_append() and vsprintf_append() format a printf style text (e.g. a `MSG_...` text of the message
 * catalogue) directly into the spare capacity of a std::string when it has at least 24 bytes of it: one
 * vsnprintf() pass when the text fits, a second pass with the exact size only when it does not. With less
 * spare capacity, e.g. a new string, the first pass goes into a buffer of 8 KB on the stack and the text is
 * appended from there; an overflowing vsnprintf() pass costs far more than that copy. A string that is
 * reused with clear() keeps its capacity, so after the first round nothing is allocated.
 *
 * append_number() appends the decimal text of a number through std::to_chars(), without a format string
 * and without the locale.
 *
 * For a literal format, std::format_to(std::back_inserter(out), "...", ...) is the better choice: it is
 * type safe and its format is checked at compile time.
 *
 * The text of @p out itself (out.c_str()) must not be an argument: the string may be reallocated or written
 * while it is read.
 *
 * Never pass a std::string itself as a printf argument, always its c_str(); a nullptr for a `%s` is
 * undefined behaviour in C and C++ and is forbidden here as well (glibc and the FreeBSD libc happen to
 * print "(null)", other implementations crash).
 */

#include <array>
#include <charconv>
#include <concepts>
#include <cstdarg>
#include <limits>
#include <string>
#include <type_traits>

namespace ocs::uti {

   /** @brief Format a printf style text and append it to a string
    *
    * @param out the string to append to; its content is kept
    * @param format the printf format; nullptr appends nothing
    * @param ap the arguments of @p format; it is only read through copies, the caller still owns it and
    *           calls va_end() on it
    * @return @p out; on an encoding error of vsnprintf() it is left as it was
    *
    * @note MT-NOTE: vsprintf_append() is MT safe
    */
   std::string &
   vsprintf_append(std::string &out, const char *format, va_list ap) __attribute__((format(printf, 2, 0)));

   /** @brief Format a printf style text and append it to a string
    *
    * The replacement for sge_dstring_sprintf_append(). For sge_dstring_sprintf(), see sprintf_assign().
    *
    * @param out the string to append to; its content is kept
    * @param format the printf format; nullptr appends nothing
    * @param ... the arguments of @p format
    * @return @p out; on an encoding error of vsnprintf() it is left as it was
    *
    * @note MT-NOTE: sprintf_append() is MT safe
    */
   std::string &
   sprintf_append(std::string &out, const char *format, ...) __attribute__((format(printf, 2, 3)));

   /** @brief Replace the content of a string with a formatted printf style text
    *
    * clear() first, then vsprintf_append(). The capacity of @p out is kept, so a caller which reserved enough
    * before (e.g. a child after fork()) gets the text without an allocation.
    *
    * @param out the string to replace
    * @param format the printf format; nullptr leaves @p out empty
    * @param ap the arguments of @p format; it is only read through copies, the caller still owns it and
    *           calls va_end() on it
    * @return @p out; on an encoding error of vsnprintf() it is empty
    *
    * @note MT-NOTE: vsprintf_assign() is MT safe
    */
   std::string &
   vsprintf_assign(std::string &out, const char *format, va_list ap) __attribute__((format(printf, 2, 0)));

   /** @brief Replace the content of a string with a formatted printf style text
    *
    * The replacement for sge_dstring_sprintf() (CS-3463), e.g. for error texts that replace what the caller
    * passed. clear() keeps the capacity of @p out.
    *
    * @param out the string to replace
    * @param format the printf format; nullptr leaves @p out empty
    * @param ... the arguments of @p format
    * @return @p out; on an encoding error of vsnprintf() it is empty
    *
    * @note MT-NOTE: sprintf_assign() is MT safe
    */
   std::string &
   sprintf_assign(std::string &out, const char *format, ...) __attribute__((format(printf, 2, 3)));

   /** @brief An integer type that append_number() takes: every integral type but bool and the character types */
   template <typename T>
   concept AppendableInteger = std::integral<T> && !std::same_as<std::remove_cv_t<T>, bool> &&
                               !std::same_as<std::remove_cv_t<T>, char> &&
                               !std::same_as<std::remove_cv_t<T>, wchar_t> &&
                               !std::same_as<std::remove_cv_t<T>, char8_t> &&
                               !std::same_as<std::remove_cv_t<T>, char16_t> &&
                               !std::same_as<std::remove_cv_t<T>, char32_t>;

   /** @brief Append the decimal text of an integer to a string
    *
    * Formats with std::to_chars() into a buffer on the stack, so neither a format string nor the locale is
    * involved. Covers uint32_t, uint64_t, int, long, size_t and every other integer type except bool and the
    * character types, which would be ambiguous.
    *
    * @tparam T the integer type
    * @param out the string to append to; its content is kept
    * @param value the number
    * @return @p out
    *
    * @note MT-NOTE: append_number() is MT safe
    */
   template <AppendableInteger T>
   std::string &
   append_number(std::string &out, const T value) {
      // digits10 is one less than the number of digits of the largest value, plus one byte for the sign
      std::array<char, std::numeric_limits<T>::digits10 + 2> buffer;
      const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
      out.append(buffer.data(), result.ptr);
      return out;
   }

   /** @brief Append the shortest text of a double that reads back as the same value
    *
    * This is the output of std::to_chars() without a format, the same as std::format("{}", value). It differs
    * from printf's `%f` and `%g`: 0.1 gives "0.1", 1e20 gives "1e+20", 100.0 gives "100".
    *
    * @param out the string to append to; its content is kept
    * @param value the number; inf and nan give "inf", "-inf", "nan" and, with the sign bit set, "-nan"
    * @return @p out
    *
    * @note MT-NOTE: append_number() is MT safe
    */
   std::string &
   append_number(std::string &out, double value);

   /** @brief Append the text of a double in a given format and precision
    *
    * std::chars_format::fixed with precision 2 gives the same text as `%.2f`, std::chars_format::general the
    * same as `%.<precision>g`, std::chars_format::scientific the same as `%.<precision>e`, all without the
    * locale (the decimal point is always '.').
    *
    * @param out the string to append to; its content is kept
    * @param value the number; inf and nan give "inf", "-inf", "nan" and, with the sign bit set, "-nan"
    * @param format the format
    * @param precision the number of digits as for printf; a negative value is treated as 6 for every format
    *                  (printf does the same for `%f`, `%e` and `%g`, but not for `%a`)
    * @return @p out; unchanged if std::to_chars() fails for another reason than the size
    *
    * @note MT-NOTE: append_number() is MT safe
    */
   std::string &
   append_number(std::string &out, double value, std::chars_format format, int precision);

}
