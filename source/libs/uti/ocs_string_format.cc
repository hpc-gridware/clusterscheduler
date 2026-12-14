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
 */

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <system_error>

#include "uti/ocs_string_format.h"

namespace {

   /** @brief Spare capacity from which the first vsnprintf() pass writes directly into the string
    *
    * Below it the first pass goes into a buffer on the stack and the text is appended from there. A pass whose
    * buffer turns out too small is expensive: glibc formats the rest of the text into a small discard buffer
    * piece by piece, measured at about 4.8 us for a text of 2 KB that overflowed a buffer of 128 bytes, against
    * 0.15 us for the whole text when it fits (CS-3463). The value lies above the small buffer of a new
    * std::string (15 characters with libstdc++, 22 with libc++), so a new string always takes the stack pass
    * and keeps a text shorter than its small buffer there, while a reused string takes the direct pass already
    * when it held a text of 16 (libstdc++) or 22 (libc++) characters before. A long text into a string with a
    * spare capacity of 24 bytes or a little more still overflows the direct pass; that is accepted, it happens
    * once per growth of a string, and the second pass leaves the capacity the text needs.
    */
   constexpr size_t MIN_DIRECT = 24;

   /** @brief Size of the stack buffer of the first pass, as large as BUFSIZ of glibc
    *
    * Large enough for every usual message text, so a second pass is rare. A fixed number rather than BUFSIZ,
    * which is 1024 on FreeBSD.
    */
   constexpr size_t STACK_PASS = 8192;

   /** @brief Upper bound of the text of a double without its precision digits
    *
    * The longest text is a fixed format of the largest double: a sign, 309 digits before the point and the
    * point itself. Scientific, general and hex formats are shorter.
    */
   constexpr size_t DOUBLE_TEXT_BOUND = 1 + 309 + 1;

}

namespace ocs::uti {

   std::string &
   vsprintf_append(std::string &out, const char *const format, va_list ap) {
      if (format == nullptr) {
         return out;
      }

      const auto old_size = out.size();
      auto needed = -1;
      va_list ap_copy;

      if (out.capacity() - old_size >= MIN_DIRECT) {
         // First pass directly into the spare capacity. vsnprintf() gets the range [p + old_size, p + n), so its
         // NUL never goes beyond p[n - 1], and a text of n - old_size characters or more shows as too long in
         // the return value.
         const auto first_size = out.capacity();
         va_copy(ap_copy, ap);
         out.resize_and_overwrite(first_size, [&](char *const p, const size_t n) noexcept {
            needed = std::vsnprintf(p + old_size, n - old_size, format, ap_copy);
            if (needed < 0 || static_cast<size_t>(needed) >= n - old_size) {
               // an encoding error, or the text did not fit: keep only the old content
               return old_size;
            }
            return old_size + static_cast<size_t>(needed);
         });
         va_end(ap_copy);

         if (needed < 0 || static_cast<size_t>(needed) < first_size - old_size) {
            return out;
         }
      } else {
         // First pass on the stack, little spare capacity: the copy is cheaper than an overflowing pass
         std::array<char, STACK_PASS> buffer;
         va_copy(ap_copy, ap);
         needed = std::vsnprintf(buffer.data(), buffer.size(), format, ap_copy);
         va_end(ap_copy);

         if (needed < 0) {
            return out;
         }
         if (static_cast<size_t>(needed) < buffer.size()) {
            // One byte more than the text, so that the same text fits into a direct pass when the string is
            // reused, and at least twice the capacity: libc++ reserves exactly what is asked for, a string that
            // grows in small pieces would otherwise be copied on every call.
            const auto total = old_size + static_cast<size_t>(needed);
            if (total >= out.capacity()) {
               out.reserve(std::max(total + 1, 2 * out.capacity()));
            }
            out.append(buffer.data(), static_cast<size_t>(needed));
            return out;
         }
      }

      // Second pass: exactly the size of the text plus its NUL, which again stays inside [p, p + n).
      const auto total = old_size + static_cast<size_t>(needed) + 1;
      va_copy(ap_copy, ap);
      out.resize_and_overwrite(total, [&](char *const p, const size_t n) noexcept {
         // a different length than in the first pass (only possible if the locale changed in between) drops
         // the text rather than keeping a truncated one
         const auto written = std::vsnprintf(p + old_size, n - old_size, format, ap_copy);
         return written == needed ? n - 1 : old_size;
      });
      va_end(ap_copy);

      return out;
   }

   std::string &
   sprintf_append(std::string &out, const char *const format, ...) {
      va_list ap;
      va_start(ap, format);
      vsprintf_append(out, format, ap);
      va_end(ap);
      return out;
   }

   std::string &
   vsprintf_assign(std::string &out, const char *const format, va_list ap) {
      out.clear();
      return vsprintf_append(out, format, ap);
   }

   std::string &
   sprintf_assign(std::string &out, const char *const format, ...) {
      va_list ap;
      va_start(ap, format);
      vsprintf_assign(out, format, ap);
      va_end(ap);
      return out;
   }

   std::string &
   append_number(std::string &out, const double value) {
      // the longest shortest form of a double has 24 characters: "-2.2250738585072014e-308"
      std::array<char, 32> buffer;
      const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
      out.append(buffer.data(), result.ptr);
      return out;
   }

   std::string &
   append_number(std::string &out, const double value, const std::chars_format format, const int precision) {
      const auto digits = precision < 0 ? 6 : precision;
      const auto old_size = out.size();

      // the bound is enough for every format, a second round only happens if a library needs more than that
      for (auto room = DOUBLE_TEXT_BOUND + static_cast<size_t>(digits); ; room *= 2) {
         auto too_large = false;
         out.resize_and_overwrite(old_size + room, [&](char *const p, const size_t n) noexcept {
            const auto result = std::to_chars(p + old_size, p + n, value, format, digits);
            if (result.ec != std::errc{}) {
               too_large = result.ec == std::errc::value_too_large;
               return old_size;
            }
            return static_cast<size_t>(result.ptr - p);
         });
         if (!too_large) {
            return out;
         }
      }
   }

}
