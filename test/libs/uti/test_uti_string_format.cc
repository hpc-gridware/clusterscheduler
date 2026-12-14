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
 * @brief Unit tests for sprintf_append(), vsprintf_append() and append_number() of `uti/ocs_string_format.h`
 *
 * Every result is compared with the text snprintf() (or sge_dstring_sprintf()) gives for the same format, so
 * the test pins the behaviour of the functions they replace, not an expectation written by hand.
 */

#include <cinttypes>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>

#include "uti/ocs_string_format.h"
#include "uti/sge_dstring.h"
#include "uti/sge_rmon_macros.h"

#include "basis_types.h"

namespace {

   int s_fail = 0;   ///< number of failed checks
   int s_id = 1;     ///< number of the next check

   /** @brief Record the result of one check and print it
    *
    * @param label what the check is about
    * @param ok whether the condition held
    */
   void
   check(const std::string &label, const bool ok) {
      printf("%s [T%02d] %s\n", ok ? "ok   " : "FAIL ", s_id, label.c_str());
      if (!ok) {
         ++s_fail;
      }
      ++s_id;
   }

   /** @brief Check that a string has the expected content, printing both on a mismatch
    *
    * @param label what the check is about
    * @param actual the string to check
    * @param expected the expected content
    */
   void
   check_equal(const std::string &label, const std::string &actual, const std::string &expected) {
      check(label, actual == expected);
      if (actual != expected) {
         printf("      expected (%zu) \"%.200s\"\n      actual   (%zu) \"%.200s\"\n", expected.size(),
                expected.c_str(), actual.size(), actual.c_str());
      }
   }

   /** @brief The text snprintf() gives for a format, the reference for every comparison
    *
    * @param format the printf format
    * @param ... the arguments of @p format
    * @return the formatted text
    */
   std::string
   reference(const char *const format, ...) __attribute__((format(printf, 1, 2)));

   std::string
   reference(const char *const format, ...) {
      va_list ap;
      va_start(ap, format);
      va_list ap_copy;
      va_copy(ap_copy, ap);
      const auto len = std::vsnprintf(nullptr, 0, format, ap_copy);
      va_end(ap_copy);
      std::string text(static_cast<size_t>(len), '\0');
      std::vsnprintf(text.data(), text.size() + 1, format, ap);
      va_end(ap);
      return text;
   }

   /** @brief Call vsprintf_append() twice with the same va_list
    *
    * The second call only gives the same text if the first one left the caller's va_list untouched.
    *
    * @param out the string to append to
    * @param format the printf format
    * @param ... the arguments of @p format
    */
   void
   append_twice(std::string &out, const char *const format, ...) __attribute__((format(printf, 2, 3)));

   void
   append_twice(std::string &out, const char *const format, ...) {
      va_list ap;
      va_start(ap, format);
      ocs::uti::vsprintf_append(out, format, ap);
      ocs::uti::vsprintf_append(out, format, ap);
      va_end(ap);
   }

   /** @brief Empty format, nullptr format and plain formats */
   void
   test_basic() {
      printf("\n--- sprintf_append: basic ---\n");

      std::string s;
      ocs::uti::sprintf_append(s, "%s", "");
      check_equal("empty text into an empty string", s, "");

      ocs::uti::sprintf_append(s, nullptr);
      check_equal("nullptr format appends nothing", s, "");

      ocs::uti::sprintf_append(s, "val=%d", 42);
      check_equal("\"val=%d\" 42", s, "val=42");

      ocs::uti::sprintf_append(s, " %s/%u%%", "x", 7U);
      check_equal("appending keeps the old content", s, "val=42 x/7%");

      s = "keep";
      ocs::uti::sprintf_append(s, nullptr);
      check_equal("nullptr format keeps a non-empty string", s, "keep");

      s.clear();
      check_equal("the return value is the string",
                  ocs::uti::sprintf_append(s, "%s-%d", "a", 1).append("!"), "a-1!");
   }

