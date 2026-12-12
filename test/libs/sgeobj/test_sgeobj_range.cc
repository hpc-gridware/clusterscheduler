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
 * @brief Unit tests for range in `libs/sgeobj`
 */

#include <cstdio>
#include <initializer_list>
#include <string>

#include "uti/sge_component.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_range.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_RN.h"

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

// ---------------------------------------------------------------------------
// range_get_all_ids  [T01–T03]
//
// range_get_all_ids() reads the (min, max, step) triple from an RN
// element.  On nullptr input all three output parameters are zeroed.
// A freshly created (zeroed) element also produces (0, 0, 0).
// ---------------------------------------------------------------------------

/**
 * @brief range_get_all_ids() [T01-T03]
 */
static void test_range_get_all_ids() {
   printf("\n--- range_get_all_ids ---\n");
   uint32_t mn, mx, st;

   // T01: nullptr range — outputs are zeroed without crashing
   mn = 1; mx = 6; st = 2;
   range_get_all_ids(ocs::tom::ConstElement<ocs::tom::RN>(), &mn, &mx, &st);
   CHECK(1, "nullptr → min=0 max=0 step=0", mn == 0 && mx == 0 && st == 0);

   // T02: freshly created (zeroed) element — also produces (0, 0, 0)
   {
      auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      mn = 1; mx = 6; st = 2;
      range_get_all_ids(*r, &mn, &mx, &st);
      CHECK(2, "zeroed element → min=0 max=0 step=0", mn == 0 && mx == 0 && st == 0);
   }

   // T03: set [1, 6, 2] then read back — roundtrip is exact
   {
      auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      range_set_all_ids(*r, 1, 6, 2);
      range_get_all_ids(*r, &mn, &mx, &st);
      CHECK(3, "set [1,6,2] → get [1,6,2]", mn == 1 && mx == 6 && st == 2);
   }
}

// ---------------------------------------------------------------------------
// range_set_all_ids  [T04–T06]
//
// range_set_all_ids() stores (min, max, step) into an RN element.
// When min == max the step is normalised to 1 regardless of what was passed.
// nullptr input is a documented no-op.
// ---------------------------------------------------------------------------

/**
 * @brief range_set_all_ids() [T04-T06]
 */
static void test_range_set_all_ids() {
   printf("\n--- range_set_all_ids ---\n");

   // T04: nullptr range — no crash, call is silently ignored
   range_set_all_ids(ocs::tom::Element<ocs::tom::RN>(), 1, 6, 2);
   CHECK(4, "nullptr — no crash", true);

   // T05: normal range [1, 6, 2] round-trips correctly
   {
      auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      uint32_t mn, mx, st;
      range_set_all_ids(*r, 1, 6, 2);
      range_get_all_ids(*r, &mn, &mx, &st);
      CHECK(5, "set [1,6,2] stores correctly", mn == 1 && mx == 6 && st == 2);
   }

   // T06: when min == max the step is normalised to 1 (single-element range)
   {
      auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      uint32_t mn, mx, st;
      range_set_all_ids(*r, 5, 5, 2);
      range_get_all_ids(*r, &mn, &mx, &st);
      CHECK(6, "min==max → step normalised to 1", mn == 5 && mx == 5 && st == 1);
   }
}

// ---------------------------------------------------------------------------
// range_get_number_of_ids  [T07–T09]
//
// range_get_number_of_ids() returns 1 + (max - min) / step using integer
// division.  The stored 'max' is a field value, not necessarily the last
// element on the step grid.  For [1, 6, 2] the ids are 1, 3, 5 → 3 ids.
// ---------------------------------------------------------------------------

static void test_range_get_number_of_ids() {
   printf("\n--- range_get_number_of_ids ---\n");

   // T07: [1, 6, 2] — ids are 1, 3, 5 → 3 ids
   {
      auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      range_set_all_ids(*r, 1, 6, 2);
      CHECK(7, "[1,6,2] → 3 ids", range_get_number_of_ids(*r) == 3);
   }

   // T08: [1, 1, 1] — single element → 1 id
   {
      auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      range_set_all_ids(*r, 1, 1, 1);
      CHECK(8, "[1,1,1] → 1 id", range_get_number_of_ids(*r) == 1);
   }

   // T09: [2, 10, 2] — ids are 2, 4, 6, 8, 10 → 5 ids
   {
      auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      range_set_all_ids(*r, 2, 10, 2);
      CHECK(9, "[2,10,2] → 5 ids", range_get_number_of_ids(*r) == 5);
   }
}

// ---------------------------------------------------------------------------
// range_is_id_within  [T10–T14]
//
// range_is_id_within() returns true when id satisfies:
//   id >= min  &&  id <= max  &&  (id - min) % step == 0
//
// For [1, 6, 2] the members on the step grid are 1, 3, 5.
// Note: max=6 is the stored field; 6 itself is NOT a member because
// (6 - 1) % 2 == 1 ≠ 0.
// ---------------------------------------------------------------------------

