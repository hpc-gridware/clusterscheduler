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
 * @brief Phase timing of stored procedure requests in qmaster (CS-3331)
 */

#include <atomic>
#include <ctime>
#include <format>
#include <iterator>

#include "ocs_ProcedureTiming.h"

namespace {
   /** @brief The counters of one dispatch slot, added to by every thread that handles its procedure */
   struct SlotCounters {
      std::atomic<uint64_t> requests{0};
      std::array<std::atomic<uint64_t>, ocs::ProcedureTiming::PHASES> wall_ns{};
      std::array<std::atomic<uint64_t>, ocs::ProcedureTiming::PHASES> cpu_ns{};
      std::atomic<uint64_t> output_bytes{0};
      std::atomic<uint64_t> packed_bytes{0};
   };

   std::array<SlotCounters, ocs::ProcedureTiming::MAX_SLOTS> slot_counters;

   /** @brief The request being timed in this thread, between begin() and commit() */
   struct Pending {
      bool active{false};
      size_t slot{0};
      ocs::ProcedureTiming::Totals totals;
   };

   thread_local Pending pending;

   /** @brief Read a clock
    *
    * @param clock_id the clock, CLOCK_MONOTONIC or CLOCK_THREAD_CPUTIME_ID
    * @return its value in ns, 0 if it cannot be read
    */
   uint64_t ocs_clock_ns(const clockid_t clock_id) {
      timespec ts{};
      if (clock_gettime(clock_id, &ts) != 0) {
         return 0;
      }
      return static_cast<uint64_t>(ts.tv_sec) * 1000000000ULL + static_cast<uint64_t>(ts.tv_nsec);
   }

   /** @brief Convert ns to s
    *
    * @param ns the time in ns
    * @return the time in s
    */
   double ocs_ns_to_s(const uint64_t ns) {
      return static_cast<double>(ns) / 1e9;
   }
}

namespace ocs {
   /** @brief Add the sums of another slot
    *
    * @param other the sums to add
    * @return this object
    */
   ProcedureTiming::Totals &ProcedureTiming::Totals::operator+=(const Totals &other) {
      requests += other.requests;
      for (size_t i = 0; i < PHASES; ++i) {
         wall_ns[i] += other.wall_ns[i];
         cpu_ns[i] += other.cpu_ns[i];
      }
      output_bytes += other.output_bytes;
      packed_bytes += other.packed_bytes;
      return *this;
   }

   /** @brief Start timing a phase, if a request is being timed in this thread
    *
    * @param phase the phase
    */
   ProcedureTiming::Scope::Scope(const Phase phase) : phase_(phase) {
      if (pending.active) {
         active_ = true;
         wall_ns_ = ocs_clock_ns(CLOCK_MONOTONIC);
         cpu_ns_ = ocs_clock_ns(CLOCK_THREAD_CPUTIME_ID);
      }
   }

   /** @brief Stop timing the phase and add its time to the pending request
    *
    * A phase that is timed twice in a request, which does not happen today,
    * would be added up. If the request was committed in between, the time is
    * dropped.
    */
   ProcedureTiming::Scope::~Scope() {
      if (active_ && pending.active) {
         const auto i = static_cast<size_t>(phase_);
         pending.totals.wall_ns[i] += ocs_clock_ns(CLOCK_MONOTONIC) - wall_ns_;
         pending.totals.cpu_ns[i] += ocs_clock_ns(CLOCK_THREAD_CPUTIME_ID) - cpu_ns_;
      }
   }

   /** @brief Start timing a procedure request in this thread
    *
    * Only while monitoring is on, as for the other monitoring counters. A
    * request that was begun and never committed is dropped.
    *
    * @param slot the dispatch slot of the procedure, below MAX_SLOTS
    * @param monitor the monitoring of the calling thread, may be nullptr
    */
   void ProcedureTiming::begin(const size_t slot, const monitoring_t *monitor) {
      pending = Pending{};
      if (monitor != nullptr && monitor->monitor_time > 0 && slot < MAX_SLOTS) {
         pending.active = true;
         pending.slot = slot;
      }
   }

