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
 * @brief Unit tests for ulong in `libs/sgeobj`
 */

#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "basis_types.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "sgeobj/sge_ulong.h"
#include "tom/ocs_Element.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"

/**
 * @brief Return the text of the first answer-list element.
 * @param[in] answer_list answer list to inspect (may be nullptr/empty)
 * @return the first answer's text, or "" if the list is empty or has no text
 */
static const char *
first_answer_text(const ocs::tom::ConstList<ocs::tom::AN> answer_list) {
   const auto aep = answer_list.front();
   const char *text = aep ? aep.get<AN_text>() : nullptr;
   return (text != nullptr) ? text : "";
}

// ---------------------------------------------------------------------------

/**
 * @brief Regression tests for ulong_parse_date_time_from_string() [T01–T08].
 *
 * ulong_parse_date_time_from_string() parses an attacker-controlled
 * [[CC]YY]MMDDhhmm[.SS] date/time string (qsub/qalter -a, qacct -b/-e, DRMAA)
 * into seconds since the epoch. The string is no longer copied: its length is
 * checked against OCS_DATE_TIME_MAX_LENGTH (= 2048), and an input of that many
 * bytes or more is rejected by the length guard. Since CS-3559 the constant
 * replaces the size of the stack buffer the string was copied into before, and
 * the guard keeps the limit that buffer set.
 *
 * SECURITY REGRESSION (CS-2349, MEDIUM-SGEOBJ-001, CWE-193/CWE-787): the length
 * guard used to be 'strlen(string) > OCS_DATE_TIME_MAX_LENGTH', which let a string of
 * length exactly 2048 through, after which strcpy() wrote 2049 bytes (data + NUL)
 * into the 2048-byte buffer — a one-byte out-of-bounds stack write. CS-2349
 * changed it to 'strlen(string) >= OCS_DATE_TIME_MAX_LENGTH', the check that is
 * still made today.
 *
 * The boundary has a clean behavioural discriminator: an input of exactly 2048
 * bytes is rejected by the length guard ("Starttime ... exceeds maximum"), whereas
 * the old code passed the guard and only later rejected the value as a malformed
 * date ("Invalid format of date/hour-minute field"). T03 therefore keeps the
 * limit at OCS_DATE_TIME_MAX_LENGTH and the guard in front of the format check.
 *
 * @return nothing; CHECK records the results
 */
static void
test_parse_date_time() {
   const size_t cap = OCS_DATE_TIME_MAX_LENGTH; // 2048

   // T01: a well-formed MMDDhhmm value parses successfully.
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      uint32_t t = 0;
      bool ok = ulong_parse_date_time_from_string(&t, &al, "06151200");
      CHECK(1, "valid MMDDhhmm date accepted", ok);
      al.reset();
   }

   // T02: RED->GREEN. An input of exactly OCS_DATE_TIME_MAX_LENGTH bytes must be
   //      rejected by the length guard, before the format check. With the
   //      off-by-one of CS-2349 it passed the guard.
   {
      std::string s(cap, '9'); // exactly 2048 chars
      ocs::tom::ListPtr<ocs::tom::AN> al;
      uint32_t t = 0;
      bool ok = ulong_parse_date_time_from_string(&t, &al, s.c_str());
      const char *msg = first_answer_text(al);
      CHECK(2, "len==OCS_DATE_TIME_MAX_LENGTH rejected (no overflow)", !ok);
      CHECK(3, "len==OCS_DATE_TIME_MAX_LENGTH rejected by length guard, not format check",
            strstr(msg, "exceeds maximum") != nullptr);
      al.reset();
   }

   // T04: an over-long input (OCS_DATE_TIME_MAX_LENGTH+1) is likewise rejected by the guard.
   {
      std::string s(cap + 1, '9');
      ocs::tom::ListPtr<ocs::tom::AN> al;
      uint32_t t = 0;
      bool ok = ulong_parse_date_time_from_string(&t, &al, s.c_str());
      const char *msg = first_answer_text(al);
      CHECK(4, "len>OCS_DATE_TIME_MAX_LENGTH rejected", !ok);
      CHECK(5, "len>OCS_DATE_TIME_MAX_LENGTH rejected by length guard",
            strstr(msg, "exceeds maximum") != nullptr);
      al.reset();
   }

   // T06: a string just under the limit (OCS_DATE_TIME_MAX_LENGTH-1) must NOT be
   //      treated as "too long" — it passes the length guard and proceeds to
   //      the format check (which rejects it as a malformed date). Guards
   //      against over-tightening the bound.
   {
      std::string s(cap - 1, '9');
      ocs::tom::ListPtr<ocs::tom::AN> al;
      uint32_t t = 0;
      bool ok = ulong_parse_date_time_from_string(&t, &al, s.c_str());
      const char *msg = first_answer_text(al);
      CHECK(6, "len==OCS_DATE_TIME_MAX_LENGTH-1 not rejected as too long", !ok);
      CHECK(7, "len==OCS_DATE_TIME_MAX_LENGTH-1 reaches format check, not length guard",
            strstr(msg, "exceeds maximum") == nullptr);
      al.reset();
   }

   // T08: NULL and empty input are rejected without crashing.
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      uint32_t t = 0;
      bool ok_null = ulong_parse_date_time_from_string(&t, &al, nullptr);
      bool ok_empty = ulong_parse_date_time_from_string(&t, &al, "");
      CHECK(8, "NULL and empty input rejected", !ok_null && !ok_empty);
      al.reset();
   }
}