static void test_range_is_id_within() {
   printf("\n--- range_is_id_within ---\n");
   auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
   range_set_all_ids(*r, 1, 6, 2);   // members: 1, 3, 5

   // T10: first element (min) is within range
   CHECK(10, "[1,6,2]: id=1 is within",   range_is_id_within(*r, 1) == true);

   // T11: last grid element (5) is within range
   CHECK(11, "[1,6,2]: id=5 is within",   range_is_id_within(*r, 5) == true);

   // T12: id=6 is the stored max but falls off the step grid — NOT within
   CHECK(12, "[1,6,2]: id=6 not on grid → not within", range_is_id_within(*r, 6) == false);

   // T13: id beyond max is not within range
   CHECK(13, "[1,6,2]: id=7 beyond max → not within", range_is_id_within(*r, 7) == false);

   // T14: nullptr range — returns false without crashing
   CHECK(14, "nullptr range → false",     range_is_id_within(nullptr, 1) == false);

}

// ---------------------------------------------------------------------------
// range_containes_id_less_than  [T15–T17]
//
// range_containes_id_less_than() returns true when range.min < id.
// The check is on the stored start value only — no step grid traversal.
// ---------------------------------------------------------------------------

static void test_range_containes_id_less_than() {
   printf("\n--- range_containes_id_less_than ---\n");
   auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
   range_set_all_ids(*r, 1, 6, 2);   // min = 1

   // T15: min (1) is less than id (3) → true
   CHECK(15, "[1,6,2]: id=3 → start < id → true",
         range_containes_id_less_than(*r, 3) == true);

   // T16: min (1) equals id (1) — NOT less than → false
   CHECK(16, "[1,6,2]: id=1 → start == id → false",
         range_containes_id_less_than(*r, 1) == false);

   // T17: nullptr range — returns false without crashing
   CHECK(17, "nullptr range → false",
         range_containes_id_less_than(nullptr, 3) == false);

}

// ---------------------------------------------------------------------------
// range_correct_end  [T18–T19]
//
// range_correct_end() adjusts the stored max so it falls exactly on the step
// grid.  If (max - min) % step != 0, max is lowered to min + floor((max-min)/step)*step.
// A max that is already aligned is left unchanged.
// ---------------------------------------------------------------------------

static void test_range_correct_end() {
   printf("\n--- range_correct_end ---\n");
   uint32_t mn, mx, st;

   // T18: [1, 6, 2] — 6 is off the grid (5 is the true last) → corrected to [1, 5, 2]
   {
      auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      range_set_all_ids(*r, 1, 6, 2);
      range_correct_end(*r);
      range_get_all_ids(*r, &mn, &mx, &st);
      CHECK(18, "[1,6,2] corrected to [1,5,2]", mn == 1 && mx == 5 && st == 2);
   }

   // T19: [1, 7, 2] — 7 is already on the grid (1,3,5,7) → unchanged
   {
      auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      range_set_all_ids(*r, 1, 7, 2);
      range_correct_end(*r);
      range_get_all_ids(*r, &mn, &mx, &st);
      CHECK(19, "[1,7,2] already aligned — unchanged", mn == 1 && mx == 7 && st == 2);
   }
}

// ---------------------------------------------------------------------------
// range_list_insert_id / range_list_is_id_within  [T20–T23]
//
// range_list_insert_id() adds a single id to a range list, creating or
// extending range elements as needed.  range_list_is_id_within() checks
// membership across all ranges in the list.
// ---------------------------------------------------------------------------

/**
 * @brief range_list_insert_id() and range_list_is_id_within() [T20-T23]
 */
static void test_range_list_insert_and_query() {
   printf("\n--- range_list_insert_id / range_list_is_id_within ---\n");
   ocs::tom::ListPtr<ocs::tom::RN> rl;
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T20: list starts empty — id not found before insert
   CHECK(20, "empty list: id 5 not found", range_list_is_id_within(rl, 5) == false);

   // T21: insert id 5 — now found in the list
   range_list_insert_id(rl, &al, 5);
   CHECK(21, "after insert 5: id 5 found", range_list_is_id_within(rl, 5) == true);

   // T22: insert id 7 — both 5 and 7 are found; 6 is not
   range_list_insert_id(rl, &al, 7);
   CHECK(22, "after insert 7: id 7 found", range_list_is_id_within(rl, 7) == true);
   CHECK(23, "id 6 not in list (was not inserted)", range_list_is_id_within(rl, 6) == false);

   al.reset();
}

// ---------------------------------------------------------------------------
// range_list_is_empty  [T24–T25]
//
// range_list_is_empty() returns true for a nullptr or zero-element list.
// ---------------------------------------------------------------------------

/**
 * @brief range_list_is_empty() [T24-T25]
 */
static void test_range_list_is_empty() {
   printf("\n--- range_list_is_empty ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T24: nullptr list — considered empty
   CHECK(24, "nullptr list is empty", range_list_is_empty(ocs::tom::ConstList<ocs::tom::RN>()) == true);

   // T25: list with one id — not empty
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      range_list_insert_id(rl, &al, 3);
      CHECK(25, "list with id 3 is not empty", range_list_is_empty(rl) == false);
   }

   al.reset();
}

