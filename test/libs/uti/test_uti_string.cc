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
 * @brief Unit tests for string in `libs/uti`
 */

#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>
#include <cstdlib>
#include <unistd.h>

#include "sge_io.h"
#include "sge_parse_args.h"
#include "sge_string.h"

// ---------------------------------------------------------------------------
// Test infrastructure
// ---------------------------------------------------------------------------

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `PASS`/`FAIL` with the test's id and label and counts the failure, so
 * a run reports every problem rather than stopping at the first.
 *
 * @param id the test number, printed as `[Tnn]`
 * @param label what the check is about, printed on failure
 * @param expr the condition that must hold
 */
#define CHECK(id, label, expr) \
   do { \
      if (!(expr)) { \
         printf("FAIL  [T%02d] %s\n", (id), (label)); \
         ++s_fail; \
      } else { \
         printf("ok    [T%02d] %s\n", (id), (label)); \
      } \
   } while (0)

// ---------------------------------------------------------------------------
// sge_strlcpy  [T01–T04]
//
// sge_strlcpy() copies at most (size-1) characters from src into dst and
// always NUL-terminates when size > 0.  It returns the length of src.
// ---------------------------------------------------------------------------

static void test_strlcpy() {
   printf("\n--- sge_strlcpy ---\n");
   char buf[10];

   // T01: source shorter than buffer — full content copied, NUL-terminated
   sge_strlcpy(buf, "hello", sizeof(buf));
   CHECK(1, "short src copied verbatim", strcmp(buf, "hello") == 0);

   // T02: source longer than buffer — truncated to (size-1) chars, NUL-terminated
   sge_strlcpy(buf, "12345678901234567890", sizeof(buf));
   CHECK(2, "long src truncated to 9 chars", strlen(buf) == 9);
   CHECK(3, "truncated string is NUL-terminated", buf[9] == '\0');

   // T04: empty source — dst becomes empty string
   sge_strlcpy(buf, "", sizeof(buf));
   CHECK(4, "empty src yields empty dst", strcmp(buf, "") == 0);
}

// ---------------------------------------------------------------------------
// sge_strlcat  [T05–T08]
//
// sge_strlcat() appends src to dst up to (size-1) total characters and always
// NUL-terminates when size > 0.
// ---------------------------------------------------------------------------

static void test_strlcat() {
   printf("\n--- sge_strlcat ---\n");
   char buf[10];

   // T05: concatenation that fits within the buffer
   sge_strlcpy(buf, "1234", sizeof(buf));
   sge_strlcat(buf, "1234", sizeof(buf));
   CHECK(5, "concat within buffer yields '12341234'", strcmp(buf, "12341234") == 0);

   // T06: concatenation that overflows — result is clamped to (size-1) chars
   sge_strlcat(buf, "1234", sizeof(buf));
   CHECK(6, "concat overflow clamped to 9 chars", strcmp(buf, "123412341") == 0);

   // T07: subsequent append when buffer already full — dst unchanged
   sge_strlcat(buf, "1234", sizeof(buf));
   CHECK(7, "append to full buffer leaves dst unchanged", strcmp(buf, "123412341") == 0);

   // T08: append to empty dst
   sge_strlcpy(buf, "", sizeof(buf));
   sge_strlcat(buf, "abc", sizeof(buf));
   CHECK(8, "append to empty dst", strcmp(buf, "abc") == 0);
}

// ---------------------------------------------------------------------------
// sge_str_move_left  [T09–T14]
//
// sge_str_move_left(start, substr) moves the content at *substr leftward so
// that it begins at *start.  Returns start on success, nullptr on invalid args.
//
// Preconditions:
//   - Both pointers must be non-null.
//   - substr must be >= start (substr points into or at the start of the buffer).
// ---------------------------------------------------------------------------

