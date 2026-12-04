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
 * @brief Phase timing of stored procedure requests in qmaster (CS-3331)
 *
 * A procedure request passes four phases in qmaster: the model copies what it
 * needs from the master lists (snapshot), the controller and the view render
 * the output into a stream (render), the output is copied into the response
 * bundle (copy), and the task is packed into the send buffer (pack). For each
 * phase the wall clock time and the CPU time of the thread are summed up per
 * dispatch slot, together with the size of the output and of the packed task.
 *
 * The sums are cumulative since qmaster start and are shown by the qping
 * status of the qmaster (`qping -info <host> <port> qmaster 1`), one line per
 * procedure. Like the other monitoring counters they are only collected while
 * monitoring is switched on (`MONITOR_TIME` in `qmaster_params`); a reader of
 * the values takes the difference of two readings.
 *
 * A request is timed in the thread that handles it: begin() selects the slot,
 * the phases are timed by Scope objects and commit() adds the request to the
 * slot. Between begin() and commit() the state is thread-local, so no lock is
 * taken; commit() adds with relaxed atomics.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "uti/sge_monitor.h"

namespace ocs {
   /** @brief Phase timing of stored procedure requests, summed up per dispatch slot */
   class ProcedureTiming {
   public:
      /** @brief The phases of a procedure request in qmaster */
      enum class Phase {
         SNAPSHOT = 0,  ///< the model copies the master list data it needs
         RENDER,        ///< the view is created and the controller renders the output
         COPY,          ///< the output is copied into the response bundle
         PACK           ///< the task, with the response, is packed into the send buffer
      };

      static constexpr size_t PHASES = 4;       ///< number of phases
      static constexpr size_t MAX_SLOTS = 128;  ///< largest number of dispatch slots

      /** @brief The sums of one slot, or of several slots that were added up */
      struct Totals {
         uint64_t requests{0};                    ///< requests committed
         std::array<uint64_t, PHASES> wall_ns{};  ///< wall clock time per phase, in ns
         std::array<uint64_t, PHASES> cpu_ns{};   ///< CPU time of the thread per phase, in ns
         uint64_t output_bytes{0};                ///< size of the rendered output
         uint64_t packed_bytes{0};                ///< size of the packed task, response included

         Totals &operator+=(const Totals &other);
      };

      /** @brief Times one phase of the current request, from construction to destruction
       *
       * Does nothing, not even read a clock, when no request is being timed in
       * this thread.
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

      static void begin(size_t slot, const monitoring_t *monitor);
      static void set_output_bytes(size_t bytes);
      static void commit(size_t packed_bytes);
      static bool is_active();
      static Totals read(size_t slot);
      static std::string format(std::string_view label, const Totals &totals);
      static const char *phase_name(Phase phase);
   };
}
