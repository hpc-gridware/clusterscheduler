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
 */

#include <atomic>
#include <cstdlib>
#include <string_view>

#include <unistd.h>

#include "uti/ocs_parse_number.h"
#include "uti/ocs_startup_progress.h"

namespace {
   /// the units of work done; only ever increased
   std::atomic<uint64_t> progress_counter{0};

   /// the current phase, 1 based; 0 before the first phase
   std::atomic<uint32_t> progress_phase{0};

   /// the number of phases
   std::atomic<uint32_t> progress_total{0};

   /// the name of the current phase, a string literal
   std::atomic<const char *> progress_name{""};

   /// whether the current phase may be taken over for a standing counter; sequentially consistent, see
   /// ocs_startup_progress_phase()
   std::atomic<bool> progress_takeable{false};

   /// test hook: microseconds every tick waits, from SGE_TEST_STARTUP_TICK_DELAY; 0 outside the testsuite
   std::atomic<unsigned int> tick_delay{0};
} // namespace

/**
 * @brief Set the number of phases, before the first phase
 *
 * Until the first phase, the progress is reported as phase 0 named "initializing".
 *
 * For the testsuite, `SGE_TEST_STARTUP_TICK_DELAY` makes every following tick wait that many microseconds, so
 * that a short startup becomes a long one whose counter grows. Only the program calling this function reads it.
 *
 * @param total the number of phases of the startup
 */
void
ocs_startup_progress_begin(const uint32_t total) {
   progress_name.store("initializing", std::memory_order_relaxed);
   progress_total.store(total, std::memory_order_relaxed);
   if (const char *delay_text = getenv("SGE_TEST_STARTUP_TICK_DELAY"); delay_text != nullptr) {
      if (unsigned int delay = 0; ocs::uti::parse_number(delay_text, delay)) {
         tick_delay.store(delay, std::memory_order_relaxed);
      }
   }
}

/**
 * @brief End the startup: the ticks do not wait any more for the test hook `SGE_TEST_STARTUP_TICK_DELAY`
 */
void
ocs_startup_progress_end() {
   tick_delay.store(0, std::memory_order_relaxed);
}

/**
 * @brief Enter a phase of the startup
 *
 * The counter is not reset: it counts the work of all phases, so that it grows as long as work is done. Entering
 * a phase counts as one unit, so that a step without units of its own between two phases is progress as well.
 *
 * Whether the phase may be taken over for a standing counter is stored sequentially consistent, as is the phase:
 * a phase that is not takeable has to be visible to the thread answering status requests before the caller goes
 * on, e.g. before sge_qmaster reads act_qmaster in its phase VERIFY (CS-3623). The flag is cleared before the
 * phase changes and set after; ocs_startup_progress_get() reads the phase first, so that a reader that sees a phase
 * that is not takeable never sees the flag set.
 *
 * @param phase the phase, 1 based, from the phase table of the caller
 * @param name the name of the phase; a string literal, it is kept as a pointer
 * @param takeable whether a process that hangs in this phase may be taken over: true only for a phase that
 *        writes nothing outside the process
 */
void
ocs_startup_progress_phase(const uint32_t phase, const char *name, const bool takeable) {
   progress_takeable.store(false, std::memory_order_seq_cst);
   progress_name.store(name != nullptr ? name : "", std::memory_order_relaxed);
   progress_phase.store(phase, std::memory_order_seq_cst);
   progress_counter.fetch_add(1, std::memory_order_relaxed);
   if (takeable) {
      progress_takeable.store(true, std::memory_order_seq_cst);
   }
}

/**
 * @brief Count units of work
 *
 * Without DENTER: called once per object read from the spool and once per unit of the long loops of the
 * startup.
 *
 * @param units the number of units done, 1 by default
 */
void
ocs_startup_progress_tick(const uint64_t units) {
   progress_counter.fetch_add(units, std::memory_order_relaxed);
   if (const unsigned int delay = tick_delay.load(std::memory_order_relaxed); delay != 0) {
      usleep(delay);
   }
}

/**
 * @brief Read the startup progress
 * @return the phase, the number of phases, the name of the phase and the counter
 */
ocs_startup_progress_t
ocs_startup_progress_get() {
   ocs_startup_progress_t progress{};
   // the phase first: a reader that sees a phase that is not takeable sees the flag cleared, see
   // ocs_startup_progress_phase()
   progress.phase = progress_phase.load(std::memory_order_seq_cst);
   progress.takeable = progress_takeable.load(std::memory_order_seq_cst);
   progress.name = progress_name.load(std::memory_order_relaxed);
   progress.total = progress_total.load(std::memory_order_relaxed);
   progress.counter = progress_counter.load(std::memory_order_relaxed);
   return progress;
}

/**
 * @brief The startup progress as text, as the status of a starting sge_qmaster reports it
 *
 * The counter is the last word, so that ocs_startup_progress_parse() finds it whatever the name of the phase
 * holds. A phase that may be taken over for a standing counter is marked with the word `takeable` before it.
 *
 * @return e.g. `phase 8/17 (jobs: debit in queues and parallel environments) takeable 123456`
 */
std::string
ocs_startup_progress_text() {
   const ocs_startup_progress_t progress = ocs_startup_progress_get();
   std::string text = "phase ";
   text += std::to_string(progress.phase);
   text += '/';
   text += std::to_string(progress.total);
   text += " (";
   text += progress.name;
   text += ") ";
   if (progress.takeable) {
      text += "takeable ";
   }
   text += std::to_string(progress.counter);
   return text;
}

