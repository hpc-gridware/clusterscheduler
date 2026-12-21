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
 * progress with qping status 4 as `STARTING: phase <n>/<total> (<name>) [takeable] <counter>`; sge_shadowd reads
 * the counter from that text and takes over a starting qmaster only when the counter stood still for
 * `SGE_STARTUP_STALL_TIME` in a phase marked `takeable`; the qmaster it starts then takes over only if the counter
 * still stands at the value the shadowd found, see ocs_startup_progress_may_take_over().
 *
 * The counter is written by one thread and read by others (the commlib thread answering a status request):
 * every value is an atomic. The counter and the name are read and written with relaxed ordering, the phase and
 * the takeable flag sequentially consistent, see ocs_startup_progress_phase(). A reader may see a phase together
 * with a counter value from shortly before or after the phase change; the counter itself never decreases.
 *
 * The spooling libraries tick for every object they read, also in other programs than sge_qmaster; there the
 * counter is simply never read.
 */

#include <cstdint>
#include <string>

/// The application status a SIRM of sge_qmaster carries while qmaster is still starting up (CS-3522); its info is
/// `STARTING: ` followed by ocs_startup_progress_text()
inline constexpr unsigned long OCS_QMASTER_STATUS_STARTING_UP = 4;

/// The environment variable through which sge_shadowd hands the counter it found standing to the sge_qmaster it
/// starts; only then the new qmaster takes over from a qmaster that still answers (CS-3623)
inline constexpr const char *OCS_SHADOWD_STALLED_COUNTER_ENV = "SGE_SHADOWD_STALLED_COUNTER";

/** @brief A snapshot of the startup progress */
struct ocs_startup_progress_t {
   uint32_t phase;   ///< the current phase, 1 based; 0 before the first phase
   uint32_t total;   ///< the number of phases
   const char *name; ///< the name of the current phase, a string literal; "" before the first phase
   uint64_t counter; ///< the units of work done since the program started
   bool takeable;    ///< whether the current phase may be taken over for a standing counter
};

void
ocs_startup_progress_begin(uint32_t total);

void
ocs_startup_progress_end();

void
ocs_startup_progress_phase(uint32_t phase, const char *name, bool takeable = false);

void
ocs_startup_progress_tick(uint64_t units = 1);

ocs_startup_progress_t
ocs_startup_progress_get();

std::string
ocs_startup_progress_text();

bool
ocs_startup_progress_parse(const char *text, uint64_t *counter, uint32_t *phase = nullptr, uint32_t *total = nullptr,
                           bool *takeable = nullptr);

bool
ocs_startup_progress_may_take_over(unsigned long application_status, const char *info,
                                   const uint64_t *expected_counter, uint64_t *counter = nullptr);

bool
ocs_startup_progress_takeover_counter(uint64_t *counter);
