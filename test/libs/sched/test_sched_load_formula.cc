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
 * @brief Unit tests for load formula in `libs/sched`
 */

#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "tom/ocs_Element.h"

#include "sort_hosts.h"

#include "ocs_test_model.h"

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

// Floating-point comparison with a small absolute tolerance
static bool feq(double a, double b) {
   return fabs(a - b) < 1e-9;
}

// ---------------------------------------------------------------------------
// validate_load_formula — valid formulas  [T01–T09]
//
// validate_load_formula() checks that a load formula string is syntactically
// valid and references only known complex attributes.  A valid formula:
//   - starts with an attribute name (optionally prefixed with '$')
//   - is followed by zero or more operator-operand pairs (+, -, *)
//   - operands may be numeric constants or '$'-prefixed attribute names
//   - must NOT start with a numeric literal
//   - must NOT use a comma as decimal separator
//   - must NOT reference undefined or reserved attribute names (e.g. "none")
//
// The test cluster resource: num_proc = 4 (double)
// ---------------------------------------------------------------------------

/**
 * @brief Formulas validate_load_formula() accepts
 * @param alpp the answer list, reset after each check
 * @param centry_list the complexes a formula may name
 */
static void test_validate_valid(ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                                const ocs::tom::ConstList<ocs::tom::CE> centry_list) {
   printf("\n--- validate_load_formula (valid) ---\n");

   // T01: bare attribute name is the simplest valid formula
   CHECK(1,  "bare attribute name",             validate_load_formula("num_proc",         alpp, centry_list, "load_formula") == true);
   alpp->reset();

   // T02: '$'-prefixed attribute name is also valid (shell-variable style)
   CHECK(2,  "$-prefixed attribute name",        validate_load_formula("$num_proc",        alpp, centry_list, "load_formula") == true);
   alpp->reset();

   // T03: multiply $name by an integer constant
   CHECK(3,  "$name * integer",                  validate_load_formula("$num_proc*2",      alpp, centry_list, "load_formula") == true);
   alpp->reset();

   // T04: multiply $name by a fractional constant
   CHECK(4,  "$name * fractional constant",      validate_load_formula("$num_proc*0.5",    alpp, centry_list, "load_formula") == true);
   alpp->reset();

   // T05: multiply without '$' prefix — both forms are accepted
   CHECK(5,  "name * integer (no $ prefix)",     validate_load_formula("num_proc*2",       alpp, centry_list, "load_formula") == true);
   alpp->reset();

   // T06: addition of an integer constant
   CHECK(6,  "name + integer",                   validate_load_formula("num_proc+1",       alpp, centry_list, "load_formula") == true);
   alpp->reset();

   // T07: subtraction of an integer constant
   CHECK(7,  "$name - integer",                  validate_load_formula("$num_proc-2",      alpp, centry_list, "load_formula") == true);
   alpp->reset();

   // T08: addition of a fractional constant
   CHECK(8,  "$name + fractional",               validate_load_formula("$num_proc+0.1",    alpp, centry_list, "load_formula") == true);
   alpp->reset();

   // T09: leading constant followed by attribute — allowed as long as attribute comes first in value terms
   CHECK(9,  "constant + $name + fractional",    validate_load_formula("1+$num_proc+0.1",  alpp, centry_list, "load_formula") == true);
   alpp->reset();
}

// ---------------------------------------------------------------------------
// validate_load_formula — invalid formulas  [T10–T12]
// ---------------------------------------------------------------------------

/**
 * @brief Formulas validate_load_formula() refuses
 * @param alpp the answer list, reset after each check
 * @param centry_list the complexes a formula may name
 */
static void test_validate_invalid(ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                                  const ocs::tom::ConstList<ocs::tom::CE> centry_list) {
   printf("\n--- validate_load_formula (invalid) ---\n");

   // T10: formula starting with a numeric literal is rejected
   //      (the parser requires the formula to begin with an attribute name)
   CHECK(10, "leading numeric rejected (2*num_proc)",   validate_load_formula("2*num_proc",      alpp, centry_list, "load_formula") == false);
   alpp->reset();

   // T11: comma as decimal separator is invalid — only '.' is accepted
   CHECK(11, "comma decimal separator rejected",        validate_load_formula("2,0+num_proc",    alpp, centry_list, "load_formula") == false);
   alpp->reset();

   // T12: "none" is a reserved keyword; it is not a valid attribute reference
   CHECK(12, "reserved keyword 'none' rejected",        validate_load_formula("none",            alpp, centry_list, "load_formula") == false);
   alpp->reset();
}

