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
 * @brief Module test of the errors the commlib queues for the application (CS-3262)
 *
 * Since step 8e of the commlib redesign the application error list is an ocs::comm::ApplicationErrorList on a
 * std::vector:
 *   - ERR-01 push queues the errors with their fields in order, take_all() hands them out once;
 *   - ERR-02 an error with the code and text of one reported within CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT seconds is
 *     queued as already logged, the window ends after that time;
 *   - ERR-03 threads pushing while another takes lose and duplicate nothing;
 *   - ERR-04 cl_commlib_push_application_error() queues for the application's error function, which gets the
 *     errors in order when the commlib calls back, without the list lock.
 */

#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include <sys/time.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/msg_commlib.h"
#include "comm/ocs_ApplicationErrorList.h"

#include "ocs_module_test.h"

namespace {

   /**
    * @brief A point in time, in whole seconds
    * @param sec the seconds
    * @return the time
    */
   struct timeval
   at(const long sec) {
      struct timeval time{};
      time.tv_sec = sec;
      return time;
   }

   /**
    * @brief ERR-01: queue and take
    * @return nothing
    */
   void
   test_push_and_take() {
      ocs::comm::ApplicationErrorList list;
      CHECK(1, "a new list holds nothing", list.size() == 0 && list.take_all().empty());

      const bool duplicates = list.push(CL_LOG_ERROR, CL_RETVAL_PARAMS, "first", at(1000)) ||
                              list.push(CL_LOG_WARNING, CL_RETVAL_MALLOC, "second", at(1001)) ||
                              list.push(CL_LOG_INFO, CL_RETVAL_UNKNOWN, "", at(1002));
      CHECK(2, "three different errors are queued, none as a duplicate", !duplicates && list.size() == 3);

      const std::vector<cl_application_error_list_elem_t> taken = list.take_all();
      CHECK(3, "take_all() hands them out in order with code, text, level and time",
            taken.size() == 3 && taken[0].cl_error == CL_RETVAL_PARAMS && taken[0].cl_info == "first" &&
            taken[0].cl_err_type == CL_LOG_ERROR && taken[0].cl_log_time.tv_sec == 1000 &&
            !taken[0].cl_already_logged && taken[1].cl_info == "second" && taken[1].cl_err_type == CL_LOG_WARNING &&
            taken[2].cl_error == CL_RETVAL_UNKNOWN && taken[2].cl_info.empty());
      CHECK(4, "the list is empty afterwards, a second take_all() gets nothing",
            list.size() == 0 && list.take_all().empty());
   }

   /**
    * @brief ERR-02: the duplicate window
    * @return nothing
    */
   void
   test_duplicate_window() {
      constexpr long WINDOW = CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT;
      ocs::comm::ApplicationErrorList list;
      list.push(CL_LOG_ERROR, CL_RETVAL_PARAMS, "connection failed", at(1000));
      CHECK(11, "the same code and text within the window are queued as already logged",
            list.push(CL_LOG_ERROR, CL_RETVAL_PARAMS, "connection failed", at(1000 + WINDOW - 1)) &&
            list.size() == 2 && list.recently_reported() == 1);
      CHECK(12, "another text or another code is no duplicate",
            !list.push(CL_LOG_ERROR, CL_RETVAL_PARAMS, "connection lost", at(1001)) &&
            !list.push(CL_LOG_ERROR, CL_RETVAL_MALLOC, "connection failed", at(1001)) &&
            list.recently_reported() == 3);
      const std::vector<cl_application_error_list_elem_t> taken = list.take_all();
      CHECK(13, "only the repeat carries cl_already_logged",
            taken.size() == 4 && !taken[0].cl_already_logged && taken[1].cl_already_logged &&
            !taken[2].cl_already_logged && !taken[3].cl_already_logged);
      CHECK(14, "taking the queued errors keeps the recently reported ones",
            list.recently_reported() == 3 &&
            list.push(CL_LOG_ERROR, CL_RETVAL_PARAMS, "connection failed", at(1010)));
      CHECK(15, "once the window has passed the error is reported again and the old ones are forgotten",
            !list.push(CL_LOG_ERROR, CL_RETVAL_PARAMS, "connection failed", at(1000 + WINDOW + 1)) &&
            list.recently_reported() == 1);
   }

   /** @brief How many errors each pushing thread of ERR-03 queues */
   constexpr int PUSHES = 2000;

