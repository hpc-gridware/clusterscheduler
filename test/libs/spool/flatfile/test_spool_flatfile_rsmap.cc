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
 * @brief Unit tests for flatfile rsmap in `libs/spool`
 */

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
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_centry.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_RESL.h"
#include "spool/flatfile/sge_flatfile_obj_rsmap.h"

#include "uti/sge_rmon_macros.h"
#include "uti/sge_unistd.h"
#include "sgeobj/sge_answer.h"

#include "ocs_test_model.h"

namespace {

/* Small test harness — a compact TEST_ASSERT that logs the failing test's
 * name plus the failed expression, keeps counting rather than aborting, and
 * lets each test return non-zero if any assertion failed. */

static int g_failures = 0;
static const char *g_current = "?";

/** @brief Begin a named section, so a later #T_ASSERT names what it was checking
 * @param name what this section is about
 */
#define T_START(name) do { g_current = (name); printf("== %s ==\n", g_current); } while (0)
/** @brief Assert one condition within the current #T_START section
 * @param cond the condition that must hold
 */
#define T_ASSERT(cond) do {                                                    \
   if (!(cond)) {                                                              \
      fprintf(stderr, "[%s] assertion failed: %s (line %d)\n",                 \
              g_current, #cond, __LINE__);                                     \
      ++g_failures;                                                            \
      return 1;                                                                \
   }                                                                           \
} while (0)

/**
 * @brief Build a fresh CE element ready for read_CE_stringval_host to fill in
 * @param name the name of the complex entry
 * @return the complex entry
 */
static ocs::tom::ElementPtr<ocs::tom::CE> make_rsmap_ce(const char *name) {
   auto ce = ocs::tom::ElementPtr<ocs::tom::CE>::create();
   ce->set<CE_name>(name);
   ce->set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP));
   return ce;
}

/**
 * @brief Read a resource map value into a complex entry
 *
 * read_CE_stringval_host() is handed a copy of the input.
 *
 * @param ce the complex entry to fill
 * @param input the value
 * @param alp the answer list
 * @return 1 if the reader accepted the value, 0 otherwise
 */
static int
run_reader(const ocs::tom::Element<ocs::tom::CE> ce, const char *input, ocs::tom::ListPtr<ocs::tom::AN> *alp) {
   std::string buf{input};
   return read_CE_stringval_host(ce, buf.data(), alp) ? 1 : 0;
}

/**
 * @brief Write a complex entry back out the way qconf or classic spooling does
 *
 * Returns what it produced, so that a value can be read in and written out again.
 *
 * @param ce the complex entry
 * @param spool false for the qconf form, true for the classic spooling form
 * @return the written value
 */
static std::string
run_writer(const ocs::tom::ConstElement<ocs::tom::CE> ce, const bool spool = false) {
   std::string out;
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   if (spool) {
      write_CE_stringval_host_spool(ce, out, &alp);
   } else {
      write_CE_stringval_host(ce, out, &alp);
   }
   alp.reset();
   return out;
}

/**
 * @brief Read a value and write it straight back out
 *
 * What comes out has to be something the reader accepts again and which describes the same map.
 * @param input the value
 * @return what the writer produced, or "<reader rejected>"
 */
static std::string
round_trip(const char *input, const bool spool = false) {
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   if (run_reader(*ce, input, &alp) != 1) {
      ce.reset();
      alp.reset();
      return "<reader rejected>";
   }
   std::string out = run_writer(*ce, spool);
   ce.reset();
   alp.reset();
   return out;
}

#if defined(WITH_EXTENSIONS)
/**
 * @brief Look up a property by name inside the properties list of a resource map entry
 *
 * Only used by the GCS-only characteristics tests.
 *
 * @param resl the resource map entry
 * @param name the name of the property
 * @return the property, empty if absent
 */