// ---------------------------------------------------------------------------
// scaled_mixed_load — formula evaluation  [T13–T21]
//
// scaled_mixed_load() evaluates a load formula against a host's resource
// values and returns the result as a double.
//
// Test setup: num_proc = 4.0
// ---------------------------------------------------------------------------

/**
 * @brief scaled_mixed_load() evaluates a formula over the values of a host
 * @param host the host carrying the complex values
 * @param centry_list the complexes a formula may name
 */
static void test_scaled_mixed_load(const ocs::tom::ConstElement<ocs::tom::EH> host,
                                   const ocs::tom::ConstList<ocs::tom::CE> centry_list) {
   printf("\n--- scaled_mixed_load ---\n");
   double val;
   const ocs::tom::ConstElement<ocs::tom::EH> no_global;
   const ocs::tom::ConstList<ocs::tom::CE> no_adjustments;

   // T13: bare attribute reference evaluates to the attribute's value
   val = scaled_mixed_load("num_proc", no_global, host, centry_list, no_adjustments);
   CHECK(13, "num_proc → 4.0",         feq(val, 4.0));

   // T14: '$'-prefixed reference evaluates to the same value
   val = scaled_mixed_load("$num_proc", no_global, host, centry_list, no_adjustments);
   CHECK(14, "$num_proc → 4.0",        feq(val, 4.0));

   // T15: multiply by 2 → 8.0
   val = scaled_mixed_load("$num_proc*2", no_global, host, centry_list, no_adjustments);
   CHECK(15, "$num_proc*2 → 8.0",      feq(val, 8.0));

   // T16: multiply by 0.5 → 2.0
   val = scaled_mixed_load("$num_proc*0.5", no_global, host, centry_list, no_adjustments);
   CHECK(16, "$num_proc*0.5 → 2.0",    feq(val, 2.0));

   // T17: multiply without '$' prefix — same result
   val = scaled_mixed_load("num_proc*2", no_global, host, centry_list, no_adjustments);
   CHECK(17, "num_proc*2 → 8.0",       feq(val, 8.0));

   // T18: add integer constant
   val = scaled_mixed_load("num_proc+1", no_global, host, centry_list, no_adjustments);
   CHECK(18, "num_proc+1 → 5.0",       feq(val, 5.0));

   // T19: subtract integer constant
   val = scaled_mixed_load("$num_proc-2", no_global, host, centry_list, no_adjustments);
   CHECK(19, "$num_proc-2 → 2.0",      feq(val, 2.0));

   // T20: add fractional constant
   val = scaled_mixed_load("$num_proc+0.1", no_global, host, centry_list, no_adjustments);
   CHECK(20, "$num_proc+0.1 → 4.1",    feq(val, 4.1));

   // T21: leading constant + attribute + fractional constant
   val = scaled_mixed_load("1+$num_proc+0.1", no_global, host, centry_list, no_adjustments);
   CHECK(21, "1+$num_proc+0.1 → 5.1",  feq(val, 5.1));
}

// ---------------------------------------------------------------------------
// scaled_mixed_load — complex names that start like a number word, non-finite weights  [T22–T41]
//
// CS-3472: strtod() was tried on every operand, so a complex named "infiniband" was read as inf
// and the rest of the name failed the formula, and a weight "nan" or "inf" made the load nan or inf.
//
// Test setup: num_proc = 4.0, infiniband = 2.0, nanoseconds = 3.0
// ---------------------------------------------------------------------------

/**
 * @brief scaled_mixed_load() reads an operand as a number only when it starts with a digit or a point
 * @param alpp the answer list, reset after each check
 * @param host the host carrying the complex values
 * @param centry_list the complexes a formula may name
 */
