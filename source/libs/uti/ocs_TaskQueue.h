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
 * @brief Thread safe FIFO task queue between producer and consumer threads (CS-3589)
 *
 * Replaces the task queue `sge_tq` on top of the libuti simple list `sge_sl`. The qmaster hands its GDI packets
 * to the worker and reader threads through three of these queues.
 */

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>

namespace ocs::uti {

   /** @brief What a task carries, so that a consumer knows how to cast #Task::data */
   enum class TaskType : uint8_t {
      ANY = 0,       ///< no task has it; as filter of TaskQueue::wait_for_task() it matches every task
      GDI_PACKET,    ///< the payload is an ocs::gdi::Packet
      TEST_1,        ///< used by the module test only
      TEST_2         ///< used by the module test only
   };

   /** @brief One queued task; the queue does not own the payload */
   struct Task {
      TaskType type{TaskType::ANY};   ///< how to interpret #data
      void *data{nullptr};            ///< the payload, owned by the consumer once it was taken off the queue
   };

   /**
    * @brief A FIFO queue of tasks, shared between producer and consumer threads
    *
    * Consumers block in wait_for_task() until a producer stores a task of the type they wait for with
    * store_notify(), or until the shutdown of the process has started (sge_thread_has_shutdown_started())
    * and they were woken with wakeup_waiting() or their wait interval ran out.
    *
    * The queue never frees a payload by itself: a consumer owns what it takes off the queue, and the tasks
    * still queued at the end are handed to the function given to clear().
    */
   class TaskQueue {
   private:
      mutable std::mutex mutex_;          ///< guards tasks_ and waiting_
      std::condition_variable cond_;      ///< notified when a task is stored or a wakeup is requested
      std::deque<Task> tasks_;            ///< the queued tasks, oldest first
      uint32_t waiting_{0};               ///< number of threads blocked in wait_for_task()

   public:
      TaskQueue() = default;
      ~TaskQueue() = default;
      TaskQueue(const TaskQueue &) = delete;
      TaskQueue &operator=(const TaskQueue &) = delete;
      TaskQueue(TaskQueue &&) = delete;
      TaskQueue &operator=(TaskQueue &&) = delete;

      /**
       * @brief Append a task at the end of the queue and wake the waiting threads
       *
       * Every waiting thread is woken, because they may wait for different task types; one of those waiting for
       * @p type (or for any type) gets the task.
       *
       * @param type the task type; TaskType::ANY is not a task type and stores nothing
       * @param data the payload; nullptr stores nothing
       * @return true if the task was stored
       */
      bool store_notify(TaskType type, void *data);

      /**
       * @brief Take the oldest task of a type off the queue, waiting until there is one
       *
       * Returns at once when a task of @p type is queued. Otherwise it blocks until one is stored, or until the
       * shutdown of the process has started; the shutdown flag is checked on every wakeup and at least every
       * @p seconds. During the shutdown a task that is queued is still returned.
       *
       * The calling thread cannot be cancelled while it is in here: a cancellation in the wait of
       * std::condition_variable would end in std::terminate(). A pending cancel request takes effect at the next
       * cancellation point after the return; the shutdown ends the wait through wakeup_waiting() instead.
       *
       * @param seconds the longest time to wait before the shutdown flag is checked again; below 1 counts as 1
       * @param type the task type to take; TaskType::ANY takes the oldest task of any type
       * @return the payload of the task, now owned by the caller, or nullptr if the shutdown has started and no
       *         task of @p type is queued
       */
      [[nodiscard]] void *wait_for_task(int seconds, TaskType type);

      /**
       * @brief Wake every thread blocked in wait_for_task()
       *
       * A woken thread looks for a task again and returns if the shutdown has started; otherwise it goes on
       * waiting.
       *
       * @return nothing
       */
      void wakeup_waiting();

      /**
       * @brief Move the tasks a predicate selects to the end of another queue
       *
       * Holds the mutexes of both queues at once (std::scoped_lock, which cannot deadlock however two threads
       * order the queues). The moved tasks keep their order; the tasks left behind keep theirs. Threads waiting
       * in @p dst are woken if a task was moved. The predicate runs with both mutexes held and must not use
       * either queue. If the predicate throws, or the destination cannot grow, neither queue has changed.
       *
       * @param dst the queue to move to; the queue itself moves nothing
       * @param pred returns true for a task that shall be moved
       * @return the number of moved tasks
       */
      size_t move_to_if(TaskQueue &dst, const std::function<bool(const Task &)> &pred);

      /**
       * @brief Remove every queued task and hand it to a function that releases its payload
       *
       * The function is called after the mutex was released, so it may take other locks.
       *
       * @param destroy called once for every removed task, oldest first; may be empty if the payloads need no
       *                release
       * @return nothing
       */
      void clear(const std::function<void(const Task &)> &destroy);

      /**
       * @brief The number of queued tasks
       * @return the number of tasks, of any type
       */
      [[nodiscard]] size_t get_task_count() const;

      /**
       * @brief The number of threads blocked in wait_for_task()
       * @return the number of waiting threads
       */
      [[nodiscard]] uint32_t get_waiting_count() const;
   };
}
