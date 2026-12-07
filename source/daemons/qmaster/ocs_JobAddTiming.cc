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
 * @brief Phase timing of job submissions in qmaster (CS-3368)
 */

#include <algorithm>
#include <atomic>
#include <ctime>
#include <format>
#include <iterator>

#include "ocs_JobAddTiming.h"

namespace {
   /** @brief The counters of one kind of submission, added to by every worker thread */
   struct KindCounters {
      std::atomic<uint64_t> submits{0};
      std::atomic<uint64_t> not_added{0};
      std::array<std::atomic<uint64_t>, ocs::JobAddTiming::PHASES> wall_ns{};
      std::array<std::atomic<uint64_t>, ocs::JobAddTiming::PHASES> cpu_ns{};
   };

   std::array<KindCounters, ocs::JobAddTiming::KINDS> kind_counters;

   /** @brief The packet and the job being timed in this thread */
   struct Pending {
      bool packet_active{false};                                   ///< between packet_begin() with monitoring on and packet_end()
      uint64_t lock_start_wall_ns{0};                              ///< wall clock at the start of the lock wait
      uint64_t lock_start_cpu_ns{0};                               ///< thread CPU clock at the start of the lock wait
      uint64_t prewrite_wall_ns{0};                                ///< script prewrite not yet booked to a job
      uint64_t prewrite_cpu_ns{0};                                 ///< CPU time of the script prewrite not yet booked
      uint64_t lock_wait_wall_ns{0};                               ///< lock wait not yet booked to a job
      uint64_t lock_wait_cpu_ns{0};                                ///< CPU time of the lock wait not yet booked
      bool job_active{false};                                      ///< while a Job object times a job
      std::array<uint64_t, ocs::JobAddTiming::PHASES> wall_ns{};  ///< phase times of the current job
      std::array<uint64_t, ocs::JobAddTiming::PHASES> cpu_ns{};   ///< phase CPU times of the current job
   };

   thread_local Pending pending;

   /** @brief Read a clock
    *
    * @param clock_id the clock, CLOCK_MONOTONIC or CLOCK_THREAD_CPUTIME_ID
    * @return its value in ns, 0 if it cannot be read
    */
   uint64_t job_add_clock_ns(const clockid_t clock_id) {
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
   double job_add_ns_to_s(const uint64_t ns) {
      return static_cast<double>(ns) / 1e9;
   }
}

namespace ocs {
   /** @brief Start timing a phase, if a job is being timed in this thread
    *
    * @param phase the phase
    */
   JobAddTiming::Scope::Scope(const Phase phase) : phase_(phase) {
      if (pending.job_active) {
         active_ = true;
         wall_ns_ = job_add_clock_ns(CLOCK_MONOTONIC);
         cpu_ns_ = job_add_clock_ns(CLOCK_THREAD_CPUTIME_ID);
      }
   }

   /** @brief Stop timing the phase and add its time to the current job
    *
    * A phase that is timed twice in a job is added up. If the job ended in
    * between, the time is dropped.
    */
   JobAddTiming::Scope::~Scope() {
      if (active_ && pending.job_active) {
         const auto i = static_cast<size_t>(phase_);
         pending.wall_ns[i] += job_add_clock_ns(CLOCK_MONOTONIC) - wall_ns_;
         pending.cpu_ns[i] += job_add_clock_ns(CLOCK_THREAD_CPUTIME_ID) - cpu_ns_;
      }
   }

   /** @brief Start timing a job add, if a packet that adds jobs is being timed in this thread
    *
    * The lock wait and the script prewrite of the packet that were not yet booked go to this job.
    */
   JobAddTiming::Job::Job() {
      if (!pending.packet_active) {
         return;
      }
      active_ = true;
      pending.job_active = true;
      pending.wall_ns.fill(0);
      pending.cpu_ns.fill(0);
      pending.wall_ns[static_cast<size_t>(Phase::LOCK_WAIT)] = pending.lock_wait_wall_ns;
      pending.cpu_ns[static_cast<size_t>(Phase::LOCK_WAIT)] = pending.lock_wait_cpu_ns;
      pending.lock_wait_wall_ns = 0;
      pending.lock_wait_cpu_ns = 0;
      pending.wall_ns[static_cast<size_t>(Phase::SCRIPT_PREWRITE)] = pending.prewrite_wall_ns;
      pending.cpu_ns[static_cast<size_t>(Phase::SCRIPT_PREWRITE)] = pending.prewrite_cpu_ns;
      pending.prewrite_wall_ns = 0;
      pending.prewrite_cpu_ns = 0;
      wall_ns_ = job_add_clock_ns(CLOCK_MONOTONIC);
      cpu_ns_ = job_add_clock_ns(CLOCK_THREAD_CPUTIME_ID);
   }

