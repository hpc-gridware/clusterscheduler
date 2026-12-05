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
 * @brief Unit tests for qquota json in `libs/procedure`
 */

/*
 * Regression test for CS-2338:
 *   QQuotaViewJSON::report_limit_string_value() must route the server-supplied
 *   scope name (RQS ST_name) through raw2quotedJSON() on BOTH branches. The
 *   same-filter (append) branch previously emitted the value raw inside a
 *   hand-written quoted string, so a name containing '"', '\\' or a newline
 *   could break out of the JSON string and inject arbitrary keys. The
 *   new-filter branch escaped but had no NULL guard.
 *
 * This test drives the view directly (no qmaster needed): it feeds crafted and
 * NULL scope values through both branches and asserts the output is escaped and
 * does not contain a raw breakout sequence.
 */

#include <cstdio>
#include <climits>
#include <cstdint>
#include <string>
#include <string>

#include "uti/ocs_OutputBuffer.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"

#include <sge_log.h>

#include "qquota/ocs_QQuotaParameterClient.h"
#include "qquota/ocs_QQuotaViewJSON.h"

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

/** @brief True if @p haystack contains @p needle as a substring. */
static bool
contains(const std::string &haystack, const std::string &needle) {
   return haystack.find(needle) != std::string::npos;
}