// ---------------------------------------------------------------------------

/**
 * @brief Priority and binding amount reject a value that is not a number [T09–T20] (CS-3143)
 *
 * ulong_parse_priority() and ulong_parse_binding_amount() compared the end pointer of strtol() with the
 * address of the output variable instead of with the input, so a text without digits parsed as 0 and
 * `qsub -p abc` was accepted with priority 0. Trailing characters were accepted as well.
 *
 * @return nothing; CHECK records the results
 */
static void
test_parse_priority_and_binding_amount() {
   /**
    * @brief Parse a priority
    * @param text the text
    * @param value receives the parsed value
    * @return true when it was accepted without an error answer, false when it was rejected with one
    */
   auto priority = [](const char *text, int &value) {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      const bool ok = ulong_parse_priority(&al, &value, text);
      return ok && al == nullptr;
   };
   /**
    * @brief Parse a binding amount
    * @param text the text
    * @param value receives the parsed value
    * @return true when it was accepted without an error answer, false otherwise
    */
   auto amount = [](const char *text, int &value) {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      const bool ok = ulong_parse_binding_amount(&al, &value, text);
      return ok && al == nullptr;
   };

   int value = 99;
   CHECK(9, "priority 10 is accepted", priority("10", value) && value == 10);
   CHECK(10, "priority -1023 is accepted", priority("-1023", value) && value == -1023);
   CHECK(11, "priority 0 is accepted", priority("0", value) && value == 0);
   CHECK(12, "priority abc is rejected", !priority("abc", value));
   CHECK(13, "an empty priority is rejected", !priority("", value));
   CHECK(14, "priority 10abc is rejected", !priority("10abc", value));
   CHECK(15, "priority 1025 is rejected", !priority("1025", value));

   CHECK(16, "binding amount 4 is accepted", amount("4", value) && value == 4);
   CHECK(17, "binding amount abc is rejected", !amount("abc", value));
   CHECK(18, "an empty binding amount is rejected", !amount("", value));
   CHECK(19, "binding amount 4x is rejected", !amount("4x", value));
   CHECK(20, "binding amount -1 is rejected", !amount("-1", value));
}

// ---------------------------------------------------------------------------

/**
 * @brief Priority and binding amount reject a number that does not fit into an int [T21–T26] (CS-3143)
 *
 * Both parsers stored the result of strtol() in an int, so 4294967306 wrapped to 10 and `qsub -p 4294967306`
 * was accepted with priority 10; a binding amount of 4294967300 became 4.
 *
 * @return nothing; CHECK records the results
 */
static void
test_parse_priority_and_binding_amount_range() {
   /**
    * @brief Parse a priority
    * @param text the text
    * @param value receives the parsed value
    * @return true when it was accepted without an error answer, false when it was rejected with one
    */
   auto priority = [](const char *text, int &value) {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      const bool ok = ulong_parse_priority(&al, &value, text);
      return ok && al == nullptr;
   };
   /**
    * @brief Parse a binding amount
    * @param text the text
    * @param value receives the parsed value
    * @return true when it was accepted without an error answer, false otherwise
    */
   auto amount = [](const char *text, int &value) {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      const bool ok = ulong_parse_binding_amount(&al, &value, text);
      return ok && al == nullptr;
   };

   int value = 99;
   CHECK(21, "priority 4294967306 is rejected", !priority("4294967306", value));
   CHECK(22, "priority -4294967296 is rejected", !priority("-4294967296", value));
   CHECK(23, "priority 99999999999999999999 is rejected", !priority("99999999999999999999", value));
   CHECK(24, "priority 1024 is accepted", priority("1024", value) && value == 1024);
   CHECK(25, "binding amount 4294967300 is rejected", !amount("4294967300", value));
   CHECK(26, "binding amount 99999999999999999999 is rejected", !amount("99999999999999999999", value));
}

