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
 * @brief Module test of ocs::uti::parse_number(), ocs_read_number(), ocs_read_line() and ocs_read_raw_line(), and of
 *        the readers of libs/uti that were moved from fixed-size buffers to them (CS-3409), and of the strict callers
 *        in libs/uti (CS-3464)
 */

#include <climits>
#include <csignal>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <unistd.h>

#include "uti/ocs_parse_number.h"
#include "uti/sge_io.h"
#include "uti/sge_signal.h"
#include "uti/sge_spool.h"

#include "ocs_module_test.h"

namespace {

   /** @brief Longer than every fixed-size line buffer the readers had (the largest was 4 * LINE_MAX) */
   constexpr size_t LONG_LINE = 100000;

   /**
    * @brief A temporary file with the given content, positioned at its start
    * @param content the content
    * @return the file, nullptr if it could not be created; the caller closes it
    */
   FILE *
   file_with(const std::string_view content) {
      FILE *fp = tmpfile();
      if (fp != nullptr) {
         if (fwrite(content.data(), 1, content.size(), fp) != content.size()) {
            fclose(fp);
            return nullptr;
         }
         rewind(fp);
      }
      return fp;
   }

   /**
    * @brief Parse a text as int, starting from a marker value
    * @param text the text
    * @param value receives the result, or keeps the marker -7 if parsing failed
    * @return what parse_number() returned
    */
   bool
   parse_int(const std::string_view text, int &value) {
      value = -7;
      return ocs::uti::parse_number(text, value);
   }

   /** @brief Integers: accepted forms, rejected forms, the value is untouched on an error */
   void
   test_integers() {
      int value = 0;
      CHECK(1, "\"42\" is 42", parse_int("42", value) && value == 42);
      CHECK(2, "\"  42 \\n\" is 42 (whitespace on both ends)", parse_int("  42 \n", value) && value == 42);
      CHECK(3, "\"+42\" is 42", parse_int("+42", value) && value == 42);
      CHECK(4, "\"-42\" is -42", parse_int("-42", value) && value == -42);
      CHECK(5, "\"12abc\" is rejected, the value stays", !parse_int("12abc", value) && value == -7);
      CHECK(6, "\"\" is rejected", !parse_int("", value) && value == -7);
      CHECK(7, "\"   \" is rejected", !parse_int("   ", value) && value == -7);
      CHECK(8, "\"+-5\", \"++5\", \"+ 5\", \"+\" are rejected",
            !parse_int("+-5", value) && !parse_int("++5", value) && !parse_int("+ 5", value) &&
            !parse_int("+", value));
      CHECK(9, "\"4 2\" is rejected", !parse_int("4 2", value));
      CHECK(10, "\"0x10\" is rejected", !parse_int("0x10", value));
      CHECK(11, "INT_MAX is accepted", parse_int(std::to_string(INT_MAX), value) && value == INT_MAX);
      CHECK(12, "INT_MAX + 1 is rejected as out of range",
            !parse_int(std::to_string(static_cast<long long>(INT_MAX) + 1), value) && value == -7);
      CHECK(13, "INT_MIN is accepted", parse_int(std::to_string(INT_MIN), value) && value == INT_MIN);
   }

   /** @brief Unsigned and 64 bit types: a sign is no wrap-around, the limits are kept */
   void
   test_unsigned() {
      uint32_t u32 = 5;
      CHECK(20, "\"-1\" is rejected for an unsigned type", !ocs::uti::parse_number("-1", u32) && u32 == 5);
      CHECK(21, "4294967295 fits uint32_t", ocs::uti::parse_number("4294967295", u32) && u32 == UINT32_MAX);
      CHECK(22, "4294967296 is rejected for uint32_t", !ocs::uti::parse_number("4294967296", u32));
      uint64_t u64 = 0;
      CHECK(23, "18446744073709551615 fits uint64_t",
            ocs::uti::parse_number("18446744073709551615\n", u64) && u64 == UINT64_MAX);
      long long ll = 0;
      CHECK(24, "-9223372036854775808 fits long long",
            ocs::uti::parse_number(" -9223372036854775808", ll) && ll == LLONG_MIN);
   }