   /** @brief Record the size of the rendered output of the pending request
    *
    * @param bytes the size in bytes
    */
   void ProcedureTiming::set_output_bytes(const size_t bytes) {
      if (pending.active) {
         pending.totals.output_bytes = bytes;
      }
   }

   /** @brief Add the pending request to its slot and end the timing
    *
    * Does nothing when no request is being timed in this thread, so it may be
    * called after any task.
    *
    * @param packed_bytes the size of the packed task
    */
   void ProcedureTiming::commit(const size_t packed_bytes) {
      if (!pending.active) {
         return;
      }
      SlotCounters &counters = slot_counters[pending.slot];
      counters.requests.fetch_add(1, std::memory_order_relaxed);
      for (size_t i = 0; i < PHASES; ++i) {
         counters.wall_ns[i].fetch_add(pending.totals.wall_ns[i], std::memory_order_relaxed);
         counters.cpu_ns[i].fetch_add(pending.totals.cpu_ns[i], std::memory_order_relaxed);
      }
      counters.output_bytes.fetch_add(pending.totals.output_bytes, std::memory_order_relaxed);
      counters.packed_bytes.fetch_add(packed_bytes, std::memory_order_relaxed);
      pending = Pending{};
   }

   /** @brief Whether a procedure request is being timed in this thread
    *
    * @return true between begin() with monitoring on and commit()
    */
   bool ProcedureTiming::is_active() {
      return pending.active;
   }

   /** @brief Read the sums of a slot
    *
    * The counters are read one by one, so a request committed meanwhile may be
    * partly included. A reader that compares two readings does not notice.
    *
    * @param slot the dispatch slot
    * @return its sums, all zero for a slot out of range
    */
   ProcedureTiming::Totals ProcedureTiming::read(const size_t slot) {
      Totals totals;
      if (slot >= MAX_SLOTS) {
         return totals;
      }
      const SlotCounters &counters = slot_counters[slot];
      totals.requests = counters.requests.load(std::memory_order_relaxed);
      for (size_t i = 0; i < PHASES; ++i) {
         totals.wall_ns[i] = counters.wall_ns[i].load(std::memory_order_relaxed);
         totals.cpu_ns[i] = counters.cpu_ns[i].load(std::memory_order_relaxed);
      }
      totals.output_bytes = counters.output_bytes.load(std::memory_order_relaxed);
      totals.packed_bytes = counters.packed_bytes.load(std::memory_order_relaxed);
      return totals;
   }

   /** @brief The name of a phase as it appears in the status output
    *
    * @param phase the phase
    * @return its name
    */
   const char *ProcedureTiming::phase_name(const Phase phase) {
      switch (phase) {
         case Phase::SNAPSHOT:
            return "snapshot";
         case Phase::RENDER:
            return "render";
         case Phase::COPY:
            return "copy";
         case Phase::PACK:
            return "pack";
      }
      return "unknown";
   }

   /** @brief Format the sums of a procedure as one line of the status output
    *
    * The line is "procedure <label>" followed by key=value pairs: requests, per
    * phase <phase>_wall_s and <phase>_cpu_s, output_bytes and packed_bytes.
    * No line break is appended.
    *
    * @param label the procedure, e.g. "qstat/job-format"; must not contain blanks
    * @param totals its sums
    * @return the line
    */
   std::string ProcedureTiming::format(const std::string_view label, const Totals &totals) {
      std::string line = std::format("procedure {} requests={}", label, totals.requests);
      for (size_t i = 0; i < PHASES; ++i) {
         const char *name = phase_name(static_cast<Phase>(i));
         std::format_to(std::back_inserter(line), " {}_wall_s={:.6f} {}_cpu_s={:.6f}", name,
                        ocs_ns_to_s(totals.wall_ns[i]), name, ocs_ns_to_s(totals.cpu_ns[i]));
      }
      std::format_to(std::back_inserter(line), " output_bytes={} packed_bytes={}", totals.output_bytes,
                     totals.packed_bytes);
      return line;
   }
}
