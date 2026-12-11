/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2023-2026 HPC-Gridware GmbH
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
 * @brief Unit tests for parse num in `libs/uti`
 */

/*
 * Tests for parse_ulong_val() / extended_parse_ulong_val() - the type-aware
 * complex-attribute value parser.
 *
 * Motivated by CS-2348: qquota used std::stoul() on a typed RQS limit value,
 * which crashed on bad input and silently mis-parsed typed values (e.g. "4G" ->
 * 4). This pins the memory/time/numeric/bool/loglevel parsing, the infinity and
 * only-positive handling, and the (non-throwing) rejection of invalid input that
 * the qquota fix now relies on.
 */

#include <cstdio>
#include <cfloat>
#include <string>

#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_CEntry.h"

#include <sge_log.h>

using ocs::CEntry;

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

/** @brief Run parse_ulong_val(); returns success and fills @p dval / @p uval. */
static bool parse(CEntry::Type type, const char *s, double &dval, uint32_t &uval) {
   dval = 0.0;
   uval = 0;
   return parse_ulong_val(&dval, &uval, type, s) != 0;
}

int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_parse_num");
   int id = 1;
   double d = 0.0;
   uint32_t u = 0;

   printf("\n--- PARSE-NUM: memory values ---\n");
   {
      CHECK(id++, "MEM \"4G\" -> 4*1024^3", parse(CEntry::Type::MEM, "4G", d, u) && d == 4.0 * 1024 * 1024 * 1024);
      CHECK(id++, "MEM \"512M\" -> 512*1024^2", parse(CEntry::Type::MEM, "512M", d, u) && d == 512.0 * 1024 * 1024);
      CHECK(id++, "MEM \"1K\" -> 1024 (binary)", parse(CEntry::Type::MEM, "1K", d, u) && d == 1024.0);
      CHECK(id++, "MEM \"1k\" -> 1000 (decimal)", parse(CEntry::Type::MEM, "1k", d, u) && d == 1000.0);
      CHECK(id++, "MEM \"2g\" -> 2*10^9 (decimal)", parse(CEntry::Type::MEM, "2g", d, u) && d == 2.0 * 1000 * 1000 * 1000);
   }

   printf("\n--- PARSE-NUM: time values (h:m:s) ---\n");
   {
      CHECK(id++, "TIME \"1:0:0\" -> 3600s", parse(CEntry::Type::TIME, "1:0:0", d, u) && d == 3600.0);
      CHECK(id++, "TIME \"0:50:0\" -> 3000s", parse(CEntry::Type::TIME, "0:50:0", d, u) && d == 3000.0);
   }

   printf("\n--- PARSE-NUM: numeric / double ---\n");
   {
      CHECK(id++, "INT \"5\" -> 5", parse(CEntry::Type::INT, "5", d, u) && d == 5.0);
      CHECK(id++, "DOUBLE \"1.5\" -> 1.5", parse(CEntry::Type::DOUBLE, "1.5", d, u) && d == 1.5);
      CHECK(id++, "DOUBLE \"-2.5\" -> -2.5 (negatives allowed)", parse(CEntry::Type::DOUBLE, "-2.5", d, u) && d == -2.5);
   }

   printf("\n--- PARSE-NUM: boolean ---\n");
   {
      CHECK(id++, "BOOL \"true\" -> 1", parse(CEntry::Type::BOOL, "true", d, u) && u == 1);
      CHECK(id++, "BOOL \"false\" -> 0", parse(CEntry::Type::BOOL, "false", d, u) && u == 0);
   }

   printf("\n--- PARSE-NUM: infinity ---\n");
   {
      CHECK(id++, "MEM \"infinity\" -> DBL_MAX (enabled by default)",
            parse(CEntry::Type::MEM, "infinity", d, u) && d == DBL_MAX);
      // extended_parse_ulong_val with enable_infinity = 0 must reject it
      CHECK(id++, "MEM \"infinity\" rejected when infinity disabled",
            extended_parse_ulong_val(&d, &u, CEntry::Type::MEM, "infinity", 0, false) == 0);
   }

   printf("\n--- PARSE-NUM: loglevel (TYPE_LOG) ---\n");
   {
      CHECK(id++, "TYPE_LOG \"log_info\" -> accepted", parse(CEntry::Type::TYPE_LOG, "log_info", d, u));
      CHECK(id++, "TYPE_LOG \"bogus\" -> rejected", !parse(CEntry::Type::TYPE_LOG, "bogus", d, u));
   }

   printf("\n--- PARSE-NUM: only-positive constraint ---\n");
   {
      CHECK(id++, "only_positive rejects \"-5\"",
            extended_parse_ulong_val(&d, &u, CEntry::Type::INT, "-5", 1, true) == 0);
      CHECK(id++, "only_positive accepts \"5\"",
            extended_parse_ulong_val(&d, &u, CEntry::Type::INT, "5", 1, true) != 0 && d == 5.0);
   }

   printf("\n--- PARSE-NUM: invalid input rejected, not crashing (CS-2348) ---\n");
   {
      CHECK(id++, "INT \"abc\" -> rejected", !parse(CEntry::Type::INT, "abc", d, u));
      CHECK(id++, "MEM empty string -> rejected", !parse(CEntry::Type::MEM, "", d, u));
      CHECK(id++, "MEM NULL -> rejected, no crash", !parse(CEntry::Type::MEM, nullptr, d, u));
      // unsupported type falls through to the default branch -> rejected
      CHECK(id++, "STR type -> rejected (unsupported)", !parse(CEntry::Type::STR, "anything", d, u));
   }

   printf("\n--- PARSE-NUM: the reason of a failure in a std::string (CS-3424) ---\n");
   {
      std::string err;
      CHECK(id++, "INT \"abc\" -> \"integer value\"",
            parse_ulong_val(&d, &u, CEntry::Type::INT, "abc", err) == 0 && err == "integer value");
      CHECK(id++, "TIME \"x\" -> \"time value\"",
            parse_ulong_val(&d, &u, CEntry::Type::TIME, "x", err) == 0 && err == "time value");
      CHECK(id++, "a value that parses clears the reason",
            parse_ulong_val(&d, &u, CEntry::Type::INT, "7", err) != 0 && err.empty() && d == 7.0);
      CHECK(id++, "only_positive rejects \"-5\" with a reason",
            extended_parse_ulong_val(&d, &u, CEntry::Type::INT, "-5", err, 1, true) == 0 && !err.empty());
      err.clear();
      CHECK(id++, "infinity disabled rejects \"infinity\" with a reason",
            extended_parse_ulong_val(&d, &u, CEntry::Type::MEM, "infinity", err, 0, false) == 0 && !err.empty());
   }

   printf("\n--- PARSE-NUM: time fields are numbers without a sign (CS-3464) ---\n");
   {
      CHECK(id++, "TIME \":5:0\" -> 300s (empty hours stay 0)", parse(CEntry::Type::TIME, ":5:0", d, u) && d == 300.0);
      CHECK(id++, "TIME \"1:2:\" -> 3720s (empty seconds stay 0)",
            parse(CEntry::Type::TIME, "1:2:", d, u) && d == 3720.0 && u == 3720);
      CHECK(id++, "TIME \"1.5:0:0\" -> 5400s", parse(CEntry::Type::TIME, "1.5:0:0", d, u) && d == 5400.0);
      CHECK(id++, "TIME \" 1:0:0 \" -> 3600s", parse(CEntry::Type::TIME, " 1:0:0 ", d, u) && d == 3600.0);
      CHECK(id++, "TIME \"-1:0:0\" -> rejected", !parse(CEntry::Type::TIME, "-1:0:0", d, u));
      CHECK(id++, "TIME \"1:-5:0\" -> rejected", !parse(CEntry::Type::TIME, "1:-5:0", d, u));
      CHECK(id++, "TIME \"0:0:-1\" -> rejected", !parse(CEntry::Type::TIME, "0:0:-1", d, u));
      CHECK(id++, "TIME \"+1:0:0\" -> rejected", !parse(CEntry::Type::TIME, "+1:0:0", d, u));
      CHECK(id++, "TIME \"nan:0:0\" -> rejected", !parse(CEntry::Type::TIME, "nan:0:0", d, u));
      CHECK(id++, "TIME \"1:inf:0\" -> rejected", !parse(CEntry::Type::TIME, "1:inf:0", d, u));
      CHECK(id++, "TIME \"0:0:1e999\" -> rejected", !parse(CEntry::Type::TIME, "0:0:1e999", d, u));
      CHECK(id++, "TIME \"0:0:99999999999\" -> rejected", !parse(CEntry::Type::TIME, "0:0:99999999999", d, u));
      CHECK(id++, "TIME \"1:x:0\" -> rejected", !parse(CEntry::Type::TIME, "1:x:0", d, u));
      CHECK(id++, "TIME \"0:0:1e-400\" -> 0s (underflow)", parse(CEntry::Type::TIME, "0:0:1e-400", d, u) && d == 0.0);
      // the unsigned value adds the whole seconds of each field, as before
      CHECK(id++, "TIME \"0:0.75:0.5\" -> 45.5s, unsigned 45",
            parse(CEntry::Type::TIME, "0:0.75:0.5", d, u) && d == 45.5 && u == 45);
      CHECK(id++, "TIME \"0:0.01:0.6\" -> unsigned 0", parse(CEntry::Type::TIME, "0:0.01:0.6", d, u) && u == 0);
   }

   printf("\n--- PARSE-NUM: decimal numbers are finite, negatives stay valid (CS-3464) ---\n");
   {
      CHECK(id++, "DOUBLE \"nan\" -> rejected", !parse(CEntry::Type::DOUBLE, "nan", d, u));
      CHECK(id++, "DOUBLE \"inf\" -> rejected", !parse(CEntry::Type::DOUBLE, "inf", d, u));
      CHECK(id++, "DOUBLE \"-inf\" -> rejected", !parse(CEntry::Type::DOUBLE, "-inf", d, u));
      CHECK(id++, "INT \"1e999\" -> rejected", !parse(CEntry::Type::INT, "1e999", d, u));
      CHECK(id++, "MEM \"nanG\" -> rejected", !parse(CEntry::Type::MEM, "nanG", d, u));
      // the unsigned value of a negative number is what the cast gave on x86-64, now without undefined behaviour
      CHECK(id++, "INT \"-10\" -> -10, unsigned 4294967286",
            parse(CEntry::Type::INT, "-10", d, u) && d == -10.0 && u == 4294967286U);
      CHECK(id++, "MEM \"8G\" -> 8*1024^3", parse(CEntry::Type::MEM, "8G", d, u) && d == 8.0 * 1024 * 1024 * 1024);
      CHECK(id++, "MEM \"1e-400\" -> 0 (underflow)", parse(CEntry::Type::MEM, "1e-400", d, u) && d == 0.0);
   }

   printf("\n--- PARSE-NUM: hexadecimal and octal numbers fit 32 bit (CS-3464) ---\n");
   {
      CHECK(id++, "INT \"0x10\" -> 16", parse(CEntry::Type::INT, "0x10", d, u) && d == 16.0 && u == 16);
      CHECK(id++, "INT \"0777\" -> 511", parse(CEntry::Type::INT, "0777", d, u) && d == 511.0 && u == 511);
      CHECK(id++, "INT \"0xffffffff\" -> 4294967295",
            parse(CEntry::Type::INT, "0xffffffff", d, u) && d == 4294967295.0 && u == 4294967295U);
      CHECK(id++, "INT \"0x100000000\" -> rejected (was 0)", !parse(CEntry::Type::INT, "0x100000000", d, u));
      CHECK(id++, "INT \"0x10000000000000000\" -> rejected", !parse(CEntry::Type::INT, "0x10000000000000000", d, u));
      CHECK(id++, "MEM \"0x10K\" -> 16384", parse(CEntry::Type::MEM, "0x10K", d, u) && d == 16384.0);
   }

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