static void test_str_move_left() {
   printf("\n--- sge_str_move_left ---\n");

   // T09: both arguments nullptr — must return nullptr without crashing
   CHECK(9,  "both nullptr → nullptr",   sge_str_move_left(nullptr, nullptr) == nullptr);

   // T10: start non-null, substr nullptr — must return nullptr
   {
      char buf[] = "123 456 789";
      CHECK(10, "substr nullptr → nullptr", sge_str_move_left(buf, nullptr) == nullptr);
   }

   // T11: start nullptr, substr non-null — must return nullptr
   {
      char buf[] = "123 456 789";
      CHECK(11, "start nullptr → nullptr", sge_str_move_left(nullptr, buf) == nullptr);
   }

   // T12: substr points before start — out-of-bounds, must return nullptr
   {
      char buf[] = "123 456 789";
      CHECK(12, "substr < start → nullptr", sge_str_move_left(buf, buf - 5) == nullptr);
   }

   // T13: substr == start — no-op, returns start with buffer unchanged
   {
      char buf[] = "123 456 789";
      const char *result = sge_str_move_left(buf, buf);
      CHECK(13, "substr == start → returns start", result == buf);
      CHECK(14, "substr == start → buffer unchanged", strcmp(buf, "123 456 789") == 0);
   }

   // T14 (second part already used id 14 above; T15 here for the shift case)
}

// helper for the shift scenarios — called with fresh buffers
static void test_str_move_left_shift() {
   printf("\n--- sge_str_move_left (shift) ---\n");

   // T15: shift suffix "456 789" to front — drops "123 " prefix
   {
      char buf[] = "123 456 789";
      const char *result = sge_str_move_left(buf, buf + 4);
      CHECK(15, "shift from offset 4 → returns start", result == buf);
      CHECK(16, "shift from offset 4 → content is '456 789'", strcmp(buf, "456 789") == 0);
   }

   // T16: shift with start not at buffer head — result pointer is start, not buf[0]
   {
      char buf[] = "456 789";   // after prior test; rebuild fresh
      const char *result = sge_str_move_left(buf + 2, buf + 4);
      CHECK(17, "shift mid-buffer → result == buf+2", result == buf + 2);
      CHECK(18, "shift mid-buffer → '789' now at buf+2", strcmp(buf + 2, "789") == 0);
   }
}

// ---------------------------------------------------------------------------
// sge_strlen  [T19–T20]
//
// sge_strlen() is a nullptr-safe wrapper: returns 0 for nullptr instead of
// crashing like plain strlen().
// ---------------------------------------------------------------------------

static void test_strlen() {
   printf("\n--- sge_strlen ---\n");

   // T19: normal string — same result as strlen()
   CHECK(19, "normal string length", sge_strlen("hello") == 5);

   // T20: nullptr — returns 0 safely
   CHECK(20, "nullptr → 0", sge_strlen(nullptr) == 0);
}

// ---------------------------------------------------------------------------
// sge_strnullcmp  [T21–T24]
//
// sge_strnullcmp() is a nullptr-safe strcmp: treats nullptr as less-than any
// non-null string.  Two nullptr arguments compare equal.
// ---------------------------------------------------------------------------

static void test_strnullcmp() {
   printf("\n--- sge_strnullcmp ---\n");

   // T21: both nullptr — equal (returns 0)
   CHECK(21, "nullptr == nullptr", sge_strnullcmp(nullptr, nullptr) == 0);

   // T22: nullptr < non-null string (returns negative)
   CHECK(22, "nullptr < string", sge_strnullcmp(nullptr, "a") < 0);

   // T23: non-null string > nullptr (returns positive)
   CHECK(23, "string > nullptr", sge_strnullcmp("a", nullptr) > 0);

   // T24: two equal non-null strings
   CHECK(24, "equal strings → 0", sge_strnullcmp("abc", "abc") == 0);
}

// ---------------------------------------------------------------------------
// sge_strnullcasecmp  [T25–T26]
//
// Like sge_strnullcmp() but case-insensitive.
// ---------------------------------------------------------------------------

static void test_strnullcasecmp() {
   printf("\n--- sge_strnullcasecmp ---\n");

   // T25: same-case equal strings
   CHECK(25, "same-case equal", sge_strnullcasecmp("abc", "abc") == 0);

   // T26: mixed-case strings that are equal when folded
   CHECK(26, "ABC == abc (case-insensitive)", sge_strnullcasecmp("ABC", "abc") == 0);
}

// ---------------------------------------------------------------------------
// sge_patternnullcmp  [T27–T29]
//
// sge_patternnullcmp() compares a string against a shell-style glob pattern
// (supports '*' and '?').  Returns 0 on match, non-zero on mismatch.
// ---------------------------------------------------------------------------