static ocs::tom::ConstElement<ocs::tom::CE>
find_prop(const ocs::tom::ConstElement<ocs::tom::RESL> resl, const char *name) {
   ocs::tom::ConstList<ocs::tom::CE> props = resl.get<RESL_properties>();
   if (props == nullptr) return nullptr;
   return props.find_first<CE_name>(name);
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

/**
 * @brief Only ids that are numbers in their canonical form are written as part of a range (CS-3464)
 *
 * The writer renders a range from the numbers of its ids. Before CS-3464 every id that sge_str_is_number() accepted
 * was taken as a number: "1.5" and "1e3" were written as 1 and joined the range 1-4. The reader does not create
 * such ids (its range parser reads "1.5" as 1-5), so the written form is checked here, not a round trip.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_write_non_canonical_numbers() {
   T_START("write_non_canonical_numbers");
   auto ce = make_rsmap_ce("gpu");
   ce->set<CE_stringval>("5");
   for (const char *id : {"1.5", "1e3", "2", "3", "4"}) {
      const auto resl = ce->emplace_back_in<CE_resource_map_list, RESL_value>(id);
      resl.set<RESL_amount>(1);
   }
   const std::string written = run_writer(*ce);
   ce.reset();
   T_ASSERT(written == "5(1.5 1e3 2-4)");
   return 0;
}

/**
 * @brief The amount of a resource map with ids is a number and nothing else (CS-3464)
 *
 * Before CS-3464 strtoul() read "2x" as 2 and "2.5" as 2, and "2x(A B)" was accepted. A whole number written as
 * "2.0" stays accepted.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_reject_amount_with_rest() {
   T_START("reject_amount_with_rest");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   T_ASSERT(run_reader(*ce, "2x(A B)", &alp) == 0);
   T_ASSERT(alp && !alp->empty());
   T_ASSERT(run_reader(*ce, "2.5(A B)", &alp) == 0);
   T_ASSERT(run_reader(*ce, "4294967296(A B)", &alp) == 0);
   T_ASSERT(round_trip("2(A B)") == "2(A B)");
   // the complex value validator accepts "2.0", so a spooled "2.0(A B)" has to read
   T_ASSERT(round_trip("2.0(A B)") == "2.0(A B)");
   ce.reset();
   alp.reset();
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
read_bounded(const char *const input, const bool expect_ok, const size_t expect_ids, const char *const expect_id) {
   fflush(stdout);
   fflush(stderr);
   const pid_t pid = fork();
   if (pid < 0) {
      return false;
   }
   if (pid == 0) {
      alarm(10);
      auto ce = make_rsmap_ce("gpu");
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      bool ok = run_reader(*ce, input, &alp) == (expect_ok ? 1 : 0);
      const ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
      if (expect_ok) {
         ok = ok && alp == nullptr && rm != nullptr && rm.size() == expect_ids &&
              (expect_id == nullptr || rm.find_first<RESL_value>(expect_id) != nullptr);
      } else {
         ok = ok && alp && !alp->empty() && rm == nullptr;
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
 * @param[out] ce receives the complex entry the value was read into
 * @param[out] alp receives the answer list of the reader
 * @return the seconds the reader took; @p ce holds no map if it refused the value
 */
static double
ocs_read_timed(const char *const input, ocs::tom::ElementPtr<ocs::tom::CE> &ce, ocs::tom::ListPtr<ocs::tom::AN> &alp) {
   ce = make_rsmap_ce("gpu");
   alp.reset();
   const auto start = std::chrono::steady_clock::now();
   static_cast<void>(run_reader(*ce, input, &alp));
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
ocs_map_is(const ocs::tom::ConstList<ocs::tom::RESL> rm,
           const std::initializer_list<std::pair<const char *, uint32_t>> expect) {
   if (rm == nullptr || rm.size() != expect.size()) {
      return false;
   }
   auto it = expect.begin();
   for (const ocs::tom::ConstElement<ocs::tom::RESL> resl : rm) {
      const char *const value = resl.get<RESL_value>();
      if (value == nullptr || strcmp(value, it->first) != 0 || resl.get<RESL_amount>() != it->second) {
         return false;
      }
      ++it;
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
      ocs::tom::ElementPtr<ocs::tom::CE> ce;
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const double all = ocs_read_timed("1048576(0-1048575)", ce, alp);
      bool ok = alp == nullptr;
      ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
      ok = ok && rm != nullptr && rm.size() == 1048576;
      uint32_t expect = 0;
      for (const ocs::tom::ConstElement<ocs::tom::RESL> resl : rm) {
         ok = ok && resl.get<RESL_value>() != nullptr && std::to_string(expect) == resl.get<RESL_value>() &&
              resl.get<RESL_amount>() == 1;
         ++expect;
      }
      printf("1048576(0-1048575): %.3f s\n", all);

      const double twice = ocs_read_timed("1048576(0-524287 0-524287)", ce, alp);
      ok = ok && alp == nullptr;
      rm = ce->get<CE_resource_map_list>();
      ok = ok && rm != nullptr && rm.size() == 524288;
      expect = 0;
      for (const ocs::tom::ConstElement<ocs::tom::RESL> resl : rm) {
         ok = ok && resl.get<RESL_value>() != nullptr && std::to_string(expect) == resl.get<RESL_value>() &&
              resl.get<RESL_amount>() == 2;
         ++expect;
      }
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
   ocs::tom::ElementPtr<ocs::tom::CE> ce;
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   static_cast<void>(ocs_read_timed("10(0-3 2-4 3 A A)", ce, alp));
   T_ASSERT(alp == nullptr);
   T_ASSERT(ocs_map_is(ce->get<CE_resource_map_list>(), {{"0", 1}, {"1", 1}, {"2", 2}, {"3", 3}, {"4", 1}, {"A", 2}}));

   static_cast<void>(ocs_read_timed("5(B 0-1 B 1)", ce, alp));
   T_ASSERT(alp == nullptr);
   T_ASSERT(ocs_map_is(ce->get<CE_resource_map_list>(), {{"B", 2}, {"0", 1}, {"1", 2}}));

   // the amount counts every id as given, the elements only the distinct ones
   static_cast<void>(ocs_read_timed("4(0-3 2-4 3 A A)", ce, alp));
   T_ASSERT(alp && !alp->empty());
   T_ASSERT(ce->get<CE_resource_map_list>() == nullptr);
   alp.reset();

#if defined(WITH_EXTENSIONS)
   // a repeated annotated id keeps one property list; a bare id of a range later on conflicts with it
   static_cast<void>(ocs_read_timed("3(2[a=b] 2[a=b] 1)", ce, alp));
   T_ASSERT(alp == nullptr);
   T_ASSERT(ocs_map_is(ce->get<CE_resource_map_list>(), {{"2", 2}, {"1", 1}}));
   T_ASSERT(ce->get<CE_resource_map_list>().find_first<RESL_value>("2").get<RESL_properties>().size() == 1);

   static_cast<void>(ocs_read_timed("3(1-2 2[a=b])", ce, alp));
   T_ASSERT(alp && !alp->empty());
   T_ASSERT(ce->get<CE_resource_map_list>() == nullptr);
   alp.reset();
#endif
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
   ocs::tom::ElementPtr<ocs::tom::CE> ce;
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   const double seconds = ocs_read_timed(input, ce, alp);
   const ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
   printf("%s: %.3f s, %zu ids%s\n", input, seconds, rm.size(), rm != nullptr ? "" : " (refused)");
   return rm != nullptr ? EXIT_SUCCESS : EXIT_FAILURE;
}

/* ------------------------------------------------------------------ */
/* positive: base grammar — must still parse exactly as before CS-1338  */
/* ------------------------------------------------------------------ */

/**
 * @brief Resource map ids given as bare names
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_bare_ids() {
   T_START("bare_ids");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "2(A B)", &alp) == 1);
   T_ASSERT(alp == nullptr);

   ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
   T_ASSERT(rm != nullptr);
   T_ASSERT(rm.size() == 2);

   ocs::tom::ConstElement<ocs::tom::RESL> r_a = rm.find_first<RESL_value>("A");
   ocs::tom::ConstElement<ocs::tom::RESL> r_b = rm.find_first<RESL_value>("B");
   T_ASSERT(r_a != nullptr && r_a.get<RESL_amount>() == 1);
   T_ASSERT(r_b != nullptr && r_b.get<RESL_amount>() == 1);
   T_ASSERT(r_a.get<RESL_properties>() == nullptr);
   T_ASSERT(r_b.get<RESL_properties>() == nullptr);

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief Resource map ids given as a range
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_range_only() {
   T_START("range_only");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "3(1-3)", &alp) == 1);
   T_ASSERT(alp == nullptr);

   ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
   T_ASSERT(rm != nullptr);
   T_ASSERT(rm.size() == 3);
   T_ASSERT(rm.find_first<RESL_value>("1") != nullptr);
   T_ASSERT(rm.find_first<RESL_value>("2") != nullptr);
   T_ASSERT(rm.find_first<RESL_value>("3") != nullptr);

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief Resource map ids given as a range and as names
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_mixed_range_and_names() {
   T_START("mixed_range_and_names");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "4(A B 1-2)", &alp) == 1);
   T_ASSERT(alp == nullptr);

   ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
   T_ASSERT(rm != nullptr);
   T_ASSERT(rm.size() == 4);
   T_ASSERT(rm.find_first<RESL_value>("A") != nullptr);
   T_ASSERT(rm.find_first<RESL_value>("B") != nullptr);
   T_ASSERT(rm.find_first<RESL_value>("1") != nullptr);
   T_ASSERT(rm.find_first<RESL_value>("2") != nullptr);

   ce.reset();
   alp.reset();
   return 0;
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

/**
 * @brief A resource map id with one characteristic
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_single_characteristic() {
   T_START("single_characteristic");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "1(gpu0[device=/dev/nvidia0])", &alp) == 1);
   T_ASSERT(alp == nullptr);

   ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
   T_ASSERT(rm != nullptr && rm.size() == 1);

   const auto r = rm.find_first<RESL_value>("gpu0");
   T_ASSERT(r != nullptr);
   const auto dev = find_prop(r, "device");
   T_ASSERT(dev != nullptr);
   T_ASSERT(strcmp(dev.get<CE_stringval>(), "/dev/nvidia0") == 0);
   /* reader stores only name+stringval verbatim; valtype must remain unset */
   T_ASSERT(dev.get<CE_valtype>() == 0);

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief A resource map id with several characteristics
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_multiple_characteristics() {
   T_START("multiple_characteristics");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce,
                       "1(gpu0[device=/dev/nvidia0,memory=80G,affinity_mask=SCCCCCCCCScccccccc])",
                       &alp) == 1);
   T_ASSERT(alp == nullptr);

   ocs::tom::ConstElement<ocs::tom::RESL> r = ce->get<CE_resource_map_list>().find_first<RESL_value>("gpu0");
   T_ASSERT(r != nullptr);

   const auto dev = find_prop(r, "device");
   const auto mem = find_prop(r, "memory");
   const auto aff = find_prop(r, "affinity_mask");
   T_ASSERT(dev != nullptr && strcmp(dev.get<CE_stringval>(), "/dev/nvidia0") == 0);
   T_ASSERT(mem != nullptr && strcmp(mem.get<CE_stringval>(), "80G") == 0);
   T_ASSERT(aff != nullptr && strcmp(aff.get<CE_stringval>(), "SCCCCCCCCScccccccc") == 0);

   /* reader stores properties in file order; the writer sorts them at emit
    * time. Verify the count so the properties list length is exact. */
   T_ASSERT(r.get<RESL_properties>().size() == 3);

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief Resource map ids with and without characteristics in one value
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_mixed_with_and_without_characteristics() {
   T_START("mixed_with_and_without_characteristics");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce,
                       "3(gpu0[device=/dev/nvidia0] gpu1 gpu2[device=/dev/nvidia2,memory=40G])",
                       &alp) == 1);
   T_ASSERT(alp == nullptr);

   ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
   T_ASSERT(rm != nullptr && rm.size() == 3);

   ocs::tom::ConstElement<ocs::tom::RESL> r0 = rm.find_first<RESL_value>("gpu0");
   ocs::tom::ConstElement<ocs::tom::RESL> r1 = rm.find_first<RESL_value>("gpu1");
   ocs::tom::ConstElement<ocs::tom::RESL> r2 = rm.find_first<RESL_value>("gpu2");
   T_ASSERT(r0 != nullptr && r1 != nullptr && r2 != nullptr);

   T_ASSERT(r0.get<RESL_properties>().size() == 1);
   T_ASSERT(r1.get<RESL_properties>() == nullptr);
   T_ASSERT(r2.get<RESL_properties>().size() == 2);

   ce.reset();
   alp.reset();
   return 0;
}

