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
 * @brief Module test of the phase timing of job submissions in qmaster (CS-3368)
 */

#include <cstdio>
#include <ctime>
#include <string>

#include "uti/sge_monitor.h"

#include "ocs_JobAddTiming.h"

using Timing = ocs::JobAddTiming;

/**
 * @brief Print the result of one check
 *
 * @param number the number of the check
 * @param what what is checked
 * @param ok whether the check passed
 * @return 0 if it passed, 1 if not
 */
static int
check(const int number, const char *what, const bool ok) {
   printf("%s CHECK %d: %s\n", ok ? "ok    " : "FAILED", number, what);
   return ok ? 0 : 1;
}

/**
 * @brief Let some wall clock time pass
 *
 * @param ms the time in ms
 */
static void
pause_ms(const long ms) {
   timespec ts{0, ms * 1000000L};
   nanosleep(&ts, nullptr);
}

/**
 * @brief Time one job add of a packet the way the worker and sge_gdi_add_job() do
 *
 * @param monitor the monitoring of the thread
 * @param kind the kind of the submission
 * @param added whether the job is added
 */
static void
time_job(const monitoring_t *monitor, const Timing::Kind kind, const bool added) {
   Timing::packet_begin(monitor);
   pause_ms(3);
   Timing::packet_prewritten();
   pause_ms(2);
   Timing::packet_locked();
   {
      Timing::Job job;
      job.set_kind(kind);
      {
         const Timing::Scope timing(Timing::Phase::JSV);
         pause_ms(5);
      }
      Timing::move_wall(Timing::Phase::JSV, Timing::Phase::RELOCK, 1000000ULL);
      {
         const Timing::Scope timing(Timing::Phase::VERIFY);
         pause_ms(1);
      }
      if (added) {
         job.set_added();
      }
   }
   Timing::packet_end();
}

/**
 * @brief Check the timing without monitoring, with monitoring and for jobs not added
 *
 * @return the number of failed checks
 */
static int
test_job_add_timing() {
   int failed = 0;
   monitoring_t off{};
   monitoring_t on{};
   on.monitor_time = 10;

   Timing::reset();
   time_job(&off, Timing::Kind::JSV, true);
   time_job(nullptr, Timing::Kind::JSV, true);
   auto totals = Timing::read(Timing::Kind::JSV);
   failed += check(1, "nothing is summed up without monitoring", totals.submits == 0 && totals.not_added == 0 &&
                   totals.wall_ns[static_cast<size_t>(Timing::Phase::TOTAL)] == 0);
   failed += check(2, "no report without a timed job", Timing::report().empty());

   time_job(&on, Timing::Kind::JSV, true);
   time_job(&on, Timing::Kind::JSV, true);
   time_job(&on, Timing::Kind::PLAIN, true);
   totals = Timing::read(Timing::Kind::JSV);
   const auto wall = [&totals](const Timing::Phase phase) {
      return totals.wall_ns[static_cast<size_t>(phase)];
   };
   failed += check(3, "two jsv submissions are counted", totals.submits == 2 && totals.not_added == 0);
   failed += check(4, "the plain submission is counted apart", Timing::read(Timing::Kind::PLAIN).submits == 1);
   failed += check(5, "the lock wait is booked", wall(Timing::Phase::LOCK_WAIT) >= 2 * 2000000ULL &&
                   wall(Timing::Phase::LOCK_WAIT) < 2 * 5000000ULL);
   failed += check(6, "the relock time is moved out of the jsv phase",
                   wall(Timing::Phase::RELOCK) == 2 * 1000000ULL && wall(Timing::Phase::JSV) >= 2 * 4000000ULL);
   failed += check(7, "the total covers the phases inside the job",
                   wall(Timing::Phase::TOTAL) >= wall(Timing::Phase::JSV) + wall(Timing::Phase::RELOCK) +
                                                 wall(Timing::Phase::VERIFY));
   failed += check(8, "untimed phases stay zero", wall(Timing::Phase::OBJECT_SPOOL) == 0);
   failed += check(13, "the script prewrite is booked apart from the lock wait and outside the total",
                   wall(Timing::Phase::SCRIPT_PREWRITE) >= 2 * 3000000ULL &&
                   wall(Timing::Phase::TOTAL) < wall(Timing::Phase::JSV) + wall(Timing::Phase::RELOCK) +
                                                wall(Timing::Phase::VERIFY) + wall(Timing::Phase::SCRIPT_PREWRITE));

   time_job(&on, Timing::Kind::JSV, false);
   const auto before = totals;
   totals = Timing::read(Timing::Kind::JSV);
   failed += check(9, "a job not added is counted, its times are dropped",
                   totals.submits == 2 && totals.not_added == 1 &&
                   totals.wall_ns[static_cast<size_t>(Timing::Phase::TOTAL)] ==
                   before.wall_ns[static_cast<size_t>(Timing::Phase::TOTAL)]);

   {
      Timing::packet_end();
      Timing::Job job;
      job.set_added();
      const Timing::Scope timing(Timing::Phase::LINK);
   }
   failed += check(10, "a job outside a timed packet is not counted",
                   Timing::read(Timing::Kind::PLAIN).submits == 1);

   const std::string report = Timing::report();
   failed += check(11, "the report has a heading and a line per kind",
                   report.starts_with("job add timing (cumulative):\n") &&
                   report.find("job_add plain submits=1 not_added=0 lock_wait_wall_s=") != std::string::npos &&
                   report.find("job_add jsv submits=2 not_added=1 ") != std::string::npos &&
                   report.find(" total_cpu_s=") != std::string::npos && report.ends_with("\n"));
   failed += check(12, "the report has the spool_write phase after object_spool",
                   report.find(" object_spool_wall_s=") < report.find(" spool_write_wall_s=") &&
                   report.find(" spool_write_wall_s=") != std::string::npos);
   failed += check(14, "the report has the script_prewrite phase after total",
                   report.find(" total_cpu_s=") < report.find(" script_prewrite_wall_s=") &&
                   report.find(" script_prewrite_cpu_s=") != std::string::npos);
   printf("%s", report.c_str());
   return failed;
}

/**
 * @brief Run the module test
 *
 * @param argc unused
 * @param argv unused
 * @return the number of failed checks
 */
int
main(int argc, char *argv[]) {
   const int failed = test_job_add_timing();

   if (failed == 0) {
      printf("PASS: test solved!\n");
   } else {
      printf("FAILED: %d test(s) NOT solved!\n", failed);
   }
   return failed;
}