   /** @brief Add the TOTAL phase and commit the job to the sums of its kind
    *
    * A job that was not added is counted in not_added, its times are dropped.
    */
   JobAddTiming::Job::~Job() {
      if (!active_ || !pending.job_active) {
         return;
      }
      pending.job_active = false;
      KindCounters &counters = kind_counters[static_cast<size_t>(kind_)];
      if (!added_) {
         counters.not_added.fetch_add(1, std::memory_order_relaxed);
         return;
      }
      const auto total = static_cast<size_t>(Phase::TOTAL);
      pending.wall_ns[total] = job_add_clock_ns(CLOCK_MONOTONIC) - wall_ns_;
      pending.cpu_ns[total] = job_add_clock_ns(CLOCK_THREAD_CPUTIME_ID) - cpu_ns_;
      counters.submits.fetch_add(1, std::memory_order_relaxed);
      for (size_t i = 0; i < PHASES; ++i) {
         counters.wall_ns[i].fetch_add(pending.wall_ns[i], std::memory_order_relaxed);
         counters.cpu_ns[i].fetch_add(pending.cpu_ns[i], std::memory_order_relaxed);
      }
   }

   /** @brief Set the kind of the submission, by default PLAIN
    *
    * @param kind the kind
    */
   void JobAddTiming::Job::set_kind(const Kind kind) {
      kind_ = kind;
   }

   /** @brief Mark the job as added, otherwise it is counted as not added */
   void JobAddTiming::Job::set_added() {
      added_ = true;
   }

   /** @brief Start timing a packet that adds jobs, before the worker writes its job scripts and takes the lock
    *
    * Only while monitoring is on, as for the other monitoring counters.
    *
    * @param monitor the monitoring of the calling thread, may be nullptr
    */
   void JobAddTiming::packet_begin(const monitoring_t *monitor) {
      pending = Pending{};
      if (monitor != nullptr && monitor->monitor_time > 0) {
         pending.packet_active = true;
         pending.lock_start_wall_ns = job_add_clock_ns(CLOCK_MONOTONIC);
         pending.lock_start_cpu_ns = job_add_clock_ns(CLOCK_THREAD_CPUTIME_ID);
      }
   }

   /** @brief Record the script prewrite of the packet, once the worker wrote the job scripts before the lock
    *
    * The prewrite is booked to the first job of the packet; the lock wait starts now.
    */
   void JobAddTiming::packet_prewritten() {
      if (pending.packet_active) {
         const uint64_t wall_ns = job_add_clock_ns(CLOCK_MONOTONIC);
         const uint64_t cpu_ns = job_add_clock_ns(CLOCK_THREAD_CPUTIME_ID);
         pending.prewrite_wall_ns = wall_ns - pending.lock_start_wall_ns;
         pending.prewrite_cpu_ns = cpu_ns - pending.lock_start_cpu_ns;
         pending.lock_start_wall_ns = wall_ns;
         pending.lock_start_cpu_ns = cpu_ns;
      }
   }

   /** @brief Record the lock wait of the packet, once the worker holds the global lock
    *
    * The wait is booked to the first job of the packet.
    */
   void JobAddTiming::packet_locked() {
      if (pending.packet_active) {
         pending.lock_wait_wall_ns = job_add_clock_ns(CLOCK_MONOTONIC) - pending.lock_start_wall_ns;
         pending.lock_wait_cpu_ns = job_add_clock_ns(CLOCK_THREAD_CPUTIME_ID) - pending.lock_start_cpu_ns;
      }
   }

   /** @brief End timing the packet; may be called for any packet */
   void JobAddTiming::packet_end() {
      pending = Pending{};
   }

   /** @brief Whether a job is being timed in this thread
    *
    * @return true while a Job object times a job
    */
   bool JobAddTiming::is_active() {
      return pending.job_active;
   }

   /** @brief Move wall clock time of the current job from one phase to another
    *
    * Used for a part of a phase that is measured inside it, such as taking the
    * lock back within the JSV round trip. At most the time of the source phase
    * is moved.
    *
    * @param from the phase that contains the time
    * @param to the phase that gets it
    * @param ns the time in ns
    */
   void JobAddTiming::move_wall(const Phase from, const Phase to, uint64_t ns) {
      if (!pending.job_active) {
         return;
      }
      auto &source = pending.wall_ns[static_cast<size_t>(from)];
      ns = std::min(ns, source);
      source -= ns;
      pending.wall_ns[static_cast<size_t>(to)] += ns;
   }

