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

/* CS-1338: focused unit tests for read_CE_stringval_host — the flatfile
 * reader for RSMAP complex_values entries. Covers bare IDs (regression),
 * ranges, mixed range+ID input, the new per-instance characteristics
 * grammar, and the negative cases the reader must reject at syntax time
 * (validation is a separate layer; not exercised here). */

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>

#include <sys/wait.h>
#include <unistd.h>

#include "uti/sge_dstring.h"
#include "uti/sge_rmon_macros.h"

#include "cull/cull_list.h"

#include "sgeobj/cull/sge_all_listsL.h"
#include "sgeobj/sge_centry.h"
#include "spool/flatfile/sge_flatfile_obj_rsmap.h"

#include <sge_log.h>

namespace {

/* Small test harness — a compact TEST_ASSERT that logs the failing test's
 * name plus the failed expression, keeps counting rather than aborting, and
 * lets each test return non-zero if any assertion failed. */

static int g_failures = 0;
static const char *g_current = "?";

#define T_START(name) do { g_current = (name); printf("== %s ==\n", g_current); } while (0)
#define T_ASSERT(cond) do {                                                    \
   if (!(cond)) {                                                              \
      fprintf(stderr, "[%s] assertion failed: %s (line %d)\n",                 \
              g_current, #cond, __LINE__);                                     \
      ++g_failures;                                                            \
      return 1;                                                                \
   }                                                                           \
} while (0)

/* Build a fresh CE_Type element ready for read_CE_stringval_host to fill in. */
static lListElem *
make_rsmap_ce(const char *name) {
   lListElem *ce = lCreateElem(CE_Type);
   lSetString(ce, CE_name, name);
   lSetUlong(ce, CE_valtype, TYPE_RSMAP);
   return ce;
}

/* read_CE_stringval_host expects a mutable buffer (sge_strtok_r modifies it),
 * so hand it a strdup and free after. */
static int
run_reader(lListElem *ce, const char *input, lList **alp) {
   char *buf = strdup(input);
   int rc = read_CE_stringval_host(ce, CE_stringval, buf, alp);
   free(buf);
   return rc;
}

/* Write a CE back out the way qconf (spool == false) or classic spooling
 * (spool == true) does and return what it produced, so that a value can be
 * read in and written out again. */
static std::string
run_writer(const lListElem *ce, const bool spool = false) {
   dstring buffer = DSTRING_INIT;
   lList *alp = nullptr;
   if (spool) {
      write_CE_stringval_host_spool(ce, CE_stringval, &buffer, &alp);
   } else {
      write_CE_stringval_host(ce, CE_stringval, &buffer, &alp);
   }
   std::string out{sge_dstring_get_string(&buffer) == nullptr ? "" : sge_dstring_get_string(&buffer)};
   sge_dstring_free(&buffer);
   lFreeList(&alp);
   return out;
}

/* Read a value and write it straight back out. What comes out has to be
 * something the reader accepts again and which describes the same map. */
static std::string
round_trip(const char *input, const bool spool = false) {
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;
   if (run_reader(ce, input, &alp) != 1) {
      lFreeElem(&ce);
      lFreeList(&alp);
      return "<reader rejected>";
   }
   std::string out = run_writer(ce, spool);
   lFreeElem(&ce);
   lFreeList(&alp);
   return out;
}

/* Look up a property by name inside a RESL's properties list; returns nullptr
 * if absent. Only used by the GCS-only characteristics tests. */
#if defined(WITH_EXTENSIONS)
static const lListElem *
find_prop(const lListElem *resl, const char *name) {
   const lList *props = lGetList(resl, RESL_properties);
   if (props == nullptr) return nullptr;
   return lGetElemStr(props, CE_name, name);
}
#endif /* WITH_EXTENSIONS */

/* ------------------------------------------------------------------ */
/* writing: what is read in has to come back out unchanged              */
/* ------------------------------------------------------------------ */

/* An id which occurs more than once describes N-way sharing of one device,
 * and the count is part of the configuration. Classic spooling has to repeat
 * the id, not collapse the map to the set of distinct ids. Without the
 * per-instance characteristics (OCS) qconf writes the same. */
static int
test_write_repeated_id() {
   T_START("write_repeated_id");
   T_ASSERT(round_trip("4(0 0 0 1)", true) == "4(0 0 0 1)");
   T_ASSERT(round_trip("4(0 0 1 1)", true) == "4(0 0 1 1)");
   T_ASSERT(round_trip("3(A A B)", true) == "3(A A B)");
#if !defined(WITH_EXTENSIONS)
   T_ASSERT(round_trip("4(0 0 0 1)") == "4(0 0 0 1)");
   T_ASSERT(round_trip("3(A A B)") == "3(A A B)");
#endif
   return 0;
}

/* Ids which occur equally often may share a range, because the written form
 * repeats the whole range once per occurrence. Ids which occur a different
 * number of times may not. */
static int
test_write_range_compaction() {
   T_START("write_range_compaction");
   T_ASSERT(round_trip("4(1-4)", true) == "4(1-4)");
   T_ASSERT(round_trip("6(0 0 1 1 2 2)", true) == "6(0-2 0-2)");
   T_ASSERT(round_trip("5(0 0 1 2 2)", true) == "5(0 0 1 2 2)");
   T_ASSERT(round_trip("2(A B)", true) == "2(A B)");
   T_ASSERT(round_trip("4(1-4)") == "4(1-4)");
   T_ASSERT(round_trip("2(A B)") == "2(A B)");
   T_ASSERT(round_trip("2(0 1)") == "2(0 1)");
#if !defined(WITH_EXTENSIONS)
   T_ASSERT(round_trip("6(0 0 1 1 2 2)") == "6(0-2 0-2)");
#endif
   return 0;
}

/* ------------------------------------------------------------------ */
/* positive: base grammar — must still parse exactly as before CS-1338  */
/* ------------------------------------------------------------------ */

static int
test_bare_ids() {
   T_START("bare_ids");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "2(A B)", &alp) == 1);
   T_ASSERT(alp == nullptr);

   const lList *rm = lGetList(ce, CE_resource_map_list);
   T_ASSERT(rm != nullptr);
   T_ASSERT(lGetNumberOfElem(rm) == 2);

   const lListElem *r_a = lGetElemStr(rm, RESL_value, "A");
   const lListElem *r_b = lGetElemStr(rm, RESL_value, "B");
   T_ASSERT(r_a != nullptr && lGetUlong(r_a, RESL_amount) == 1);
   T_ASSERT(r_b != nullptr && lGetUlong(r_b, RESL_amount) == 1);
   T_ASSERT(lGetList(r_a, RESL_properties) == nullptr);
   T_ASSERT(lGetList(r_b, RESL_properties) == nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

static int
test_range_only() {
   T_START("range_only");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "3(1-3)", &alp) == 1);
   T_ASSERT(alp == nullptr);

   const lList *rm = lGetList(ce, CE_resource_map_list);
   T_ASSERT(rm != nullptr);
   T_ASSERT(lGetNumberOfElem(rm) == 3);
   T_ASSERT(lGetElemStr(rm, RESL_value, "1") != nullptr);
   T_ASSERT(lGetElemStr(rm, RESL_value, "2") != nullptr);
   T_ASSERT(lGetElemStr(rm, RESL_value, "3") != nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

static int
test_mixed_range_and_names() {
   T_START("mixed_range_and_names");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "4(A B 1-2)", &alp) == 1);
   T_ASSERT(alp == nullptr);

   const lList *rm = lGetList(ce, CE_resource_map_list);
   T_ASSERT(rm != nullptr);
   T_ASSERT(lGetNumberOfElem(rm) == 4);
   T_ASSERT(lGetElemStr(rm, RESL_value, "A") != nullptr);
   T_ASSERT(lGetElemStr(rm, RESL_value, "B") != nullptr);
   T_ASSERT(lGetElemStr(rm, RESL_value, "1") != nullptr);
   T_ASSERT(lGetElemStr(rm, RESL_value, "2") != nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/**
 * @brief Read a resource map value in a child process that is killed after 10 seconds
 *
 * A reader that does not come back fails the check instead of hanging the test.
 *
 * @param input the value
 * @param expect_ok whether the reader has to accept the value
 * @param expect_ids the number of distinct ids the map has to hold if it is accepted
 * @param expect_id an id the accepted map has to hold, nullptr for none
 * @return true if the child came back in time and found what was expected
 */
static bool
read_bounded(const char *const input, const bool expect_ok, const int expect_ids, const char *const expect_id) {
   fflush(stdout);
   fflush(stderr);
   const pid_t pid = fork();
   if (pid < 0) {
      return false;
   }
   if (pid == 0) {
      alarm(10);
      lListElem *ce = make_rsmap_ce("gpu");
      lList *alp = nullptr;
      bool ok = run_reader(ce, input, &alp) == (expect_ok ? 1 : 0);
      const lList *rm = lGetList(ce, CE_resource_map_list);
      if (expect_ok) {
         ok = ok && alp == nullptr && rm != nullptr && static_cast<int>(lGetNumberOfElem(rm)) == expect_ids &&
              (expect_id == nullptr || lGetElemStr(rm, RESL_value, expect_id) != nullptr);
      } else {
         ok = ok && lGetNumberOfElem(alp) > 0 && rm == nullptr;
      }
      _exit(ok ? 0 : 1);
   }
   int status = 0;
   if (waitpid(pid, &status, 0) != pid) {
      return false;
   }
   if (WIFSIGNALED(status)) {
      fprintf(stderr, "reading \"%s\" was killed by signal %d\n", input, WTERMSIG(status));
      return false;
   }
   return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/**
 * @brief Id ranges that end at 4294967295 are read in bounded time (CS-3478)
 *
 * The range was expanded by stepping its start until it passed the end, which wrapped around at 4294967295, so
 * the reader never came back. A range holding more ids than the amount is refused without being expanded.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_range_at_uint32_max() {
   T_START("range_at_uint32_max");
   T_ASSERT(read_bounded("1(4294967295)", true, 1, "4294967295"));
   T_ASSERT(read_bounded("6(4294967290-4294967295)", true, 6, "4294967295"));
   T_ASSERT(read_bounded("5(1-3 4294967294-4294967295)", true, 5, "4294967294"));
   T_ASSERT(read_bounded("3(1-3 4294967294-4294967295)", false, 0, nullptr));
   T_ASSERT(read_bounded("2(0-4294967295)", false, 0, nullptr));
   T_ASSERT(read_bounded("4294967295(0-4294967295)", false, 0, nullptr));
   T_ASSERT(read_bounded("4294967295(A 1-4294967295)", false, 0, nullptr));
   return 0;
}

/**
 * @brief A value listing ids holds at most LIMIT_MAX_RSMAP_IDS of them, like the short form (CS-3480)
 *
 * A consistent value like "4294967295(0-4294967294)" expanded four billion ids. The amount is now checked against
 * the upper bound of MAX_RSMAP_IDS before any id is stored.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_reject_amount_above_limit() {
   T_START("reject_amount_above_limit");
   T_ASSERT(read_bounded("4294967295(0-4294967294)", false, 0, nullptr));
   T_ASSERT(read_bounded("1048577(0-1048576)", false, 0, nullptr));
   T_ASSERT(read_bounded("1048577(A 0-1048575)", false, 0, nullptr));
   T_ASSERT(read_bounded("4(0-3)", true, 4, "3"));
   return 0;
}

/**
 * @brief Read a value and report how long the reader took
 *
 * @param input the value
 * @param[out] ce receives the complex entry the value was read into; a previous one is freed
 * @param[out] alp receives the answer list of the reader; a previous one is freed
 * @return the seconds the reader took; @p ce holds no map if it refused the value
 */
static double
ocs_read_timed(const char *const input, lListElem **ce, lList **alp) {
   lFreeElem(ce);
   lFreeList(alp);
   *ce = make_rsmap_ce("gpu");
   const auto start = std::chrono::steady_clock::now();
   [[maybe_unused]] const int rc = run_reader(*ce, input, alp);
   return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

/**
 * @brief Whether a map holds the given ids in the given order with the given amounts
 *
 * @param rm the map
 * @param expect the ids and their amounts, in the order of the list
 * @return true if @p rm holds exactly these elements
 */
static bool
ocs_map_is(const lList *const rm, const std::initializer_list<std::pair<const char *, u_long32>> expect) {
   if (rm == nullptr || lGetNumberOfElem(rm) != expect.size()) {
      return false;
   }
   auto it = expect.begin();
   const lListElem *resl;
   for_each_ep(resl, rm) {
      const char *const value = lGetString(resl, RESL_value);
      if (value == nullptr || strcmp(value, it->first) != 0 || lGetUlong(resl, RESL_amount) != it->second) {
         return false;
      }
      ++it;
   }
   return true;
}

/**
 * @brief Whether a map holds the ids 0 to n-1 in this order, each with the given amount
 *
 * @param rm the map
 * @param n the number of ids
 * @param amount the amount of every id
 * @return true if @p rm holds exactly these elements
 */
static bool
ocs_map_is_sequence(const lList *const rm, const u_long32 n, const u_long32 amount) {
   if (rm == nullptr || lGetNumberOfElem(rm) != n) {
      return false;
   }
   u_long32 expect = 0;
   const lListElem *resl;
   for_each_ep(resl, rm) {
      const char *const value = lGetString(resl, RESL_value);
      if (value == nullptr || std::to_string(expect) != value || lGetUlong(resl, RESL_amount) != amount) {
         return false;
      }
      ++expect;
   }
   return true;
}

/**
 * @brief The largest ranges a value may hold are read in linear time (CS-3486)
 *
 * store_resl() searched the ids stored so far for every new id, so a range of n ids took O(n^2) string comparisons:
 * "1048576(0-1048575)", valid at the upper bound of MAX_RSMAP_IDS, ran for hours. Read in a child bounded by
 * alarm(); the bound is generous for a Debug or sanitizer build, the old reader exceeded it by orders of magnitude.
 * Besides the time it checks that every id is stored once, in the order of the range, and that an id given twice
 * by overlapping ranges counts 2.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_large_range_linear_time() {
   T_START("large_range_linear_time");
   fflush(stdout);
   fflush(stderr);
   const pid_t pid = fork();
   T_ASSERT(pid >= 0);
   if (pid == 0) {
      alarm(60);
      lListElem *ce = nullptr;
      lList *alp = nullptr;
      const double all = ocs_read_timed("1048576(0-1048575)", &ce, &alp);
      bool ok = alp == nullptr && ocs_map_is_sequence(lGetList(ce, CE_resource_map_list), 1048576, 1);
      printf("1048576(0-1048575): %.3f s\n", all);

      const double twice = ocs_read_timed("1048576(0-524287 0-524287)", &ce, &alp);
      ok = ok && alp == nullptr && ocs_map_is_sequence(lGetList(ce, CE_resource_map_list), 524288, 2);
      printf("1048576(0-524287 0-524287): %.3f s\n", twice);
      fflush(stdout);
      _exit(ok ? 0 : 1);
   }
   int status = 0;
   T_ASSERT(waitpid(pid, &status, 0) == pid);
   if (WIFSIGNALED(status)) {
      fprintf(stderr, "reading the largest ranges was killed by signal %d\n", WTERMSIG(status));
   }
   T_ASSERT(WIFEXITED(status) && WEXITSTATUS(status) == 0);
   return 0;
}

/**
 * @brief Overlapping ranges and repeated single ids fold into one element per id with its count (CS-3486)
 *
 * The elements stay in the order in which their ids first appear, whether an id comes from a range or stands alone.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_overlapping_ranges_and_repeated_ids() {
   T_START("overlapping_ranges_and_repeated_ids");
   lListElem *ce = nullptr;
   lList *alp = nullptr;
   bool ok = true;

   ocs_read_timed("10(0-3 2-4 3 A A)", &ce, &alp);
   ok = ok && alp == nullptr &&
        ocs_map_is(lGetList(ce, CE_resource_map_list), {{"0", 1}, {"1", 1}, {"2", 2}, {"3", 3}, {"4", 1}, {"A", 2}});
   if (ok) {
      ocs_read_timed("5(B 0-1 B 1)", &ce, &alp);
      ok = alp == nullptr && ocs_map_is(lGetList(ce, CE_resource_map_list), {{"B", 2}, {"0", 1}, {"1", 2}});
   }
   if (ok) {
      // the amount counts every id as given, the elements only the distinct ones
      ocs_read_timed("4(0-3 2-4 3 A A)", &ce, &alp);
      ok = alp != nullptr && lGetNumberOfElem(alp) > 0 && lGetList(ce, CE_resource_map_list) == nullptr;
   }
#if defined(WITH_EXTENSIONS)
   if (ok) {
      // a repeated annotated id keeps one property list; a bare id of a range later on conflicts with it
      ocs_read_timed("3(2[a=b] 2[a=b] 1)", &ce, &alp);
      const lListElem *two = lGetElemStr(lGetList(ce, CE_resource_map_list), RESL_value, "2");
      ok = alp == nullptr && ocs_map_is(lGetList(ce, CE_resource_map_list), {{"2", 2}, {"1", 1}}) &&
           two != nullptr && lGetNumberOfElem(lGetList(two, RESL_properties)) == 1;
   }
   if (ok) {
      ocs_read_timed("3(1-2 2[a=b])", &ce, &alp);
      ok = alp != nullptr && lGetNumberOfElem(alp) > 0 && lGetList(ce, CE_resource_map_list) == nullptr;
   }
#endif
   lFreeElem(&ce);
   lFreeList(&alp);
   T_ASSERT(ok);
   return 0;
}

/**
 * @brief Read one value and print how long the reader took, for a measurement by hand (CS-3486)
 *
 * @param input the value
 * @return EXIT_SUCCESS if the reader accepted the value, EXIT_FAILURE otherwise
 */
static int
ocs_time_value(const char *const input) {
   lListElem *ce = nullptr;
   lList *alp = nullptr;
   const double seconds = ocs_read_timed(input, &ce, &alp);
   const lList *const rm = lGetList(ce, CE_resource_map_list);
   printf("%s: %.3f s, %u ids%s\n", input, seconds, lGetNumberOfElem(rm), rm != nullptr ? "" : " (refused)");
   const int ret = rm != nullptr ? EXIT_SUCCESS : EXIT_FAILURE;
   lFreeElem(&ce);
   lFreeList(&alp);
   return ret;
}

/* ------------------------------------------------------------------ */
/* per-instance characteristics grammar (GCS only)                      */
/*                                                                      */
/* Characteristics are a GCS-only feature: read_CE_stringval_host       */
/* rejects them outright in an OCS build, so the cases below only make  */
/* sense with extensions enabled. The OCS side is covered by            */
/* test_characteristics_rejected_in_ocs() at the end of this file.      */
/* ------------------------------------------------------------------ */
#if defined(WITH_EXTENSIONS)

static int
test_single_characteristic() {
   T_START("single_characteristic");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "1(gpu0[device=/dev/nvidia0])", &alp) == 1);
   T_ASSERT(alp == nullptr);

   const lList *rm = lGetList(ce, CE_resource_map_list);
   T_ASSERT(rm != nullptr && lGetNumberOfElem(rm) == 1);

   const lListElem *r = lGetElemStr(rm, RESL_value, "gpu0");
   T_ASSERT(r != nullptr);
   const lListElem *dev = find_prop(r, "device");
   T_ASSERT(dev != nullptr);
   T_ASSERT(strcmp(lGetString(dev, CE_stringval), "/dev/nvidia0") == 0);
   /* reader stores only name+stringval verbatim; valtype must remain unset */
   T_ASSERT(lGetUlong(dev, CE_valtype) == 0);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

static int
test_multiple_characteristics() {
   T_START("multiple_characteristics");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce,
                       "1(gpu0[device=/dev/nvidia0,memory=80G,affinity_mask=SCCCCCCCCScccccccc])",
                       &alp) == 1);
   T_ASSERT(alp == nullptr);

   const lListElem *r = lGetElemStr(lGetList(ce, CE_resource_map_list),
                                    RESL_value, "gpu0");
   T_ASSERT(r != nullptr);

   const lListElem *dev = find_prop(r, "device");
   const lListElem *mem = find_prop(r, "memory");
   const lListElem *aff = find_prop(r, "affinity_mask");
   T_ASSERT(dev != nullptr && strcmp(lGetString(dev, CE_stringval), "/dev/nvidia0") == 0);
   T_ASSERT(mem != nullptr && strcmp(lGetString(mem, CE_stringval), "80G") == 0);
   T_ASSERT(aff != nullptr && strcmp(lGetString(aff, CE_stringval), "SCCCCCCCCScccccccc") == 0);

   /* reader stores properties in file order; the writer sorts them at emit
    * time. Verify the count so the properties list length is exact. */
   T_ASSERT(lGetNumberOfElem(lGetList(r, RESL_properties)) == 3);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

static int
test_mixed_with_and_without_characteristics() {
   T_START("mixed_with_and_without_characteristics");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce,
                       "3(gpu0[device=/dev/nvidia0] gpu1 gpu2[device=/dev/nvidia2,memory=40G])",
                       &alp) == 1);
   T_ASSERT(alp == nullptr);

   const lList *rm = lGetList(ce, CE_resource_map_list);
   T_ASSERT(rm != nullptr && lGetNumberOfElem(rm) == 3);

   const lListElem *r0 = lGetElemStr(rm, RESL_value, "gpu0");
   const lListElem *r1 = lGetElemStr(rm, RESL_value, "gpu1");
   const lListElem *r2 = lGetElemStr(rm, RESL_value, "gpu2");
   T_ASSERT(r0 != nullptr && r1 != nullptr && r2 != nullptr);

   T_ASSERT(lGetNumberOfElem(lGetList(r0, RESL_properties)) == 1);
   T_ASSERT(lGetList(r1, RESL_properties) == nullptr);
   T_ASSERT(lGetNumberOfElem(lGetList(r2, RESL_properties)) == 2);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/* ------------------------------------------------------------------ */
