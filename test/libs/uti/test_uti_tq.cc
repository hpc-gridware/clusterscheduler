/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *   Copyright: 2009 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Unit tests for ocs::uti::TaskQueue in `libs/uti` (CS-3589)
 *
 * Covers the FIFO order, the type filter of wait_for_task(), the waiting-thread counter, the wakeup at
 * shutdown, move_to_if() between two queues under concurrent producers, consumers and movers in both
 * directions, and clear(). The shutdown test sets the process-wide shutdown flag and therefore runs last.
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

#include "uti/ocs_TaskQueue.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_thread_ctrl.h"

namespace {
   using ocs::uti::Task;
   using ocs::uti::TaskQueue;
   using ocs::uti::TaskType;
   using Clock = std::chrono::steady_clock;

   int s_fail = 0;   ///< number of failed checks
   int s_id = 1;     ///< number of the next check

   /**
    * @brief Record the outcome of one check and print it
    * @param label what the check is about
    * @param ok whether the check holds
    * @return @p ok
    */
   bool
   check(const char *label, const bool ok) {
      printf("%s [T%02d] %s\n", ok ? "ok   " : "FAIL ", s_id++, label);
      if (!ok) {
         ++s_fail;
      }
      return ok;
   }

   /**
    * @brief Encode a number as task payload; the queue never dereferences it
    * @param value the number, must not be 0 (a null payload is not stored)
    * @return the payload
    */
   void *
   to_data(const uintptr_t value) {
      return reinterpret_cast<void *>(value);
   }

   /**
    * @brief Decode a payload made by to_data()
    * @param data the payload
    * @return the number
    */
   uintptr_t
   from_data(const void *data) {
      return reinterpret_cast<uintptr_t>(data);
   }

