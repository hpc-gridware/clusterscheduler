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
 * @brief The startup progress of sge_qmaster: one monotonic counter and the current phase (CS-3623)
 *
 * While sge_qmaster reads its spooled data, the main thread advances the counter once per unit of work: an
 * object read from the spool, a job debited, a queue instance updated, and so on. The phases of the startup come
 * from one table in sge_qmaster, which also gives their total. The status function of sge_qmaster reports the
 * progress with qping status 4 as `STARTING: phase <n>/<total> (<name>) <counter>`; sge_shadowd reads the counter
 * from that text and takes over a starting qmaster only when the counter stood still for
 * `SGE_GET_ACTIVE_INTERVAL`.
 *
 * The counter is written by one thread and read by others (the commlib thread answering a status request):
 * every value is an atomic, read and written with relaxed ordering. A reader may see a phase together with a
 * counter value from shortly before or after the phase change; the counter itself never decreases.
 *
 * The spooling libraries tick for every object they read, also in other programs than sge_qmaster; there the
 * counter is simply never read.
 */

#include <cstdint>
#include <string>

/// The application status a SIRM of sge_qmaster carries while qmaster is still starting up (CS-3522); its info is
/// `STARTING: ` followed by ocs_startup_progress_text()
inline constexpr unsigned long OCS_QMASTER_STATUS_STARTING_UP = 4;

/// The last phases of the sge_qmaster startup run after qmaster began to write to its spool (the commit of the
/// startup repairs and the start of the threads). sge_shadowd does not take over a qmaster in one of them because
/// of a standing counter: it has written already, and a second master would write concurrently (CS-3623).
inline constexpr uint32_t OCS_QMASTER_STARTUP_WRITING_PHASES = 2;

/** @brief A snapshot of the startup progress */
struct ocs_startup_progress_t {
   uint32_t phase;   ///< the current phase, 1 based; 0 before the first phase
   uint32_t total;   ///< the number of phases
   const char *name; ///< the name of the current phase, a string literal; "" before the first phase
   uint64_t counter; ///< the units of work done since the program started
};

void
ocs_startup_progress_begin(uint32_t total);

void
ocs_startup_progress_end();

void
ocs_startup_progress_phase(uint32_t phase, const char *name);

void
ocs_startup_progress_tick(uint64_t units = 1);

ocs_startup_progress_t
ocs_startup_progress_get();

std::string
ocs_startup_progress_text();

bool
ocs_startup_progress_parse(const char *text, uint64_t *counter, uint32_t *phase = nullptr, uint32_t *total = nullptr);