static void test_patternnullcmp() {
   printf("\n--- sge_patternnullcmp ---\n");

   // T27: exact match with no wildcards
   CHECK(27, "exact match", sge_patternnullcmp("hello", "hello") == 0);

   // T28: '*' wildcard matches any suffix
   CHECK(28, "'hel*' matches 'hello'", sge_patternnullcmp("hello", "hel*") == 0);

   // T29: pattern does not match the string
   CHECK(29, "'world' does not match 'hello'", sge_patternnullcmp("hello", "world") != 0);
}

// ---------------------------------------------------------------------------
// sge_basename  [T30–T33]
//
// sge_basename(str, delim) returns a pointer to the substring following the
// last occurrence of delim in str.  If delim does not appear in str the whole
// string is returned.  Returns nullptr for nullptr input.
// ---------------------------------------------------------------------------

static void test_basename() {
   printf("\n--- sge_basename ---\n");

   // T30: normal path with '/' delimiter
   CHECK(30, "last component of '/a/b/c'", strcmp(sge_basename("/a/b/c", '/'), "c") == 0);

   // T31: delimiter not present — full string returned
   CHECK(31, "no delimiter → whole string", strcmp(sge_basename("nodot", '.'), "nodot") == 0);

   // T32: trailing delimiter — implementation returns nullptr (not an empty string)
   CHECK(32, "trailing '/' → nullptr", sge_basename("path/", '/') == nullptr);

   // T33: nullptr input — returns nullptr
   CHECK(33, "nullptr → nullptr", sge_basename(nullptr, '/') == nullptr);
}

// ---------------------------------------------------------------------------
// sge_strip_blanks  [T34–T36]
//
// sge_strip_blanks() removes ALL space characters from a string in-place
// (including interior spaces — it is NOT a trim operation).
// The function modifies the string in-place and returns void.
// ---------------------------------------------------------------------------

static void test_strip_blanks() {
   printf("\n--- sge_strip_blanks ---\n");

   // T34: leading spaces are removed
   {
      char buf[] = "   hello";
      sge_strip_blanks(buf);
      CHECK(34, "leading spaces removed", strcmp(buf, "hello") == 0);
   }

   // T35: trailing spaces are removed
   {
      char buf[] = "hello   ";
      sge_strip_blanks(buf);
      CHECK(35, "trailing spaces removed", strcmp(buf, "hello") == 0);
   }

   // T36: interior spaces are also removed (not a trim — all spaces go)
   {
      char buf[] = "a b c";
      sge_strip_blanks(buf);
      CHECK(36, "interior spaces removed (all spaces, not trim)", strcmp(buf, "abc") == 0);
   }
}

// ---------------------------------------------------------------------------
// sge_strtoupper / sge_strtolower  [T37–T38]
//
// These functions convert a string in-place and return void.
// ---------------------------------------------------------------------------

static void test_case_convert() {
   printf("\n--- sge_strtoupper / sge_strtolower ---\n");

   // T37: lowercase → uppercase
   {
      char buf[] = "hello";
      sge_strtoupper(buf, strlen(buf));
      CHECK(37, "sge_strtoupper converts to uppercase", strcmp(buf, "HELLO") == 0);
   }

   // T38: uppercase → lowercase
   {
      char buf[] = "HELLO";
      sge_strtolower(buf, strlen(buf));
      CHECK(38, "sge_strtolower converts to lowercase", strcmp(buf, "hello") == 0);
   }
}

// ---------------------------------------------------------------------------
// sge_strisint  [T39–T42]
//
// sge_strisint() returns 1 if every character in str is a digit, 0 otherwise.
// Note: an empty string returns 1 (loop never executes — vacuously true).
// ---------------------------------------------------------------------------

static void test_strisint() {
   printf("\n--- sge_strisint ---\n");

   // T39: pure digit string
   CHECK(39, "digit string is int", sge_strisint("12345") == 1);

   // T40: string with letters — not an integer
   CHECK(40, "alpha string is not int", sge_strisint("abc") == 0);

   // T41: negative number with leading '-' — not an integer (only digits accepted)
   CHECK(41, "negative number not accepted (has '-')", sge_strisint("-1") == 0);

   // T42: empty string — returns 1 (vacuously true; documents current behavior)
   CHECK(42, "empty string returns 1 (vacuously true)", sge_strisint("") == 1);
}

// ---------------------------------------------------------------------------
// sge_has_whitespace  [T43–T45]
//
// sge_has_whitespace() returns true if the string contains any whitespace
// character (space, tab, newline, etc.).
// ---------------------------------------------------------------------------