// ---------------------------------------------------------------------------
// range_list_get_first_id / range_list_get_last_id  [T26–T27]
//
// These functions return the start of the first range element and the end of
// the last range element respectively.  For an empty list they return 0.
// ---------------------------------------------------------------------------

/**
 * @brief range_list_get_first_id() and range_list_get_last_id() [T26-T27]
 */
static void test_range_list_first_last() {
   printf("\n--- range_list_get_first_id / range_list_get_last_id ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // build list: insert 1, 3, 5 → after compress these form a range [1-5:2]
   ocs::tom::ListPtr<ocs::tom::RN> rl;
   range_list_insert_id(rl, &al, 1);
   range_list_insert_id(rl, &al, 3);
   range_list_insert_id(rl, &al, 5);

   // T26: first id is 1
   CHECK(26, "first id is 1", range_list_get_first_id(rl, &al) == 1);

   // T27: last id is 5
   CHECK(27, "last id is 5", range_list_get_last_id(rl, &al) == 5);

   al.reset();
}

// ---------------------------------------------------------------------------
// range_list_get_number_of_ids  [T28–T29]
//
// Returns the total count of distinct ids across all ranges in the list.
// An empty or nullptr list returns 0.
// ---------------------------------------------------------------------------

/**
 * @brief range_list_get_number_of_ids() [T28-T29]
 */
static void test_range_list_number_of_ids() {
   printf("\n--- range_list_get_number_of_ids ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T28: nullptr list — 0 ids
   CHECK(28, "nullptr list → 0 ids", range_list_get_number_of_ids(ocs::tom::ConstList<ocs::tom::RN>()) == 0);

   // T29: list with ids 1, 2, 3, 4, 5 inserted individually → 5 ids
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      for (uint32_t i = 1; i <= 5; i++) {
         range_list_insert_id(rl, &al, i);
      }
      CHECK(29, "5 inserted ids → count 5", range_list_get_number_of_ids(rl) == 5);
   }

   al.reset();
}

// ---------------------------------------------------------------------------
// range_list_parse_from_string  [T30–T33]
//
// Parses a human-readable range string (e.g. "1-5:2", "3", "1-3") into an
// RN list.  Returns true on success, false on error.
// ---------------------------------------------------------------------------

/**
 * @brief range_list_parse_from_string() [T30-T33]
 */
static void test_range_list_parse_from_string() {
   printf("\n--- range_list_parse_from_string ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T30: simple single id "3" — parses to a one-element list containing id 3
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      bool ok = range_list_parse_from_string(rl, &al, "3", false, true, false);
      CHECK(30, "\"3\" parses successfully", ok == true);
      CHECK(31, "\"3\" → contains id 3", range_list_is_id_within(rl, 3) == true);
      al.reset();
   }

   // T32: stepped range "1-5:2" — ids are 1, 3, 5 → 3 ids total
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      bool ok = range_list_parse_from_string(rl, &al, "1-5:2", false, true, false);
      CHECK(32, "\"1-5:2\" parses successfully", ok == true);
      CHECK(33, "\"1-5:2\" → 3 ids (1,3,5)", range_list_get_number_of_ids(rl) == 3);
      al.reset();
   }
}

// ---------------------------------------------------------------------------
// range_is_id_within — id between grid points  [T34]
//
// Additional scenario: an id that falls within [min, max] but is not on the
// step grid must be rejected.  This complements T12 (id == stored max).
// ---------------------------------------------------------------------------

static void test_range_is_id_within_extended() {
   printf("\n--- range_is_id_within (step-grid check) ---\n");
   auto r = ocs::tom::ElementPtr<ocs::tom::RN>::create();
   range_set_all_ids(*r, 1, 6, 2);   // members: 1, 3, 5

   // T34: id=2 is in [1,6] but not on the step grid → false
   CHECK(34, "[1,6,2]: id=2 in bounds but off grid → false",
         range_is_id_within(*r, 2) == false);

}

// ---------------------------------------------------------------------------
// range_list_remove_id  [T35–T37]
//
// range_list_remove_id() removes a single id from a range list, splitting or
// shrinking the affected range element as necessary:
//   - single-element range → range element deleted, list freed when empty
//   - id at start → start advances by one step
//   - id in the middle → range is split into two separate elements
// ---------------------------------------------------------------------------

/**
 * @brief range_list_remove_id() [T35-T40]
 */
static void test_range_list_remove_id() {
   printf("\n--- range_list_remove_id ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T35: remove the only id from a list → list becomes nullptr (freed)
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      range_list_insert_id(rl, &al, 5);
      range_list_remove_id(rl, &al, 5);
      CHECK(35, "remove only id → list is nullptr", rl == nullptr);
   }

   // T36: remove start of a multi-id range → start advances by step
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      for (uint32_t i = 1; i <= 5; i++) {
         range_list_insert_id(rl, &al, i);
      }
      // list is 1-5:1; remove id 1 → 2-5:1
      range_list_remove_id(rl, &al, 1);
      CHECK(36, "remove start: id 1 gone",  range_list_is_id_within(rl, 1) == false);
      CHECK(37, "remove start: id 2 still present", range_list_is_id_within(rl, 2) == true);
   }

   // T37: remove id from middle of range → range splits; both sides remain
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      for (uint32_t i = 1; i <= 5; i++) {
         range_list_insert_id(rl, &al, i);
      }
      // list is 1-5:1; remove id 3 → {1,2} and {4,5}
      range_list_remove_id(rl, &al, 3);
      CHECK(38, "remove middle: id 3 gone",         range_list_is_id_within(rl, 3) == false);
      CHECK(39, "remove middle: id 2 still present", range_list_is_id_within(rl, 2) == true);
      CHECK(40, "remove middle: id 4 still present", range_list_is_id_within(rl, 4) == true);
   }

   al.reset();
}