   /** @brief Floating point numbers */
   void
   test_double() {
      double d = 0.0;
      CHECK(30, "\"1.5\" is 1.5", ocs::uti::parse_number("1.5", d) && d == 1.5);
      CHECK(31, "\" 0.25 \\n\" is 0.25", ocs::uti::parse_number(" 0.25 \n", d) && d == 0.25);
      CHECK(32, "\"1e3\" is 1000", ocs::uti::parse_number("1e3", d) && d == 1000.0);
      CHECK(33, "\"+2.5\" is 2.5", ocs::uti::parse_number("+2.5", d) && d == 2.5);
      d = 9.0;
      CHECK(34, "\"1.5x\" is rejected, the value stays", !ocs::uti::parse_number("1.5x", d) && d == 9.0);
      CHECK(35, "\"1e99999\" is rejected as out of range", !ocs::uti::parse_number("1e99999", d) && d == 9.0);
      CHECK(36, "\"+ 1\" and \"\" are rejected", !ocs::uti::parse_number("+ 1", d) && !ocs::uti::parse_number("", d));
      // CS-3423: strtold() reads 1e999 as a finite long double, the cast to double gave inf
      CHECK(37, "\"1e999\" is rejected for a double, the value stays", !ocs::uti::parse_number("1e999", d) && d == 9.0);
      float f = 1.0f;
      CHECK(38, "\"1e39\" is rejected for a float, \"1e38\" is read",
            !ocs::uti::parse_number("1e39", f) && f == 1.0f && ocs::uti::parse_number("1e38", f) && f > 9e37f);
   }

   /** @brief What parse_number() should give for one text and one NonFinite value */
   enum class Expect {
      Rejected,   ///< false, the value stays
      Nan,        ///< true, a nan
      PlusInf,    ///< true, +inf
      MinusInf,   ///< true, -inf
      Number      ///< true, the expected finite number
   };

   /**
    * @brief Parse one text with each NonFinite value and compare with the expectations (CS-3438)
    *
    * @tparam T double or float
    * @param text the text
    * @param reject the expectation with NonFinite::Reject
    * @param allow_infinity the expectation with NonFinite::AllowInfinity
    * @param allow_all the expectation with NonFinite::AllowAll
    * @param number the value expected for Expect::Number
    * @return true if all three results are as expected
    */
   template<typename T>
   bool
   non_finite_case(const char *text, const Expect reject, const Expect allow_infinity, const Expect allow_all,
                   const T number = T{0}) {
      const std::pair<ocs::uti::NonFinite, Expect> cases[] = {{ocs::uti::NonFinite::Reject, reject},
                                                              {ocs::uti::NonFinite::AllowInfinity, allow_infinity},
                                                              {ocs::uti::NonFinite::AllowAll, allow_all}};
      bool ok = true;
      for (const auto &[non_finite, expect] : cases) {
         constexpr T untouched = T{42};
         T value = untouched;
         const bool parsed = ocs::uti::parse_number(text, value, non_finite);
         switch (expect) {
            case Expect::Rejected:
               ok = ok && !parsed && value == untouched;
               break;
            case Expect::Nan:
               ok = ok && parsed && std::isnan(value);
               break;
            case Expect::PlusInf:
               ok = ok && parsed && std::isinf(value) && value > 0;
               break;
            case Expect::MinusInf:
               ok = ok && parsed && std::isinf(value) && value < 0;
               break;
            case Expect::Number:
               ok = ok && parsed && value == number;
               break;
         }
      }
      return ok;
   }

