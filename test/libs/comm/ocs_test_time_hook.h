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

/**
 * @file ocs_test_time_hook.h
 * @brief A test seam in gettimeofday(): runs an action of the test at the next call of one thread.
 *
 * Some commlib functions read the clock between looking an entry up and appending it, while their list is
 * unlocked (the host name cache while it calls the name service, the endpoint list before CS-3347). A module test
 * that has to put another thread's work into such a gap arms the hook, and the next gettimeofday() of the arming
 * thread runs the test's action before it reads the clock. The library has
 * no seam of its own for that: the test binary defines gettimeofday() itself, so that the static commlib
 * linked into it calls this definition instead of the C library's.
 *
 * The header defines a function with external linkage, so exactly one translation unit of a test binary
 * includes it.
 */

#include <atomic>
#include <ctime>
#include <utility>

#include <pthread.h>
#include <sys/time.h>

namespace ocs::test {

   /** @brief What the hook runs; it must not log through the commlib when the caller may hold the log list */
   using TimeHookAction = void (*)();

   /** @brief The action of the armed hook, nullptr when the hook is not armed */
   inline std::atomic<TimeHookAction> time_hook_action{nullptr};

   /** @brief The thread whose next gettimeofday() runs the action */
   inline pthread_t time_hook_thread{};

   /** @brief Whether the armed action ran */
   inline std::atomic<bool> time_hook_fired{false};

   /** @brief Run an action at the next gettimeofday() of the calling thread, once
    * @param action the action
    * @return nothing
    */
   inline void
   arm_time_hook(const TimeHookAction action) {
      time_hook_thread = pthread_self();
      time_hook_fired = false;
      time_hook_action = action;
   }

   /** @brief Take an armed action back that did not run
    * @return nothing
    */
   inline void
   disarm_time_hook() {
      time_hook_action = nullptr;
   }

   /** @brief Read the clock without gettimeofday()
    * @param tv receives the time
    * @return 0 on success, -1 on an error
    */
   inline int
   read_clock(struct timeval *tv) {
      struct timespec ts{};
      if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
         return -1;
      }
      tv->tv_sec = ts.tv_sec;
      tv->tv_usec = static_cast<decltype(tv->tv_usec)>(ts.tv_nsec / 1000);
      return 0;
   }

   /** @brief Names the type of the second parameter of a gettimeofday(), which differs between C libraries
    *
    * Only used in decltype; a noexcept declaration, as glibc's for C++, converts to the parameter.
    *
    * @param func the function
    * @return nothing, the function is not defined
    */
   template <typename R, typename T, typename Z>
   Z gettimeofday_zone(R (*func)(T, Z));

   /** @brief The time zone parameter type of the declaration in <sys/time.h> */
   using GettimeofdayZoneType = decltype(gettimeofday_zone(&::gettimeofday));

} // namespace ocs::test

/** @brief The test binary's gettimeofday(): runs an armed action of the calling thread, then reads the clock
 *
 * It repeats the exception specification of the declaration in <sys/time.h>, which glibc declares noexcept.
 *
 * @param tv receives the time
 * @param tz ignored, as by every current C library
 * @return 0 on success, -1 on an error
 */
extern "C" int
gettimeofday(struct timeval *tv, [[maybe_unused]] ocs::test::GettimeofdayZoneType tz) noexcept(
        noexcept(::gettimeofday(std::declval<struct timeval *>(), std::declval<ocs::test::GettimeofdayZoneType>()))) {
   if (ocs::test::time_hook_action.load() != nullptr && pthread_equal(ocs::test::time_hook_thread, pthread_self())) {
      if (const ocs::test::TimeHookAction action = ocs::test::time_hook_action.exchange(nullptr); action != nullptr) {
         ocs::test::time_hook_fired = true;
         action();
      }
   }
   return ocs::test::read_clock(tv);
}
