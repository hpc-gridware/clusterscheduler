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
 * @brief Fault points: throw an exception on purpose inside a chosen code region
 *
 * A fault point marks a place inside a locked region where a test may make the
 * code throw, to prove that the region gives up its locks when an exception
 * unwinds it and that the caller (in qmaster the exception net of the GDI task)
 * answers the request and goes on. Fault points exist in builds with
 * ENABLE_DEBUG_CHECKS only; elsewhere OCS_FAULT_POINT() expands to nothing.
 *
 * qmaster arms one fault point by name through the test parameter
 * `qmaster_params __TEST_FAULT=<name>` (see merge_configuration()); removing
 * the parameter disarms it. While armed, every pass through the fault point of
 * that name throws an ocs::RuntimeException.
 *
 * Arming and checking take no lock and call no configuration getter: a fault
 * point sits inside regions that hold qmaster locks or mutexes, and the
 * getters take LOCK_MASTER_CONF, which is not recursive. The armed name is
 * kept as a 64 bit hash in an atomic.
 *
 * A test hook that has to do something other than throw (e.g. stop qmaster
 * on purpose) asks fault_point_is_armed() instead, which exists in debug
 * builds only as well.
 *
 * fault_point() and its message exist in debug builds only, so a test can
 * tell from the qmaster binary whether it has fault points (it contains the
 * text "armed through __TEST_FAULT").
 */

#include <string_view>

namespace ocs::uti {
   void fault_point_arm(std::string_view name);
#if defined(ENABLE_DEBUG_CHECKS)
   void fault_point(const char *name);
   bool fault_point_is_armed(std::string_view name);
#endif
}

#if defined(ENABLE_DEBUG_CHECKS)
/// throw an ocs::RuntimeException here if the fault point @p name is armed (debug builds only)
#define OCS_FAULT_POINT(name) ocs::uti::fault_point(name)
#else
/// fault points exist in builds with ENABLE_DEBUG_CHECKS only
#define OCS_FAULT_POINT(name) do { } while (false)
#endif
