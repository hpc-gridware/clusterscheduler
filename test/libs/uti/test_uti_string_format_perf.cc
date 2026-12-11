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
 * @brief Micro benchmark: sge_dstring_sprintf() against ocs::uti::sprintf_append() and std::format_to() (CS-3463)
 *
 * Formats a short text (about 20 characters) and a long one (about 2 KB), each into a buffer that is reused
 * across the iterations (cleared before each one) and into a new buffer per iteration, and prints the median
 * time per operation in nanoseconds over several runs. It asserts nothing on the times, only that the three
 * ways produce the same text; the numbers are only comparable on one host and in a Release build.
 *
 * Platform differences to keep in mind when reading the numbers: the short text has 17 to 19 characters, more
 * than the small buffer of a libstdc++ std::string (15) but less than that of libc++ (22), so std::format_to
 * into a new string allocates on Linux and not on FreeBSD. BUFSIZ, the stack buffer of sge_dstring_sprintf(),
 * is 8192 with glibc and 1024 on FreeBSD, so there the long text takes the second, malloc'ed pass of the dstring.
 *
 * Usage: test_uti_string_format_perf [runs [factor]], factor multiplies the iterations per run
 */

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <iterator>
#include <string>
#include <vector>

#include "uti/ocs_string_format.h"
#include "uti/sge_dstring.h"
#include "uti/sge_rmon_macros.h"
#include "ocs_test_number.h"

namespace {

   /// receives the length and one character of every result, so the work cannot be optimised away
   volatile size_t s_sink = 0;

   /** @brief The arguments of one benchmark text */
   struct Text {
      const char *name;       ///< "short" or "long"
      const char *word;       ///< the string argument
      unsigned job_id;        ///< the unsigned argument
      int task_id;            ///< the signed argument
      size_t iterations;      ///< iterations per run
   };

   /** @brief Run one variant and return the median time per operation
    *
    * @tparam Op the type of the operation, a template parameter so the call is inlined rather than made
    *            through a std::function
    * @param runs the number of runs, the median of which is taken
    * @param iterations the number of operations per run
    * @param op one operation, called with the iteration number
    * @return the median over @p runs of the time per operation in nanoseconds
    */
   template <typename Op>
   double
   median_ns(const int runs, const size_t iterations, const Op &op) {
      std::vector<double> ns_per_op;
      ns_per_op.reserve(static_cast<size_t>(runs));
      for (auto run = 0; run < runs; ++run) {
         const auto start = std::chrono::steady_clock::now();
         for (size_t i = 0; i < iterations; ++i) {
            op(i);
         }
         const auto end = std::chrono::steady_clock::now();
         const std::chrono::duration<double, std::nano> elapsed = end - start;
         ns_per_op.push_back(elapsed.count() / static_cast<double>(iterations));
      }
      std::ranges::sort(ns_per_op);
      return ns_per_op[ns_per_op.size() / 2];
   }

   /** @brief Check once that the three ways give the same text
    *
    * @param t the arguments
    * @return true if sge_dstring_sprintf(), sprintf_append() and std::format_to() agree
    */
   bool
   same_text(const Text &t) {
      dstring ds = DSTRING_INIT;
      sge_dstring_sprintf(&ds, "job %u.%d: %s", t.job_id, t.task_id, t.word);
      std::string a;
      ocs::uti::sprintf_append(a, "job %u.%d: %s", t.job_id, t.task_id, t.word);
      std::string b;
      std::format_to(std::back_inserter(b), "job {}.{}: {}", t.job_id, t.task_id, t.word);
      const auto same = a == sge_dstring_get_string(&ds) && a == b;
      sge_dstring_free(&ds);
      if (!same) {
         printf("FAIL: the %s text differs between the three ways\n", t.name);
      }
      return same;
   }

   /** @brief Measure and print every variant for one text
    *
    * @param t the arguments
    * @param runs the number of runs per variant
    */
   void
   measure(const Text &t, const int runs) {
      const auto n = t.iterations;

      dstring reused_ds = DSTRING_INIT;
      const auto dstring_reuse = median_ns(runs, n, [&](const size_t i) {
         sge_dstring_sprintf(&reused_ds, "job %u.%d: %s", t.job_id, static_cast<int>(i & 0xff), t.word);
         s_sink = sge_dstring_strlen(&reused_ds) + static_cast<size_t>(sge_dstring_get_string(&reused_ds)[0]);
      });
      sge_dstring_free(&reused_ds);

      const auto dstring_new = median_ns(runs, n, [&](const size_t i) {
         dstring ds = DSTRING_INIT;
         sge_dstring_sprintf(&ds, "job %u.%d: %s", t.job_id, static_cast<int>(i & 0xff), t.word);
         s_sink = sge_dstring_strlen(&ds) + static_cast<size_t>(sge_dstring_get_string(&ds)[0]);
         sge_dstring_free(&ds);
      });

      std::string reused;
      const auto sprintf_reuse = median_ns(runs, n, [&](const size_t i) {
         reused.clear();
         ocs::uti::sprintf_append(reused, "job %u.%d: %s", t.job_id, static_cast<int>(i & 0xff), t.word);
         s_sink = reused.size() + static_cast<size_t>(reused.back());
      });

      const auto sprintf_new = median_ns(runs, n, [&](const size_t i) {
         std::string s;
         ocs::uti::sprintf_append(s, "job %u.%d: %s", t.job_id, static_cast<int>(i & 0xff), t.word);
         s_sink = s.size() + static_cast<size_t>(s.back());
      });

      const auto format_reuse = median_ns(runs, n, [&](const size_t i) {
         reused.clear();
         std::format_to(std::back_inserter(reused), "job {}.{}: {}", t.job_id, static_cast<int>(i & 0xff), t.word);
         s_sink = reused.size() + static_cast<size_t>(reused.back());
      });

      const auto format_new = median_ns(runs, n, [&](const size_t i) {
         std::string s;
         std::format_to(std::back_inserter(s), "job {}.{}: {}", t.job_id, static_cast<int>(i & 0xff), t.word);
         s_sink = s.size() + static_cast<size_t>(s.back());
      });

      printf("%-6s %-28s %10.1f %10.1f\n", t.name, "sge_dstring_sprintf", dstring_reuse, dstring_new);
      printf("%-6s %-28s %10.1f %10.1f\n", t.name, "ocs::uti::sprintf_append", sprintf_reuse, sprintf_new);
      printf("%-6s %-28s %10.1f %10.1f\n", t.name, "std::format_to", format_reuse, format_new);
   }

}

/** @brief Run the benchmark
 *
 * @param argc the number of arguments
 * @param argv optional: the number of runs (default 7) and a factor for the iterations (default 1)
 * @return 0 if the three ways give the same text, 1 otherwise
 */
int
main(const int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_string_format_perf");

   const auto runs = argc > 1 ? std::max(1, ocs_test_number<int>(argv[1], "argument 1")) : 7;
   const auto factor =
      argc > 2 ? static_cast<size_t>(std::max(1, ocs_test_number<int>(argv[2], "argument 2"))) : size_t{1};

   const std::string long_word(2000, 'w');
   const Text texts[] = {
      {"short", "all.q", 4711U, 0, 200000 * factor},
      {"long", long_word.c_str(), 4711U, 0, 20000 * factor},
   };

   auto ok = true;
   for (const auto &t : texts) {
      ok = same_text(t) && ok;
   }

   printf("median ns/op of %d runs\n", runs);
   printf("%-6s %-28s %10s %10s\n", "text", "way", "reused", "new");
   for (const auto &t : texts) {
      measure(t, runs);
   }

   DRETURN(ok ? 0 : 1);
}