   /**
    * @brief nan, inf, overflow and underflow for one floating point type with every NonFinite value (CS-3438)
    *
    * @tparam T double or float
    * @param first the number of the first CHECK; ten numbers are used
    * @param type the name of the type for the messages
    */
   template<typename T>
   void
   test_non_finite_of(const int first, const std::string &type) {
      using E = Expect;
      const auto msg = [&type](const char *text) { return std::string(text) + " for " + type; };
      CHECK(first, msg("\"nan\" only with AllowAll").c_str(),
            non_finite_case<T>("nan", E::Rejected, E::Rejected, E::Nan));
      CHECK(first + 1, msg("\"NaN\" only with AllowAll").c_str(),
            non_finite_case<T>("NaN", E::Rejected, E::Rejected, E::Nan));
      CHECK(first + 2, msg("\"inf\" with AllowInfinity and AllowAll").c_str(),
            non_finite_case<T>("inf", E::Rejected, E::PlusInf, E::PlusInf));
      CHECK(first + 3, msg("\"-inf\" with AllowInfinity and AllowAll").c_str(),
            non_finite_case<T>("-inf", E::Rejected, E::MinusInf, E::MinusInf));
      CHECK(first + 4, msg("\"infinity\" with AllowInfinity and AllowAll").c_str(),
            non_finite_case<T>("infinity", E::Rejected, E::PlusInf, E::PlusInf));
      CHECK(first + 5, msg("\"1e999\" is beyond the range, always rejected").c_str(),
            non_finite_case<T>("1e999", E::Rejected, E::Rejected, E::Rejected));
      CHECK(first + 6, msg("\"-1e999\" is beyond the range, always rejected").c_str(),
            non_finite_case<T>("-1e999", E::Rejected, E::Rejected, E::Rejected));
      CHECK(first + 7, msg("\"1e-5000\" underflows to 0, always accepted").c_str(),
            non_finite_case<T>("1e-5000", E::Number, E::Number, E::Number, T{0}));
      if constexpr (std::is_same_v<T, float>) {
         CHECK(first + 8, msg("\"1e308\" is beyond the range of float, always rejected").c_str(),
               non_finite_case<T>("1e308", E::Rejected, E::Rejected, E::Rejected));
      } else {
         CHECK(first + 8, msg("\"1e308\" is read").c_str(),
               non_finite_case<T>("1e308", E::Number, E::Number, E::Number, static_cast<T>(1e308)));
      }
      CHECK(first + 9, msg("\"0x1p3\" is hexadecimal floating point 8, always accepted").c_str(),
            non_finite_case<T>("0x1p3", E::Number, E::Number, E::Number, T{8}));
   }

   /** @brief nan, inf, overflow and underflow for double and float (CS-3438) */
   void
   test_non_finite() {
      test_non_finite_of<double>(80, "double");
      test_non_finite_of<float>(90, "float");
      // the default of parse_numbers() and ocs_read_number() is Reject as well
      double a = 1.0;
      double b = 2.0;
      CHECK(100, "parse_numbers() rejects \"inf\" by default and takes it with AllowInfinity",
            !ocs::uti::parse_numbers("1 inf", a, b) && b == 2.0 &&
            ocs::uti::parse_numbers("1 inf", ocs::uti::NonFinite::AllowInfinity, a, b) && std::isinf(b));
   }

   /** @brief parse_numbers(): a fixed count of whitespace-separated numbers, each one strict (CS-3423) */
   void
   test_numbers() {
      int a = 1;
      unsigned long b = 2;
      CHECK(70, "\" 12  34 \" gives 12 and 34", ocs::uti::parse_numbers(" 12  34 ", a, b) && a == 12 && b == 34);
      a = 1;
      b = 2;
      CHECK(71, "a missing number is an error, no value changes",
            !ocs::uti::parse_numbers("12", a, b) && a == 1 && b == 2);
      CHECK(72, "an additional number is an error (sscanf() ignored it)",
            !ocs::uti::parse_numbers("12 34 56", a, b) && a == 1 && b == 2);
      CHECK(73, "trailing text on the last number is an error", !ocs::uti::parse_numbers("12 34x", a, b) && a == 1);
      CHECK(74, "trailing text on the first number is an error", !ocs::uti::parse_numbers("12x 34", a, b) && b == 2);
      CHECK(75, "an overflow of one number is an error",
            !ocs::uti::parse_numbers("2147483648 1", a, b) && a == 1 && b == 2);
      std::string_view text = "  7 rest";
      CHECK(76, "parse_next_number() takes the first word and leaves the rest",
            ocs::uti::parse_next_number(text, a) && a == 7 && text == " rest");
   }

   /** @brief ocs_read_number(): empty lines in front are skipped, the line can be long, trailing text is an error */
   void
   test_read_number() {
      int value = 0;
      FILE *fp = file_with("\n\n   123\n456\n");
      CHECK(40, "empty lines and blanks in front of the number are skipped",
            fp != nullptr && ocs_read_number(fp, value) && value == 123);
      if (fp != nullptr) {
         fclose(fp);
      }

      fp = file_with("77" + std::string(LONG_LINE, ' ') + "\n");
      value = 0;
      CHECK(41, "a number followed by a line longer than any old buffer is read",
            fp != nullptr && ocs_read_number(fp, value) && value == 77);
      if (fp != nullptr) {
         fclose(fp);
      }

      fp = file_with("123 456\n");
      value = 5;
      CHECK(42, "text after the number is an error (fscanf(\"%d\") ignored it)",
            fp != nullptr && !ocs_read_number(fp, value) && value == 5);
      if (fp != nullptr) {
         fclose(fp);
      }

      fp = file_with("");
      CHECK(43, "an empty file has no number", fp != nullptr && !ocs_read_number(fp, value) && value == 5);
      if (fp != nullptr) {
         fclose(fp);
      }

      uint32_t u32 = 0;
      fp = file_with("4294967295");
      CHECK(44, "a number without a newline at the end of the file is read",
            fp != nullptr && ocs_read_number(fp, u32) && u32 == UINT32_MAX);
      if (fp != nullptr) {
         fclose(fp);
      }
   }

