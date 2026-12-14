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
 * @brief Micro benchmark: the cost of DENTER, DRETURN and DPRINTF while tracing is off (CS-3533)
 *
 * Calls small traced functions in a loop and prints the median time per call in nanoseconds over several
 * runs, next to the same function without tracing. Monitoring is opened with DENTER_MAIN as in every program,
 * but no layer is switched on, which is the state of every daemon and client that runs without
 * SGE_DEBUG_LEVEL. It asserts nothing on the times; the numbers are only comparable on one host and between
 * builds of the same type.
 *
 * Usage: test_uti_rmon_perf [runs [factor]], factor multiplies the iterations per run
 */

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "comm/cl_commlib.h"
#include "comm/lists/cl_log_list.h"
#include "uti/sge_rmon_macros.h"
#include "ocs_test_number.h"

namespace {

   /// receives every result, so the work cannot be optimised away
   volatile long s_sink = 0;

   /** @brief The same work as the traced functions, without tracing
    *
    * @param i the loop counter
    * @return a value derived from @p i
    */
   [[gnu::noinline]] long
   plain(const long i) {
      if (i % 7 == 0) {
         return i + 1;
      }
      return i * 3;
   }

   /** @brief A traced function with two return paths
    *
    * @param i the loop counter
    * @return a value derived from @p i
    */
   [[gnu::noinline]] long
   traced(const long i) {
      DENTER(TOP_LAYER);
      if (i % 7 == 0) {
         DRETURN(i + 1);
      }
      DRETURN(i * 3);
   }

   /** @brief A traced function that also writes two debug messages
    *
    * @param i the loop counter
    * @return a value derived from @p i
    */
   [[gnu::noinline]] long
   traced_print(const long i) {
      DENTER(TOP_LAYER);
      DPRINTF("value %ld\n", i);
      if (i % 7 == 0) {
         DPRINTF("multiple of seven\n");
         DRETURN(i + 1);
      }
      DRETURN(i * 3);
   }

   /** @brief A function that writes two debug messages of a layer, as the communication library does
    *
    * @param i the loop counter
    * @return a value derived from @p i
    */
   [[gnu::noinline]] long
   layer_print(const long i) {
      DPRINTF_LAYER(COMMD_LAYER, "value %ld", i);
      if (i % 7 == 0) {
         DPRINTF_LAYER(COMMT_LAYER, "multiple of seven");
         return i + 1;
      }
      return i * 3;
   }

   /** @brief The same as layer_print(), with the log macros the communication library used before CS-3534
    *
    * @param i the loop counter
    * @return a value derived from @p i
    */
   [[gnu::noinline]] long
   cl_log_print(const long i) {
      CL_LOG_INT(CL_LOG_INFO, "value", static_cast<int>(i));
      if (i % 7 == 0) {
         CL_LOG(CL_LOG_INFO, "multiple of seven");
         return i + 1;
      }
      return i * 3;
   }

   /** @brief Run one function in a loop and return the median time per call
    *
    * @tparam Op the type of the function, a template parameter so the loop calls it directly
    * @param runs the number of runs, the median of which is taken
    * @param iterations the number of calls per run
    * @param op the function
    * @return the median over @p runs of the time per call in nanoseconds
    */
   template <typename Op>
   double
   median_ns(const int runs, const long iterations, const Op &op) {
      std::vector<double> ns_per_op;
      ns_per_op.reserve(static_cast<size_t>(runs));
      for (auto run = 0; run < runs; ++run) {
         long sum = 0;
         const auto start = std::chrono::steady_clock::now();
         for (long i = 0; i < iterations; ++i) {
            sum += op(i);
         }
         const auto end = std::chrono::steady_clock::now();
         s_sink = sum;
         const std::chrono::duration<double, std::nano> elapsed = end - start;
         ns_per_op.push_back(elapsed.count() / static_cast<double>(iterations));
      }
      std::ranges::sort(ns_per_op);
      return ns_per_op[ns_per_op.size() / 2];
   }

} // namespace

/** @brief Measure and print the time per call of the plain and the traced functions
 *
 * @param argc argument count
 * @param argv optional number of runs and iteration factor
 * @return 0, or 1 if debug output is switched on
 */
int
main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_rmon_perf");

   const auto runs = argc > 1 ? std::max(1, ocs_test_number<int>(argv[1], "argument 1")) : 9;
   const auto factor = argc > 2 ? std::max(1, ocs_test_number<int>(argv[2], "argument 2")) : 1;
   if (TRACEON) {
      fprintf(stderr, "debug output is switched on, the numbers would measure it; unset SGE_DEBUG_LEVEL\n");
      DRETURN(1);
   }

   const long iterations = 20'000'000L * factor;
   printf("tracing off, median of %d runs of %ld calls, ns per call\n", runs, iterations);
   printf("   %-36s %8.2f\n", "plain function", median_ns(runs, iterations, plain));
   printf("   %-36s %8.2f\n", "DENTER + DRETURN", median_ns(runs, iterations, traced));
   printf("   %-36s %8.2f\n", "DENTER + DPRINTF + DRETURN", median_ns(runs, iterations, traced_print));
   printf("   %-36s %8.2f\n", "2 x DPRINTF_LAYER", median_ns(runs, iterations, layer_print));
   double app_thread_ns = 0;
   std::thread app_thread([&] { app_thread_ns = median_ns(runs, iterations, cl_log_print); });
   app_thread.join();
   printf("   %-36s %8.2f\n", "2 x CL_LOG, no commlib setup", app_thread_ns);
   if (cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr) == CL_RETVAL_OK) {
      printf("   %-36s %8.2f\n", "2 x CL_LOG, log list off, main thread", median_ns(runs, iterations, cl_log_print));
      std::thread off_thread([&] { app_thread_ns = median_ns(runs, iterations, cl_log_print); });
      off_thread.join();
      printf("   %-36s %8.2f\n", "2 x CL_LOG, log list off, other thread", app_thread_ns);
      cl_com_cleanup_commlib();
   }
   DRETURN(0);
}