static void test_operand_kind(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::ConstElement<ocs::tom::EH> host,
                              const ocs::tom::ConstList<ocs::tom::CE> centry_list) {
   printf("\n--- scaled_mixed_load (operand kind, CS-3472) ---\n");
   double val;
   const ocs::tom::ConstElement<ocs::tom::EH> no_global;
   const ocs::tom::ConstList<ocs::tom::CE> no_adjustments;

   // T22: the validator accepts a complex whose name starts with "inf"
   CHECK(22, "validate: infiniband accepted",
         validate_load_formula("infiniband", alpp, centry_list, "load_formula") == true);
   alpp->reset();

   // T23: ... and the scheduler reads it as that complex, not as the number inf
   val = scaled_mixed_load("infiniband", no_global, host, centry_list, no_adjustments);
   CHECK(23, "infiniband → 2.0",              feq(val, 2.0));

   // T24: the same as the second term of a sum
   val = scaled_mixed_load("num_proc+infiniband", no_global, host, centry_list, no_adjustments);
   CHECK(24, "num_proc+infiniband → 6.0",     feq(val, 6.0));

   // T25: the same as the weight of a product
   val = scaled_mixed_load("num_proc*infiniband", no_global, host, centry_list, no_adjustments);
   CHECK(25, "num_proc*infiniband → 8.0",     feq(val, 8.0));

   // T26: a weight "nan" is no number and no complex -> error value instead of nan
   val = scaled_mixed_load("num_proc*nan", no_global, host, centry_list, no_adjustments);
   CHECK(26, "num_proc*nan → ERROR_LOAD_VAL", val == ERROR_LOAD_VAL);

   // T27: a weight "inf" likewise
   val = scaled_mixed_load("num_proc*inf", no_global, host, centry_list, no_adjustments);
   CHECK(27, "num_proc*inf → ERROR_LOAD_VAL", val == ERROR_LOAD_VAL);

   // T28: a term "nan" likewise
   val = scaled_mixed_load("num_proc+nan", no_global, host, centry_list, no_adjustments);
   CHECK(28, "num_proc+nan → ERROR_LOAD_VAL", val == ERROR_LOAD_VAL);

   // T29: a number that overflows to inf is rejected
   val = scaled_mixed_load("num_proc*1e999", no_global, host, centry_list, no_adjustments);
   CHECK(29, "num_proc*1e999 → ERROR_LOAD_VAL", val == ERROR_LOAD_VAL);

   // T30: a weight starting with a point is still a number
   val = scaled_mixed_load("num_proc*.5", no_global, host, centry_list, no_adjustments);
   CHECK(30, "num_proc*.5 → 2.0",             feq(val, 2.0));

   // T31: a weight with an exponent is still a number
   val = scaled_mixed_load("num_proc*1e1", no_global, host, centry_list, no_adjustments);
   CHECK(31, "num_proc*1e1 → 40.0",           feq(val, 40.0));

   // T32: a number followed by something that is no operator is an error
   val = scaled_mixed_load("4x+num_proc", no_global, host, centry_list, no_adjustments);
   CHECK(32, "4x+num_proc → ERROR_LOAD_VAL",  val == ERROR_LOAD_VAL);

   // T33: a lone point is no number
   val = scaled_mixed_load("num_proc*.", no_global, host, centry_list, no_adjustments);
   CHECK(33, "num_proc*. → ERROR_LOAD_VAL",   val == ERROR_LOAD_VAL);

   // T34: text after a numeric weight is an error, not ignored
   val = scaled_mixed_load("num_proc*2abc", no_global, host, centry_list, no_adjustments);
   CHECK(34, "num_proc*2abc → ERROR_LOAD_VAL", val == ERROR_LOAD_VAL);

   // T35: a second weight is an error, not ignored
   val = scaled_mixed_load("num_proc*2*3", no_global, host, centry_list, no_adjustments);
   CHECK(35, "num_proc*2*3 → ERROR_LOAD_VAL", val == ERROR_LOAD_VAL);

   // T36: a complex whose name starts with "nan" is read as that complex
   val = scaled_mixed_load("nanoseconds", no_global, host, centry_list, no_adjustments);
   CHECK(36, "nanoseconds → 3.0",             feq(val, 3.0));

   // T37–T40: with the complexes, the validator refuses the weights the scheduler cannot evaluate
   CHECK(37, "validate: num_proc*nan refused",
         validate_load_formula("num_proc*nan", alpp, centry_list, "load_formula") == false);
   alpp->reset();
   CHECK(38, "validate: num_proc*inf refused",
         validate_load_formula("num_proc*inf", alpp, centry_list, "load_formula") == false);
   alpp->reset();
   CHECK(39, "validate: num_proc+nan refused",
         validate_load_formula("num_proc+nan", alpp, centry_list, "load_formula") == false);
   alpp->reset();
   CHECK(40, "validate: num_proc*.5 accepted",
         validate_load_formula("num_proc*.5", alpp, centry_list, "load_formula") == true);
   alpp->reset();

   // T41: without a complex list, as for a configuration read from the spool, a weight "nan" stored by an
   //      earlier version is still read rather than refused
   CHECK(41, "validate without complexes: num_proc*nan read",
         validate_load_formula("num_proc*nan", alpp, ocs::tom::ConstList<ocs::tom::CE>(), "load_formula") == true);
   alpp->reset();
}

