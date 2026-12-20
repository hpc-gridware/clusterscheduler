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
 * @brief Module test of the hand-over of the FIFO reader/writer lock (CS-3630)
 *
 * Works on a private sge_fifo_rw_lock_t, not on the global locks of sge_lock.cc, so the scenarios
 * control every waiter themselves.
 *
 * With the argument `bench` the hand-over latency is measured with many repetitions and printed;
 * without it the same measurement runs briefly as a smoke test.
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "uti/sge_lock_fifo.h"

#include "ocs_module_test.h"

namespace {
   /**
    * @brief Nanoseconds of the monotonic clock
    *
    * @return the current time in nanoseconds
    */
   int64_t
   now_ns() {
      return std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
   }

   /** @brief Shared state of one latency measurement */
   struct LatencyBench {
      sge_fifo_rw_lock_t lock{};              ///< the lock under test
      std::atomic<int> generation{0};         ///< incremented by the writer to start a round
      std::atomic<int> done{0};               ///< readers that got and released the lock in this round
      std::atomic<int64_t> last_ns{0};        ///< latest time a reader of this round got the lock
      std::atomic<bool> stop{false};          ///< tells the readers to end
   };

   /**
    * @brief Reader thread of the latency measurement: take the read lock once per round
    *
    * @param b the shared state
    * @param readers number of readers in the measurement
    * @return nothing
    */
   void
   latency_reader(LatencyBench &b, const int readers) {
      int seen = 0;
      while (true) {
         b.generation.wait(seen);
         seen = b.generation.load();
         if (b.stop.load()) {
            break;
         }
         sge_fifo_lock(&b.lock, true);
         const int64_t t = now_ns();
         int64_t prev = b.last_ns.load();
         while (prev < t && !b.last_ns.compare_exchange_weak(prev, t)) {
         }
         sge_fifo_ulock(&b.lock, true);
         if (b.done.fetch_add(1) + 1 == readers) {
            b.done.notify_all();
         }
      }
   }

   /**
    * @brief Measure the time from a writer's unlock until the last of N queued readers got the lock
    *
    * The writer holds the lock, starts a round and gives the readers time to queue behind it, then
    * releases the lock. The latency of a round is the time from the release until the last reader
    * holds the lock.
    *
    * @param readers number of reader threads
    * @param rounds number of rounds
    * @param queue_wait_us how long the writer waits for the readers to queue, in microseconds
    * @param latencies_us receives one latency per round, in microseconds
    * @return true if every round completed
    */
   bool
   measure_latency(const int readers, const int rounds, const int queue_wait_us, std::vector<double> &latencies_us) {
      LatencyBench b;
      if (!sge_fifo_lock_init(&b.lock)) {
         return false;
      }
      std::vector<std::thread> threads;
      threads.reserve(readers);
      for (int i = 0; i < readers; ++i) {
         threads.emplace_back(latency_reader, std::ref(b), readers);
      }
      for (int r = 0; r < rounds; ++r) {
         sge_fifo_lock(&b.lock, false);
         b.done.store(0);
         b.last_ns.store(0);
         b.generation.fetch_add(1);
         b.generation.notify_all();
         std::this_thread::sleep_for(std::chrono::microseconds(queue_wait_us));
         const int64_t t0 = now_ns();
         sge_fifo_ulock(&b.lock, false);
         int d;
         while ((d = b.done.load()) < readers) {
            b.done.wait(d);
         }
         latencies_us.push_back(static_cast<double>(b.last_ns.load() - t0) / 1000.0);
      }
      b.stop.store(true);
      b.generation.fetch_add(1);
      b.generation.notify_all();
      for (auto &t : threads) {
         t.join();
      }
      return static_cast<int>(latencies_us.size()) == rounds;
   }

   /**
    * @brief The value at a quantile of a sample
    *
    * @param v the sample, sorted in place
    * @param q the quantile in [0, 1]
    * @return the value at the quantile, 0 for an empty sample
    */
   double
   quantile(std::vector<double> &v, const double q) {
      if (v.empty()) {
         return 0.0;
      }
      std::sort(v.begin(), v.end());
      const auto i = static_cast<size_t>(q * static_cast<double>(v.size() - 1));
      return v[i];
   }

   /**
    * @brief Hand-over latency from a writer to N queued readers
    *
    * @return nothing; CHECK records the results
    */
   void
   test_latency() {
      const auto &args = ocs::module_test::args();
      const bool bench = std::find(args.begin(), args.end(), "bench") != args.end();
      const std::vector<int> counts = bench ? std::vector<int>{4, 8, 16, 32} : std::vector<int>{4, 16};
      const int rounds = bench ? 300 : 20;

      bool all_done = true;
      for (const int n : counts) {
         std::vector<double> lat;
         all_done = measure_latency(n, rounds, 2000, lat) && all_done;
         const double p50 = quantile(lat, 0.5);
         const double p90 = quantile(lat, 0.9);
         const double max = lat.empty() ? 0.0 : lat.back();
         printf("latency readers=%d rounds=%d p50_us=%.1f p90_us=%.1f max_us=%.1f\n", n, rounds, p50, p90, max);
      }
      fflush(stdout);
      CHECK(1, "every round handed the lock to all queued readers", all_done);
   }
}

/**
 * @brief Runs the scenarios of the FIFO lock hand-over test
 *
 * @param argc number of arguments
 * @param argv the arguments; `bench` measures with many repetitions
 * @return 0 if every scenario passed
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"FIFOBATCH-01", "hand-over latency to queued readers",
       "a writer's release reaches all readers queued behind it",
       {"hold the write lock", "let N readers queue", "release and time until the last reader holds the lock"},
       "every round completes; the latencies are printed",
       {}, {1}, test_latency},
   });
}
