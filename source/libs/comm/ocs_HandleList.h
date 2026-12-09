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
 * @brief Every commlib handle of the process, on a std::vector (CS-3262)
 *
 * Lives beside the commlib rather than in lists/, because it works on #cl_com_handle_t.
 */

#include <cstddef>
#include <mutex>
#include <vector>

#include "comm/cl_data_types.h"

namespace ocs::comm {

   /**
    * @brief The handles of the process
    *
    * Replaces the handle list on top of the raw list. The list does not own the handles: cl_com_create_handle()
    * makes them and cl_commlib_shutdown_handle() frees them after taking them out of the list. A pointer to a
    * handle therefore stays valid while the handle is in the list, whatever happens to the vector.
    *
    * The commlib holds the list lock over whole regions, e.g. while a handle is created or shut down, so the
    * lock is handed out with lock() and the functions that need it take the guard as a token. size() and first()
    * lock by themselves. The mutex is not recursive, as the raw list mutex was not.
    */
   class HandleList {
   public:
      /** @brief A guard of the list mutex, the token the locked member functions require */
      using Lock = std::unique_lock<std::mutex>;

   private:
      mutable std::mutex mutex_;                  ///< guards handles_
      std::vector<cl_com_handle_t *> handles_;   ///< the handles, in the order they were added

      /**
       * @brief Abort if a token does not hold the mutex of this list
       * @param lock the token
       * @return nothing
       */
      void check_held(const Lock &lock) const;

   public:
      HandleList() = default;
      HandleList(const HandleList &) = delete;
      HandleList &operator=(const HandleList &) = delete;

      /**
       * @brief Lock the list
       * @return the guard; unlock() or its end releases the list
       */
      [[nodiscard]] Lock lock() const;

      /**
       * @brief Make room for one more handle, so that the next append() under the same lock cannot fail
       * @param lock the token of lock()
       * @return nothing
       * @throw std::bad_alloc if the list cannot grow
       */
      void reserve_one_more(const Lock &lock);

      /**
       * @brief Add a handle at the end
       *
       * Does not throw after reserve_one_more() under the same lock.
       *
       * @param lock the token of lock()
       * @param handle the handle, not nullptr
       * @return nothing
       * @throw std::bad_alloc if the list cannot grow
       */
      void append(const Lock &lock, cl_com_handle_t *handle);

      /**
       * @brief Take a handle out
       * @param lock the token of lock()
       * @param handle the handle
       * @return true if it was in the list
       */
      bool remove(const Lock &lock, const cl_com_handle_t *handle);

      /**
       * @brief The handles, in the order they were added
       * @param lock the token of lock(); the reference is valid only while it holds the mutex
       * @return the handles
       */
      [[nodiscard]] const std::vector<cl_com_handle_t *> &handles(const Lock &lock) const;

      /**
       * @brief The first handle
       * @return the handle, or nullptr for an empty list
       */
      [[nodiscard]] cl_com_handle_t *first() const;

      /**
       * @brief Number of handles
       * @return the number of handles in the list
       */
      [[nodiscard]] std::size_t size() const;
   };

} // namespace ocs::comm