/* ------------------------------------------------------------------ */
/* negative: syntax errors the reader must reject                       */
/* ------------------------------------------------------------------ */

/**
 * @brief A characteristics block without its closing bracket is rejected
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_reject_unclosed_bracket() {
   T_START("reject_unclosed_bracket");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "1(gpu0[device=/dev/nvidia0)", &alp) == 0);
   T_ASSERT(alp != nullptr);
   /* reader must clear the partial resource_map_list on failure so callers
    * don't observe half-parsed state */
   T_ASSERT(!ce->get<CE_resource_map_list>());

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief A characteristic without '=' is rejected
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_reject_missing_eq() {
   T_START("reject_missing_eq");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "1(gpu0[device])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(!ce->get<CE_resource_map_list>());

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief A characteristic given twice for one id is rejected, not thrown on
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_reject_repeated_characteristic() {
   T_START("reject_repeated_characteristic");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "1(gpu0[memory=80G,memory=40G])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(!ce->get<CE_resource_map_list>());

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief Characteristics on a range of ids are rejected
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_reject_characteristics_on_range() {
   T_START("reject_characteristics_on_range");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "2(1-2[device=/dev/nvidia0])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(!ce->get<CE_resource_map_list>());

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief A bare number is a range of exactly one id, and there it names a single instance
 *
 * it takes characteristics like any other identifier. Only a range covering more than one is refused.
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_characteristics_on_numeric_id() {
   T_START("characteristics_on_numeric_id");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "2(0[device=/dev/nvidia0] 1[device=/dev/nvidia1])", &alp) == 1);
   T_ASSERT(ce->get<CE_resource_map_list>().size() == 2);

   ocs::tom::ConstElement<ocs::tom::RESL> resl = ce->find_first_in<CE_resource_map_list, RESL_value>("0");
   T_ASSERT(resl != nullptr);
   T_ASSERT(resl.get<RESL_properties>().size() == 1);
   T_ASSERT(strcmp(resl.get<RESL_properties>().front().get<CE_stringval>(),
                   "/dev/nvidia0") == 0);

   ce.reset();
   alp.reset();

   /* a range of one written as a range is still a single instance */
   ce = make_rsmap_ce("gpu");
   T_ASSERT(run_reader(*ce, "1(3-3[device=/dev/nvidia3])", &alp) == 1);
   T_ASSERT((ce->find_first_in<CE_resource_map_list, RESL_value>("3") != nullptr));

   ce.reset();
   alp.reset();
   return 0;
}

/* ------------------------------------------------------------------ */
/* shared=N: N jobs or tasks can share an id (GCS only)                 */
/* ------------------------------------------------------------------ */

/**
 * @brief Read a value which has to be accepted and return the count of one id
 *
 * @param input the value
 * @param id the id
 * @param ids if not nullptr, receives the number of ids stored
 * @return the count of the id, 0 if the value is refused or the id does not exist
 */
static uint32_t
shared_count(const char *input, const char *id, int *ids = nullptr) {
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   uint32_t count = 0;
   if (run_reader(*ce, input, &alp) == 1 && alp == nullptr) {
      const auto resl = ce->find_first_in<CE_resource_map_list, RESL_value>(id);
      if (resl != nullptr) {
         count = resl.get<RESL_amount>();
      }
      if (ids != nullptr) {
         *ids = static_cast<int>(ce->get<CE_resource_map_list>().size());
      }
   }
   ce.reset();
   alp.reset();
   return count;
}

/**
 * @brief Read a value which has to be refused
 *
 * The reader must report an error and leave no partial resource map behind.
 *
 * @param input the value
 * @return true if the value was refused that way
 */
static bool
shared_refused(const char *input) {
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   const bool refused = run_reader(*ce, input, &alp) == 0 && alp != nullptr &&
                        !ce->get<CE_resource_map_list>();
   ce.reset();
   alp.reset();
   return refused;
}

/**
 * @brief shared=N is stored as the count of the id, the same as N repetitions
 *
 * It is not a characteristic. The amount counts the shared instances.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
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
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   T_ASSERT(run_reader(*ce, "8(0[device=/dev/nvidia0,shared=4] 1[shared=4,device=/dev/nvidia1])",
                       &alp) == 1);
   ocs::tom::ConstElement<ocs::tom::RESL> resl =
         ce->find_first_in<CE_resource_map_list, RESL_value>("1");
   T_ASSERT(resl != nullptr);
   T_ASSERT(resl.get<RESL_amount>() == 4);
   T_ASSERT(resl.get<RESL_properties>().size() == 1);
   T_ASSERT(find_prop(resl, "shared") == nullptr);
   T_ASSERT(find_prop(resl, "device") != nullptr);
   ce.reset();
   alp.reset();

   /* with shared= as the only entry no properties list is left */
   ce = make_rsmap_ce("gpu");
   T_ASSERT(run_reader(*ce, "2(gpu0[shared=2])", &alp) == 1);
   resl = ce->find_first_in<CE_resource_map_list, RESL_value>("gpu0");
   T_ASSERT(resl != nullptr);
   T_ASSERT(resl.get<RESL_properties>() == nullptr);
   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief Values with shared= which are refused
 *
 * Values which are not a number > 0, shared= given twice, an id given with shared= and repeated,
 * a range with characteristics besides shared= and an amount which does not count the shared
 * instances.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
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

/**
 * @brief qconf writes an id held more than once as id[shared=N], classic spooling repeats it
 *
 * shared= follows the sorted characteristics. Both forms read back to the same map.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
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

/**
 * @brief The amount of an id stored in an element with the given value, the n-th one of that value in list order
 *
 * @param rm the map
 * @param id the id
 * @param n which element holding @p id, counted from 0
 * @return its RESL_amount, or UINT32_MAX if the map holds fewer elements of @p id
 */
static uint32_t
ocs_amount_of(const ocs::tom::ConstList<ocs::tom::RESL> rm, const char *const id, const int n) {
   int seen = 0;
   for (const ocs::tom::ConstElement<ocs::tom::RESL> resl : rm) {
      if (const char *const value = resl.get<RESL_value>(); value != nullptr && strcmp(value, id) == 0) {
         if (seen++ == n) {
            return resl.get<RESL_amount>();
         }
      }
   }
   return UINT32_MAX;
}

/**
 * @brief Build a complex entry whose map holds an id twice, around @p fill other ids
 *
 * The first element of "d" has amount 1, the second amount 7. With @p lookup the list is searched by RESL_value
 * before the second "d" is appended, so a list long enough has its hash table then and the second "d" joins it.
 *
 * @param fill the number of ids between the two elements of "d"
 * @param lookup whether to search the list before the second "d" is appended
 * @return the complex entry
 */
static ocs::tom::ElementPtr<ocs::tom::CE>
ocs_ce_holding_d_twice(const uint32_t fill, const bool lookup) {
   auto ce = make_rsmap_ce("gpu");
   ce->emplace_back_in<CE_resource_map_list, RESL_value>("d").set<RESL_amount>(1);
   for (uint32_t i = 0; i < fill; i++) {
      ce->emplace_back_in<CE_resource_map_list, RESL_value>(std::to_string(i).c_str()).set<RESL_amount>(1);
   }
   if (lookup) {
      [[maybe_unused]] const auto probe = ce->find_first_in<CE_resource_map_list, RESL_value>("0");
   }
   ce->emplace_back_in<CE_resource_map_list, RESL_value>("d").set<RESL_amount>(7);
   return ce;
}

/**
 * @brief An id that a list the complex entry holds already defines is found there (CS-3486)
 *
 * The reader adds to a map the complex entry holds. An id found in it counts once more; an id the map holds twice
 * counts on its first element in list order, which a search of the list finds. Lists below and above the length
 * from which RESL_value is looked up through a hash table (16) are read, the latter with and without a table that
 * exists before the reader runs.
 *
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_ids_of_a_map_held_before() {
   T_START("ids_of_a_map_held_before");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   // a short map, searched linearly
   auto ce = make_rsmap_ce("gpu");
   T_ASSERT(run_reader(*ce, "2(A B)", &alp) == 1);
   T_ASSERT(run_reader(*ce, "2(B C)", &alp) == 1);
   T_ASSERT(alp == nullptr);
   T_ASSERT(ocs_map_is(ce->get<CE_resource_map_list>(), {{"A", 1}, {"B", 2}, {"C", 1}}));

   // a long map: an id held before, and a new one given twice after the table exists
   ce = make_rsmap_ce("gpu");
   T_ASSERT(run_reader(*ce, "20(0-19)", &alp) == 1);
   T_ASSERT(run_reader(*ce, "4(5 X 19 X)", &alp) == 1);
   T_ASSERT(alp == nullptr);
   ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
   T_ASSERT(rm.size() == 21);
   T_ASSERT(ocs_amount_of(rm, "5", 0) == 2 && ocs_amount_of(rm, "19", 0) == 2 && ocs_amount_of(rm, "4", 0) == 1);
   T_ASSERT(ocs_amount_of(rm, "X", 0) == 2 && ocs_amount_of(rm, "X", 1) == UINT32_MAX);
   T_ASSERT(strcmp(rm.back().get<RESL_value>(), "X") == 0);

   // an id held twice counts on its first element
   for (const uint32_t fill : {0U, 20U}) {
      for (const bool lookup : {false, true}) {
         ce = ocs_ce_holding_d_twice(fill, lookup);
         T_ASSERT(run_reader(*ce, "1(d)", &alp) == 1);
         T_ASSERT(alp == nullptr);
         rm = ce->get<CE_resource_map_list>();
         T_ASSERT(rm.size() == fill + 2);
         T_ASSERT(ocs_amount_of(rm, "d", 0) == 2 && ocs_amount_of(rm, "d", 1) == 7);
      }
   }

#if defined(WITH_EXTENSIONS)
   // the characteristics of an id held before decide as for an id of the same value
   ce = make_rsmap_ce("gpu");
   T_ASSERT(run_reader(*ce, "17(0-15 g[a=b])", &alp) == 1);
   T_ASSERT(run_reader(*ce, "1(g[a=b])", &alp) == 1);
   T_ASSERT(alp == nullptr);
   T_ASSERT(ocs_amount_of(ce->get<CE_resource_map_list>(), "g", 0) == 2);
   T_ASSERT(run_reader(*ce, "1(g)", &alp) == 0);
   T_ASSERT(alp != nullptr && alp->size() == 1);
   T_ASSERT(ce->get<CE_resource_map_list>() == nullptr);
#endif
   return 0;
}

/* ------------------------------------------------------------------ */
/* duplicate-id semantics (CS-1338, Option A: all occurrences must match) */
/* ------------------------------------------------------------------ */

/**
 * @brief Regression: a bare id given twice is stored once with amount 2 and no properties
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_duplicate_bare() {
   T_START("duplicate_bare");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "2(gpu0 gpu0)", &alp) == 1);
   T_ASSERT(alp == nullptr);

   ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
   T_ASSERT(rm != nullptr && rm.size() == 1);
   ocs::tom::ConstElement<ocs::tom::RESL> r = rm.find_first<RESL_value>("gpu0");
   T_ASSERT(r != nullptr);
   T_ASSERT(r.get<RESL_amount>() == 2);
   T_ASSERT(r.get<RESL_properties>() == nullptr);

   ce.reset();
   alp.reset();
   return 0;
}

/* The remaining duplicate-id cases all involve characteristics, so they are
 * likewise GCS only. */
#if defined(WITH_EXTENSIONS)

/**
 * @brief Duplicate id with identical characteristics
 *
 * stored once, amount=2.
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_duplicate_matching_characteristics() {
   T_START("duplicate_matching_characteristics");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "2(gpu0[memory=80G] gpu0[memory=80G])", &alp) == 1);
   T_ASSERT(alp == nullptr);

   ocs::tom::ConstList<ocs::tom::RESL> rm = ce->get<CE_resource_map_list>();
   T_ASSERT(rm != nullptr && rm.size() == 1);
   ocs::tom::ConstElement<ocs::tom::RESL> r = rm.find_first<RESL_value>("gpu0");
   T_ASSERT(r != nullptr);
   T_ASSERT(r.get<RESL_amount>() == 2);
   ocs::tom::ConstList<ocs::tom::CE> props = r.get<RESL_properties>();
   T_ASSERT(props != nullptr && props.size() == 1);
   ocs::tom::ConstElement<ocs::tom::CE> mem = props.find_first<CE_name>("memory");
   T_ASSERT(mem != nullptr && strcmp(mem.get<CE_stringval>(), "80G") == 0);

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief Comparison is order-independent
 *
 * same characteristics in different input order are treated as identical.
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_duplicate_matching_reordered() {
   T_START("duplicate_matching_reordered");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "2(gpu0[a=1,b=2] gpu0[b=2,a=1])", &alp) == 1);
   T_ASSERT(alp == nullptr);

   ocs::tom::ConstElement<ocs::tom::RESL> r = ce->get<CE_resource_map_list>().find_first<RESL_value>("gpu0");
   T_ASSERT(r != nullptr && r.get<RESL_amount>() == 2);
   T_ASSERT(r.get<RESL_properties>().size() == 2);

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief Duplicate id with conflicting characteristics
 *
 * reject.
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_reject_duplicate_conflict() {
   T_START("reject_duplicate_conflict");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "2(gpu0[memory=80G] gpu0[memory=40G])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(!ce->get<CE_resource_map_list>());

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief Whitespace inside a [...] block is stripped — this makes admin-typed '\\' + <newline> line-continuation
 *        transparent
 *
 * The flatfile scanner turns that continuation into a single space; the reader must not treat that space as an
 * id-list separator.
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_whitespace_inside_brackets() {
   T_START("whitespace_inside_brackets");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   /* Simulate what the flatfile scanner delivers after resolving a
    * '\' + newline continuation:
    *     gpu0[device=/dev/nvidia0,\<newline>       memory=80G]
    * becomes a single space between ',' and 'memory' in the buffer. */
   T_ASSERT(run_reader(*ce, "1(gpu0[device=/dev/nvidia0, memory=80G])", &alp) == 1);
   T_ASSERT(alp == nullptr);

   ocs::tom::ConstElement<ocs::tom::RESL> r = ce->get<CE_resource_map_list>().find_first<RESL_value>("gpu0");
   T_ASSERT(r != nullptr && r.get<RESL_amount>() == 1);
   ocs::tom::ConstList<ocs::tom::CE> props = r.get<RESL_properties>();
   T_ASSERT(props != nullptr && props.size() == 2);

   ocs::tom::ConstElement<ocs::tom::CE> dev = props.find_first<CE_name>("device");
   ocs::tom::ConstElement<ocs::tom::CE> mem = props.find_first<CE_name>("memory");
   T_ASSERT(dev != nullptr && strcmp(dev.get<CE_stringval>(), "/dev/nvidia0") == 0);
   // whitespace must NOT leak into the characteristic name — 'memory', not ' memory'
   T_ASSERT(mem != nullptr && strcmp(mem.get<CE_stringval>(), "80G") == 0);

   ce.reset();
   alp.reset();
   return 0;
}

