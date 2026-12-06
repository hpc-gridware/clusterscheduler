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
 */

#include <atomic>
#include <cstdint>
#include <string>

#include "uti/ocs_Exception.h"
#include "uti/ocs_FaultPoint.h"

namespace {
   /// hash of the armed fault point name, 0 if none is armed
   std::atomic<uint64_t> armed_fault_point{0};

   /**
    * @brief The FNV-1a hash of a fault point name, never 0
    *
    * @param name the name
    * @return the hash; 0 is mapped to 1, as 0 means "none armed"
    */
   uint64_t
   fault_point_hash(const std::string_view name) {
      uint64_t hash = 14695981039346656037ULL;
      for (const char c : name) {
         hash ^= static_cast<unsigned char>(c);
         hash *= 1099511628211ULL;
      }
      return hash == 0 ? 1 : hash;
   }
}

/**
 * @brief Arm the fault point of a name, or disarm all
 *
 * Takes no lock: it is called while the configuration is merged under
 * LOCK_MASTER_CONF. No DENTER for the same reason as in fault_point().
 *
 * @param name the name of the fault point to arm; an empty name disarms
 */
void
ocs::uti::fault_point_arm(const std::string_view name) {
   armed_fault_point.store(name.empty() ? 0 : fault_point_hash(name), std::memory_order_relaxed);
}

#if defined(ENABLE_DEBUG_CHECKS)
/**
 * @brief Throw if the fault point @p name is armed
 *
 * Use it through OCS_FAULT_POINT(), which exists in debug builds only. No
 * DENTER: it runs inside locked regions and must not trace.
 *
 * @param name the name of this fault point
 * @throw ocs::RuntimeException if the fault point of this name is armed
 */
void
ocs::uti::fault_point(const char *name) {
   if (name != nullptr && fault_point_is_armed(name)) {
      throw ocs::RuntimeException(std::string("fault point \"") + name + "\" armed through __TEST_FAULT");
   }
}

/**
 * @brief Whether the fault point @p name is armed
 *
 * For test hooks that do something other than throw. Debug builds only; no
 * DENTER, it may run inside locked regions.
 *
 * @param name the name of the fault point
 * @return true if `__TEST_FAULT` names it
 */
bool
ocs::uti::fault_point_is_armed(const std::string_view name) {
   const uint64_t armed = armed_fault_point.load(std::memory_order_relaxed);
   return armed != 0 && armed == fault_point_hash(name);
}
#endif