static void test_has_whitespace() {
   printf("\n--- sge_has_whitespace ---\n");

   // T43: space character
   CHECK(43, "string with space has whitespace", sge_has_whitespace("a b") == true);

   // T44: tab character
   CHECK(44, "string with tab has whitespace", sge_has_whitespace("a\tb") == true);

   // T45: no whitespace
   CHECK(45, "string without whitespace", sge_has_whitespace("abc") == false);
}

// ---------------------------------------------------------------------------
// sge_str_is_number  [T46–T49]
//
// sge_str_is_number() returns true when the string can be parsed as an integer
// or floating-point number.
// ---------------------------------------------------------------------------

static void test_str_is_number() {
   printf("\n--- sge_str_is_number ---\n");

   // T46: plain integer
   CHECK(46, "integer string is a number", sge_str_is_number("42") == true);

   // T47: negative integer
   CHECK(47, "negative integer is a number", sge_str_is_number("-7") == true);

   // T48: decimal number
   CHECK(48, "decimal string is a number", sge_str_is_number("3.14") == true);

   // T49: non-numeric string
   CHECK(49, "alpha string is not a number", sge_str_is_number("abc") == false);
}

/**
 * @brief Tests for sge_replace_substring()  [T50–T53, T84–T86]
 *
 * sge_replace_substring(src, from, to) returns a string with all occurrences
 * of 'from' replaced by 'to', from left to right and without overlap. It
 * returns std::nullopt when an argument is nullptr, 'from' is empty or does
 * not appear in src.
 */
static void test_replace_substring() {
   printf("\n--- sge_replace_substring ---\n");

   // T50: 'from' appears — result is set
   {
      const auto r = sge_replace_substring("hello world", "world", "there");
      CHECK(50, "match → result set", r.has_value());

      // T51: replaced content is correct
      CHECK(51, "replacement content correct", r && *r == "hello there");
   }

   // T52: 'from' does not appear — returns std::nullopt (not the original string)
   {
      const auto r = sge_replace_substring("hello", "xyz", "abc");
      CHECK(52, "no match → nullopt", !r);
   }

   // T53: nullptr src — returns std::nullopt without crashing
   {
      const auto r = sge_replace_substring(nullptr, "x", "y");
      CHECK(53, "nullptr src → nullopt", !r);
   }

   // T84: empty search string — returns std::nullopt (formerly an endless loop)
   {
      const auto r = sge_replace_substring("abc", "", "x");
      CHECK(84, "empty search → nullopt", !r);
   }

   // T85/T86: overlapping occurrences are replaced left to right without overlap; the
   // shorter replacement formerly overran the buffer sized by the overlapping count
   {
      const auto r = sge_replace_substring("aaa", "aa", "");
      CHECK(85, "overlap match → result set", r.has_value());
      CHECK(86, "overlap replaced left to right", r && *r == "a");
   }
}

// ---------------------------------------------------------------------------
// sge_compress_slashes  [T54–T56, T82–T83]
//
// sge_compress_slashes() collapses runs of consecutive '/' characters into a
// single '/' in-place.  A string with no consecutive slashes is unchanged.
// ---------------------------------------------------------------------------

static void test_compress_slashes() {
   printf("\n--- sge_compress_slashes ---\n");

   // T54: a run of two slashes is collapsed to one
   {
      char buf[] = "a//b";
      sge_compress_slashes(buf);
      CHECK(54, "double slash compressed to single", strcmp(buf, "a/b") == 0);
   }

   // T55: a string with no consecutive slashes is unchanged
   {
      char buf[] = "a/b/c";
      sge_compress_slashes(buf);
      CHECK(55, "no consecutive slashes — unchanged", strcmp(buf, "a/b/c") == 0);
   }

   // T56: a run of three slashes is also collapsed to one
   {
      char buf[] = "a///b";
      sge_compress_slashes(buf);
      CHECK(56, "triple slash compressed to single", strcmp(buf, "a/b") == 0);
   }

   // T82: runs in a longer string; the old code appended the string's own tail with an overlapping strcat()
   {
      char buf[] = "//home//user///dir/file//";
      sge_compress_slashes(buf);
      CHECK(82, "runs in a longer string compressed", strcmp(buf, "/home/user/dir/file/") == 0);
   }

   // T83: the old code garbled this one to "/home/ueer" (glibc, x86_64)
   {
      std::string str = "/home//user";
      sge_compress_slashes(str.data());
      CHECK(83, "tail after a run is copied correctly", strcmp(str.c_str(), "/home/user") == 0);
   }
}