   /** @brief Read the sums of a kind
    *
    * The counters are read one by one, so a job committed meanwhile may be
    * partly included. A reader that compares two readings does not notice.
    *
    * @param kind the kind
    * @return its sums
    */
   JobAddTiming::Totals JobAddTiming::read(const Kind kind) {
      Totals totals;
      const KindCounters &counters = kind_counters[static_cast<size_t>(kind)];
      totals.submits = counters.submits.load(std::memory_order_relaxed);
      totals.not_added = counters.not_added.load(std::memory_order_relaxed);
      for (size_t i = 0; i < PHASES; ++i) {
         totals.wall_ns[i] = counters.wall_ns[i].load(std::memory_order_relaxed);
         totals.cpu_ns[i] = counters.cpu_ns[i].load(std::memory_order_relaxed);
      }
      return totals;
   }

   /** @brief Set all sums to zero, for the module test */
   void JobAddTiming::reset() {
      for (auto &counters : kind_counters) {
         counters.submits.store(0, std::memory_order_relaxed);
         counters.not_added.store(0, std::memory_order_relaxed);
         for (size_t i = 0; i < PHASES; ++i) {
            counters.wall_ns[i].store(0, std::memory_order_relaxed);
            counters.cpu_ns[i].store(0, std::memory_order_relaxed);
         }
      }
   }

   /** @brief The name of a phase as it appears in the status output
    *
    * @param phase the phase
    * @return its name
    */
   const char *JobAddTiming::phase_name(const Phase phase) {
      switch (phase) {
         case Phase::LOCK_WAIT:
            return "lock_wait";
         case Phase::VERIFY_PRE:
            return "verify_pre";
         case Phase::JSV:
            return "jsv";
         case Phase::RELOCK:
            return "relock";
         case Phase::VERIFY:
            return "verify";
         case Phase::SCRIPT_SPOOL:
            return "script_spool";
         case Phase::CATEGORY:
            return "category";
         case Phase::OBJECT_SPOOL:
            return "object_spool";
         case Phase::SPOOL_WRITE:
            return "spool_write";
         case Phase::COMMIT:
            return "commit";
         case Phase::LINK:
            return "link";
         case Phase::TOTAL:
            return "total";
         case Phase::SCRIPT_PREWRITE:
            return "script_prewrite";
      }
      return "unknown";
   }

   /** @brief The name of a kind as it appears in the status output
    *
    * @param kind the kind
    * @return its name
    */
   const char *JobAddTiming::kind_name(const Kind kind) {
      switch (kind) {
         case Kind::PLAIN:
            return "plain";
         case Kind::JSV:
            return "jsv";
      }
      return "unknown";
   }

   /** @brief Format the sums of a kind as one line of the status output
    *
    * The line is "job_add <kind>" followed by key=value pairs: submits,
    * not_added and per phase <phase>_wall_s and <phase>_cpu_s.
    *
    * @param kind the kind
    * @param totals its sums
    * @return the line, without a line break
    */
   std::string JobAddTiming::format(const Kind kind, const Totals &totals) {
      std::string line = std::format("job_add {} submits={} not_added={}", kind_name(kind), totals.submits,
                                     totals.not_added);
      for (size_t i = 0; i < PHASES; ++i) {
         const char *name = phase_name(static_cast<Phase>(i));
         std::format_to(std::back_inserter(line), " {}_wall_s={:.6f} {}_cpu_s={:.6f}", name,
                        job_add_ns_to_s(totals.wall_ns[i]), name, job_add_ns_to_s(totals.cpu_ns[i]));
      }
      return line;
   }

   /** @brief The status output of all kinds that have seen a submission
    *
    * @return a heading and one line per kind, each ending with a line break; empty if no job was timed
    */
   std::string JobAddTiming::report() {
      std::string report;
      for (size_t k = 0; k < KINDS; ++k) {
         const auto kind = static_cast<Kind>(k);
         const auto totals = read(kind);
         if (totals.submits == 0 && totals.not_added == 0) {
            continue;
         }
         if (report.empty()) {
            report = "job add timing (cumulative):\n";
         }
         report += format(kind, totals);
         report += "\n";
      }
      return report;
   }
}