// ---------------------------------------------------------------------------

/**
 * @brief Range check of the seconds of ulong_parse_date_time_from_string() [T27–T29] (CS-3144)
 *
 * The check of the seconds tested the day of the month instead of the seconds, so a negative value
 * such as `.-1` was accepted and normalized by mktime() into the previous minute. T28 therefore fails
 * against the unpatched code. T29 runs the error path for an invalid hour, which leaked the tokenizer
 * context before; a leak checker run of this test covers that.
 *
 * @return nothing; CHECK records the results
 */
static void
test_parse_date_time_seconds() {
   // T27: valid seconds are accepted
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      uint32_t t = 0;
      bool ok = ulong_parse_date_time_from_string(&t, &al, "06151200.59");
      CHECK(27, "seconds 59 accepted", ok);
   }

   // T28: RED->GREEN. Negative seconds are rejected as an invalid second
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      uint32_t t = 0;
      bool ok = ulong_parse_date_time_from_string(&t, &al, "06151200.-1");
      const char *msg = first_answer_text(al);
      printf("   answer: %s\n", msg);
      CHECK(28, "negative seconds rejected as an invalid second",
            !ok && strcmp(msg, MSG_PARSE_INVALIDSECOND) == 0);
   }

   // T29: an invalid hour is rejected
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      uint32_t t = 0;
      bool ok = ulong_parse_date_time_from_string(&t, &al, "202612012500");
      CHECK(29, "hour 25 rejected", !ok);
   }
}

/**
 * @brief Inputs without digits around the dot [T30–T31] (CS-3144)
 *
 * For "." and ".." the tokenizer finds no token, so the date part was a nullptr that went into strlen().
 * Both crashed the parser, and through the server JSV the qmaster, before the fix.
 *
 * @return nothing; CHECK records the results
 */
static void
test_parse_date_time_dots_only() {
   const char *inputs[] = {".", ".."};
   int id = 30;
   for (const char *input : inputs) {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      uint32_t t = 0;
      const bool ok = ulong_parse_date_time_from_string(&t, &al, input);
      const char *msg = first_answer_text(al);
      const std::string label = std::string("\"") + input + "\" rejected as an invalid date/hour-minute field";
      CHECK(id, label.c_str(), !ok && strcmp(msg, MSG_PARSE_INVALIDHOURMIN) == 0);
      ++id;
   }
}

// ---------------------------------------------------------------------------

/**
 * @brief The task concurrency rejects trailing characters and values out of range [T32–T39] (CS-3219)
 *
 * ulong_parse_task_concurrency() (`qsub -tc`) only checked that strtol() read a digit: `-tc 5x` was taken as 5,
 * 4294967301 was truncated to 5, and the value of the output parameter was reported for a text without digits.
 *
 * @return nothing; CHECK records the results
 */
static void
test_parse_task_concurrency() {
   /**
    * @brief Parse a task concurrency
    * @param text the text
    * @param value receives the parsed value
    * @return true when it was accepted without an error answer, false when it was rejected with one
    */
   auto concurrency = [](const char *text, int &value) {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      const bool ok = ulong_parse_task_concurrency(&al, &value, text);
      return ok && al == nullptr;
   };
   int value = 99;
   CHECK(32, "task concurrency 5 is accepted", concurrency("5", value) && value == 5);
   CHECK(33, "task concurrency 0 is accepted", concurrency("0", value) && value == 0);
   value = 99;
   CHECK(34, "task concurrency 5x is rejected, the value is unchanged", !concurrency("5x", value) && value == 99);
   CHECK(35, "an empty task concurrency is rejected", !concurrency("", value) && value == 99);
   CHECK(36, "task concurrency -1 is rejected", !concurrency("-1", value) && value == 99);
   CHECK(37, "task concurrency 4294967301 is rejected", !concurrency("4294967301", value) && value == 99);
   CHECK(38, "task concurrency 99999999999999999999 is rejected", !concurrency("99999999999999999999", value));
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      ulong_parse_task_concurrency(&al, &value, "5x");
      CHECK(39, "the message names the text as given", strstr(first_answer_text(al), "5x") != nullptr);
   }
}