// ---------------------------------------------------------------------------
// scaled_mixed_load — division by 0, bit operators, non-finite results  [T42–T53]
//
// CS-3479: a divisor of 0 made the load inf or nan, the bit operators cut their operands to 32 bit (a memory size
// in bytes lost its upper bits) and were undefined for negative ones.
//
// Test setup: num_proc = 4, zero = 0, big = 2^33, neg = -1
// ---------------------------------------------------------------------------

/**
 * @brief scaled_mixed_load() refuses a division by 0 and computes the bit operators on 64 bit
 * @param host the host carrying the complex values
 * @param centry_list the complexes a formula may name
 */
static void test_division_and_bits(const ocs::tom::ConstElement<ocs::tom::EH> host,
                                   const ocs::tom::ConstList<ocs::tom::CE> centry_list) {
   printf("\n--- scaled_mixed_load (division by 0, bit operators, CS-3479) ---\n");
   double val;
   const ocs::tom::ConstElement<ocs::tom::EH> no_global;
   const ocs::tom::ConstList<ocs::tom::CE> no_adjustments;
   constexpr double big = 8589934592.0;   // 2^33

   val = scaled_mixed_load("num_proc/2", no_global, host, centry_list, no_adjustments);
   CHECK(42, "num_proc/2 → 2.0",                  feq(val, 2.0));

   val = scaled_mixed_load("num_proc/0", no_global, host, centry_list, no_adjustments);
   CHECK(43, "num_proc/0 → ERROR_LOAD_VAL",        val == ERROR_LOAD_VAL);

   val = scaled_mixed_load("num_proc/zero", no_global, host, centry_list, no_adjustments);
   CHECK(44, "num_proc/zero (a complex of 0) → ERROR_LOAD_VAL", val == ERROR_LOAD_VAL);

   val = scaled_mixed_load("num_proc+zero/0", no_global, host, centry_list, no_adjustments);
   CHECK(45, "num_proc+zero/0 → ERROR_LOAD_VAL",   val == ERROR_LOAD_VAL);

   val = scaled_mixed_load("num_proc&6", no_global, host, centry_list, no_adjustments);
   CHECK(46, "num_proc&6 → 4.0",                   feq(val, 4.0));

   val = scaled_mixed_load("num_proc^5", no_global, host, centry_list, no_adjustments);
   CHECK(47, "num_proc^5 → 1.0",                   feq(val, 1.0));

   val = scaled_mixed_load("big|1", no_global, host, centry_list, no_adjustments);
   CHECK(48, "big|1 → 2^33 + 1 (was cut to 32 bit)", feq(val, big + 1.0));

   val = scaled_mixed_load("big&big", no_global, host, centry_list, no_adjustments);
   CHECK(49, "big&big → 2^33 (was 0)",             feq(val, big));

   val = scaled_mixed_load("big^1", no_global, host, centry_list, no_adjustments);
   CHECK(50, "big^1 → 2^33 + 1",                   feq(val, big + 1.0));

   val = scaled_mixed_load("neg&1", no_global, host, centry_list, no_adjustments);
   CHECK(51, "neg&1 → ERROR_LOAD_VAL (a negative operand)", val == ERROR_LOAD_VAL);

   val = scaled_mixed_load("num_proc|1e30", no_global, host, centry_list, no_adjustments);
   CHECK(52, "num_proc|1e30 → ERROR_LOAD_VAL (beyond 64 bit)", val == ERROR_LOAD_VAL);

   val = scaled_mixed_load("num_proc*1e308", no_global, host, centry_list, no_adjustments);
   CHECK(53, "num_proc*1e308 → ERROR_LOAD_VAL (infinite)", val == ERROR_LOAD_VAL);
}