/**
 * @brief Bare + annotated occurrences of the same id are also a mismatch
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_reject_duplicate_bare_vs_annotated() {
   T_START("reject_duplicate_bare_vs_annotated");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "2(gpu0[memory=80G] gpu0)", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(!ce->get<CE_resource_map_list>());

   ce.reset();
   alp.reset();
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
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "3(1[a=b] 1-2)", &alp) == 0);
   T_ASSERT(alp != nullptr && alp->size() == 1);
   T_ASSERT(!ce->get<CE_resource_map_list>());
   alp.reset();

   T_ASSERT(run_reader(*ce, "2(1[a=b] 1)", &alp) == 0);
   T_ASSERT(alp != nullptr && alp->size() == 1);
   T_ASSERT(!ce->get<CE_resource_map_list>());
   alp.reset();

   // a range repeating bare ids stays a valid N-way sharing
   T_ASSERT(run_reader(*ce, "4(1-2 1-2)", &alp) == 1);
   T_ASSERT(alp == nullptr);
   T_ASSERT(ce->get<CE_resource_map_list>().size() == 2);

   ce.reset();
   alp.reset();
   return 0;
}

#endif /* WITH_EXTENSIONS */

#if !defined(WITH_EXTENSIONS)
/* ------------------------------------------------------------------ */
/* OCS build: characteristics must be refused, not silently ignored     */
/* ------------------------------------------------------------------ */