/**
 * @brief Read the counter from the status info of a starting sge_qmaster
 *
 * The info is the text of ocs_startup_progress_text(), behind a prefix such as `STARTING: `, maybe followed
 * by white space and a line break. The counter is the last word of the first line.
 *
 * @param text the status info
 * @param counter receives the counter
 * @param phase receives the phase; may be nullptr
 * @param total receives the number of phases; may be nullptr
 * @param takeable receives whether the phase is marked `takeable`; may be nullptr
 * @return true if the first line has the form `... phase <n>/<total> (<name>) [takeable] <counter>`, false
 *         otherwise
 */
bool
ocs_startup_progress_parse(const char *text, uint64_t *counter, uint32_t *phase, uint32_t *total, bool *takeable) {
   if (text == nullptr || counter == nullptr) {
      return false;
   }
   std::string line = text;
   if (const std::size_t end = line.find('\n'); end != std::string::npos) {
      line.erase(end);
   }
   while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r')) {
      line.pop_back();
   }
   const std::size_t last_space = line.rfind(' ');
   const std::size_t phase_pos = line.find("phase ");
   if (last_space == std::string::npos || last_space == 0 || phase_pos == std::string::npos) {
      return false;
   }
   // the optional mark of a takeable phase stands between the name and the counter
   constexpr std::string_view takeable_mark{" takeable"};
   bool marked = false;
   std::size_t name_end = last_space;
   if (last_space >= takeable_mark.size() &&
       std::string_view{line}.substr(last_space - takeable_mark.size(), takeable_mark.size()) == takeable_mark) {
      marked = true;
      name_end = last_space - takeable_mark.size();
   }
   if (name_end == 0 || line[name_end - 1] != ')') {
      return false;
   }
   uint64_t value = 0;
   if (!ocs::uti::parse_number(line.c_str() + last_space + 1, value)) {
      return false;
   }
   // "phase <n>/<total> (": the numbers end at the slash and at the blank before the parenthesis
   const std::size_t slash = line.find('/', phase_pos);
   const std::size_t blank = slash == std::string::npos ? std::string::npos : line.find(' ', slash);
   uint32_t phase_value = 0;
   uint32_t total_value = 0;
   if (blank == std::string::npos ||
       !ocs::uti::parse_number(line.substr(phase_pos + 6, slash - phase_pos - 6), phase_value) ||
       !ocs::uti::parse_number(line.substr(slash + 1, blank - slash - 1), total_value)) {
      return false;
   }
   *counter = value;
   if (phase != nullptr) {
      *phase = phase_value;
   }
   if (total != nullptr) {
      *total = total_value;
   }
   if (takeable != nullptr) {
      *takeable = marked;
   }
   return true;
}

/**
 * @brief May a qmaster be taken over because its startup stands still? (CS-3623)
 *
 * Evaluates the answer of a sge_qmaster to a status request. It may be taken over if it reports that it is
 * starting up (#OCS_QMASTER_STATUS_STARTING_UP), its info holds the startup progress, and the qmaster marks its
 * current phase as `takeable`: only it knows which of its phases write nothing outside the process. Phase 0, before
 * the first phase, is never takeable. With @p expected_counter, its counter must also stand exactly at that value:
 * the qmaster that sge_shadowd starts takes over only from a qmaster whose counter did not move since the shadowd
 * found it standing.
 *
 * @param application_status the application status of the answer
 * @param info the info of the answer, may be nullptr
 * @param expected_counter the counter the qmaster must still report, or nullptr for any counter
 * @param counter receives the counter the qmaster reported, if the info holds one; may be nullptr
 * @return true if the qmaster may be taken over, false if it counts as running
 */
bool
ocs_startup_progress_may_take_over(const unsigned long application_status, const char *info,
                                   const uint64_t *expected_counter, uint64_t *counter) {
   uint64_t reported = 0;
   uint32_t phase = 0;
   uint32_t total = 0;
   bool takeable = false;
   if (application_status != OCS_QMASTER_STATUS_STARTING_UP ||
       !ocs_startup_progress_parse(info, &reported, &phase, &total, &takeable)) {
      return false;
   }
   if (counter != nullptr) {
      *counter = reported;
   }
   if (!takeable || phase == 0 || phase > total) {
      return false;
   }
   return expected_counter == nullptr || reported == *expected_counter;
}

/**
 * @brief The counter sge_shadowd found standing, if this qmaster was started to take over (CS-3623)
 *
 * sge_shadowd starts sge_qmaster with #OCS_SHADOWD_STALLED_COUNTER_ENV when it takes over from a qmaster that still
 * answers, because its startup stood still. The value is read strictly; a value that is no number counts as unset,
 * so the new qmaster does not take over from a qmaster that answers.
 *
 * @param counter receives the counter
 * @return true if the variable is set to a number, false otherwise
 */
bool
ocs_startup_progress_takeover_counter(uint64_t *counter) {
   const char *text = getenv(OCS_SHADOWD_STALLED_COUNTER_ENV);
   uint64_t value = 0;
   if (counter == nullptr || text == nullptr || !ocs::uti::parse_number(text, value)) {
      return false;
   }
   *counter = value;
   return true;
}