// ---------------------------------------------------------------------------
// sge_strip_trailing_blanks  [T57–T59]
//
// sge_strip_trailing_blanks() removes trailing space and tab characters
// in-place.  Only ' ' and '\t' are stripped — it does NOT remove interior or
// leading whitespace (contrast with sge_strip_blanks).
// ---------------------------------------------------------------------------

static void test_strip_white_space_at_eol() {
   printf("\n--- sge_strip_trailing_blanks ---\n");

   // T57: trailing spaces are removed
   {
      char buf[] = "hello   ";
      sge_strip_trailing_blanks(buf);
      CHECK(57, "trailing spaces removed", strcmp(buf, "hello") == 0);
   }

   // T58: trailing tab is removed
   {
      char buf[] = "hello\t\t";
      sge_strip_trailing_blanks(buf);
      CHECK(58, "trailing tabs removed", strcmp(buf, "hello") == 0);
   }

   // T59: leading spaces are NOT touched — only end-of-line whitespace is stripped
   {
      char buf[] = "  hello";
      sge_strip_trailing_blanks(buf);
      CHECK(59, "leading spaces not touched", strcmp(buf, "  hello") == 0);
   }
}

// ---------------------------------------------------------------------------
// sge_strip_slash_at_eol  [T60–T62]
//
// sge_strip_slash_at_eol() removes all trailing '/' characters in-place.
// Note: the implementation does not guard against an empty string, so callers
// must not pass one.
// ---------------------------------------------------------------------------

static void test_strip_slash_at_eol() {
   printf("\n--- sge_strip_slash_at_eol ---\n");

   // T60: single trailing slash removed
   {
      char buf[] = "path/";
      sge_strip_slash_at_eol(buf);
      CHECK(60, "single trailing slash removed", strcmp(buf, "path") == 0);
   }

   // T61: multiple trailing slashes all removed
   {
      char buf[] = "path///";
      sge_strip_slash_at_eol(buf);
      CHECK(61, "multiple trailing slashes removed", strcmp(buf, "path") == 0);
   }

   // T62: no trailing slash — string unchanged
   {
      char buf[] = "path";
      sge_strip_slash_at_eol(buf);
      CHECK(62, "no trailing slash — unchanged", strcmp(buf, "path") == 0);
   }
}

/**
 * @brief Tests for sge_dirname()  [T63–T66]
 *
 * sge_dirname(name, delim) returns a string containing everything before the
 * first occurrence of delim:
 *   - nullptr input → std::nullopt
 *   - string starting with delim → std::nullopt
 *   - no delim in string → copy of entire string
 *   - delim present → copy of prefix
 */
static void test_dirname() {
   printf("\n--- sge_dirname ---\n");

   // T63: normal path — prefix before first '/' is returned
   {
      const auto d = sge_dirname("src/libs/uti", '/');
      CHECK(63, "prefix before first '/' is 'src'", d && *d == "src");
   }

   // T64: no delimiter present — copy of entire string returned
   {
      const auto d = sge_dirname("nodot", '.');
      CHECK(64, "no delimiter → copy of whole string", d && *d == "nodot");
   }

   // T65: string starts with delimiter — returns nullptr
   {
      const auto d = sge_dirname("/absolute/path", '/');
      CHECK(65, "starts with '/' → nullopt", !d);
   }

   // T66: nullptr input — returns nullptr without crashing
   {
      const auto d = sge_dirname(nullptr, '/');
      CHECK(66, "nullptr → nullopt", !d);
   }
}

// ---------------------------------------------------------------------------
// sge_str_reverse  [T67–T70]
//
// sge_str_reverse() reverses a string in-place.  nullptr is a no-op.
// ---------------------------------------------------------------------------

