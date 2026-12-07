#pragma once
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
 *
 * A job submission passes several phases in the worker thread that handles
 * it: waiting for the global write lock, the verification, the round trip to
 * the server JSV (which already runs without the global lock), taking the lock
 * back, spooling of the job script and of the job, the commit, and adding the
 * job to the master list. For each phase the wall clock time and the CPU time
 * of the thread are summed up per kind of submission: without and with server
 * JSV.
 *
 * The sums are cumulative since qmaster start and are shown by the qping
 * status of the qmaster (`qping -info <host> <port> qmaster 1`), one line per
 * kind. Like the other monitoring counters they are only collected while
 * monitoring is switched on (`MONITOR_TIME` in `qmaster_params`); a reader of
 * the values takes the difference of two readings.
 *
 * The worker marks a packet that adds jobs with packet_begin() before it writes
 * the job scripts of the packet (CS-3388), with packet_prewritten() once they
 * are written and with packet_locked() once it holds the global lock. The two
 * times between are the script prewrite and the lock wait, both booked to the
 * first job of the packet.
 * sge_gdi_add_job() times each job with a Job object and its phases with Scope
 * objects. A job that was not added (rejected, or only verified) is counted,
 * its times are dropped. All state between the calls is thread-local, the sums
 * are added with relaxed atomics.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "uti/sge_monitor.h"

namespace ocs {
   /** @brief Phase timing of job submissions, summed up per kind of submission */
   class JobAddTiming {
   public:
      /** @brief The phases of a job submission in qmaster */
      enum class Phase {
         LOCK_WAIT = 0,  ///< the worker waits for the global write lock
         VERIFY_PRE,     ///< the verification before the server JSV
         JSV,            ///< the round trip to the server JSV, without taking the lock back
         RELOCK,         ///< taking the global write lock back after the server JSV (wall clock only)
         VERIFY,         ///< the final verification
         SCRIPT_SPOOL,   ///< opening the spooling transaction and writing the job script
         CATEGORY,       ///< assigning the category and linking the predecessors
         OBJECT_SPOOL,   ///< spooling the job and creating its event
         SPOOL_WRITE,    ///< the part of OBJECT_SPOOL that writes the job to the spooling (without the event)
         COMMIT,         ///< committing the spooling transaction
         LINK,           ///< adding the job to the master job list and counting it for its user
         TOTAL,          ///< the whole job add, from the start of sge_gdi_add_job() to its end
         SCRIPT_PREWRITE ///< writing the job scripts of the packet before the global lock (CS-3388), outside TOTAL
      };

      /** @brief The kinds of submission the sums are kept apart for */
      enum class Kind {
         PLAIN = 0,  ///< no server JSV
         JSV         ///< with server JSV
      };

      static constexpr size_t PHASES = 13;  ///< number of phases
      static constexpr size_t KINDS = 2;    ///< number of kinds

      /** @brief The sums of one kind */
      struct Totals {
         uint64_t submits{0};                     ///< jobs added
         uint64_t not_added{0};                   ///< jobs rejected or only verified, their times are not summed
         std::array<uint64_t, PHASES> wall_ns{};  ///< wall clock time per phase, in ns
         std::array<uint64_t, PHASES> cpu_ns{};   ///< CPU time of the thread per phase, in ns
      };

      /** @brief Times one phase of the current job, from construction to destruction
       *
       * Does nothing, not even read a clock, when no job is being timed in this
       * thread.
       */
      class Scope {
      public:
         explicit Scope(Phase phase);
         ~Scope();
         Scope(const Scope &) = delete;
         Scope &operator=(const Scope &) = delete;

      private:
         Phase phase_;          ///< the phase this scope times
         bool active_{false};   ///< whether the clocks were read at construction
         uint64_t wall_ns_{0};  ///< wall clock at construction
         uint64_t cpu_ns_{0};   ///< thread CPU clock at construction
      };

      /** @brief Times one job add, from construction to destruction
       *
       * The construction starts the job, the destruction adds the TOTAL phase
       * and commits the job to the sums of its kind. Does nothing when no packet
       * that adds jobs is being timed in this thread.
       */
      class Job {
      public:
         Job();
         ~Job();
         Job(const Job &) = delete;
         Job &operator=(const Job &) = delete;

         void set_kind(Kind kind);
         void set_added();

      private:
         bool active_{false};   ///< whether the job is being timed
         Kind kind_{Kind::PLAIN};  ///< the kind of submission
         bool added_{false};    ///< whether the job was added
         uint64_t wall_ns_{0};  ///< wall clock at construction
         uint64_t cpu_ns_{0};   ///< thread CPU clock at construction
      };

      static void packet_begin(const monitoring_t *monitor);
      static void packet_prewritten();
      static void packet_locked();
      static void packet_end();
      static bool is_active();
      static void move_wall(Phase from, Phase to, uint64_t ns);
      static Totals read(Kind kind);
      static void reset();
      static std::string format(Kind kind, const Totals &totals);
      static std::string report();
      static const char *phase_name(Phase phase);
      static const char *kind_name(Kind kind);
   };
}