   /** @brief Texts that just fit into the spare capacity and texts one character longer */
   void
   test_exact_fit() {
      printf("\n--- sprintf_append: exact fit and overflow into the second pass ---\n");

      for (const size_t old_len : {size_t{0}, size_t{1}, size_t{100}}) {
         // a capacity well beyond the minimum of the first pass, so the first pass uses exactly the capacity
         std::string s;
         s.reserve(old_len + 1000);
         s.assign(old_len, 'o');
         const auto capacity = s.capacity();
         const auto fit = capacity - old_len - 1;   // one byte stays for the NUL of vsnprintf()

         const std::string text(fit, 'f');
         ocs::uti::sprintf_append(s, "%s", text.c_str());
         check_equal("after " + std::to_string(old_len) + " characters, " + std::to_string(fit) +
                     " characters fit in one pass", s, std::string(old_len, 'o') + text);
         check("the capacity did not change for a text that fits", s.capacity() == capacity);

         s.assign(old_len, 'o');
         const std::string longer = text + "L";
         ocs::uti::sprintf_append(s, "%s", longer.c_str());
         check_equal("after " + std::to_string(old_len) + " characters, " + std::to_string(fit + 1) +
                     " characters take the second pass", s, std::string(old_len, 'o') + longer);
      }

      // a new string: the first pass goes into the stack buffer of 8192 bytes, the second the exact size
      for (const size_t len : {size_t{15}, size_t{16}, size_t{22}, size_t{23}, size_t{24}, size_t{256},
                               size_t{8191}, size_t{8192}, size_t{8193}}) {
         std::string s;
         const std::string text(len, 'n');
         ocs::uti::sprintf_append(s, "%s", text.c_str());
         check_equal(std::to_string(len) + " characters into a new string", s, text);
      }

      // the spare capacity at the boundary between the stack pass and the direct pass
      for (const size_t spare : {size_t{23}, size_t{24}}) {
         for (const size_t len : {spare - 1, spare, spare + 1}) {
            std::string s;
            s.reserve(1000);
            const auto old_len = s.capacity() - spare;
            s.assign(old_len, 'o');
            const std::string text(len, 's');
            ocs::uti::sprintf_append(s, "%s", text.c_str());
            check_equal(std::to_string(len) + " characters with a spare capacity of " + std::to_string(spare), s,
                        std::string(old_len, 'o') + text);
         }
      }

      // a string that grows in small pieces grows geometrically, it is not reallocated on every call
      std::string grown;
      auto reallocations = 0;
      for (auto i = 0; i < 10000; ++i) {
         const auto capacity = grown.capacity();
         ocs::uti::sprintf_append(grown, "%04d;", i % 10000);
         reallocations += grown.capacity() != capacity ? 1 : 0;
      }
      check("10000 small appends: the text has 50000 characters", grown.size() == 50000);
      check("10000 small appends: at most 40 reallocations (" + std::to_string(reallocations) + ")",
            reallocations <= 40);

      // a short text stays in the small buffer of a new string, nothing goes to the heap
      std::string small;
      const auto sso_capacity = small.capacity();
      ocs::uti::sprintf_append(small, "%d/%s", 7, "ab");
      check_equal("a short text into a new string", small, "7/ab");
      check("a short text into a new string keeps the small buffer", small.capacity() == sso_capacity);
   }

   /** @brief Long texts, many arguments, and a comparison with snprintf() and sge_dstring_sprintf() */
   void
   test_long_and_compare() {
      printf("\n--- sprintf_append: long texts, comparison with snprintf() and sge_dstring_sprintf() ---\n");

      const std::string big(100000, 'b');
      std::string s = "head:";
      ocs::uti::sprintf_append(s, "%s|%d|%s", big.c_str(), -5, big.c_str());
      check_equal("two texts of 100000 characters", s, "head:" + big + "|-5|" + big);

      const uint64_t u64 = std::numeric_limits<uint64_t>::max();
      const uint32_t u32 = 4000000000U;
      const double d = 3.14159;
      const char *const name = "queue@host";

      dstring ds = DSTRING_INIT;
      sge_dstring_sprintf(&ds, "job " sge_u32 " in %-12s at %8.3f, " sge_u64 " bytes, %c%5s%%", u32, name, d, u64,
                          'x', "ab");
      s.clear();
      ocs::uti::sprintf_append(s, "job " sge_u32 " in %-12s at %8.3f, " sge_u64 " bytes, %c%5s%%", u32, name, d, u64,
                               'x', "ab");
      check_equal("the same text as sge_dstring_sprintf()", s, sge_dstring_get_string(&ds));
      check_equal("the same text as snprintf()", s,
                  reference("job " sge_u32 " in %-12s at %8.3f, " sge_u64 " bytes, %c%5s%%", u32, name, d, u64,
                            'x', "ab"));
      sge_dstring_free(&ds);

      // the old content of a string is kept when the new text takes the second pass and the string is moved
      s = "prefix-";
      ocs::uti::sprintf_append(s, "%s", big.c_str());
      check_equal("the old content survives the reallocation of the second pass", s, "prefix-" + big);
   }