// ---------------------------------------------------------------------------
// range_list_sort_uniq_compress  [T41–T42]
//
// range_list_sort_uniq_compress() sorts the list by start id, removes
// overlapping/duplicate ids, and merges adjacent ranges.  After the call
// the list is in canonical (sorted, non-overlapping, compressed) form.
// ---------------------------------------------------------------------------

/**
 * @brief range_list_sort_uniq_compress() [T41-T43]
 */
static void test_range_list_sort_uniq_compress() {
   printf("\n--- range_list_sort_uniq_compress ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // Build an unordered list: insert 5, 3, 1 individually
   ocs::tom::ListPtr<ocs::tom::RN> rl;
   range_list_insert_id(rl, &al, 5);
   range_list_insert_id(rl, &al, 3);
   range_list_insert_id(rl, &al, 1);

   range_list_sort_uniq_compress(rl, &al, true);

   // T41: all three ids are still present after compression
   CHECK(41, "after compress: id 1 present", range_list_is_id_within(rl, 1) == true);
   CHECK(42, "after compress: id 5 present", range_list_is_id_within(rl, 5) == true);

   // T42: total count is preserved (no ids lost or duplicated)
   CHECK(43, "after compress: 3 ids total", range_list_get_number_of_ids(rl) == 3);

   al.reset();
}

// ---------------------------------------------------------------------------
// range_list_get_average  [T44–T45]
//
// range_list_get_average() returns the arithmetic mean of all ids in the list.
// An optional upperbound caps the max of each range before averaging.
// Returns 0 for a nullptr or empty list.
// ---------------------------------------------------------------------------

/**
 * @brief range_list_get_average() [T44-T45]
 */
static void test_range_list_get_average() {
   printf("\n--- range_list_get_average ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T44: average of ids 1,2,3,4,5 → 3.0
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      for (uint32_t i = 1; i <= 5; i++) {
         range_list_insert_id(rl, &al, i);
      }
      double avg = range_list_get_average(rl, 0);
      CHECK(44, "average of 1-5 → 3.0", avg == 3.0);
   }

   // T45: nullptr list → average is 0
   CHECK(45, "nullptr list → average 0", range_list_get_average(ocs::tom::ConstList<ocs::tom::RN>(), 0) == 0.0);

   al.reset();
}

// ---------------------------------------------------------------------------
// Set operations  [T46–T51]
//
// range_list_calculate_union_set()       — all ids from both lists
// range_list_calculate_difference_set()  — ids in list1 that are not in list2
// range_list_calculate_intersection_set()— ids present in both lists
// ---------------------------------------------------------------------------

/**
 * @brief Builds a range list by inserting the given ids one by one.
 * @param ids the ids to insert, in insertion order
 * @return the range list owning the inserted ids
 */
static ocs::tom::ListPtr<ocs::tom::RN> make_range_list(std::initializer_list<uint32_t> ids) {
   ocs::tom::ListPtr<ocs::tom::RN> rl;
   ocs::tom::ListPtr<ocs::tom::AN> al;
   for (uint32_t id : ids) {
      range_list_insert_id(rl, &al, id);
   }
   al.reset();
   return rl;
}

/**
 * @brief Union, difference and intersection of range lists [T46-T54]
 */
static void test_set_operations() {
   printf("\n--- set operations ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // union: {1,2} ∪ {4,5} → {1,2,4,5}
   {
      auto a = make_range_list({1, 2});
      auto b = make_range_list({4, 5});
      ocs::tom::ListPtr<ocs::tom::RN> u;
      range_list_calculate_union_set(u, &al, a, b);
      CHECK(46, "union {1,2}+{4,5}: id 1 present", range_list_is_id_within(u, 1) == true);
      CHECK(47, "union {1,2}+{4,5}: id 4 present", range_list_is_id_within(u, 4) == true);
      CHECK(48, "union {1,2}+{4,5}: 4 ids total",  range_list_get_number_of_ids(u) == 4);
   }

   // difference: {1,2,3,4,5} − {2,4} → {1,3,5}
   {
      auto a = make_range_list({1, 2, 3, 4, 5});
      auto b = make_range_list({2, 4});
      ocs::tom::ListPtr<ocs::tom::RN> d;
      range_list_calculate_difference_set(d, &al, a, b);
      CHECK(49, "diff {1-5}-{2,4}: id 3 present", range_list_is_id_within(d, 3) == true);
      CHECK(50, "diff {1-5}-{2,4}: id 2 absent",  range_list_is_id_within(d, 2) == false);
      CHECK(51, "diff {1-5}-{2,4}: 3 ids total",  range_list_get_number_of_ids(d) == 3);
   }

   // intersection: {1,2,3} ∩ {2,3,4} → {2,3}
   {
      auto a = make_range_list({1, 2, 3});
      auto b = make_range_list({2, 3, 4});
      ocs::tom::ListPtr<ocs::tom::RN> i;
      range_list_calculate_intersection_set(i, &al, a, b);
      CHECK(52, "intersect {1-3}∩{2-4}: id 2 present", range_list_is_id_within(i, 2) == true);
      CHECK(53, "intersect {1-3}∩{2-4}: id 1 absent",  range_list_is_id_within(i, 1) == false);
      CHECK(54, "intersect {1-3}∩{2-4}: 2 ids total",  range_list_get_number_of_ids(i) == 2);
   }

   al.reset();
}

// ---------------------------------------------------------------------------
// range_list_containes_id_less_than  [T55–T56]
//
// List-level wrapper: returns true if any range in the list has start < id.
// ---------------------------------------------------------------------------

/**
 * @brief range_list_containes_id_less_than() [T55-T56]
 */
static void test_range_list_containes_id_less_than() {
   printf("\n--- range_list_containes_id_less_than ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   auto rl = make_range_list({3, 4, 5});

   // T55: list start (3) is less than id 5 → true
   CHECK(55, "list start 3 < id 5 → true",
         range_list_containes_id_less_than(rl, 5) == true);

   // T56: list start (3) equals id 3 — not strictly less than → false
   CHECK(56, "list start 3 == id 3 → false",
         range_list_containes_id_less_than(rl, 3) == false);

   al.reset();
}

// ---------------------------------------------------------------------------
// range_list_get_first_id / range_list_get_last_id — nullptr list  [T57]
//
// Both functions return 0 and add an error to the answer list when the list
// is nullptr or empty.
// ---------------------------------------------------------------------------

/**
 * @brief range_list_get_first_id() and range_list_get_last_id() on an empty list [T57-T58]
 */
static void test_range_list_first_last_nullptr() {
   printf("\n--- range_list_get_first_id / last — nullptr ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T57: nullptr list → first id is 0
   CHECK(57, "nullptr list → first id 0", range_list_get_first_id(ocs::tom::ConstList<ocs::tom::RN>(), &al) == 0);

   // T58: nullptr list → last id is 0
   CHECK(58, "nullptr list → last id 0", range_list_get_last_id(ocs::tom::ConstList<ocs::tom::RN>(), &al) == 0);

   al.reset();
}

// ---------------------------------------------------------------------------
// range_list_parse_from_string — additional cases  [T59–T65]
// ---------------------------------------------------------------------------

/**
 * @brief range_list_parse_from_string(), additional cases [T59-T65]
 */
static void test_range_list_parse_extended() {
   printf("\n--- range_list_parse_from_string (extended) ---\n");
   ocs::tom::ListPtr<ocs::tom::AN> al;

   // T59: contiguous range "1-3" (no explicit step) → ids 1, 2, 3 → 3 ids
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      bool ok = range_list_parse_from_string(rl, &al, "1-3", false, true, false);
      CHECK(59, "\"1-3\" parses successfully", ok == true);
      CHECK(60, "\"1-3\" → 3 ids", range_list_get_number_of_ids(rl) == 3);
      CHECK(61, "\"1-3\" → id 2 present", range_list_is_id_within(rl, 2) == true);
      al.reset();
   }

   // T62: a single unparseable token is treated as "undefined" (returns true, empty list)
   //      — documents current behavior; this mirrors the NONE sentinel convention
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      bool ok = range_list_parse_from_string(rl, &al, "abc", false, true, false);
      CHECK(62, "single unparseable token treated as undefined → true", ok == true);
      CHECK(63, "undefined parse → list is empty", range_list_is_empty(rl));
      al.reset();
   }

   // T64: valid first token followed by an invalid second token → parse fails
   //      (the second token may not be undefined after a valid first range)
   {
      ocs::tom::ListPtr<ocs::tom::RN> rl;
      bool ok = range_list_parse_from_string(rl, &al, "1,abc", false, true, false);
      // the list parsed before the error is freed, not left behind (CS-3066)
      CHECK(64, "valid then invalid token → parse fails and leaves no list", ok == false && rl == nullptr);
      al.reset();
   }

   // T65: a list the caller discards right after the parse is freed by its handle (CS-3066); the typed form
   // always has a target, the former "no target list" case of the raw overload is gone with it
   {
      ocs::tom::ListPtr<ocs::tom::RN> discarded;
      bool ok = range_list_parse_from_string(discarded, &al, "1-3,5", false, true, false);
      CHECK(65, "parse into a discarded list succeeds; nothing is left behind under the address sanitizer",
            ok == true && al == nullptr);
      al.reset();
   }
}

// ---------------------------------------------------------------------------
// range_list_move_first_n_ids  [T66–T75]
//
// Moves the first n ids of a list with several ranges into a second list
// (CS-3108: the count used to end only the inner loop, so every id of the
// following ranges was moved as well, and n == 0 moved everything).
// ---------------------------------------------------------------------------

/**
 * @brief Moves the first n ids of the list {1-3, 7-10} and checks both lists
 * @param n the number of ids to move
 * @param moved out: number of ids in the destination afterwards
 * @param left out: number of ids left in the source afterwards
 * @return true when the destination holds exactly the n smallest ids
 */
static bool move_first_n(const uint32_t n, uint32_t &moved, uint32_t &left) {
   auto src = make_range_list({1, 2, 3, 7, 8, 9, 10});
   ocs::tom::ListPtr<ocs::tom::RN> dst;
   range_list_move_first_n_ids(src, nullptr, dst, n);
   moved = range_list_get_number_of_ids(dst);
   left = range_list_get_number_of_ids(src);
   const uint32_t ids[] = {1, 2, 3, 7, 8, 9, 10};
   bool ok = true;
   for (uint32_t i = 0; i < 7; i++) {
      ok = ok && range_list_is_id_within(dst, ids[i]) == (i < n);
      ok = ok && range_list_is_id_within(src, ids[i]) == (i >= n);
   }
   return ok;
}

/**
 * @brief range_list_move_first_n_ids() with several ranges [T66-T75]
 */
static void test_range_list_move_first_n_ids() {
   printf("\n--- range_list_move_first_n_ids ---\n");
   uint32_t moved;
   uint32_t left;

   CHECK(66, "n == 0 moves nothing", move_first_n(0, moved, left) && moved == 0 && left == 7);
   CHECK(67, "n smaller than the first range moves 2 ids", move_first_n(2, moved, left) && moved == 2 && left == 5);
   CHECK(68, "n equal to the first range moves 3 ids", move_first_n(3, moved, left) && moved == 3 && left == 4);
   CHECK(69, "n reaching into the second range moves 5 ids", move_first_n(5, moved, left) && moved == 5 && left == 2);
   CHECK(70, "n equal to all ids moves 7 ids", move_first_n(7, moved, left) && moved == 7 && left == 0);
   CHECK(71, "n larger than all ids moves 7 ids", move_first_n(20, moved, left) && moved == 7 && left == 0);

   // the emptied source is freed, not left behind as an empty list
   {
      auto src = make_range_list({1, 2, 3, 7});
      ocs::tom::ListPtr<ocs::tom::RN> dst;
      range_list_move_first_n_ids(src, nullptr, dst, 4);
      CHECK(72, "emptied source is freed", src == nullptr);
   }

   // ranges with a step
   {
      ocs::tom::ListPtr<ocs::tom::AN> al;
      ocs::tom::ListPtr<ocs::tom::RN> src;
      // the parser keeps the ranges in no particular order, the ids are moved in list order
      range_list_parse_from_string(src, &al, "1-9:2,20-30:5", false, true, false);
      range_list_sort_uniq_compress(*src, &al, true);
      ocs::tom::ListPtr<ocs::tom::RN> dst;
      range_list_move_first_n_ids(src, nullptr, dst, 6);
      CHECK(73, "stepped ranges: 6 ids moved", range_list_get_number_of_ids(dst) == 6);
      CHECK(74, "stepped ranges: 20 moved, 25 stays",
            range_list_is_id_within(dst, 20) && !range_list_is_id_within(dst, 25) &&
            range_list_is_id_within(src, 25));
      CHECK(75, "stepped ranges: 2 ids left", range_list_get_number_of_ids(src) == 2);
      al.reset();
   }
}

// ---------------------------------------------------------------------------
// range_parse_from_string — strict numbers and separators (CS-3464)  [T76–T111]
// ---------------------------------------------------------------------------

/**
 * @brief Does a range specifier parse to exactly the given range?
 * @param text the specifier
 * @param step_allowed whether a `:step` suffix may appear
 * @param inf_allowed whether an open upper bound may appear
 * @param min the expected lower bound
 * @param max the expected upper bound
 * @param step the expected step
 * @return true if the specifier parsed without an error to that range
 */
static bool parses_to(const char *text, const bool step_allowed, const bool inf_allowed, const uint32_t min,
                      const uint32_t max, const uint32_t step) {
   ocs::tom::ListPtr<ocs::tom::AN> al;
   const auto r = range_parse_from_string(&al, text, step_allowed, inf_allowed);
   const bool ok = r != nullptr && al == nullptr && r->get<RN_min>() == min && r->get<RN_max>() == max &&
                   r->get<RN_step>() == step;
   if (!ok) {
      printf("      \"%s\" gave %s\n", text,
             r == nullptr ? "no range" : (std::to_string(r->get<RN_min>()) + "-" + std::to_string(r->get<RN_max>()) +
                                         ":" + std::to_string(r->get<RN_step>())).c_str());
   }
   return ok;
}

/**
 * @brief Is a range specifier refused with an error message?
 * @param text the specifier
 * @param step_allowed whether a `:step` suffix may appear
 * @param inf_allowed whether an open upper bound may appear
 * @return true if no range came back and the answer list holds an error
 */
static bool is_refused(const char *text, const bool step_allowed, const bool inf_allowed) {
   ocs::tom::ListPtr<ocs::tom::AN> al;
   const auto r = range_parse_from_string(&al, text, step_allowed, inf_allowed);
   const bool ok = r == nullptr && al != nullptr && answer_list_has_error(&al);
   if (!ok) {
      printf("      \"%s\" gave %s\n", text,
             r == nullptr ? "no range and no error" : (std::to_string(r->get<RN_min>()) + "-" +
                                                      std::to_string(r->get<RN_max>()) + ":" +
                                                      std::to_string(r->get<RN_step>())).c_str());
   }
   return ok;
}

/**
 * @brief range_parse_from_string() reads decimal numbers up to 4294967295 and checks the separators strictly
 */
static void test_range_parse_strict() {
   printf("\n--- range_parse_from_string (strict, CS-3464) ---\n");

   // forms written by the writers and documented for qsub -t, PE ranges, gid_range, processors and RSMAP ids
   CHECK(76, "\"5\" → 5-5",                       parses_to("5", true, false, 5, 5, 1));
   CHECK(77, "\"1-10:2\" → 1-10:2",               parses_to("1-10:2", true, false, 1, 10, 2));
   CHECK(78, "\"1-10\" → 1-10",                   parses_to("1-10", true, false, 1, 10, 1));
   CHECK(79, "\"-4\" (PE) → 1-4",                 parses_to("-4", false, true, 1, 4, 1));
   CHECK(80, "\"2-\" (PE) → 2-infinity",          parses_to("2-", false, true, 2, RANGE_INFINITY, 1));
   CHECK(81, "\"10-1\" → 1-10",                   parses_to("10-1", false, false, 1, 10, 1));
   CHECK(82, "\"0\" → 0-0",                       parses_to("0", false, false, 0, 0, 1));
   CHECK(83, "\"20000-20100\" (gid_range)",       parses_to("20000-20100", false, false, 20000, 20100, 1));
   CHECK(84, "\"4294967295\" → largest id",       parses_to("4294967295", false, false, 4294967295U, 4294967295U, 1));
   CHECK(85, "blanks around the specifier",       parses_to(" 1-10 ", true, false, 1, 10, 1));
   CHECK(86, "blank in front of a number",        parses_to("1- 5", false, false, 1, 5, 1));
   CHECK(87, "\"010\" is decimal 10",             parses_to("010", false, false, 10, 10, 1));

   // the separators are checked strictly: strtol() took "5x6" as 5-6, "5x" as 5-infinity, "1.5" as 1-5
   CHECK(88, "\"5x6\" refused",                   is_refused("5x6", true, true));
   CHECK(89, "\"5x\" refused",                    is_refused("5x", true, true));
   CHECK(90, "\"1.5\" refused",                   is_refused("1.5", false, false));
   CHECK(91, "\"1--5\" refused",                  is_refused("1--5", false, false));
   CHECK(92, "\"+5\" refused",                    is_refused("+5", false, false));
   CHECK(93, "\"5:2\" refused",                   is_refused("5:2", true, false));
   CHECK(94, "\"0x10\" refused",                  is_refused("0x10", false, false));
   CHECK(95, "\"abc\" refused",                   is_refused("abc", false, false));
   CHECK(96, "\"1-10x\" refused",                 is_refused("1-10x", true, false));
   CHECK(97, "\"1-10:2\" without step refused",   is_refused("1-10:2", false, false));

   // numbers beyond 32 bit were cut to another number
   CHECK(98, "\"4294967296\" refused",            is_refused("4294967296", false, false));
   CHECK(99, "\"1-4294967296\" refused",          is_refused("1-4294967296", false, false));
   CHECK(100, "\"-4294967296\" (PE) refused",     is_refused("-4294967296", false, true));

   // the step is a decimal number from 1 on; strtod() took "2.0", "0x2" and "1e10" (beyond 32 bit)
   CHECK(101, "\"1-10:0\" refused",               is_refused("1-10:0", true, false));
   CHECK(102, "\"1-10:-2\" refused",              is_refused("1-10:-2", true, false));
   CHECK(103, "\"1-10:2.0\" refused",             is_refused("1-10:2.0", true, false));
   CHECK(104, "\"1-10:0x2\" refused",             is_refused("1-10:0x2", true, false));
   CHECK(105, "\"1-10:1e10\" refused",            is_refused("1-10:1e10", true, false));
   CHECK(106, "\"1-10:4294967296\" refused",      is_refused("1-10:4294967296", true, false));
   CHECK(107, "\"1-10:2x\" refused",              is_refused("1-10:2x", true, false));
   CHECK(108, "\"1-10:\" refused",                is_refused("1-10:", true, false));

   // the RSMAP id parser asks range_parse_get_ids(): "1.5" and "0x1" are ids, not the ranges 1-5 and 0-1
   uint32_t start = 0;
   uint32_t end = 0;
   uint32_t step = 0;
   CHECK(109, "RSMAP \"1.5\" is no range",        !range_parse_get_ids("1.5", 0, start, end, step));
   CHECK(110, "RSMAP \"0x1\" is no range",        !range_parse_get_ids("0x1", 0, start, end, step));
   CHECK(111, "RSMAP \"0-3\" is the range 0-3",
         range_parse_get_ids("0-3", 0, start, end, step) && start == 0 && end == 3 && step == 1);
}

// ---------------------------------------------------------------------------
// ocs_range_append / ocs_range_list_append and their dstring bridges  [T112–T125]
//
// Pins the text of a range and of a range list, the comma that a range gets
// when the string is not empty, and that the bridges leave the text of an
// untouched dstring nullptr when there is nothing to append (CS-3463).
// ---------------------------------------------------------------------------

/**
 * @brief Build a range list from (start, end, step) triples, without compressing them
 * @param ranges the triples
 * @return the list
 */
static ocs::tom::ListPtr<ocs::tom::RN>
make_ranges(const std::initializer_list<std::initializer_list<uint32_t>> ranges) {
   auto rl = ocs::tom::ListPtr<ocs::tom::RN>::create("");
   for (const auto &triple : ranges) {
      const auto *v = triple.begin();
      auto range = ocs::tom::ElementPtr<ocs::tom::RN>::create();
      range_set_all_ids(*range, v[0], v[1], v[2]);
      rl->push_back(std::move(range));
   }
   return rl;
}

/**
 * @brief The text of ranges and range lists [T112-T125]
 * @return nothing
 */
static void test_range_print() {
   printf("\n--- ocs_range_append / ocs_range_list_append ---\n");

   std::string out;
   CHECK(112, "single id", ocs_range_append(out, 5, 5, 1, false, false, false) == "5");
   out.clear();
   CHECK(113, "single id always as range", ocs_range_append(out, 5, 5, 1, false, false, true) == "5-5");
   out.clear();
   CHECK(114, "two ids one step apart", ocs_range_append(out, 1, 3, 2, false, false, false) == "1,3");
   out.clear();
   CHECK(115, "range with step", ocs_range_append(out, 1, 9, 2, false, false, false) == "1-9:2");
   out.clear();
   CHECK(116, "range, step ignored", ocs_range_append(out, 1, 9, 2, true, false, false) == "1-9");
   out.clear();
   CHECK(117, "range, comma as separator", ocs_range_append(out, 1, 9, 2, false, true, false) == "1,9,2");
   out = "x";
   CHECK(118, "a string that is not empty gets a comma first",
         ocs_range_append(out, 5, 5, 1, false, false, false) == "x,5");

   const auto rl = make_ranges({{1, 3, 1}, {7, 7, 1}});
   CHECK(119, "list of two ranges", ocs_range_list_text(rl, true, false, false) == "1-3,7");
   CHECK(120, "empty handle", ocs_range_list_text(ocs::tom::ConstList<ocs::tom::RN>(), true, false, false) ==
                              "UNDEFINED");
   const auto empty = ocs::tom::ListPtr<ocs::tom::RN>::create("");
   CHECK(121, "list without ranges", ocs_range_list_text(empty, true, false, false).empty());

   dstring ds = DSTRING_INIT;
   range_list_print_to_string(empty, &ds, true, false, false);
   CHECK(122, "bridge: nothing appended leaves the text nullptr", sge_dstring_get_string(&ds) == nullptr);
   range_list_print_to_string(rl, &ds, true, false, false);
   CHECK(123, "bridge: list onto an empty dstring",
         sge_dstring_get_string(&ds) != nullptr && std::string(sge_dstring_get_string(&ds)) == "1-3,7");
   sge_dstring_copy_string(&ds, "x");
   range_list_print_to_string(rl, &ds, true, false, false);
   CHECK(124, "bridge: list onto a dstring holding text gets a comma first",
         std::string(sge_dstring_get_string(&ds)) == "x,1-3,7");
   sge_dstring_copy_string(&ds, "a");
   range_to_dstring(5, 5, 1, &ds, false, false, false);
   CHECK(125, "bridge: single range onto a dstring holding text", std::string(sge_dstring_get_string(&ds)) == "a,5");
   sge_dstring_free(&ds);
}

// ---------------------------------------------------------------------------

/**
 * @brief Run the checks of the range module
 * @param argc unused
 * @param argv unused
 * @return 0 if every check holds, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   component_set_daemonized(true);   // suppress sge_log stderr output during tests
   ocs::module_test::install_gcs_model();

   test_range_get_all_ids();
   test_range_set_all_ids();
   test_range_get_number_of_ids();
   test_range_is_id_within();
   test_range_containes_id_less_than();
   test_range_correct_end();
   test_range_list_insert_and_query();
   test_range_list_is_empty();
   test_range_list_first_last();
   test_range_list_number_of_ids();
   test_range_list_parse_from_string();
   test_range_is_id_within_extended();
   test_range_list_remove_id();
   test_range_list_sort_uniq_compress();
   test_range_list_get_average();
   test_set_operations();
   test_range_list_containes_id_less_than();
   test_range_list_first_last_nullptr();
   test_range_list_parse_extended();
   test_range_list_move_first_n_ids();
   test_range_parse_strict();
   test_range_print();

   printf("\n%s — %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