   /**
    * @brief Poll a condition until it holds or a timeout ran out
    * @tparam Cond a callable returning bool
    * @param cond the condition
    * @param timeout the longest time to wait
    * @return true if the condition held in time
    */
   template <typename Cond>
   bool
   wait_until(Cond cond, const std::chrono::milliseconds timeout = std::chrono::seconds(10)) {
      const auto end = Clock::now() + timeout;
      while (!cond()) {
         if (Clock::now() > end) {
            return false;
         }
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      return true;
   }

   /**
    * @brief Store, count and the rejected stores
    * @return nothing
    */
   void
   test_basic() {
      printf("\n--- store and count ---\n");
      TaskQueue q;
      check("a new queue holds no task", q.get_task_count() == 0);
      check("a new queue has no waiting thread", q.get_waiting_count() == 0);
      check("store_notify(TEST_1) stores", q.store_notify(TaskType::TEST_1, to_data(1)));
      check("store_notify(TEST_2) stores", q.store_notify(TaskType::TEST_2, to_data(2)));
      check("two tasks are counted", q.get_task_count() == 2);
      check("store_notify(ANY) is refused", !q.store_notify(TaskType::ANY, to_data(3)));
      check("store_notify(nullptr) is refused", !q.store_notify(TaskType::TEST_1, nullptr));
      check("the refused stores left the count alone", q.get_task_count() == 2);
   }

   /**
    * @brief FIFO order, also within a type, and the type filter
    * @return nothing
    */
   void
   test_fifo_and_filter() {
      printf("\n--- FIFO order and type filter ---\n");
      TaskQueue q;
      constexpr uintptr_t n = 1000;
      for (uintptr_t i = 1; i <= n; ++i) {
         q.store_notify(i % 2 == 0 ? TaskType::TEST_2 : TaskType::TEST_1, to_data(i));
      }

      // the first TEST_2 task is the second task; the filter skips the TEST_1 task before it
      check("wait_for_task(TEST_2) takes the oldest TEST_2 task", from_data(q.wait_for_task(1, TaskType::TEST_2)) == 2);
      check("wait_for_task(TEST_2) takes the next TEST_2 task", from_data(q.wait_for_task(1, TaskType::TEST_2)) == 4);
      check("wait_for_task(TEST_1) takes the oldest TEST_1 task", from_data(q.wait_for_task(1, TaskType::TEST_1)) == 1);

      // ANY takes the rest strictly in the order of storing
      bool in_order = true;
      for (uintptr_t expected = 3; expected <= n; ++expected) {
         if (expected == 4) {
            continue;
         }
         if (from_data(q.wait_for_task(1, TaskType::ANY)) != expected) {
            in_order = false;
            break;
         }
      }
      check("wait_for_task(ANY) returns the remaining tasks in FIFO order", in_order);
      check("the queue is empty afterwards", q.get_task_count() == 0);
   }

   /**
    * @brief A blocked consumer is counted, ignores tasks of another type and takes the first of its own
    * @return nothing
    */
   void
   test_waiting_count() {
      printf("\n--- waiting count and blocking ---\n");
      TaskQueue q;
      std::atomic<uintptr_t> got{0};
      std::thread consumer([&q, &got] { got = from_data(q.wait_for_task(1, TaskType::TEST_1)); });

      check("the blocked consumer is counted", wait_until([&q] { return q.get_waiting_count() == 1; }));
      q.store_notify(TaskType::TEST_2, to_data(20));
      std::this_thread::sleep_for(std::chrono::milliseconds(1500));
      check("a task of another type does not end the wait", got == 0 && q.get_waiting_count() == 1);
      q.store_notify(TaskType::TEST_1, to_data(10));
      consumer.join();
      check("the consumer got the task of its type", got == 10);
      check("the waiting count is back to 0", q.get_waiting_count() == 0);
      check("the task of the other type is still queued", q.get_task_count() == 1);
   }

   /**
    * @brief move_to_if() keeps both orders, wakes the consumers of the destination and refuses itself
    * @return nothing
    */
   void
   test_move() {
      printf("\n--- move_to_if ---\n");
      TaskQueue src;
      TaskQueue dst;
      dst.store_notify(TaskType::TEST_1, to_data(100));
      for (uintptr_t i = 1; i <= 10; ++i) {
         src.store_notify(TaskType::TEST_1, to_data(i));
      }
      const auto even = [](const Task &task) { return from_data(task.data) % 2 == 0; };
      check("move_to_if moves the 5 selected tasks", src.move_to_if(dst, even) == 5);
      check("the source keeps 5 tasks", src.get_task_count() == 5);
      check("the destination holds 6 tasks", dst.get_task_count() == 6);

      bool dst_order = from_data(dst.wait_for_task(1, TaskType::ANY)) == 100;
      for (uintptr_t expected = 2; expected <= 10; expected += 2) {
         dst_order = dst_order && from_data(dst.wait_for_task(1, TaskType::ANY)) == expected;
      }
      check("the moved tasks follow the old ones in their order", dst_order);
      bool src_order = true;
      for (uintptr_t expected = 1; expected <= 9; expected += 2) {
         src_order = src_order && from_data(src.wait_for_task(1, TaskType::ANY)) == expected;
      }
      check("the tasks left behind keep their order", src_order);

      src.store_notify(TaskType::TEST_1, to_data(1));
      check("a queue moves nothing to itself", src.move_to_if(src, [](const Task &) { return true; }) == 0);

      // a consumer of the destination with a long interval must be woken by the move, not by the interval
      std::atomic<uintptr_t> got{0};
      std::thread consumer([&dst, &got] { got = from_data(dst.wait_for_task(60, TaskType::TEST_1)); });
      wait_until([&dst] { return dst.get_waiting_count() == 1; });
      const auto start = Clock::now();
      src.move_to_if(dst, [](const Task &) { return true; });
      consumer.join();
      check("the move wakes a consumer of the destination at once",
            got == 1 && Clock::now() - start < std::chrono::seconds(5));
   }

   /**
    * @brief clear() hands every task to the release function, oldest first
    * @return nothing
    */
   void
   test_clear() {
      printf("\n--- clear ---\n");
      TaskQueue q;
      for (uintptr_t i = 1; i <= 5; ++i) {
         q.store_notify(TaskType::TEST_2, to_data(i));
      }
      std::vector<uintptr_t> released;
      q.clear([&released](const Task &task) { released.push_back(from_data(task.data)); });
      check("clear releases every task in order", released == std::vector<uintptr_t>{1, 2, 3, 4, 5});
      check("the queue is empty after clear", q.get_task_count() == 0);
      q.store_notify(TaskType::TEST_2, to_data(1));
      q.clear({});
      check("clear without a release function empties the queue", q.get_task_count() == 0);
   }

   /**
    * @brief Producers fill a waiting queue, two movers shift tasks between it and the consumer queue in both
    * directions (opposite lock order), consumers drain the consumer queue; every task arrives exactly once
    * @return nothing
    */
   void
   test_concurrent_move() {
      printf("\n--- concurrent move between two queues ---\n");
      constexpr int producers = 8;
      constexpr int consumers = 8;
      constexpr uintptr_t per_producer = 20000;
      constexpr uintptr_t total = producers * per_producer;

      TaskQueue waiting;
      TaskQueue ready;
      std::vector<std::atomic<int>> seen(total + 1);
      std::atomic<uintptr_t> consumed{0};
      std::atomic<bool> stop_movers{false};

      std::vector<std::thread> threads;
      for (int p = 0; p < producers; ++p) {
         threads.emplace_back([&waiting, p] {
            for (uintptr_t i = 1; i <= per_producer; ++i) {
               waiting.store_notify(TaskType::TEST_1, to_data(p * per_producer + i));
            }
         });
      }
      // a consumer ends with a sentinel task, a number above total
      std::vector<std::thread> consumer_threads;
      for (int c = 0; c < consumers; ++c) {
         consumer_threads.emplace_back([&ready, &seen, &consumed] {
            while (true) {
               const uintptr_t value = from_data(ready.wait_for_task(1, TaskType::TEST_1));
               if (value > total) {
                  break;
               }
               ++seen[value];
               ++consumed;
            }
         });
      }
      // forward: everything; backward: every 64th task, so the tasks travel back and forth, but only a limited
      // number of times. Like the mirror thread of the qmaster, which moves once per event, the movers pause
      // between two moves: two threads spinning on both mutexes would starve the producers and consumers.
      std::atomic<int> bounces{0};
      threads.emplace_back([&waiting, &ready, &stop_movers] {
         while (!stop_movers) {
            waiting.move_to_if(ready, [](const Task &) { return true; });
            std::this_thread::sleep_for(std::chrono::microseconds(100));
         }
      });
      threads.emplace_back([&waiting, &ready, &stop_movers, &bounces] {
         while (!stop_movers) {
            ready.move_to_if(waiting, [&bounces](const Task &task) {
               return from_data(task.data) % 64 == 0 && bounces.fetch_add(1) < 20000;
            });
            std::this_thread::sleep_for(std::chrono::microseconds(100));
         }
      });

      const auto start = Clock::now();
      const bool done = wait_until([&consumed] { return consumed >= total; }, std::chrono::seconds(120));
      stop_movers = true;
      if (!done) {
         // a deadlock or a lost task: the threads cannot be joined, give up
         check("all tasks were consumed within 120 s", false);
         printf("      consumed %lu of %lu, queued %zu + %zu, waiting %u + %u\n",
                static_cast<unsigned long>(consumed.load()), static_cast<unsigned long>(total),
                waiting.get_task_count(), ready.get_task_count(), waiting.get_waiting_count(),
                ready.get_waiting_count());
         printf("%d failure(s)\n", s_fail);
         fflush(stdout);
         std::_Exit(1);
      }
      const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
      for (auto &thread : threads) {
         thread.join();
      }
      for (int c = 0; c < consumers; ++c) {
         ready.store_notify(TaskType::TEST_1, to_data(total + 1));
      }
      for (auto &thread : consumer_threads) {
         thread.join();
      }
      bool exactly_once = true;
      for (uintptr_t i = 1; i <= total; ++i) {
         exactly_once = exactly_once && seen[i] == 1;
      }
      check("every task arrived exactly once", exactly_once);
      check("both queues are empty", waiting.get_task_count() == 0 && ready.get_task_count() == 0);
      printf("      %lu tasks through two queues in %lld ms, %d moved back\n", static_cast<unsigned long>(total),
             static_cast<long long>(ms), std::min(bounces.load(), 20000));
   }

   /**
    * @brief 24 producers of two types and 24 consumers of three filters; the shutdown wakes the blocked
    * consumers, which first drain the tasks of their type. Sets the process-wide shutdown flag, runs last.
    * @return nothing
    */
   void
   test_producer_consumer_shutdown() {
      printf("\n--- producer-consumer (24x24 threads, typed) and shutdown ---\n");
      constexpr int producers = 24;
      constexpr int consumers = 24;
      constexpr uintptr_t per_producer = 10000;

      TaskQueue q;
      std::atomic<uintptr_t> consumed{0};
      std::atomic<bool> wrong_type{false};

      std::vector<std::thread> consumer_threads;
      for (int c = 0; c < consumers; ++c) {
         const TaskType filter = c % 3 == 0 ? TaskType::TEST_1 : c % 3 == 1 ? TaskType::TEST_2 : TaskType::ANY;
         consumer_threads.emplace_back([&q, &consumed, &wrong_type, filter] {
            // a long interval: only the wakeup at shutdown ends the wait in time
            while (void *data = q.wait_for_task(60, filter)) {
               const auto type = from_data(data) % 2 == 1 ? TaskType::TEST_1 : TaskType::TEST_2;
               if (filter != TaskType::ANY && filter != type) {
                  wrong_type = true;
               }
               ++consumed;
            }
         });
      }
      const auto start = Clock::now();
      std::vector<std::thread> producer_threads;
      for (int p = 0; p < producers; ++p) {
         producer_threads.emplace_back([&q, p] {
            // producer p stores only odd (TEST_1) or only even (TEST_2) numbers
            const uintptr_t parity = p % 2 == 0 ? 1 : 2;
            for (uintptr_t i = 0; i < per_producer; ++i) {
               const uintptr_t value = (p * per_producer + i) * 2 + parity;
               q.store_notify(parity == 1 ? TaskType::TEST_1 : TaskType::TEST_2, to_data(value));
            }
         });
      }
      for (auto &thread : producer_threads) {
         thread.join();
      }
      constexpr uintptr_t total = producers * per_producer;
      wait_until([&consumed] { return consumed >= total; }, std::chrono::seconds(60));
      const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
      check("the consumers took every task", consumed == total);
      check("no consumer got a task of another type", !wrong_type);
      check("all consumers wait now", wait_until([&q] { return q.get_waiting_count() == consumers; }));

      const auto shutdown = Clock::now();
      sge_thread_notify_all_waiting();
      q.wakeup_waiting();
      for (auto &thread : consumer_threads) {
         thread.join();
      }
      check("the wakeup at shutdown ends every wait at once", Clock::now() - shutdown < std::chrono::seconds(5));
      check("no thread waits after the shutdown", q.get_waiting_count() == 0);
      check("wait_for_task returns nullptr at once after the shutdown",
            q.wait_for_task(60, TaskType::ANY) == nullptr);
      q.store_notify(TaskType::TEST_1, to_data(1));
      check("a queued task is still delivered during the shutdown", from_data(q.wait_for_task(60, TaskType::ANY)) == 1);
      printf("      %lu tasks in %lld ms\n", static_cast<unsigned long>(total), static_cast<long long>(ms));
   }
}

/**
 * @brief Run every test of the task queue
 * @param argc unused
 * @param argv unused
 * @return 0 if every check passed, 1 otherwise
 */
int
main([[maybe_unused]] int argc, [[maybe_unused]] char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_tq");

   test_basic();
   test_fifo_and_filter();
   test_waiting_count();
   test_move();
   test_clear();
   test_concurrent_move();
   // sets the process-wide shutdown flag, so it must be the last one
   test_producer_consumer_shutdown();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
