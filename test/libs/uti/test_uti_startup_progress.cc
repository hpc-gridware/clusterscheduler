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
 * @brief Module test of the startup progress of sge_qmaster (CS-3623)
 */

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <thread>

#include "uti/ocs_startup_progress.h"

#include "ocs_module_test.h"

/**
 * @brief Phases, ticks and the text a starting sge_qmaster reports
 * @return nothing; CHECK records the results
 */
static void
test_phases_and_text() {
   const ocs_startup_progress_t initial = ocs_startup_progress_get();
   CHECK(1, "before the begin: phase 0, no counter", initial.phase == 0 && initial.counter == 0);

   ocs_startup_progress_begin(16);
   CHECK(2, "after the begin: phase 0 of 16, initializing",
         ocs_startup_progress_text() == "phase 0/16 (initializing) 0");

   // entering a phase counts one unit
   ocs_startup_progress_phase(1, "spool: open");
   ocs_startup_progress_tick();
   ocs_startup_progress_tick(41);
   const ocs_startup_progress_t progress = ocs_startup_progress_get();
   CHECK(3, "a phase and 42 units", progress.phase == 1 && progress.total == 16 && progress.counter == 43);
   CHECK(4, "the text", ocs_startup_progress_text() == "phase 1/16 (spool: open) 43");

   ocs_startup_progress_phase(9, "jobs: debit in queues and parallel environments");
   CHECK(5, "a new phase keeps the counter and adds one unit", ocs_startup_progress_get().counter == 44);
}

/**
 * @brief The counter read back from the status info, as sge_shadowd reads it
 * @return nothing; CHECK records the results
 */
static void
test_parse() {
   uint64_t counter = 0;
   uint32_t phase = 0;
   uint32_t total = 0;
   CHECK(10, "the status info of a starting qmaster",
         ocs_startup_progress_parse("STARTING: phase 8/17 (jobs: debit) 123456\n", &counter, &phase, &total) &&
         counter == 123456 && phase == 8 && total == 17);
   counter = 0;
   CHECK(11, "a phase name with parentheses and digits",
         ocs_startup_progress_parse("STARTING: phase 2/16 (read (a) 7, b) 99", &counter) && counter == 99);
   CHECK(12, "the text of ocs_startup_progress_text()",
         ocs_startup_progress_parse(ocs_startup_progress_text().c_str(), &counter) &&
         counter == ocs_startup_progress_get().counter);
   CHECK(13, "an info without progress", !ocs_startup_progress_parse("MAIN: R (1.0) | OK", &counter));
   CHECK(14, "the info before CS-3623",
         !ocs_startup_progress_parse("STARTING: sge_qmaster is reading its spooled data and does not accept "
                                     "requests yet", &counter));
   CHECK(15, "no number at the end", !ocs_startup_progress_parse("STARTING: phase 1/16 (x) 12a", &counter));
   CHECK(17, "no phase number", !ocs_startup_progress_parse("STARTING: phase x/16 (x) 12", &counter));
   CHECK(16, "nullptr", !ocs_startup_progress_parse(nullptr, &counter) &&
                        !ocs_startup_progress_parse("phase 1/1 (x) 1", nullptr));
}

/**
 * @brief Whether a qmaster may be taken over for a standing counter, as sge_shadowd and sge_qmaster decide it
 * @return nothing; CHECK records the results
 */