// ---------------------------------------------------------------------------

/**
 * @brief Run the checks of this module test
 * @param argc unused
 * @param argv unused
 * @return 0 if every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_sched_load_formula");

   ocs::module_test::install_gcs_model();

   // build a single-entry complex with num_proc = 4
   auto centry_list = ocs::tom::ListPtr<ocs::tom::CE>::create("");
   auto new_centry = ocs::tom::ElementPtr<ocs::tom::CE>::create();
   new_centry->set<CE_name>("num_proc");
   new_centry->set<CE_stringval>("4");
   new_centry->set<CE_doubleval>(4);
   const ocs::tom::Element<ocs::tom::CE> centry = centry_list->push_back(std::move(new_centry));

   // a complex whose name strtod() reads as "inf" (CS-3472), infiniband = 2
   auto new_ib_centry = ocs::tom::ElementPtr<ocs::tom::CE>::create();
   new_ib_centry->set<CE_name>("infiniband");
   new_ib_centry->set<CE_stringval>("2");
   new_ib_centry->set<CE_doubleval>(2);
   const ocs::tom::Element<ocs::tom::CE> ib_centry = centry_list->push_back(std::move(new_ib_centry));

   // a complex whose name strtod() reads as "nan" (CS-3472), nanoseconds = 3
   auto new_ns_centry = ocs::tom::ElementPtr<ocs::tom::CE>::create();
   new_ns_centry->set<CE_name>("nanoseconds");
   new_ns_centry->set<CE_stringval>("3");
   new_ns_centry->set<CE_doubleval>(3);
   const ocs::tom::Element<ocs::tom::CE> ns_centry = centry_list->push_back(std::move(new_ns_centry));

   // complexes for the division and the bit operators (CS-3479): zero = 0, big = 2^33, neg = -1
   std::vector<ocs::tom::Element<ocs::tom::CE>> more_centries;
   for (const auto &[name, value] : {std::pair<const char *, double>{"zero", 0.0}, {"big", 8589934592.0},
                                     {"neg", -1.0}}) {
      auto new_more = ocs::tom::ElementPtr<ocs::tom::CE>::create();
      new_more->set<CE_name>(name);
      new_more->set<CE_stringval>(std::to_string(value).c_str());
      new_more->set<CE_doubleval>(value);
      more_centries.push_back(centry_list->push_back(std::move(new_more)));
   }

   // build a host element carrying the complex values
   auto host_centry_list = ocs::tom::ListPtr<ocs::tom::CE>::create("");
   host_centry_list->push_back(centry.clone());
   host_centry_list->push_back(ib_centry.clone());
   host_centry_list->push_back(ns_centry.clone());
   for (const auto &more : more_centries) {
      host_centry_list->push_back(more.clone());
   }
   auto host = ocs::tom::ElementPtr<ocs::tom::EH>::create();
   host->set<EH_consumable_config_list>(std::move(host_centry_list));

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   test_validate_valid(&answer_list, *centry_list);
   test_validate_invalid(&answer_list, *centry_list);
   test_scaled_mixed_load(*host, *centry_list);
   test_operand_kind(&answer_list, *host, *centry_list);
   test_division_and_bits(*host, *centry_list);

   centry_list.reset();
   host.reset();

   printf("\n%s — %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