   /** @brief ocs_read_line() and ocs_read_raw_line() over the same content */
   void
   test_read_lines() {
      const std::string long_line(LONG_LINE, 'x');
      const std::string content = "first\n\n  indented  \n" + long_line + "\nlast";

      FILE *fp = file_with(content);
      std::string line;
      bool ok = fp != nullptr;
      ok = ok && ocs_read_raw_line(fp, line) && line == "first";
      ok = ok && ocs_read_raw_line(fp, line) && line.empty();
      CHECK(50, "ocs_read_raw_line() returns an empty line as an empty string", ok);
      ok = ok && ocs_read_raw_line(fp, line) && line == "  indented  ";
      CHECK(51, "ocs_read_raw_line() keeps leading and trailing blanks", ok);
      ok = ok && ocs_read_raw_line(fp, line) && line == long_line;
      CHECK(52, "ocs_read_raw_line() reads a line of 100000 characters in one piece", ok);
      ok = ok && ocs_read_raw_line(fp, line) && line == "last";
      CHECK(53, "ocs_read_raw_line() returns the last line without a newline", ok);
      ok = ok && !ocs_read_raw_line(fp, line) && line == "last";
      CHECK(54, "ocs_read_raw_line() returns false at the end, the line is unchanged", ok);
      if (fp != nullptr) {
         fclose(fp);
      }

      fp = file_with(content);
      ok = fp != nullptr;
      ok = ok && ocs_read_line(fp, line) && line == "first";
      ok = ok && ocs_read_line(fp, line) && line == "indented  ";
      CHECK(55, "ocs_read_line() skips the empty line and the leading blanks", ok);
      ok = ok && ocs_read_line(fp, line) && line == long_line;
      CHECK(56, "ocs_read_line() reads a line of 100000 characters in one piece", ok);
      ok = ok && ocs_read_line(fp, line) && line == "last" && !ocs_read_line(fp, line);
      CHECK(57, "ocs_read_line() returns the last line, then false", ok);
      if (fp != nullptr) {
         fclose(fp);
      }

      fp = file_with("");
      line = "unchanged";
      CHECK(58, "both readers return false on an empty stream",
            fp != nullptr && !ocs_read_raw_line(fp, line) && !ocs_read_line(fp, line) && line == "unchanged");
      if (fp != nullptr) {
         fclose(fp);
      }
   }

   /**
    * @brief A temporary file with a name, removed when the object goes
    */
   class NamedFile {
   public:
      /**
       * @brief Create the file with the given content
       * @param content the content
       */
      explicit NamedFile(const std::string_view content) {
         char name[] = "/tmp/test_uti_parse_number.XXXXXX";
         const int fd = mkstemp(name);
         if (fd >= 0) {
            ok_ = write(fd, content.data(), content.size()) == static_cast<ssize_t>(content.size());
            close(fd);
            name_ = name;
         }
      }

      /** @brief Remove the file */
      ~NamedFile() {
         if (!name_.empty()) {
            unlink(name_.c_str());
         }
      }

      NamedFile(const NamedFile &) = delete;
      NamedFile &operator=(const NamedFile &) = delete;

      /**
       * @brief The name of the file
       * @return the name, empty if the file could not be created
       */
      [[nodiscard]] const char *name() const {
         return name_.c_str();
      }

      /**
       * @brief Whether the file was written completely
       * @return true if it was
       */
      [[nodiscard]] bool ok() const {
         return ok_;
      }

   private:
      std::string name_; ///< the file name
      bool ok_{false};   ///< the content was written
   };