static void
test_may_take_over() {
   const uint64_t expected = 4711;
   const uint64_t other = 4712;
   uint64_t counter = 0;
   CHECK(30, "a starting qmaster in a takeable phase",
         ocs_startup_progress_may_take_over(OCS_QMASTER_STATUS_STARTING_UP,
                                            "STARTING: phase 14/17 (keys) takeable 4711", nullptr, &counter) &&
         counter == 4711);
   CHECK(31, "the counter the shadowd found",
         ocs_startup_progress_may_take_over(OCS_QMASTER_STATUS_STARTING_UP,
                                            "STARTING: phase 8/17 (debit) takeable 4711", &expected));
   CHECK(32, "a counter that moved",
         !ocs_startup_progress_may_take_over(OCS_QMASTER_STATUS_STARTING_UP,
                                             "STARTING: phase 8/17 (debit) takeable 4711", &other));
   CHECK(33, "a phase that is not marked takeable, whatever its number",
         !ocs_startup_progress_may_take_over(OCS_QMASTER_STATUS_STARTING_UP, "STARTING: phase 8/17 (debit) 4711",
                                             nullptr) &&
         !ocs_startup_progress_may_take_over(OCS_QMASTER_STATUS_STARTING_UP, "STARTING: phase 15/17 (v) 4711",
                                             nullptr) &&
         !ocs_startup_progress_may_take_over(OCS_QMASTER_STATUS_STARTING_UP,
                                             "STARTING: phase 0/17 (initializing) takeable 4711", nullptr));
   CHECK(34, "a running qmaster, an info without progress",
         !ocs_startup_progress_may_take_over(0, "STARTING: phase 8/17 (debit) takeable 4711", nullptr) &&
         !ocs_startup_progress_may_take_over(OCS_QMASTER_STATUS_STARTING_UP, "MAIN: R (1.0) | OK", nullptr) &&
         !ocs_startup_progress_may_take_over(OCS_QMASTER_STATUS_STARTING_UP, nullptr, nullptr));
   bool takeable = false;
   uint32_t phase = 0;
   CHECK(38, "the takeable mark is parsed, the counter stays the last word",
         ocs_startup_progress_parse("STARTING: phase 8/17 (a (b) c) takeable 99\n", &counter, &phase, nullptr,
                                    &takeable) && takeable && counter == 99 && phase == 8 &&
         ocs_startup_progress_parse("STARTING: phase 8/17 (takeable) 98", &counter, nullptr, nullptr, &takeable) &&
         !takeable && counter == 98);
   ocs_startup_progress_phase(3, "takeable phase", true);
   const std::string text = ocs_startup_progress_text();
   ocs_startup_progress_phase(4, "phase that is not takeable");
   CHECK(39, "the text marks a takeable phase, the next phase is not takeable",
         text.find(") takeable ") != std::string::npos && !ocs_startup_progress_get().takeable &&
         ocs_startup_progress_text().find("takeable ") == std::string::npos);
   unsetenv(OCS_SHADOWD_STALLED_COUNTER_ENV);
   CHECK(35, "no counter handed over", !ocs_startup_progress_takeover_counter(&counter));
   setenv(OCS_SHADOWD_STALLED_COUNTER_ENV, "4711", 1);
   CHECK(36, "the counter handed over", ocs_startup_progress_takeover_counter(&counter) && counter == 4711);
   setenv(OCS_SHADOWD_STALLED_COUNTER_ENV, "47x", 1);
   CHECK(37, "a handed over value that is no number", !ocs_startup_progress_takeover_counter(&counter));
   unsetenv(OCS_SHADOWD_STALLED_COUNTER_ENV);
}

/**
 * @brief The counter read by another thread while one thread ticks never decreases
 * @return nothing; CHECK records the results
 */
static void
test_concurrent_read() {
   std::atomic<bool> done{false};
   bool monotonic = true;
   std::thread reader([&done, &monotonic]() {
      uint64_t last = 0;
      while (!done.load()) {
         uint64_t counter = 0;
         if (!ocs_startup_progress_parse(ocs_startup_progress_text().c_str(), &counter) || counter < last) {
            monotonic = false;
         }
         last = counter;
      }
   });
   const uint64_t before = ocs_startup_progress_get().counter;
   for (int i = 0; i < 1000000; i++) {
      ocs_startup_progress_tick();
   }
   done.store(true);
   reader.join();
   CHECK(20, "the reader saw a counter that never decreased", monotonic);
   CHECK(21, "every tick counted", ocs_startup_progress_get().counter == before + 1000000);
}

int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"STP-01", "phases and text",
       "the phases, the units and the text of the startup progress",
       {"read before the begin", "begin with 16 phases", "enter a phase, tick 42 units", "enter another phase"},
       "the text is `phase <n>/<total> (<name>) <counter>`; a phase change keeps the counter",
       {}, {1, 2, 3, 4, 5}, test_phases_and_text},
      {"STP-02", "parse",
       "the counter is read back from the status info of a starting qmaster",
       {"parse status infos with and without progress"},
       "the counter is the last word behind the phase name; other infos are refused",
       {}, {10, 11, 12, 13, 14, 15, 16, 17}, test_parse},
      {"STP-03", "concurrent read",
       "one thread ticks, another reads the text, as qmaster's main and commlib threads do",
       {"tick 1,000,000 times while another thread reads"},
       "the counter read never decreases and every tick is counted",
       {}, {20, 21}, test_concurrent_read},
      {"STP-04", "take over",
       "whether a qmaster may be taken over because its startup stands still",
       {"evaluate status answers", "read the counter sge_shadowd hands over"},
       "only a starting qmaster before its final phases, with the counter the shadowd found, may be taken over",
       {}, {30, 31, 32, 33, 34, 35, 36, 37, 38, 39}, test_may_take_over},
   });
}
