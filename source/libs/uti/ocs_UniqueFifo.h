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
 * @brief A FIFO that ignores duplicate pushes
 */

#include <cstddef>
#include <deque>
#include <functional>
#include <unordered_set>
#include <utility>

namespace ocs {
   /**
    * @brief A queue that ignores duplicate pushes, preserving arrival order
    *
    *  Combines a std::unordered_set, which owns the values and finds duplicates
    *  in O(1), with a std::deque of pointers into it (for fair drain in arrival
    *  order). The elements of the set do not move, not even on a rehash. The two
    *  containers are kept in sync internally, also when a push throws, and
    *  cannot be desynced from outside. Not copyable, because the pointers of a
    *  copy would refer to the original.
    *
    *  Useful when a producer can mark the same key dirty many times before a
    *  consumer drains it, and the consumer wants each key processed exactly
    *  once in arrival order - for example the per-user / per-project spool
    *  fan-in in ocs::SharetreeUsage.
    *
    *  Not thread-safe. Callers serialise access through whatever lock already
    *  protects the surrounding state (LOCK_GLOBAL in the SharetreeUsage case).
    */
   template <typename T, typename Hash = std::hash<T>, typename Equal = std::equal_to<T>>
   class UniqueFifo {
   public:
      /// An empty queue
      UniqueFifo() = default;

      UniqueFifo(const UniqueFifo &) = delete;
      UniqueFifo &operator=(const UniqueFifo &) = delete;

      /**
       * @brief Enqueue a value at the tail if it is not already present
       *
       * A duplicate push is silently dropped. If the push throws, for example
       * because memory is short, the queue is unchanged and the value can be
       * pushed again.
       *
       * @param value the value to enqueue
       * @return true if it was newly added, false if it was already queued
       */
      bool push(T value) {
         const auto [it, inserted] = values_.insert(std::move(value));
         if (!inserted) {
            return false;
         }
         try {
            order_.push_back(&*it);
         } catch (...) {
            values_.erase(it);
            throw;
         }
         return true;
      }

      /**
       * @brief Remove and return the oldest element
       *
       * @return the element that was at the front
       * @warning The caller must ensure the queue is not #empty first.
       */
      T pop_front() {
         auto node = values_.extract(*order_.front());
         order_.pop_front();
         return std::move(node.value());
      }

      /**
       * @brief Is the queue empty?
       * @return true when no elements are queued
       */
      bool empty() const noexcept {
         return order_.empty();
      }

      /**
       * @brief How many elements are queued?
       * @return the number of queued elements
       */
      std::size_t size() const noexcept {
         return order_.size();
      }

      /// Discard every queued element
      void clear() noexcept {
         order_.clear();
         values_.clear();
      }

   private:
      std::unordered_set<T, Hash, Equal> values_;   ///< the queued elements
      std::deque<const T *> order_;                 ///< pointers to them, in arrival order
   };
}