static void test_str_reverse() {
   printf("\n--- sge_str_reverse ---\n");

   // T67: normal string is reversed
   {
      char buf[] = "hello";
      sge_str_reverse(buf);
      CHECK(67, "\"hello\" reversed to \"olleh\"", strcmp(buf, "olleh") == 0);
   }

   // T68: palindrome content is unchanged after reversal
   {
      char buf[] = "abcba";
      sge_str_reverse(buf);
      CHECK(68, "palindrome content unchanged after reverse", strcmp(buf, "abcba") == 0);
   }

   // T69: nullptr — no crash
   {
      sge_str_reverse(nullptr);
      CHECK(69, "nullptr — no crash", true);
   }

   // T70: single character — unchanged
   {
      char buf[] = "x";
      sge_str_reverse(buf);
      CHECK(70, "single char unchanged", strcmp(buf, "x") == 0);
   }
}

/**
 * @brief Tests for ocs_jobname(): the first word before the first ';', without its directories
 */
static void test_jobname() {
   printf("\n--- ocs_jobname ---\n");

   // T75-T78: ';' then ' ' splitting
   CHECK(75, "'cd /home/me/5five; hostname' → 'cd'", ocs_jobname("cd /home/me/5five; hostname") == "cd");
   CHECK(76, "'cat /tmp/5five' → 'cat'", ocs_jobname("cat /tmp/5five") == "cat");
   CHECK(77, "'bla;blub' → 'bla'", ocs_jobname("bla;blub") == "bla");
   CHECK(78, "'a b' → 'a'", ocs_jobname("a b") == "a");

   // T79: no ';'/' ' — basename of the whole string
   CHECK(79, "'/home/me/4Ujob' → '4Ujob'", ocs_jobname("/home/me/4Ujob") == "4Ujob");

   // T80/T81: nullptr / empty → no value
   CHECK(80, "nullptr → no value", !ocs_jobname(nullptr).has_value());
   CHECK(81, "empty string → no value", !ocs_jobname("").has_value());

   // T101-T103: leading separators are skipped, a word ending with '/' and a command without a word give none
   CHECK(101, "';; /bin/sleep 5;x' → 'sleep'", ocs_jobname(";; /bin/sleep 5;x") == "sleep");
   CHECK(102, "'/usr/bin/ arg' → no value", !ocs_jobname("/usr/bin/ arg").has_value());
   CHECK(103, "';;;' and '  ;x' → no value", !ocs_jobname(";;;").has_value() && !ocs_jobname("  ;x").has_value());
}

// ---------------------------------------------------------------------------

/**
 * @brief Tests for string_list()  [T87–T92]
 *
 * string_list() cuts its argument in place and returns the tokens followed by a
 * terminating nullptr, or an empty vector when there is no token.
 */
static void test_string_list() {
   printf("\n--- string_list ---\n");

   // T87: blanks only — no token, empty vector
   {
      char buf[] = "  \t ";
      const std::vector<char *> v = string_list(buf, " \t");
      CHECK(87, "blanks only → empty vector", v.empty());
   }

   // T88–T91: two tokens and the terminating nullptr
   {
      char buf[] = ",a,,b,";
      const std::vector<char *> v = string_list(buf, ",");
      CHECK(88, "two tokens + terminator", v.size() == 3);
      CHECK(89, "first token 'a'", v.size() == 3 && strcmp(v[0], "a") == 0);
      CHECK(90, "second token 'b'", v.size() == 3 && strcmp(v[1], "b") == 0);
      CHECK(91, "terminated by nullptr", v.size() == 3 && v[2] == nullptr);
   }

   // T92: nullptr — empty vector
   {
      CHECK(92, "nullptr → empty vector", string_list(nullptr, ",").empty());
   }
}

/**
 * @brief Tests for sge_parse_args()  [T93–T95]
 *
 * sge_parse_args() splits at whitespace (including '\n'), keeps a quoted
 * section together and drops the quotes; leading whitespace yields an empty
 * first argument.
 */
static void test_parse_args() {
   printf("\n--- sge_parse_args ---\n");

   // T93/T94: leading blank, single and double quotes, newline as separator
   {
      const std::vector<std::string> v = sge_parse_args(" a 'b c'\n\"d\"");
      CHECK(93, "four arguments", v.size() == 4);
      CHECK(94, "arguments '', 'a', 'b c', 'd'",
            v.size() == 4 && v[0].empty() && v[1] == "a" && v[2] == "b c" && v[3] == "d");
   }

   // T95: nullptr — no argument
   {
      CHECK(95, "nullptr → empty vector", sge_parse_args(nullptr).empty());
   }
}