   /** @brief sge_readpid() and sge_get_confval_array() read lines of any length (CS-3409) */
   void
   test_uti_readers() {
      {
         const NamedFile pid_file("\n   4711 trailing words are ignored\n");
         CHECK(60, "sge_readpid() reads the pid after an empty line and blanks, words after it are ignored",
               pid_file.ok() && sge_readpid(pid_file.name()) == 4711);
      }
      {
         const NamedFile pid_file("4711" + std::string(LONG_LINE, ' ') + "\n");
         CHECK(61, "sge_readpid() reads the pid of a line longer than its old buffer of 512 bytes",
               pid_file.ok() && sge_readpid(pid_file.name()) == 4711);
      }
      {
         const NamedFile pid_file("123abc\n");
         CHECK(62, "sge_readpid() gives 0 for a word that is not only digits", pid_file.ok() &&
               sge_readpid(pid_file.name()) == 0);
      }
      {
         // the first line is longer than the 4096 bytes of the old buffer; its tail must not become a line of
         // its own that sets spooling_params
         const std::string filler(4096 - std::strlen("comment_key "), 'x');
         const NamedFile conf("comment_key " + filler + "spooling_params fake\n"
                              "\n  # comment\n"
                              "qmaster_spool_dir   /a/b\n"
                              "spooling_params host=a port=5 \n"
                              "long_value " + std::string(LONG_LINE, 'v') + "\n");
         bootstrap_entry_t names[] = {{"qmaster_spool_dir", true}, {"spooling_params", true},
                                      {"long_value", true}};
         auto values = std::make_unique<char[][4097]>(3);
         const int missing = sge_get_confval_array(conf.name(), 3, 3, names, values.get(), nullptr);
         CHECK(63, "sge_get_confval_array() finds every key", conf.ok() && missing == 0);
         CHECK(64, "the tail of a long line is no line of its own",
               std::strcmp(values[1], "host=a port=5") == 0);
         CHECK(65, "qmaster_spool_dir is read after an empty line and an indented comment",
               std::strcmp(values[0], "/a/b") == 0);
         CHECK(66, "a value longer than the value buffer is cut to 4096 bytes",
               std::strlen(values[2]) == 4096 && values[2][0] == 'v');
      }
   }