   /** @brief The va_list of the caller is only read through copies */
   void
   test_va_list() {
      printf("\n--- vsprintf_append: the caller's va_list stays usable ---\n");

      std::string s;
      append_twice(s, "%s=%d;", "a", 1);
      check_equal("two passes over one va_list, short text", s, "a=1;a=1;");

      const std::string big(5000, 'v');
      s.clear();
      append_twice(s, "%s=%d;", big.c_str(), 2);
      check_equal("two passes over one va_list, each with a second vsnprintf() pass", s,
                  big + "=2;" + big + "=2;");
   }

   /** @brief A string that is reused with clear() keeps its capacity */
   void
   test_reuse() {
      printf("\n--- sprintf_append: reuse with clear() ---\n");

      const std::string text(300, 'r');
      std::string s;
      ocs::uti::sprintf_append(s, "%s %d", text.c_str(), 0);
      const auto capacity = s.capacity();
      auto stable = true;
      auto correct = true;
      for (auto i = 1; i < 1000; ++i) {
         s.clear();
         ocs::uti::sprintf_append(s, "%s %d", text.c_str(), i % 10);
         stable = stable && s.capacity() == capacity;
         correct = correct && s == text + " " + std::to_string(i % 10);
      }
      check("1000 rounds with clear(): every text is right", correct);
      check("1000 rounds with clear(): the capacity never changed", stable);
   }

   /** @brief append_number() for the integer types in use */
   void
   test_append_number_integer() {
      printf("\n--- append_number: integers ---\n");

      std::string s;
      ocs::uti::append_number(s, 0);
      check_equal("int 0", s, "0");

      s = "x=";
      ocs::uti::append_number(s, -1);
      check_equal("int -1 appended", s, "x=-1");

      s.clear();
      ocs::uti::append_number(s, std::numeric_limits<int>::min());
      check_equal("int min", s, reference("%d", std::numeric_limits<int>::min()));

      s.clear();
      ocs::uti::append_number(s, std::numeric_limits<uint32_t>::max());
      check_equal("uint32_t max", s, reference(sge_u32, std::numeric_limits<uint32_t>::max()));

      s.clear();
      ocs::uti::append_number(s, std::numeric_limits<uint64_t>::max());
      check_equal("uint64_t max", s, reference(sge_u64, std::numeric_limits<uint64_t>::max()));

      s.clear();
      ocs::uti::append_number(s, std::numeric_limits<int64_t>::min());
      check_equal("int64_t min", s, reference("%" PRId64, std::numeric_limits<int64_t>::min()));

      s.clear();
      ocs::uti::append_number(s, std::numeric_limits<long>::min());
      check_equal("long min", s, reference("%ld", std::numeric_limits<long>::min()));

      s.clear();
      ocs::uti::append_number(s, std::numeric_limits<size_t>::max());
      check_equal("size_t max", s, reference("%zu", std::numeric_limits<size_t>::max()));

      s.clear();
      ocs::uti::append_number(s, uint8_t{255});
      check_equal("uint8_t 255 is a number, not a character", s, "255");

      s.clear();
      ocs::uti::append_number(ocs::uti::append_number(s, 1).append("/"), 2U);
      check_equal("the return value is the string", s, "1/2");
   }

