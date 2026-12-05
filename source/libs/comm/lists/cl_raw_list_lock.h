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
 * @brief Scoped guard for the lock of a commlib raw list
 */

#include <utility>

#include "comm/lists/cl_errors.h"
#include "comm/lists/cl_list_types.h"
#include "comm/lists/cl_raw_list.h"

namespace cl {

   /**
    * @brief Holds the lock of a commlib raw list for its lifetime
    *
    * Replaces a `cl_raw_list_lock()` ... `cl_raw_list_unlock()` pair and keeps the commlib error-code idiom:
    * the constructor records the result of `cl_raw_list_lock()` (`ok()`, `error()`), and `unlock()` returns
    * the result of `cl_raw_list_unlock()`, so code that passes the unlock result on keeps doing so at the old
    * place. Unlike the guards of uti/ocs_ScopedLock.h an unlock failure does not abort: commlib reports it as a
    * return code, and commlib is also linked into clients and libdrmaa. The destructor ignores it;
    * `cl_raw_list_unlock()` has already logged it. A list without a mutex (locking disabled) is a no-op, as
    * with the functions.
    */
   class RawListLock {
      cl_raw_list_t *list_;   ///< the list
      int lock_result_;       ///< result of cl_raw_list_lock(), CL_RETVAL_OK if the lock was not taken yet
      bool owns_;             ///< whether the guard holds the list lock now

   public:
      /**
       * @brief Locks the list
       *
       * @param list the list; nullptr gives a guard that holds nothing and reports CL_RETVAL_PARAMS
       */
      explicit RawListLock(cl_raw_list_t *list)
         : list_(list), lock_result_(cl_raw_list_lock(list)), owns_(lock_result_ == CL_RETVAL_OK) {
      }

      /**
       * @brief Locks the list if @p do_lock is true, otherwise creates a guard that holds nothing yet
       *
       * @param list the list
       * @param do_lock whether to lock it now
       */
      RawListLock(cl_raw_list_t *list, const bool do_lock)
         : list_(list), lock_result_(do_lock ? cl_raw_list_lock(list) : CL_RETVAL_OK),
           owns_(do_lock && lock_result_ == CL_RETVAL_OK) {
      }

      /** @brief Unlocks the list if the guard holds its lock; a failure is ignored (already logged) */
      ~RawListLock() noexcept {
         if (owns_) {
            cl_raw_list_unlock(list_);
         }
      }

      RawListLock(const RawListLock &) = delete;
      RawListLock &operator=(const RawListLock &) = delete;

      /**
       * @brief Takes over the list lock of another guard, which holds nothing afterwards
       *
       * @param other the guard to move from
       */
      RawListLock(RawListLock &&other) noexcept
         : list_(other.list_), lock_result_(other.lock_result_), owns_(std::exchange(other.owns_, false)) {
      }

      RawListLock &operator=(RawListLock &&) = delete;

      /**
       * @brief Whether the list was locked successfully
       *
       * @return true if the last lock attempt returned CL_RETVAL_OK
       */
      [[nodiscard]] bool ok() const noexcept {
         return lock_result_ == CL_RETVAL_OK;
      }

      /**
       * @brief The result of the last lock attempt
       *
       * @return CL_RETVAL_OK or the error code of cl_raw_list_lock()
       */
      [[nodiscard]] int error() const noexcept {
         return lock_result_;
      }

      /**
       * @brief Whether the guard holds the list lock now
       *
       * @return true if the lock is held through this guard
       */
      [[nodiscard]] bool owns_lock() const noexcept {
         return owns_;
      }

      /**
       * @brief Locks the list again after an `unlock()`
       *
       * @return the result of cl_raw_list_lock(); the guard holds the lock only on CL_RETVAL_OK
       */
      int lock() {
         if (owns_) {
            return CL_RETVAL_OK;
         }
         lock_result_ = cl_raw_list_lock(list_);
         owns_ = lock_result_ == CL_RETVAL_OK;
         return lock_result_;
      }

      /**
       * @brief Unlocks the list in the middle of the region; the destructor then unlocks nothing
       *
       * @return the result of cl_raw_list_unlock(), or CL_RETVAL_OK if the guard did not hold the lock
       */
      int unlock() {
         if (!owns_) {
            return CL_RETVAL_OK;
         }
         owns_ = false;
         return cl_raw_list_unlock(list_);
      }

      /**
       * @brief Unlocks the list and returns the result of the region under the commlib list contract (CS-3357)
       *
       * #CL_RETVAL_OK says the region changed the list (or produced what the caller now owns). That change
       * stands whatever unlocking returns, so an unlock failure is not returned then: the caller would take the
       * change for not done and free or reuse what the list now holds. cl_raw_list_unlock() has logged the
       * failure. Any other result says nothing was changed; an unlock failure is returned instead of it.
       *
       * @param result the result of the locked region
       * @return @p result if it is #CL_RETVAL_OK, otherwise the unlock error, or @p result if unlocking succeeded
       */
      int unlock_with_result(const int result) {
         const int unlock_result = unlock();
         if (result == CL_RETVAL_OK || unlock_result == CL_RETVAL_OK) {
            return result;
         }
         return unlock_result;
      }
   };

} // namespace cl