   /** @brief Strict callers in libs/uti (CS-3464): the spool layout variables and the signal numbers */
   void
   test_uti_callers() {
      CHECK(110, "SGE_MAX_TASKS_PER_DIRECTORY unset gives the default",
            ocs_spool_tasks_from_env("SGE_MAX_TASKS_PER_DIRECTORY", nullptr, 4096) == 4096);
      CHECK(111, "\"100\" gives 100", ocs_spool_tasks_from_env("SGE_MAX_TASKS_PER_DIRECTORY", "100", 4096) == 100);
      CHECK(112, "\"12x\" gives the default, not 12",
            ocs_spool_tasks_from_env("SGE_MAX_TASKS_PER_DIRECTORY", "12x", 4096) == 4096);
      CHECK(113, "\"-5\" gives the default, not 4294967291",
            ocs_spool_tasks_from_env("SGE_MAX_TASKS_PER_DIRECTORY", "-5", 4096) == 4096);
      CHECK(114, "\"0\" gives the default", ocs_spool_tasks_from_env("SGE_MAX_TASKS_PER_FILE", "0", 1) == 1);
      CHECK(115, "\"abc\" gives the default", ocs_spool_tasks_from_env("SGE_MAX_TASKS_PER_FILE", "abc", 1) == 1);
      CHECK(116, "\"4294967296\" gives the default",
            ocs_spool_tasks_from_env("SGE_MAX_TASKS_PER_FILE", "4294967296", 1) == 1);

      const std::string sigint = std::to_string(SIGINT);
      const std::string sigint_beyond_32_bit = std::to_string(4294967296ULL + SIGINT);
      CHECK(117, "sge_str2signal(): the number of SIGINT is SGE_SIGINT", sge_str2signal(sigint.c_str()) == SGE_SIGINT);
      CHECK(118, "sge_str2signal(): the name INT is SGE_SIGINT", sge_str2signal("int") == SGE_SIGINT);
      CHECK(119, "sge_str2signal(): SIGINT + 2^32 is no signal",
            sge_str2signal(sigint_beyond_32_bit.c_str()) == static_cast<uint32_t>(-1));
      CHECK(120, "sge_str2signal(): \"\" is no signal", sge_str2signal("") == static_cast<uint32_t>(-1));
      CHECK(121, "sge_str2signal(): \"0\" is no signal", sge_str2signal("0") == static_cast<uint32_t>(-1));
      CHECK(122, "sge_sys_str2signal(): the number of SIGINT is SIGINT",
            sge_sys_str2signal(sigint.c_str()) == static_cast<uint32_t>(SIGINT));
      CHECK(123, "sge_sys_str2signal(): the name KILL is SIGKILL",
            sge_sys_str2signal("KILL") == static_cast<uint32_t>(SIGKILL));
      CHECK(124, "sge_sys_str2signal(): SIGINT + 2^32 is unknown",
            sge_sys_str2signal(sigint_beyond_32_bit.c_str()) == SIGUNKNOWN);
      CHECK(125, "sge_sys_str2signal(): \"2x\" is unknown", sge_sys_str2signal("2x") == SIGUNKNOWN);
   }

}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"PNUM-01", "integers (CS-3409)",
       "parse_number() accepts exactly one integer with optional whitespace and '+', and nothing else",
       {"parse valid and invalid texts as int", "parse the limits of int and one past them"},
       "valid texts give their value, every other text is rejected and leaves the value unchanged",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}, test_integers},
      {"PNUM-02", "unsigned and 64 bit integers (CS-3409)",
       "a '-' is rejected for an unsigned type, the limits of 32 and 64 bit types are kept",
       {"parse -1, UINT32_MAX and UINT32_MAX + 1 as uint32_t", "parse UINT64_MAX and LLONG_MIN"},
       "-1 and the overflow are rejected, the limits are read exactly",
       {}, {20, 21, 22, 23, 24}, test_unsigned},
      {"PNUM-03", "floating point numbers (CS-3409)",
       "parse_number() reads a double strictly",
       {"parse valid doubles", "parse a double with trailing text, an overflow, an empty text",
        "parse a value beyond the range of double and of float (CS-3423)"},
       "valid texts give their value, the others are rejected and leave the value unchanged",
       {}, {30, 31, 32, 33, 34, 35, 36, 37, 38}, test_double},
      {"PNUM-04", "one-value files (CS-3409)",
       "ocs_read_number() reads the number of the first non-empty line, of any length, strictly",
       {"read a file with empty lines in front", "read a number followed by 100000 blanks",
        "read a line with two numbers", "read an empty file", "read a number without a newline"},
       "the number is read in the good cases, the other cases are errors that leave the value unchanged",
       {}, {40, 41, 42, 43, 44}, test_read_number},
      {"PNUM-05", "line readers (CS-3409)",
       "ocs_read_raw_line() returns every line unchanged, ocs_read_line() skips empty lines and leading blanks, "
       "both read lines of any length",
       {"read a file with an empty line, an indented line, a line of 100000 characters and a last line "
        "without a newline, with both readers"},
       "each reader returns the lines its contract promises and false at the end",
       {}, {50, 51, 52, 53, 54, 55, 56, 57, 58}, test_read_lines},
      {"PNUM-06", "readers of libs/uti (CS-3409)",
       "sge_readpid() and sge_get_confval_array() read lines longer than their former fixed-size buffers",
       {"read pid files with an empty line, a long line and a word that is no number",
        "read a bootstrap-like file with a line longer than 4096 bytes, a comment and a long value"},
       "the pids and values are the ones of the lines, the tail of a long line is no line of its own",
       {}, {60, 61, 62, 63, 64, 65, 66}, test_uti_readers},
      {"PNUM-07", "several numbers in one text (CS-3423)",
       "parse_numbers() reads exactly one strict number per value, parse_next_number() reads one word",
       {"parse two numbers, one, three, with trailing text, with an overflow", "take the first word of a text"},
       "the good case gives both values, every other case is an error that changes no value",
       {}, {70, 71, 72, 73, 74, 75, 76}, test_numbers},
      {"PNUM-08", "nan, inf, overflow and underflow (CS-3438)",
       "a floating point parse rejects nan and inf unless NonFinite allows them, an underflow gives 0, a value "
       "beyond the range of the type is rejected",
       {"parse nan, NaN, inf, -inf, infinity, 1e999, -1e999, 1e-5000, 1e308 and 0x1p3 as double and as float "
        "with Reject, AllowInfinity and AllowAll", "parse two numbers with inf with and without AllowInfinity"},
       "nan only with AllowAll, inf with AllowInfinity and AllowAll, 1e-5000 is 0, out of range is rejected",
       {}, {80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 95, 96, 97, 98, 99, 100}, test_non_finite},
      {"PNUM-09", "strict callers in libs/uti (CS-3464)",
       "the spool layout variables give their default for every value that is no number greater than 0, a signal "
       "number beyond its range is no signal",
       {"read SGE_MAX_TASKS_PER_DIRECTORY and SGE_MAX_TASKS_PER_FILE values with a rest, a sign, 0 and an overflow",
        "map signal names and numbers, one beyond 32 bit, \"\", \"0\" and \"2x\""},
       "valid values are taken, every other value gives the default or no signal",
       {}, {110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125}, test_uti_callers},
   });
}
