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
 * @brief Implementation of the thread safe FIFO task queue (CS-3589)
 */

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <vector>

#include <pthread.h>

#include "uti/ocs_TaskQueue.h"
#include "uti/sge_thread_ctrl.h"

namespace {
   /**
    * @brief Whether a task matches the type filter of a consumer
    * @param task the queued task
    * @param type the filter; TaskType::ANY matches every task
    * @return true if the consumer may take the task
    */
   bool
   matches(const ocs::uti::Task &task, const ocs::uti::TaskType type) {
      return type == ocs::uti::TaskType::ANY || task.type == type;
   }

   /**
    * @brief Disables the cancellation of the calling thread for its lifetime and restores the old state after
    *
    * The wait of std::condition_variable is a cancellation point. A thread cancelled in it would be unwound
    * through a noexcept function of libstdc++, which ends in std::terminate() instead of the cleanup handlers.
    * The qmaster threads that wait in a task queue have cancellation disabled anyway outside of
    * cl_thread_func_testcancel(); this guard makes the queue safe for any caller. A pending cancel request takes
    * effect at the next cancellation point after the old state was restored.
    */
   class CancelDisabler {
   private:
      int old_state_{PTHREAD_CANCEL_DISABLE};   ///< the cancel state before the guard

   public:
      /** @brief Disable the cancellation of the calling thread and remember the old state */
      CancelDisabler() {
         pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old_state_);
      }

      /** @brief Restore the cancel state found by the constructor */
      ~CancelDisabler() {
         pthread_setcancelstate(old_state_, nullptr);
      }

      CancelDisabler(const CancelDisabler &) = delete;
      CancelDisabler &operator=(const CancelDisabler &) = delete;
   };

   /** @brief Counts a thread as waiting in a task queue for its lifetime; the queue mutex must be held */
   class WaitingCounter {
   private:
      uint32_t &waiting_;   ///< the counter of the queue

   public:
      /**
       * @brief Count the calling thread as waiting
       * @param waiting the counter of the queue, guarded by the queue mutex the caller holds
       */
      explicit WaitingCounter(uint32_t &waiting) : waiting_(waiting) {
         ++waiting_;
      }

      /** @brief Count the thread no longer; the queue mutex is held again when this runs */
      ~WaitingCounter() {
         --waiting_;
      }

      WaitingCounter(const WaitingCounter &) = delete;
      WaitingCounter &operator=(const WaitingCounter &) = delete;
   };
}

bool
ocs::uti::TaskQueue::store_notify(const TaskType type, void *data) {
   if (type == TaskType::ANY || data == nullptr) {
      return false;
   }

   std::unique_lock lock(mutex_);
   tasks_.push_back({type, data});
   const bool notify = waiting_ > 0;
   lock.unlock();

   // waiting threads may filter for different types, so one notification could reach the wrong one
   if (notify) {
      cond_.notify_all();
   }
   return true;
}

void *
ocs::uti::TaskQueue::wait_for_task(const int seconds, const TaskType type) {
   const auto interval = std::chrono::seconds(std::max(seconds, 1));
   const auto pred = [type](const Task &task) { return matches(task, type); };

   // declared before the lock, so that the old cancel state is restored only after the mutex was released
   const CancelDisabler no_cancel;
   std::unique_lock lock(mutex_);
   auto it = std::find_if(tasks_.begin(), tasks_.end(), pred);
   if (it == tasks_.end() && !sge_thread_has_shutdown_started()) {
      // counts the thread as waiting for as long as it is in the loop, also if something in there throws
      const WaitingCounter counted(waiting_);
      do {
         // a spurious wakeup, a wakeup for a task of another type and the end of the interval all lead to the
         // same re-check of the queue and of the shutdown flag
         cond_.wait_for(lock, interval);
         it = std::find_if(tasks_.begin(), tasks_.end(), pred);
      } while (it == tasks_.end() && !sge_thread_has_shutdown_started());
   }

   void *data = nullptr;
   if (it != tasks_.end()) {
      data = it->data;
      tasks_.erase(it);
   }
   return data;
}

void
ocs::uti::TaskQueue::wakeup_waiting() {
   // taking the mutex orders the wakeup after a waiter that has checked the shutdown flag but not yet blocked
   std::unique_lock lock(mutex_);
   lock.unlock();
   cond_.notify_all();
}

size_t
ocs::uti::TaskQueue::move_to_if(TaskQueue &dst, const std::function<bool(const Task &)> &pred) {
   if (&dst == this) {
      return 0;
   }

   std::scoped_lock lock(mutex_, dst.mutex_);
   if (tasks_.empty()) {
      return 0;
   }

   // 1st pass: only the predicate runs; if it throws, neither queue has changed
   std::vector<bool> selected(tasks_.size(), false);
   size_t moved = 0;
   for (size_t i = 0; i < tasks_.size(); ++i) {
      if (pred(tasks_[i])) {
         selected[i] = true;
         ++moved;
      }
   }
   if (moved == 0) {
      return 0;
   }

   // 2nd pass: append the selected tasks to dst in their order; if the deque cannot grow, dst is restored, so that
   // no task is in both queues
   const size_t dst_size = dst.tasks_.size();
   try {
      for (size_t i = 0; i < tasks_.size(); ++i) {
         if (selected[i]) {
            dst.tasks_.push_back(tasks_[i]);
         }
      }
   } catch (...) {
      dst.tasks_.resize(dst_size);
      throw;
   }

   // 3rd pass: close the gaps in this queue in place, the tasks left behind keep their order; cannot throw
   size_t out = 0;
   for (size_t i = 0; i < tasks_.size(); ++i) {
      if (!selected[i]) {
         tasks_[out++] = tasks_[i];
      }
   }
   tasks_.resize(out);

   if (dst.waiting_ > 0) {
      dst.cond_.notify_all();
   }
   return moved;
}

void
ocs::uti::TaskQueue::clear(const std::function<void(const Task &)> &destroy) {
   std::deque<Task> removed;
   {
      std::scoped_lock lock(mutex_);
      removed.swap(tasks_);
   }
   if (destroy) {
      std::ranges::for_each(removed, destroy);
   }
}

size_t
ocs::uti::TaskQueue::get_task_count() const {
   std::scoped_lock lock(mutex_);
   return tasks_.size();
}

uint32_t
ocs::uti::TaskQueue::get_waiting_count() const {
   std::scoped_lock lock(mutex_);
   return waiting_;
}