/* negative: syntax errors the reader must reject                       */
/* ------------------------------------------------------------------ */

static int
test_reject_unclosed_bracket() {
   T_START("reject_unclosed_bracket");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "1(gpu0[device=/dev/nvidia0)", &alp) == 0);
   T_ASSERT(alp != nullptr);
   /* reader must clear the partial resource_map_list on failure so callers
    * don't observe half-parsed state */
   T_ASSERT(lGetList(ce, CE_resource_map_list) == nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

static int
test_reject_missing_eq() {
   T_START("reject_missing_eq");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "1(gpu0[device])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(lGetList(ce, CE_resource_map_list) == nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

static int
test_reject_characteristics_on_range() {
   T_START("reject_characteristics_on_range");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "2(1-2[device=/dev/nvidia0])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(lGetList(ce, CE_resource_map_list) == nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/*
 * A bare number is a range of exactly one id, and there it names a single instance: it takes
 * characteristics like any other identifier. Only a range covering more than one is refused.
 */
static int
test_characteristics_on_numeric_id() {
   T_START("characteristics_on_numeric_id");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "2(0[device=/dev/nvidia0] 1[device=/dev/nvidia1])", &alp) == 1);
   T_ASSERT(lGetNumberOfElem(lGetList(ce, CE_resource_map_list)) == 2);

   const lListElem *resl = lGetSubStr(ce, RESL_value, "0", CE_resource_map_list);
   T_ASSERT(resl != nullptr);
   T_ASSERT(lGetNumberOfElem(lGetList(resl, RESL_properties)) == 1);
   T_ASSERT(strcmp(lGetString(lFirst(lGetList(resl, RESL_properties)), CE_stringval),
                   "/dev/nvidia0") == 0);

   lFreeElem(&ce);
   lFreeList(&alp);

   /* a range of one written as a range is still a single instance */
   ce = make_rsmap_ce("gpu");
   T_ASSERT(run_reader(ce, "1(3-3[device=/dev/nvidia3])", &alp) == 1);
   T_ASSERT(lGetSubStr(ce, RESL_value, "3", CE_resource_map_list) != nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/* ------------------------------------------------------------------ */
/* shared=N: N jobs or tasks can share an id (GCS only)                 */
/* ------------------------------------------------------------------ */

/* Read a value which has to be accepted and return the count of one id, 0 if
 * the value is refused or the id does not exist. */
static u_long32
shared_count(const char *input, const char *id, int *ids = nullptr) {
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;
   u_long32 count = 0;
   if (run_reader(ce, input, &alp) == 1 && alp == nullptr) {
      const lListElem *resl = lGetSubStr(ce, RESL_value, id, CE_resource_map_list);
      if (resl != nullptr) {
         count = lGetUlong(resl, RESL_amount);
      }
      if (ids != nullptr) {
         *ids = lGetNumberOfElem(lGetList(ce, CE_resource_map_list));
      }
   }
   lFreeElem(&ce);
   lFreeList(&alp);
   return count;
}

/* Read a value which has to be refused; the reader must report an error and
 * leave no partial resource map behind. */
static bool
shared_refused(const char *input) {
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;
   const bool refused = run_reader(ce, input, &alp) == 0 && alp != nullptr &&
                        lGetList(ce, CE_resource_map_list) == nullptr;
   lFreeElem(&ce);
   lFreeList(&alp);
   return refused;
}

/* shared=N is stored as the count of the id, the same as N repetitions, and it
 * is not a characteristic. The amount counts the shared instances. */
static int
test_shared_parse() {
   T_START("shared_parse");
   int ids = 0;
   T_ASSERT(shared_count("8(0[shared=4] 1[shared=4])", "1", &ids) == 4);
   T_ASSERT(ids == 2);
   T_ASSERT(shared_count("32(0-7[shared=4])", "7", &ids) == 4);
   T_ASSERT(ids == 8);
   T_ASSERT(shared_count("8(0 0 0 0 1[shared=4])", "0") == 4);
   T_ASSERT(shared_count("1(0[shared=1])", "0") == 1);
   T_ASSERT(shared_count("5(A[shared=3] B B)", "A") == 3);
   T_ASSERT(shared_count("2(0-1[ shared = 1 ])", "1") == 1);

   /* shared= is taken out of the characteristics */
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;
   T_ASSERT(run_reader(ce, "8(0[device=/dev/nvidia0,shared=4] 1[shared=4,device=/dev/nvidia1])",
                       &alp) == 1);
   const lListElem *resl = lGetSubStr(ce, RESL_value, "1", CE_resource_map_list);
   T_ASSERT(resl != nullptr);
   T_ASSERT(lGetUlong(resl, RESL_amount) == 4);
   T_ASSERT(lGetNumberOfElem(lGetList(resl, RESL_properties)) == 1);
   T_ASSERT(find_prop(resl, "shared") == nullptr);
   T_ASSERT(find_prop(resl, "device") != nullptr);
   lFreeElem(&ce);
   lFreeList(&alp);

   /* with shared= as the only entry no properties list is left */
   ce = make_rsmap_ce("gpu");
   T_ASSERT(run_reader(ce, "2(gpu0[shared=2])", &alp) == 1);
   resl = lGetSubStr(ce, RESL_value, "gpu0", CE_resource_map_list);
   T_ASSERT(resl != nullptr);
   T_ASSERT(lGetList(resl, RESL_properties) == nullptr);
   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/* Refused: values which are not a number > 0, shared= given twice, an id given
 * with shared= and repeated, a range with characteristics besides shared= and
 * an amount which does not count the shared instances. */
static int
test_shared_reject() {
   T_START("shared_reject");
   T_ASSERT(shared_refused("4(0[shared=0] 1-3)"));
   T_ASSERT(shared_refused("4(0[shared=x])"));
   T_ASSERT(shared_refused("4(0[shared=])"));
   T_ASSERT(shared_refused("4(0[shared=-4])"));
   T_ASSERT(shared_refused("4(0[shared=+4])"));
   T_ASSERT(shared_refused("4(0[shared=4G])"));
   T_ASSERT(shared_refused("4(0[shared=4294967296])"));
   T_ASSERT(shared_refused("4(0[shared=2,shared=2])"));
   T_ASSERT(shared_refused("4(0 0[shared=3])"));
   T_ASSERT(shared_refused("4(0[shared=3] 0)"));
   T_ASSERT(shared_refused("4(0[shared=2] 0[shared=2])"));
   T_ASSERT(shared_refused("4(0[shared=2] 0-1)"));
   T_ASSERT(shared_refused("6(0-1 1[shared=4])"));
   T_ASSERT(shared_refused("6(0-2[shared=2] 1[shared=2])"));
   T_ASSERT(shared_refused("8(0-1[device=/dev/nvidia0,shared=4])"));
   T_ASSERT(shared_refused("4(0[shared=4] 1)"));
   T_ASSERT(shared_refused("8(0-7[shared=4])"));
   T_ASSERT(shared_refused("4(0[shared=4294967295] 1-4294967295[shared=4294967295])"));
   return 0;
}

/* qconf writes an id held more than once compact as id[shared=N], shared=
 * after the sorted characteristics, and classic spooling repeats the id. Both
 * forms read back to the same map. */
static int
test_shared_write() {
   T_START("shared_write");
   T_ASSERT(round_trip("8(0 0 0 0 1 1 1 1)") == "8(0-1[shared=4])");
   T_ASSERT(round_trip("8(0-1[shared=4])", true) == "8(0 0 0 0 1 1 1 1)");
   T_ASSERT(round_trip("12(0-2[shared=4])", true) == "12(0-2 0-2 0-2 0-2)");
   T_ASSERT(round_trip("8(0-1 0-1 0-1 0-1)") == "8(0-1[shared=4])");
   T_ASSERT(round_trip("32(0-7[shared=4])") == "32(0-7[shared=4])");
   T_ASSERT(round_trip("4(0 0 0 1)") == "4(0[shared=3] 1)");
   T_ASSERT(round_trip("4(0 0 1 1)") == "4(0-1[shared=2])");
   T_ASSERT(round_trip("3(A A B)") == "3(A[shared=2] B)");
   T_ASSERT(round_trip("6(0 0 1 1 2 2)") == "6(0-2[shared=2])");
   T_ASSERT(round_trip("5(0 0 1 2 2)") == "5(0[shared=2] 1 2[shared=2])");
   T_ASSERT(round_trip("7(0 0 1 1 2 3 4)") == "7(0-1[shared=2] 2-4)");
   T_ASSERT(round_trip("1(0[shared=1])") == "1(0)");
   T_ASSERT(round_trip("2(gpu0[memory=80G] gpu0[memory=80G])") ==
            "2(gpu0[memory=80G,shared=2])");
   T_ASSERT(round_trip("8(0[shared=4,device=/dev/nvidia0] 1[device=/dev/nvidia1,shared=4])") ==
            "8(0[device=/dev/nvidia0,shared=4] 1[device=/dev/nvidia1,shared=4])");
   T_ASSERT(round_trip("4(0[device=/dev/nvidia0,shared=4])", true) ==
            "4(0[device=/dev/nvidia0] 0[device=/dev/nvidia0] 0[device=/dev/nvidia0] "
            "0[device=/dev/nvidia0])");
   T_ASSERT(round_trip("4(0[device=/dev/nvidia0] 0[device=/dev/nvidia0] 0[device=/dev/nvidia0] "
                       "0[device=/dev/nvidia0])") == "4(0[device=/dev/nvidia0,shared=4])");
   return 0;
}

#endif /* WITH_EXTENSIONS */

/* ------------------------------------------------------------------ */
/* duplicate-id semantics (CS-1338, Option A: all occurrences must match) */
/* ------------------------------------------------------------------ */

/* Regression: bare + bare duplicate. amount=2, no properties. */
static int
test_duplicate_bare() {
   T_START("duplicate_bare");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "2(gpu0 gpu0)", &alp) == 1);
   T_ASSERT(alp == nullptr);

   const lList *rm = lGetList(ce, CE_resource_map_list);
   T_ASSERT(rm != nullptr && lGetNumberOfElem(rm) == 1);
   const lListElem *r = lGetElemStr(rm, RESL_value, "gpu0");
   T_ASSERT(r != nullptr);
   T_ASSERT(lGetUlong(r, RESL_amount) == 2);
   T_ASSERT(lGetList(r, RESL_properties) == nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/* The remaining duplicate-id cases all involve characteristics, so they are
 * likewise GCS only. */
#if defined(WITH_EXTENSIONS)

/* Duplicate id with identical characteristics: stored once, amount=2. */
static int
test_duplicate_matching_characteristics() {
   T_START("duplicate_matching_characteristics");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "2(gpu0[memory=80G] gpu0[memory=80G])", &alp) == 1);
   T_ASSERT(alp == nullptr);

   const lList *rm = lGetList(ce, CE_resource_map_list);
   T_ASSERT(rm != nullptr && lGetNumberOfElem(rm) == 1);
   const lListElem *r = lGetElemStr(rm, RESL_value, "gpu0");
   T_ASSERT(r != nullptr);
   T_ASSERT(lGetUlong(r, RESL_amount) == 2);
   const lList *props = lGetList(r, RESL_properties);
   T_ASSERT(props != nullptr && lGetNumberOfElem(props) == 1);
   const lListElem *mem = lGetElemStr(props, CE_name, "memory");
   T_ASSERT(mem != nullptr && strcmp(lGetString(mem, CE_stringval), "80G") == 0);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/* Comparison is order-independent: same characteristics in different input
 * order are treated as identical. */
static int
test_duplicate_matching_reordered() {
   T_START("duplicate_matching_reordered");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "2(gpu0[a=1,b=2] gpu0[b=2,a=1])", &alp) == 1);
   T_ASSERT(alp == nullptr);

   const lListElem *r = lGetElemStr(lGetList(ce, CE_resource_map_list),
                                    RESL_value, "gpu0");
   T_ASSERT(r != nullptr && lGetUlong(r, RESL_amount) == 2);
   T_ASSERT(lGetNumberOfElem(lGetList(r, RESL_properties)) == 2);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/* Duplicate id with conflicting characteristics: reject. */
static int
test_reject_duplicate_conflict() {
   T_START("reject_duplicate_conflict");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "2(gpu0[memory=80G] gpu0[memory=40G])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(lGetList(ce, CE_resource_map_list) == nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/* Whitespace inside a [...] block is stripped — this makes admin-typed
 * '\\' + <newline> line-continuation transparent. The flatfile scanner
 * turns that continuation into a single space; the reader must not treat
 * that space as an id-list separator. */
static int
test_whitespace_inside_brackets() {
   T_START("whitespace_inside_brackets");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   /* Simulate what the flatfile scanner delivers after resolving a
    * '\' + newline continuation:
    *     gpu0[device=/dev/nvidia0,\<newline>       memory=80G]
    * becomes a single space between ',' and 'memory' in the buffer. */
   T_ASSERT(run_reader(ce, "1(gpu0[device=/dev/nvidia0, memory=80G])", &alp) == 1);
   T_ASSERT(alp == nullptr);

   const lListElem *r = lGetElemStr(lGetList(ce, CE_resource_map_list),
                                    RESL_value, "gpu0");
   T_ASSERT(r != nullptr && lGetUlong(r, RESL_amount) == 1);
   const lList *props = lGetList(r, RESL_properties);
   T_ASSERT(props != nullptr && lGetNumberOfElem(props) == 2);

   const lListElem *dev = lGetElemStr(props, CE_name, "device");
   const lListElem *mem = lGetElemStr(props, CE_name, "memory");
   T_ASSERT(dev != nullptr && strcmp(lGetString(dev, CE_stringval), "/dev/nvidia0") == 0);
   // whitespace must NOT leak into the characteristic name — 'memory', not ' memory'
   T_ASSERT(mem != nullptr && strcmp(lGetString(mem, CE_stringval), "80G") == 0);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/* Bare + annotated occurrences of the same id are also a mismatch. */
static int
test_reject_duplicate_bare_vs_annotated() {
   T_START("reject_duplicate_bare_vs_annotated");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "2(gpu0[memory=80G] gpu0)", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(lGetList(ce, CE_resource_map_list) == nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

/**
 * @brief An annotated id defined again through a range is a conflict like a bare single id (CS-3481)
 *
 * The range branch ignored the result of store_resl(), so "3(1[a=b] 1-2)" was accepted with a conflict in the
 * answer list. A bare number is a range of one and went the same way.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_reject_duplicate_annotated_vs_range() {
   T_START("reject_duplicate_annotated_vs_range");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "3(1[a=b] 1-2)", &alp) == 0);
   T_ASSERT(lGetNumberOfElem(alp) == 1);
   T_ASSERT(lGetList(ce, CE_resource_map_list) == nullptr);
   lFreeList(&alp);

   T_ASSERT(run_reader(ce, "2(1[a=b] 1)", &alp) == 0);
   T_ASSERT(lGetNumberOfElem(alp) == 1);
   T_ASSERT(lGetList(ce, CE_resource_map_list) == nullptr);
   lFreeList(&alp);

   // a range repeating bare ids stays a valid N-way sharing
   T_ASSERT(run_reader(ce, "4(1-2 1-2)", &alp) == 1);
   T_ASSERT(alp == nullptr);
   T_ASSERT(lGetNumberOfElem(lGetList(ce, CE_resource_map_list)) == 2);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}

#endif /* WITH_EXTENSIONS */

#if !defined(WITH_EXTENSIONS)
/* ------------------------------------------------------------------ */
/* OCS build: characteristics must be refused, not silently ignored     */
/* ------------------------------------------------------------------ */

/* An OCS build must reject any id carrying a characteristics block, and must
 * not leave a half-parsed resource map behind. Silently dropping the
 * characteristics would be worse than failing: a site could believe device
 * isolation was configured when nothing was applied. */
static int
test_characteristics_rejected_in_ocs() {
   T_START("characteristics_rejected_in_ocs");
   lListElem *ce = make_rsmap_ce("gpu");
   lList *alp = nullptr;

   T_ASSERT(run_reader(ce, "1(gpu0[device=/dev/nvidia0])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(lGetList(ce, CE_resource_map_list) == nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);

   /* the plain grammar keeps working in OCS */
   ce = make_rsmap_ce("gpu");
   alp = nullptr;
   T_ASSERT(run_reader(ce, "2(gpu0 gpu1)", &alp) == 1);
   T_ASSERT(alp == nullptr);
   T_ASSERT(lGetNumberOfElem(lGetList(ce, CE_resource_map_list)) == 2);

   lFreeElem(&ce);
   lFreeList(&alp);

   /* so is shared=, which is written in the brackets */
   ce = make_rsmap_ce("gpu");
   T_ASSERT(run_reader(ce, "4(0[shared=4])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(lGetList(ce, CE_resource_map_list) == nullptr);

   lFreeElem(&ce);
   lFreeList(&alp);
   return 0;
}
#endif /* !WITH_EXTENSIONS */

}  /* anonymous namespace */

/**
 * @brief Run the checks of the flatfile spooling of resource maps
 *
 * With `-time <value>` it only reads the value and prints how long that took.
 *
 * @param argc the number of arguments
 * @param argv the arguments: none, or `-time <value>`
 * @return EXIT_SUCCESS if every check holds; a failed check exits with 1
 */
int main(int argc, char **argv) {
   DENTER_MAIN(TOP_LAYER, "test_ff_rsmap");
   lInit(nmv);

   if (argc == 3 && strcmp(argv[1], "-time") == 0) {
      DRETURN(ocs_time_value(argv[2]));
   }

   /* base grammar - available in both OCS and GCS */
   test_bare_ids();
   test_range_only();
   test_mixed_range_and_names();
   test_duplicate_bare();
   test_write_repeated_id();
   test_write_range_compaction();
   test_range_at_uint32_max();
   test_reject_amount_above_limit();
   test_overlapping_ranges_and_repeated_ids();
   test_large_range_linear_time();

#if defined(WITH_EXTENSIONS)
   /* per-instance characteristics - GCS only */
   test_single_characteristic();
   test_multiple_characteristics();
   test_mixed_with_and_without_characteristics();
   test_reject_unclosed_bracket();
   test_reject_missing_eq();
   test_reject_characteristics_on_range();
   test_characteristics_on_numeric_id();
   test_duplicate_matching_characteristics();
   test_duplicate_matching_reordered();
   test_reject_duplicate_conflict();
   test_reject_duplicate_bare_vs_annotated();
   test_reject_duplicate_annotated_vs_range();
   test_whitespace_inside_brackets();
   test_shared_parse();
   test_shared_reject();
   test_shared_write();
#else
   test_characteristics_rejected_in_ocs();
#endif

   if (g_failures > 0) {
      fprintf(stderr, "\n=== %d test(s) FAILED ===\n", g_failures);
      sge_exit(1);
   }
   printf("\n=== all tests passed ===\n");
   DRETURN(EXIT_SUCCESS);
}
