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
 * @brief Unit tests for the number fields of a classic accounting record as qacct reads them (CS-3464)
 *
 * Every form the writer (`ACTFILE_FPRINTF_FORMAT`, `sge_u32`, `sge_u64`, `%d`, `%f`) produces is read, and a
 * field that is no number in that format is refused instead of becoming 0 or its number prefix.
 */

#include <cstdint>
#include <cstdio>

#include "ocs_qacct_fields.h"

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `ok`/`FAIL` with the test's id and label and counts the failure, so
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

/**
 * @brief Run the checks of this module test
 * @return 0 if every check passed, 1 otherwise
 */
int main() {
   uint32_t u = 0;
   uint64_t t = 0;

   printf("\n--- sge_u32 fields: job number, priority, failed, the ru_* counts, task number, ar ---\n");
   CHECK(1, "\"4711\" -> 4711", ocs_qacct_field_u32("4711", u) && u == 4711);
   CHECK(2, "\"0\" -> 0", ocs_qacct_field_u32("0", u) && u == 0);
   CHECK(3, "\"4294967295\" -> 4294967295", ocs_qacct_field_u32("4294967295", u) && u == 4294967295U);
   CHECK(4, "\"abc\" refused (was 0)", !ocs_qacct_field_u32("abc", u));
   CHECK(5, "\"5x\" refused (was 5)", !ocs_qacct_field_u32("5x", u));
   CHECK(6, "\"\" refused (was 0)", !ocs_qacct_field_u32("", u));
   CHECK(7, "\"4294967296\" refused (was cut)", !ocs_qacct_field_u32("4294967296", u));
   CHECK(8, "\"-1\" refused", !ocs_qacct_field_u32("-1", u));

   printf("\n--- %%d fields: exit status, slots ---\n");
   CHECK(9, "\"0\" -> 0", ocs_qacct_field_int_as_u32("0", u) && u == 0);
   CHECK(10, "\"137\" -> 137", ocs_qacct_field_int_as_u32("137", u) && u == 137);
   CHECK(11, "\"-1\" -> 4294967295, as strtoul() stored it", ocs_qacct_field_int_as_u32("-1", u) && u == 4294967295U);
   CHECK(12, "\"2147483647\" -> 2147483647", ocs_qacct_field_int_as_u32("2147483647", u) && u == 2147483647U);
   CHECK(13, "\"1x\" refused (was 1)", !ocs_qacct_field_int_as_u32("1x", u));
   CHECK(25, "\"-2147483648\" -> 2147483648", ocs_qacct_field_int_as_u32("-2147483648", u) && u == 2147483648U);
   CHECK(26, "\"2147483648\" refused (beyond %d)", !ocs_qacct_field_int_as_u32("2147483648", u));

   printf("\n--- %%f fields: ru_maxrss, ru_inblock ---\n");
   CHECK(14, "\"123.000000\" -> 123", ocs_qacct_field_double_as_u32("123.000000", u) && u == 123);
   CHECK(15, "\"123.900000\" -> 123 (cut, as before)", ocs_qacct_field_double_as_u32("123.900000", u) && u == 123);
   CHECK(16, "\"0.000000\" -> 0", ocs_qacct_field_double_as_u32("0.000000", u) && u == 0);
   CHECK(17, "\"5000000000.000000\" -> 4294967295", ocs_qacct_field_double_as_u32("5000000000.000000", u) &&
                                                       u == 4294967295U);
   CHECK(18, "\"nan\" refused", !ocs_qacct_field_double_as_u32("nan", u));
   CHECK(19, "\"12abc\" refused (was 12)", !ocs_qacct_field_double_as_u32("12abc", u));
   CHECK(27, "\"-0.000000\" -> 0", ocs_qacct_field_double_as_u32("-0.000000", u) && u == 0);
   CHECK(28, "\"inf\" refused", !ocs_qacct_field_double_as_u32("inf", u));

   printf("\n--- sge_u64 time fields: submission, start, end ---\n");
   CHECK(20, "\"1765450000\" -> microseconds", ocs_qacct_field_time("1765450000", t) && t == 1765450000000000ULL);
   CHECK(21, "\"0\" -> 0 (a job that never started)", ocs_qacct_field_time("0", t) && t == 0);
   CHECK(22, "\"4294967296\" -> beyond 32 bit, not cut",
         ocs_qacct_field_time("4294967296", t) && t == 4294967296000000ULL);
   CHECK(23, "\"18446744073709551615\" refused (no microsecond form)",
         !ocs_qacct_field_time("18446744073709551615", t));
   CHECK(24, "\"17654x\" refused (was 17654)", !ocs_qacct_field_time("17654x", t));

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