// ---------------------------------------------------------------------------

/**
 * @brief The text of times, memory sizes and numbers [T40–T53] (CS-3463)
 *
 * Pins what ocs_double_*_append() write, the text the former C buffer functions wrote, so the move to
 * std::string cannot change it unnoticed.
 *
 * @return nothing; CHECK records the results
 */
static void
test_double_print() {
   CHECK(40, "time below a day", ocs_double_time(3661) == "01:01:01");
   CHECK(41, "time above a day", ocs_double_time(90061) == "1:01:01:01");
   CHECK(42, "time with microseconds", ocs_double_time(1.5, true) == "00:00:01.500000");
   CHECK(43, "time infinity", ocs_double_time(DBL_MAX) == "INFINITY");
   CHECK(44, "memory in G", ocs_double_memory(4294967296.0) == "4.000G");
   CHECK(45, "memory in K", ocs_double_memory(1536) == "1.500K");
   CHECK(46, "memory without unit", ocs_double_memory(100) == "100.000");
   std::string out;
   CHECK(47, "int in range", ocs_double_int_append(out, 42.7) && out == "42");
   out.clear();
   CHECK(48, "int out of range", !ocs_double_int_append(out, 1e12) && out == "integer_overflow");
   out.clear();
   CHECK(49, "plain double", ocs_double_append(out, 1.5) == "1.500000");
   out.clear();
   CHECK(50, "typed time", ocs_double_append(out, 60, ocs::CEntry::Type::TIME) == "00:01:00");
   out = "x=";
   CHECK(51, "typed memory appends", ocs_double_append(out, 1048576, ocs::CEntry::Type::MEM) == "x=1.000M");

   out.clear();
   CHECK(52, "typed double", ocs_double_append(out, 1.5, ocs::CEntry::Type::DOUBLE) == "1.500000");
   out = "x";
   CHECK(53, "time with microseconds appends", ocs_double_time_append(out, 1.5, true) == "x00:00:01.500000");
}

// ---------------------------------------------------------------------------

/**
 * @brief The text of the dominant value of a resource [T54–T58] (CS-3463)
 *
 * Pins what ocs_centry_dominant_value_append() writes, the value of the job's request when the request is not
 * the template value, the value of the resource otherwise, in the format of the resource's type.
 *
 * @return nothing; CHECK records the results
 */
static void
test_dominant_value() {
   auto ce = ocs::tom::ElementPtr<ocs::tom::CE>::create();
   uint32_t dominant = 0;
   uint64_t u64 = 0;

   ce->set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::MEM));
   ce->set<CE_pj_dominant>(DOMINANT_TYPE_VALUE);
   ce->set<CE_dominant>(DOMINANT_LAYER_HOST | DOMINANT_TYPE_LOAD);
   ce->set<CE_doubleval>(1048576.0);
   std::string out = "x=";
   CHECK(54, "the resource's memory value, appended, with its dominance and number",
         ocs_centry_dominant_value_append(out, *ce, dominant, nullptr, &u64) && out == "x=1.000M" &&
         dominant == (DOMINANT_LAYER_HOST | DOMINANT_TYPE_LOAD) && u64 == 1048576);

   ce->set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::TIME));
   ce->set<CE_pj_dominant>(DOMINANT_LAYER_QUEUE | DOMINANT_TYPE_FIXED);
   ce->set<CE_pj_doubleval>(60.0);
   out.clear();
   double dbl = 0.0;
   CHECK(55, "the job's time value when its request is not the template value",
         ocs_centry_dominant_value_append(out, *ce, dominant, &dbl, nullptr) && out == "00:01:00" &&
         dominant == (DOMINANT_LAYER_QUEUE | DOMINANT_TYPE_FIXED) && dbl == 60.0);

   ce->set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::INT));
   ce->set<CE_pj_doubleval>(42.0);
   out.clear();
   CHECK(56, "an int value", ocs_centry_dominant_value_append(out, *ce, dominant, nullptr, nullptr) && out == "42");

   ce->set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::STR));
   ce->set<CE_pj_dominant>(DOMINANT_TYPE_VALUE);
   ce->set<CE_stringval>("abc");
   out = "x=";
   CHECK(57, "a string value, appended", ocs_centry_dominant_value_append(out, *ce, dominant, nullptr, &u64) &&
                                         out == "x=abc" && u64 == 0);

   ce->set<CE_stringval>(nullptr);
   out = "kept";
   CHECK(58, "a string resource without a value appends nothing and says so",
         !ocs_centry_dominant_value_append(out, *ce, dominant, nullptr, nullptr) && out == "kept");
}