int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_procedure_qquota_json");
   int id = 1;

   // suppress ERROR-level sge_log output
   component_set_daemonized(true);

   ocs::QQuotaParameterClient parameter("qquota");

   // a scope name crafted to break out of the JSON string and inject keys
   const char *crafted = "alice\",\"injected\":1,\"x\":\"";
   const std::string escaped = ocs::QQuotaViewJSON::raw2quotedJSON(crafted);

   printf("\n--- QQUOTA-JSON: same-filter scope value escaping ---\n");
   {
      ocs::QQuotaViewJSON view(parameter);
      ocs::OutputBuffer os;
      // two scopes under the SAME filter name: the 2nd drives the append branch
      // (the formerly-raw line) which is the actual CS-2338 path
      view.report_limit_string_value(os, "users", "bob", false);
      view.report_limit_string_value(os, "users", crafted, false);
      const std::string out = std::string(os.view());

      // the crafted value must appear in its fully escaped form ...
      CHECK(id, "QQUOTA-JSON: same-filter crafted value -> escaped",
            contains(out, escaped)); id++;
      // ... and the raw breakout sequence ("alice","injected":1) must NOT appear
      CHECK(id, "QQUOTA-JSON: same-filter crafted value -> no raw breakout",
            !contains(out, "alice\",\"injected\":1")); id++;
   }

   printf("\n--- QQUOTA-JSON: new-filter scope value escaping ---\n");
   {
      ocs::QQuotaViewJSON view(parameter);
      ocs::OutputBuffer os;
      view.report_limit_string_value(os, "users", crafted, false);
      const std::string out = std::string(os.view());
      CHECK(id, "QQUOTA-JSON: new-filter crafted value -> escaped",
            contains(out, escaped)); id++;
      CHECK(id, "QQUOTA-JSON: new-filter crafted value -> no raw breakout",
            !contains(out, "alice\",\"injected\":1")); id++;
   }

   printf("\n--- QQUOTA-JSON: NULL scope value guard ---\n");
   {
      // new-filter branch with NULL must not crash and renders an empty string
      ocs::QQuotaViewJSON view(parameter);
      ocs::OutputBuffer os;
      view.report_limit_string_value(os, "queues", nullptr, false);
      const std::string out = std::string(os.view());
      CHECK(id, "QQUOTA-JSON: new-filter NULL value -> empty string",
            contains(out, "\"name\": \"\"")); id++;
   }
   {
      // same-filter (append) branch with NULL must not crash either
      ocs::QQuotaViewJSON view(parameter);
      ocs::OutputBuffer os;
      view.report_limit_string_value(os, "queues", "q1", false);
      view.report_limit_string_value(os, "queues", nullptr, false);
      const std::string out = std::string(os.view());
      CHECK(id, "QQUOTA-JSON: same-filter NULL value -> empty string",
            contains(out, "\"name\": \"\"")); id++;
   }

   printf("\n--- QQUOTA-JSON: rule/resource NULL guards ---\n");
   {
      // NULL rqs_name/rule_name must not crash and render empty strings
      ocs::QQuotaViewJSON view(parameter);
      ocs::OutputBuffer os;
      view.report_limit_rule_begin(os, nullptr, nullptr);
      const std::string out = std::string(os.view());
      CHECK(id, "QQUOTA-JSON: NULL rqs_name -> empty string",
            contains(out, "\"rqs_name\": \"\"")); id++;
      CHECK(id, "QQUOTA-JSON: NULL rule_name -> empty string",
            contains(out, "\"rule_name\": \"\"")); id++;
   }
   {
      // NULL resource name must not crash and renders an empty string
      ocs::QQuotaViewJSON view(parameter);
      ocs::OutputBuffer os;
      view.report_resource_value(os, nullptr, ocs::CEntry::Type::INT, 5, 0);
      const std::string out = std::string(os.view());
      CHECK(id, "QQUOTA-JSON: NULL resource -> empty string",
            contains(out, "\"resource\": \"\"")); id++;
   }

   // ProcedureView::is_JSON_number() — decides whether a value may be emitted
   // unquoted in JSON. Pins the safe set (CS-2365, LOW-QSTAT-002): only valid
   // RFC 8259 numbers, NOT strtod-accepted-but-invalid-JSON tokens such as
   // inf/nan/hex, which the previous strtod() gate let through unquoted.
   printf("\n--- is_JSON_number ---\n");
   {
      // valid JSON numbers → may be emitted unquoted
      CHECK(id, "is_JSON_number '0'",        ocs::QQuotaViewJSON::is_JSON_number("0"));        id++;
      CHECK(id, "is_JSON_number '-1'",       ocs::QQuotaViewJSON::is_JSON_number("-1"));       id++;
      CHECK(id, "is_JSON_number '1.5'",      ocs::QQuotaViewJSON::is_JSON_number("1.5"));      id++;
      CHECK(id, "is_JSON_number '1e10'",     ocs::QQuotaViewJSON::is_JSON_number("1e10"));     id++;
      CHECK(id, "is_JSON_number '-0.5e+3'",  ocs::QQuotaViewJSON::is_JSON_number("-0.5e+3"));  id++;

      // strtod-accepted but NOT valid JSON → must be rejected (would be quoted)
      CHECK(id, "is_JSON_number 'inf' rejected",      !ocs::QQuotaViewJSON::is_JSON_number("inf"));      id++;
      CHECK(id, "is_JSON_number 'nan' rejected",      !ocs::QQuotaViewJSON::is_JSON_number("nan"));      id++;
      CHECK(id, "is_JSON_number 'infinity' rejected", !ocs::QQuotaViewJSON::is_JSON_number("infinity")); id++;
      CHECK(id, "is_JSON_number '0x1p4' rejected",    !ocs::QQuotaViewJSON::is_JSON_number("0x1p4"));    id++;
      CHECK(id, "is_JSON_number '+1' rejected",       !ocs::QQuotaViewJSON::is_JSON_number("+1"));       id++;
      CHECK(id, "is_JSON_number '.5' rejected",       !ocs::QQuotaViewJSON::is_JSON_number(".5"));       id++;
      CHECK(id, "is_JSON_number '1.' rejected",       !ocs::QQuotaViewJSON::is_JSON_number("1."));       id++;
      CHECK(id, "is_JSON_number '01' rejected",       !ocs::QQuotaViewJSON::is_JSON_number("01"));       id++;
      CHECK(id, "is_JSON_number '1,000' rejected",    !ocs::QQuotaViewJSON::is_JSON_number("1,000"));    id++;
      CHECK(id, "is_JSON_number 'abc' rejected",      !ocs::QQuotaViewJSON::is_JSON_number("abc"));      id++;
      CHECK(id, "is_JSON_number '' rejected",         !ocs::QQuotaViewJSON::is_JSON_number(""));         id++;
      CHECK(id, "is_JSON_number nullptr rejected",    !ocs::QQuotaViewJSON::is_JSON_number(nullptr));    id++;
   }

   // ProcedureView::add_saturating_int() — saturating add used for the qstat
   // per-task line-count loop bound (CS-2367, LOW-QSTAT-004): INT_MAX + 1 must
   // clamp to INT_MAX instead of overflowing (UB).
   printf("\n--- add_saturating_int ---\n");
   {
      CHECK(id, "add_saturating_int(5, 1) == 6",          ocs::QQuotaViewJSON::add_saturating_int(5, 1) == 6);          id++;
      CHECK(id, "add_saturating_int(INT_MAX, 0) == INT_MAX", ocs::QQuotaViewJSON::add_saturating_int(INT_MAX, 0) == INT_MAX); id++;
      CHECK(id, "add_saturating_int(INT_MAX, 1) == INT_MAX (clamped)", ocs::QQuotaViewJSON::add_saturating_int(INT_MAX, 1) == INT_MAX); id++;
      CHECK(id, "add_saturating_int(INT_MAX-1, 1) == INT_MAX", ocs::QQuotaViewJSON::add_saturating_int(INT_MAX - 1, 1) == INT_MAX); id++;
      CHECK(id, "add_saturating_int(INT_MIN, -1) == INT_MIN (clamped)", ocs::QQuotaViewJSON::add_saturating_int(INT_MIN, -1) == INT_MIN); id++;
      CHECK(id, "add_saturating_int(-5, 3) == -2",        ocs::QQuotaViewJSON::add_saturating_int(-5, 3) == -2);        id++;
      CHECK(id, "add_saturating_int(0, 0) == 0",          ocs::QQuotaViewJSON::add_saturating_int(0, 0) == 0);          id++;
   }

   // ProcedureView::add_saturating_u32() — saturating add for the qstat -g c
   // uint32 slot-total accumulators (CS-2368, LOW-QSTAT-005): UINT32_MAX + 1 must
   // clamp to UINT32_MAX instead of wrapping to a small value.
   printf("\n--- add_saturating_u32 ---\n");
   {
      CHECK(id, "add_saturating_u32(5, 1) == 6",            ocs::QQuotaViewJSON::add_saturating_u32(5u, 1u) == 6u); id++;
      CHECK(id, "add_saturating_u32(UINT32_MAX, 0)",        ocs::QQuotaViewJSON::add_saturating_u32(UINT32_MAX, 0u) == UINT32_MAX); id++;
      CHECK(id, "add_saturating_u32(UINT32_MAX, 1) clamped", ocs::QQuotaViewJSON::add_saturating_u32(UINT32_MAX, 1u) == UINT32_MAX); id++;
      CHECK(id, "add_saturating_u32(UINT32_MAX-1, 5) clamped", ocs::QQuotaViewJSON::add_saturating_u32(UINT32_MAX - 1u, 5u) == UINT32_MAX); id++;
      CHECK(id, "add_saturating_u32(0, 0) == 0",            ocs::QQuotaViewJSON::add_saturating_u32(0u, 0u) == 0u); id++;
   }

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