/**
 * @brief Tests for parse_quoted_command_line() and convert_arg_list_to_vector()  [T111–T123]
 *
 * parse_quoted_command_line() splits at whitespace, a single or double quoted
 * section is one argument without its quotes, a quote inside an unquoted word is
 * kept, escapes are not interpreted. An unterminated quote returns 1 (") or 2 (')
 * and keeps the arguments before it. convert_arg_list_to_vector() gives an argv
 * terminated by nullptr that points into the strings.
 */
static void test_parse_quoted_command_line() {
   printf("\n--- parse_quoted_command_line ---\n");

   // T111/T112: quoted sections with the other quote inside, surrounding whitespace
   {
      std::vector<std::string> v;
      const int ret = parse_quoted_command_line("  foo \"bar trala 'hey hu'\"\t'x y' ", v);
      CHECK(111, "quoted: return 0", ret == 0);
      CHECK(112, "quoted: 'foo', 'bar trala 'hey hu'', 'x y'",
            v.size() == 3 && v[0] == "foo" && v[1] == "bar trala 'hey hu'" && v[2] == "x y");
   }

   // T113: a closing quote ends the argument, a quote inside an unquoted word is kept
   {
      std::vector<std::string> v;
      const int ret = parse_quoted_command_line("foo \"bar trala '\"hey hu'", v);
      CHECK(113, "adjacent quote: 'foo', 'bar trala '', 'hey', 'hu''",
            ret == 0 && v.size() == 4 && v[0] == "foo" && v[1] == "bar trala '" && v[2] == "hey" && v[3] == "hu'");
   }

   // T114: escapes are not interpreted
   {
      std::vector<std::string> v;
      const int ret = parse_quoted_command_line(R"("foo \"bar huhu\" trala" hey)", v);
      CHECK(114, "escapes: 'foo \\', 'bar', 'huhu\\\"', 'trala\"', 'hey'",
            ret == 0 && v.size() == 5 && v[0] == "foo \\" && v[1] == "bar" && v[2] == "huhu\\\"" &&
            v[3] == "trala\"" && v[4] == "hey");
   }

   // T115/T116: empty quotes give an empty argument, empty input and whitespace only give none
   {
      std::vector<std::string> v;
      const int ret = parse_quoted_command_line("a '' \"\"", v);
      CHECK(115, "empty quotes: 'a', '', ''", ret == 0 && v.size() == 3 && v[1].empty() && v[2].empty());
      std::vector<std::string> e;
      CHECK(116, "empty, blank and nullptr input: no argument",
            parse_quoted_command_line("", e) == 0 && parse_quoted_command_line(" \t\n", e) == 0 &&
            parse_quoted_command_line(nullptr, e) == 0 && e.empty());
   }

   // T117/T118: an unterminated double quote returns 1, the arguments before it are kept
   {
      std::vector<std::string> v;
      const int ret = parse_quoted_command_line("foo \"bar trala hey hu", v);
      CHECK(117, "unterminated \": return 1", ret == 1);
      CHECK(118, "unterminated \": only 'foo'", v.size() == 1 && v[0] == "foo");
   }

   // T119: an unterminated single quote returns 2
   {
      std::vector<std::string> v;
      const int ret = parse_quoted_command_line("a b 'c", v);
      CHECK(119, "unterminated ': return 2, 'a', 'b'", ret == 2 && v.size() == 2 && v[1] == "b");
   }

   // T120: the arguments are appended to what the vector already holds
   {
      std::vector<std::string> v{"x"};
      parse_quoted_command_line("y", v);
      CHECK(120, "appends", v.size() == 2 && v[0] == "x" && v[1] == "y");
   }

   // T121/T122: argv from the arguments, nullptr terminated, pointing into the strings
   {
      std::vector<std::string> v{"rsh", "-p", "4711"};
      const std::vector<char *> argv = convert_arg_list_to_vector(v);
      CHECK(121, "argv: size 4, last nullptr", argv.size() == 4 && argv[3] == nullptr);
      CHECK(122, "argv: elements point into the strings",
            argv[0] == v[0].data() && argv[2] == v[2].data() && strcmp(argv[1], "-p") == 0);
      std::vector<std::string> none;
      CHECK(123, "argv of no argument: just nullptr",
            convert_arg_list_to_vector(none).size() == 1 && convert_arg_list_to_vector(none)[0] == nullptr);
   }
}

/**
 * @brief Tests for stra_from_str()  [T96–T97]
 *
 * stra_from_str() splits a qstat profile into its words and skips lines that
 * start with '#'.
 */