// ---------------------------------------------------------------------------

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   ocs::module_test::install_gcs_model();

   return ocs::module_test::run(argc, argv, {
      {"ULONG-01", "date/time parsing at the length limit (CS-2349)",
       "ulong_parse_date_time_from_string() rejects an input of OCS_DATE_TIME_MAX_LENGTH bytes or more by its "
       "length guard, before the format check, and still parses a valid date",
       {"parse a valid MMDDhhmm date",
        "parse an input of exactly OCS_DATE_TIME_MAX_LENGTH bytes and one of OCS_DATE_TIME_MAX_LENGTH+1 bytes",
        "parse an input of OCS_DATE_TIME_MAX_LENGTH-1 bytes",
        "parse nullptr and an empty string"},
       "the valid date is accepted, both over-long inputs are rejected by the length guard, the "
       "input that fits reaches the format check, nullptr and the empty string are rejected",
       {}, {1, 2, 3, 4, 5, 6, 7, 8}, test_parse_date_time},
      {"ULONG-02", "priority and binding amount that are not a number (CS-3143)",
       "ulong_parse_priority() and ulong_parse_binding_amount() reject a text that is not a whole number, "
       "also one with trailing characters, instead of taking it as 0",
       {"parse valid priorities and binding amounts",
        "parse abc, an empty text and a number with trailing characters",
        "parse values out of range"},
       "the valid values are accepted, everything else is rejected with an error answer",
       {}, {9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20}, test_parse_priority_and_binding_amount},
      {"ULONG-03", "priority and binding amount out of the int range (CS-3143)",
       "ulong_parse_priority() and ulong_parse_binding_amount() reject a number that does not fit into an int "
       "instead of wrapping it into the accepted range",
       {"parse numbers above and below the int range and above the long long range",
        "parse the largest valid priority"},
       "the numbers out of range are rejected with an error answer, 1024 is accepted",
       {}, {21, 22, 23, 24, 25, 26}, test_parse_priority_and_binding_amount_range},
      {"ULONG-04", "range of the seconds and the error path of an invalid hour (CS-3144)",
       "ulong_parse_date_time_from_string() accepts seconds from 0 to 59 only and rejects an invalid hour",
       {"parse a date with seconds 59",
        "parse a date with seconds -1",
        "parse a date with hour 25"},
       "seconds 59 are accepted, seconds -1 and hour 25 are rejected",
       {}, {27, 28, 29}, test_parse_date_time_seconds},
      {"ULONG-05", "a date/time of dots only (CS-3144)",
       "ulong_parse_date_time_from_string() rejects an input without digits around the dot instead of crashing",
       {"parse \".\"", "parse \"..\""},
       "both are rejected as an invalid date/hour-minute field",
       {}, {30, 31}, test_parse_date_time_dots_only},
      {"ULONG-06", "task concurrency with trailing characters or out of range (CS-3219)",
       "ulong_parse_task_concurrency() rejects a text that is not a whole number from 0 to INT_MAX, also one "
       "with trailing characters, and leaves the output unchanged",
       {"parse valid values",
        "parse values with trailing characters, empty texts, negative values and values out of range"},
       "the valid values are accepted, everything else is rejected with an error answer naming the text",
       {}, {32, 33, 34, 35, 36, 37, 38, 39}, test_parse_task_concurrency},
      {"ULONG-07", "text of times, memory sizes and numbers (CS-3463)",
       "ocs_double_time_append(), ocs_double_memory_append(), ocs_double_int_append() and ocs_double_append() "
       "write the same text the former C buffer functions wrote",
       {"render times below and above a day, with microseconds and infinity",
        "render memory sizes with and without a unit",
        "render an int in and out of range, a plain double and typed values",
        "append to a text already there"},
       "every text is as pinned, appending keeps the text already there",
       {}, {40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53}, test_double_print},
      {"ULONG-08", "text of the dominant value of a resource (CS-3463)",
       "ocs_centry_dominant_value_append() writes the value that applies in the format of the resource's type, as "
       "sge_get_dominant_stringval() did",
       {"render the resource's memory value and the job's time value",
        "render an int value and a string value",
        "render a string resource without a value"},
       "every text is as pinned and appended, the dominance and the numbers are reported, the string resource "
       "without a value appends nothing and gives false",
       {}, {54, 55, 56, 57, 58}, test_dominant_value},
   });
}