   /**
    * @brief ERR-03: push and take at the same time
    * @return nothing
    */
   void
   test_concurrent_push_and_take() {
      ocs::comm::ApplicationErrorList list;
      std::atomic<int> pushers_done{0};
      std::vector<cl_application_error_list_elem_t> taken;

      std::thread taker([&list, &pushers_done, &taken] {
         while (pushers_done < 2) {
            for (cl_application_error_list_elem_t &error : list.take_all()) {
               taken.push_back(std::move(error));
            }
         }
         for (cl_application_error_list_elem_t &error : list.take_all()) {
            taken.push_back(std::move(error));
         }
      });
      std::vector<std::thread> pushers;
      for (int pusher = 1; pusher <= 2; ++pusher) {
         pushers.emplace_back([&list, &pushers_done, pusher] {
            for (int i = 0; i < PUSHES; ++i) {
               // a text of its own for every error: none is a duplicate
               list.push(CL_LOG_ERROR, pusher, std::to_string(i), at(1000));
            }
            ++pushers_done;
         });
      }
      for (std::thread &pusher : pushers) {
         pusher.join();
      }
      taker.join();

      std::vector<int> next(3, 0);
      bool in_order = true;
      for (const cl_application_error_list_elem_t &error : taken) {
         in_order = in_order && error.cl_error >= 1 && error.cl_error <= 2 &&
                    error.cl_info == std::to_string(next[error.cl_error]++);
      }
      CHECK(21, "every error is taken exactly once", taken.size() == 2 * PUSHES && next[1] == PUSHES &&
                                                     next[2] == PUSHES);
      CHECK(22, "each thread's errors are taken in the order it queued them", in_order);
   }

   /** @brief The errors the application's error function of ERR-04 got */
   std::vector<cl_application_error_list_elem_t> reported;

   /**
    * @brief The application's error function of ERR-04: copies the error
    * @param commlib_error the error
    * @return nothing
    */
   void
   collect_error(const cl_application_error_list_elem_t *commlib_error) {
      if (commlib_error != nullptr) {
         reported.push_back(*commlib_error);
      }
   }

   /**
    * @brief ERR-04: the commlib functions on top of the list
    * @return nothing
    */
   void
   test_commlib_api() {
      reported.clear();
      if (cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr) != CL_RETVAL_OK) {
         CHECK(31, "without an error function an error is refused with CL_RETVAL_UNKNOWN", false);
         CHECK(32, "with an error function errors are queued, a missing text as CL_RETVAL_PARAMS", false);
         CHECK(33, "the error function gets every error once and in order when the commlib calls back", false);
         CHECK(34, "the repeat is handed over marked as already logged", false);
         return;
      }
      cl_com_set_error_func(nullptr);
      CHECK(31, "without an error function an error is refused with CL_RETVAL_UNKNOWN",
            cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS, "dropped") == CL_RETVAL_UNKNOWN);

      cl_com_set_error_func(collect_error);
      const bool queued =
              cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS, "first") == CL_RETVAL_OK &&
              cl_commlib_push_application_error(CL_LOG_WARNING, CL_RETVAL_MALLOC, nullptr) == CL_RETVAL_PARAMS &&
              cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS, "first") == CL_RETVAL_OK;
      CHECK(32, "with an error function errors are queued, a missing text as CL_RETVAL_PARAMS", queued);

      // the cleanup hands what is queued to the error function
      cl_com_cleanup_commlib();
      const std::string no_info = MSG_CL_COMMLIB_NO_ADDITIONAL_INFO;
      CHECK(33, "the error function gets every error once and in order when the commlib calls back",
            reported.size() == 3 && reported[0].cl_info == "first" && reported[0].cl_error == CL_RETVAL_PARAMS &&
            reported[1].cl_info == no_info && reported[1].cl_err_type == CL_LOG_WARNING &&
            reported[2].cl_info == "first");
      CHECK(34, "the repeat is handed over marked as already logged",
            reported.size() == 3 && !reported[0].cl_already_logged && !reported[1].cl_already_logged &&
            reported[2].cl_already_logged);
      cl_com_set_error_func(nullptr);
   }

} // namespace

/** @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"ERR-01", "application error queue (CS-3262)",
       "ocs::comm::ApplicationErrorList::push() queues errors with their fields, take_all() hands them out once",
       {"push three different errors", "take them", "take again"},
       "the errors come out in order with code, text, level and time, the list is empty afterwards",
       {}, {1, 2, 3, 4}, test_push_and_take},
      {"ERR-02", "duplicate window of the application errors (CS-3262)",
       "an error with the code and text of one reported within CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT seconds is queued "
       "as already logged",
       {"push an error and repeat it within the window", "push near misses", "take the errors",
        "repeat it after the window"},
       "only the repeat within the window is marked, after the window the error counts as new",
       {}, {11, 12, 13, 14, 15}, test_duplicate_window},
      {"ERR-03", "concurrent push and take (CS-3262)",
       "two threads push 2000 errors each while a third takes them",
       {"start the taker and two pushers", "join them"},
       "every error is taken once, each pusher's in its order",
       {}, {21, 22}, test_concurrent_push_and_take},
      {"ERR-04", "commlib application errors (CS-3262)",
       "cl_commlib_push_application_error() queues errors for the application's error function, which the commlib "
       "calls with each error in order",
       {"push without an error function", "register one and push three errors, one without text, one repeated",
        "clean up the commlib, which calls back"},
       "CL_RETVAL_UNKNOWN without a function; with it the three errors arrive in order, the repeat marked",
       {}, {31, 32, 33, 34}, test_commlib_api},
   });
}