static void test_stra_from_str() {
   printf("\n--- stra_from_str ---\n");

   // T96: comment lines only — empty vector
   {
      CHECK(96, "comments only → empty vector", stra_from_str("# one\n#two\n", " \n\t").empty());
   }

   // T97: words of two lines, the comment line between them skipped
   {
      const std::vector<std::string> v = stra_from_str("-u a\n# -f\n\t-r\n", " \n\t");
      CHECK(97, "words '-u', 'a', '-r'", v.size() == 3 && v[0] == "-u" && v[1] == "a" && v[2] == "-r");
   }
}

/**
 * @brief Tests for sge_file2string()  [T98–T100]
 *
 * An empty file gives an empty string, a missing file std::nullopt. The file is
 * a temporary one in /tmp, removed again by the test.
 */
static void test_file2string() {
   printf("\n--- sge_file2string ---\n");

   char path[] = "/tmp/test_uti_string_XXXXXX";
   const int fd = mkstemp(path);
   CHECK(98, "temporary file created", fd != -1);
   if (fd == -1) {
      return;
   }
   close(fd);

   // T99: empty file — empty string, not std::nullopt
   {
      const auto content = sge_file2string(path);
      CHECK(99, "empty file → \"\"", content && content->empty());
   }

   unlink(path);

   // T100: missing file — std::nullopt
   {
      CHECK(100, "missing file → nullopt", !sge_file2string(path));
   }
}

/**
 * @brief ocs_argv_join_append() joins as sge_dstring_from_argv() did and appends (CS-3463) [T105-T110]
 *
 * @return nothing
 */
static void test_argv_join_append() {
   const char *argv[] = {"ls", "-l", "/tmp"};
   std::string out;
   CHECK(105, "argv join: plain words separated by one blank",
         ocs_argv_join_append(out, 3, argv, false, false) == "ls -l /tmp");

   const char *argv2[] = {"echo", "hello world", "*.c"};
   out.clear();
   CHECK(106, "argv join: whitespace quoted, pattern not",
         ocs_argv_join_append(out, 3, argv2, true, false) == "echo 'hello world' *.c");
   out.clear();
   CHECK(107, "argv join: pattern quoted, whitespace not",
         ocs_argv_join_append(out, 3, argv2, false, true) == "echo hello world '*.c'");
   out.clear();
   CHECK(108, "argv join: both quoted", ocs_argv_join_append(out, 3, argv2, true, true) == "echo 'hello world' '*.c'");

   out = "x";
   CHECK(109, "argv join: appends to the text already there", ocs_argv_join_append(out, 1, argv, true, true) == "xls");
   out.clear();
   CHECK(110, "argv join: no arguments give an empty text", ocs_argv_join_append(out, 0, argv, true, true).empty());
}

/**
 * @brief ocs_sprintf() formats into a std::string of any length (CS-3409)
 */
static void test_ocs_sprintf() {
   printf("\n--- ocs_sprintf ---\n");

   CHECK(101, "plain format", ocs_sprintf("job %d of %s", 42, "user") == "job 42 of user");
   CHECK(102, "empty result", ocs_sprintf("%s", "").empty());

   // longer than any of the replaced error buffers (10000, 20480 bytes)
   const std::string long_arg(30000, 'x');
   const std::string formatted = ocs_sprintf("<%s>", long_arg.c_str());
   CHECK(104, "a text of 30002 characters is not cut off",
         formatted.size() == 30002 && formatted.front() == '<' && formatted.back() == '>');
}

int main(int /*argc*/, char * /*argv*/[]) {
   test_strlcpy();
   test_strlcat();
   test_str_move_left();
   test_str_move_left_shift();
   test_strlen();
   test_strnullcmp();
   test_strnullcasecmp();
   test_patternnullcmp();
   test_basename();
   test_strip_blanks();
   test_case_convert();
   test_strisint();
   test_has_whitespace();
   test_str_is_number();
   test_replace_substring();
   test_compress_slashes();
   test_strip_white_space_at_eol();
   test_strip_slash_at_eol();
   test_dirname();
   test_str_reverse();
   test_jobname();
   test_string_list();
   test_parse_args();
   test_parse_quoted_command_line();
   test_stra_from_str();
   test_file2string();
   test_ocs_sprintf();
   test_argv_join_append();

   printf("\n%s — %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