   /** @brief append_number() for double, shortest form and with a precision */
   void
   test_append_number_double() {
      printf("\n--- append_number: double ---\n");

      const auto shortest = [](const double value) {
         std::string s;
         ocs::uti::append_number(s, value);
         return s;
      };
      check_equal("0.1 shortest", shortest(0.1), "0.1");
      check_equal("100.0 shortest", shortest(100.0), "100");
      check_equal("1e20 shortest", shortest(1e20), "1e+20");
      check_equal("-0.0 shortest", shortest(-0.0), "-0");
      check_equal("inf shortest", shortest(std::numeric_limits<double>::infinity()), "inf");
      check_equal("-inf shortest", shortest(-std::numeric_limits<double>::infinity()), "-inf");
      check_equal("nan shortest", shortest(std::numeric_limits<double>::quiet_NaN()), "nan");
      check_equal("min denormal shortest", shortest(-std::numeric_limits<double>::denorm_min()), "-5e-324");
      check_equal("lowest normal shortest", shortest(-std::numeric_limits<double>::min()),
                  "-2.2250738585072014e-308");

      const auto with_precision = [](const double value, const std::chars_format format, const int precision) {
         std::string s = "#";
         ocs::uti::append_number(s, value, format, precision);
         return s;
      };
      check_equal("3.14159 fixed 2 as %.2f", with_precision(3.14159, std::chars_format::fixed, 2),
                  "#" + reference("%.2f", 3.14159));
      check_equal("3.14159 general 3 as %.3g", with_precision(3.14159, std::chars_format::general, 3),
                  "#" + reference("%.3g", 3.14159));
      check_equal("3.14159 scientific 3 as %.3e", with_precision(3.14159, std::chars_format::scientific, 3),
                  "#" + reference("%.3e", 3.14159));
      check_equal("negative precision is 6, as %f", with_precision(2.5, std::chars_format::fixed, -1),
                  "#" + reference("%f", 2.5));
      check_equal("1e300 fixed 2 needs several passes, as %.2f", with_precision(1e300, std::chars_format::fixed, 2),
                  "#" + reference("%.2f", 1e300));
      check_equal("-max fixed 0, as %.0f", with_precision(-std::numeric_limits<double>::max(),
                                                          std::chars_format::fixed, 0),
                  "#" + reference("%.0f", -std::numeric_limits<double>::max()));
      check_equal("1/3 fixed 100, as %.100f", with_precision(1.0 / 3.0, std::chars_format::fixed, 100),
                  "#" + reference("%.100f", 1.0 / 3.0));
   }


   /** @brief Replace a string through vsprintf_assign(), the va_list form of sprintf_assign()
    *
    * @param out the string to replace
    * @param format the printf format
    * @param ... the arguments of @p format
    * @return nothing
    */
   void
   assign_through_va_list(std::string &out, const char *const format, ...) __attribute__((format(printf, 2, 3)));

   void
   assign_through_va_list(std::string &out, const char *const format, ...) {
      va_list ap;
      va_start(ap, format);
      ocs::uti::vsprintf_assign(out, format, ap);
      va_end(ap);
   }

   /** @brief sprintf_assign() and vsprintf_assign() replace the content, as sge_dstring_sprintf() did (CS-3463)
    *
    * @return nothing
    */
   void
   test_assign() {
      printf("\n--- sprintf_assign / vsprintf_assign: the content is replaced ---\n");

      std::string s = "old text";
      check_equal("sprintf_assign replaces the content", ocs::uti::sprintf_assign(s, "%s=%d", "a", 1), "a=1");
      s = "old text";
      ocs::uti::sprintf_assign(s, nullptr);
      check_equal("nullptr format leaves the string empty", s, "");
      s = "old text";
      ocs::uti::sprintf_assign(s, "%s", "");
      check_equal("an empty result leaves the string empty", s, "");

      const std::string big(10000, 'b');
      s = "old text";
      ocs::uti::sprintf_assign(s, "%s;%d", big.c_str(), 7);
      check_equal("a text longer than the stack pass replaces the content", s, big + ";7");

      s = "old text";
      assign_through_va_list(s, "%s-%u", "x", 42U);
      check_equal("vsprintf_assign replaces the content", s, "x-42");

      dstring ds = DSTRING_INIT;
      sge_dstring_copy_string(&ds, "old text");
      sge_dstring_sprintf(&ds, "job " sge_u32 " in %-12s", 4711U, "all.q");
      s = "old text";
      ocs::uti::sprintf_assign(s, "job " sge_u32 " in %-12s", 4711U, "all.q");
      check_equal("the same text as sge_dstring_sprintf() on a written buffer", s, sge_dstring_get_string(&ds));
      sge_dstring_free(&ds);

      s.reserve(4096);
      const auto capacity = s.capacity();
      ocs::uti::sprintf_assign(s, "%s", std::string(1000, 'c').c_str());
      check("sprintf_assign keeps the reserved capacity", s.capacity() == capacity && s.size() == 1000);
   }
}

/** @brief Run every test
 *
 * @return 0 if every check passed, 1 otherwise
 */
int
main() {
   DENTER_MAIN(TOP_LAYER, "test_uti_string_format");

   test_basic();
   test_exact_fit();
   test_long_and_compare();
   test_va_list();
   test_reuse();
   test_append_number_integer();
   test_append_number_double();
   test_assign();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