/**
 * @brief An OCS build must reject any id carrying a characteristics block, and must not leave a half-parsed resource
 *        map behind
 *
 * Silently dropping the characteristics would be worse than failing: a site could believe device isolation was
 * configured when nothing was applied.
 * @return 0 if every assertion held, 1 otherwise
 */
static int
test_characteristics_rejected_in_ocs() {
   T_START("characteristics_rejected_in_ocs");
   auto ce = make_rsmap_ce("gpu");
   ocs::tom::ListPtr<ocs::tom::AN> alp;

   T_ASSERT(run_reader(*ce, "1(gpu0[device=/dev/nvidia0])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(!ce->get<CE_resource_map_list>());

   ce.reset();
   alp.reset();

   /* the plain grammar keeps working in OCS */
   ce = make_rsmap_ce("gpu");
   alp = nullptr;
   T_ASSERT(run_reader(*ce, "2(gpu0 gpu1)", &alp) == 1);
   T_ASSERT(alp == nullptr);
   T_ASSERT(ce->get<CE_resource_map_list>().size() == 2);

   ce.reset();
   alp.reset();

   /* so is shared=, which is written in the brackets */
   ce = make_rsmap_ce("gpu");
   alp = nullptr;
   T_ASSERT(run_reader(*ce, "4(0[shared=4])", &alp) == 0);
   T_ASSERT(alp != nullptr);
   T_ASSERT(!ce->get<CE_resource_map_list>());

   ce.reset();
   alp.reset();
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
   ocs::module_test::install_gcs_model();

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
   test_write_non_canonical_numbers();
   test_reject_amount_with_rest();
   test_range_at_uint32_max();
   test_reject_amount_above_limit();
   test_overlapping_ranges_and_repeated_ids();
   test_large_range_linear_time();
   test_ids_of_a_map_held_before();

#if defined(WITH_EXTENSIONS)
   /* per-instance characteristics - GCS only */
   test_single_characteristic();
   test_multiple_characteristics();
   test_mixed_with_and_without_characteristics();
   test_reject_unclosed_bracket();
   test_reject_missing_eq();
   test_reject_repeated_characteristic();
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
