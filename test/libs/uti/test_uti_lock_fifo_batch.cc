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
 * @brief Module test of the hand-over of the FIFO reader/writer lock (CS-3630)
 *
 * Works on a private sge_fifo_rw_lock_t, not on the global locks of sge_lock.cc, so the scenarios
 * control every waiter themselves.
 *
 * With the argument `bench` the hand-over latency is measured with many repetitions and printed;
 * without it the same measurement runs briefly as a smoke test.
 *
 * Some scenarios keep a queued thread from waking up although it was signaled: SIGUSR1 sent to that
 * thread runs a handler that blocks on a semaphore, so the thread cannot return from its wait until
 * the test posts the semaphore. With that the states between a release and the wake-up of a batch
 * can be checked deterministically through sge_fifo_get_details().
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <pthread.h>
#include <semaphore.h>

#include "uti/sge_lock_fifo.h"

#include "ocs_module_test.h"

namespace {
   /**
    * @brief Nanoseconds of the monotonic clock
    *
    * @return the current time in nanoseconds
    */
   int64_t
   now_ns() {
      return std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
   }

   /** @brief Shared state of one latency measurement */
   struct LatencyBench {
      sge_fifo_rw_lock_t lock{};              ///< the lock under test
      std::atomic<int> generation{0};         ///< incremented by the writer to start a round
      std::atomic<int> done{0};               ///< readers that got and released the lock in this round
      std::atomic<int64_t> last_ns{0};        ///< latest time a reader of this round got the lock
      std::atomic<bool> stop{false};          ///< tells the readers to end
   };

   /**
    * @brief Reader thread of the latency measurement: take the read lock once per round
    *
    * @param b the shared state
    * @param readers number of readers in the measurement
    * @return nothing
    */
   void
   latency_reader(LatencyBench &b, const int readers) {
      int seen = 0;
      while (true) {
         b.generation.wait(seen);
         seen = b.generation.load();
         if (b.stop.load()) {
            break;
         }
         sge_fifo_lock(&b.lock, true);
         const int64_t t = now_ns();
         int64_t prev = b.last_ns.load();
         while (prev < t && !b.last_ns.compare_exchange_weak(prev, t)) {
         }
         sge_fifo_ulock(&b.lock, true);
         if (b.done.fetch_add(1) + 1 == readers) {
            b.done.notify_all();
         }
      }
   }

   /**
    * @brief Measure the time from a writer's unlock until the last of N queued readers got the lock
    *
    * The writer holds the lock, starts a round and gives the readers time to queue behind it, then
    * releases the lock. The latency of a round is the time from the release until the last reader
    * holds the lock.
    *
    * @param readers number of reader threads
    * @param rounds number of rounds
    * @param queue_wait_us how long the writer waits for the readers to queue, in microseconds
    * @param latencies_us receives one latency per round, in microseconds
    * @return true if every round completed
    */
   bool
   measure_latency(const int readers, const int rounds, const int queue_wait_us, std::vector<double> &latencies_us) {
      LatencyBench b;
      if (!sge_fifo_lock_init(&b.lock)) {
         return false;
      }
      std::vector<std::thread> threads;
      threads.reserve(readers);
      for (int i = 0; i < readers; ++i) {
         threads.emplace_back(latency_reader, std::ref(b), readers);
      }
      for (int r = 0; r < rounds; ++r) {
         sge_fifo_lock(&b.lock, false);
         b.done.store(0);
         b.last_ns.store(0);
         b.generation.fetch_add(1);
         b.generation.notify_all();
         std::this_thread::sleep_for(std::chrono::microseconds(queue_wait_us));
         const int64_t t0 = now_ns();
         sge_fifo_ulock(&b.lock, false);
         int d;
         while ((d = b.done.load()) < readers) {
            b.done.wait(d);
         }
         latencies_us.push_back(static_cast<double>(b.last_ns.load() - t0) / 1000.0);
      }
      b.stop.store(true);
      b.generation.fetch_add(1);
      b.generation.notify_all();
      for (auto &t : threads) {
         t.join();
      }
      return static_cast<int>(latencies_us.size()) == rounds;
   }

   /**
    * @brief The value at a quantile of a sample
    *
    * @param v the sample, sorted in place
    * @param q the quantile in [0, 1]
    * @return the value at the quantile, 0 for an empty sample
    */
   double
   quantile(std::vector<double> &v, const double q) {
      if (v.empty()) {
         return 0.0;
      }
      std::sort(v.begin(), v.end());
      const auto i = static_cast<size_t>(q * static_cast<double>(v.size() - 1));
      return v[i];
   }

   /**
    * @brief Hand-over latency from a writer to N queued readers
    *
    * @return nothing; CHECK records the results
    */
   void
   test_latency() {
      const auto &args = ocs::module_test::args();
      const bool bench = std::find(args.begin(), args.end(), "bench") != args.end();
      const std::vector<int> counts = bench ? std::vector<int>{4, 8, 16, 32} : std::vector<int>{4, 16};
      const int rounds = bench ? 300 : 20;

      bool all_done = true;
      for (const int n : counts) {
         std::vector<double> lat;
         all_done = measure_latency(n, rounds, 2000, lat) && all_done;
         const double p50 = quantile(lat, 0.5);
         const double p90 = quantile(lat, 0.9);
         const double max = lat.empty() ? 0.0 : lat.back();
         printf("latency readers=%d rounds=%d p50_us=%.1f p90_us=%.1f max_us=%.1f\n", n, rounds, p50, p90, max);
      }
      fflush(stdout);
      CHECK(24, "every round handed the lock to all queued readers", all_done);
   }
   /**
    * @brief Snapshot of the counters of a lock
    *
    * @param lock the lock
    * @return the counters
    */
   sge_fifo_details_t
   details(sge_fifo_rw_lock_t &lock) {
      sge_fifo_details_t d{};
      sge_fifo_get_details(&lock, &d);
      return d;
   }

   /**
    * @brief Polls a condition until it holds or a time limit is reached
    *
    * @tparam P a callable without arguments that returns bool
    * @param pred the condition
    * @param timeout_ms the time limit in milliseconds
    * @return true if the condition held in time
    */
   template <typename P>
   bool
   wait_until(P pred, const int timeout_ms = 10000) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
      while (!pred()) {
         if (std::chrono::steady_clock::now() > deadline) {
            return false;
         }
         std::this_thread::sleep_for(std::chrono::microseconds(100));
      }
      return true;
   }

   sem_t hold_sem;                       ///< posted to let a held thread return from the signal handler
   std::atomic<int> held_threads{0};     ///< threads currently blocked in the signal handler

   /**
    * @brief Signal handler that keeps the receiving thread from running until hold_sem is posted
    *
    * Uses lock-free atomics and sem_wait(). POSIX lists only sem_post() as async-signal-safe; sem_wait()
    * works in a handler on glibc and on FreeBSD, the platforms this test runs on.
    *
    * @param sig the signal number, unused
    * @return nothing
    */
   void
   hold_handler([[maybe_unused]] int sig) {
      held_threads.fetch_add(1);
      while (sem_wait(&hold_sem) != 0) {
      }
      held_threads.fetch_sub(1);
   }

   /**
    * @brief Installs hold_handler() for SIGUSR1 once
    *
    * @return true if the semaphore and the handler are in place
    */
   bool
   install_hold_handler() {
      static bool installed = false;
      if (!installed) {
         struct sigaction sa{};
         sa.sa_handler = hold_handler;
         sigemptyset(&sa.sa_mask);
         installed = sem_init(&hold_sem, 0, 0) == 0 && sigaction(SIGUSR1, &sa, nullptr) == 0;
      }
      return installed;
   }

   /**
    * @brief Keeps a thread from running until release_held() is called
    *
    * @param t the thread; it should be waiting in the lock
    * @return true if the thread entered the handler in time
    */
   bool
   hold(std::thread &t) {
      if (!install_hold_handler()) {
         return false;
      }
      const int before = held_threads.load();
      pthread_kill(t.native_handle(), SIGUSR1);
      return wait_until([&] { return held_threads.load() > before; });
   }

   /**
    * @brief Lets one held thread run again
    *
    * Posts the semaphore only if the thread really was held, so a failed hold() leaves no count behind
    * that would let the next scenario's thread pass the handler.
    *
    * @param held what hold() returned for the thread
    * @return nothing
    */
   void
   release_held(const bool held) {
      if (held) {
         sem_post(&hold_sem);
      }
   }

   /**
    * @brief Writer hand-over in arrival order, readers between writers kept in place
    *
    * @return nothing; CHECK records the results
    */
   void
   test_fifo_order() {
      sge_fifo_rw_lock_t lock{};
      sge_fifo_lock_init(&lock);
      std::atomic<int> next{0};
      std::vector<int> order(6, -1);
      std::vector<std::thread> threads;

      // arrival: W1 W2 R3 W4 R5 W6 behind the writer that holds the lock
      const std::vector<bool> is_reader{false, false, true, false, true, false};
      sge_fifo_lock(&lock, false);
      bool queued_in_order = true;
      for (int i = 0; i < 6; ++i) {
         threads.emplace_back([&, i] {
            sge_fifo_lock(&lock, is_reader[i]);
            order[i] = next.fetch_add(1);
            sge_fifo_ulock(&lock, is_reader[i]);
         });
         queued_in_order = wait_until([&] { return details(lock).queued == i + 1; }) && queued_in_order;
      }
      sge_fifo_ulock(&lock, false);
      for (auto &t : threads) {
         t.join();
      }
      bool ascending = true;
      for (int i = 1; i < 6; ++i) {
         ascending = ascending && order[i] > order[i - 1];
      }
      const sge_fifo_details_t d = details(lock);
      CHECK(1, "every thread queued in arrival order", queued_in_order);
      CHECK(2, "the threads got the lock in arrival order", ascending);
      CHECK(3, "the queue is empty afterwards", d.queued == 0 && d.signaled == 0 && d.batch_count == 0);
   }

   /**
    * @brief Readers queued behind a writer are woken as one batch and hold the lock together
    *
    * @return nothing; CHECK records the results
    */
   void
   test_batch() {
      constexpr int readers = 8;
      sge_fifo_rw_lock_t lock{};
      sge_fifo_lock_init(&lock);
      std::atomic<int> inside{0};
      std::atomic<int> max_inside{0};
      std::atomic<bool> go{false};
      std::vector<std::thread> threads;

      sge_fifo_lock(&lock, false);
      for (int i = 0; i < readers; ++i) {
         threads.emplace_back([&] {
            sge_fifo_lock(&lock, true);
            const int n = inside.fetch_add(1) + 1;
            int m = max_inside.load();
            while (m < n && !max_inside.compare_exchange_weak(m, n)) {
            }
            while (!go.load()) {
               std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
            inside.fetch_sub(1);
            sge_fifo_ulock(&lock, true);
         });
      }
      const bool all_queued = wait_until([&] { return details(lock).reader_waiting == readers; });
      sge_fifo_ulock(&lock, false);
      const bool all_inside = wait_until([&] { return inside.load() == readers; });
      const sge_fifo_details_t d = details(lock);
      go.store(true);
      for (auto &t : threads) {
         t.join();
      }
      CHECK(4, "all readers queued behind the writer", all_queued);
      CHECK(5, "all readers hold the lock at the same time after the writer's release",
            all_inside && max_inside.load() == readers);
      CHECK(6, "the batch is complete and its positions are free",
            d.reader_active == readers && d.queued == 0 && d.signaled == 0 && d.batch_count == 0);
   }

   /**
    * @brief While a batch member sleeps, a new reader is admitted, a new writer is not
    *
    * @return nothing; CHECK records the results
    */
   void
   test_pending_batch() {
      sge_fifo_rw_lock_t lock{};
      sge_fifo_lock_init(&lock);
      std::atomic<bool> r1_in{false};

      sge_fifo_lock(&lock, false);
      std::thread r1([&] {
         sge_fifo_lock(&lock, true);
         r1_in.store(true);
         sge_fifo_ulock(&lock, true);
      });
      const bool queued = wait_until([&] { return details(lock).reader_waiting == 1; });
      const bool held = hold(r1);
      sge_fifo_ulock(&lock, false);
      const sge_fifo_details_t pending = details(lock);

      // a reader may pass the sleeping batch member: no writer is between them
      const bool try_reader = sge_fifo_try_lock(&lock, true);
      if (try_reader) {
         sge_fifo_ulock(&lock, true);
      }
      std::atomic<bool> r2_in{false};
      std::thread r2([&] {
         sge_fifo_lock(&lock, true);
         r2_in.store(true);
         sge_fifo_ulock(&lock, true);
      });
      const bool r2_admitted = wait_until([&] { return r2_in.load(); });

      // a writer must not pass it
      const bool try_writer = sge_fifo_try_lock(&lock, false);
      if (try_writer) {
         sge_fifo_ulock(&lock, false);
      }

      // release before joining r2: if r2 wrongly queued behind r1, joining first would hang
      release_held(held);
      r2.join();
      r1.join();
      const sge_fifo_details_t after = details(lock);
      CHECK(7, "the reader was queued and is held asleep after being signaled", queued && held &&
            pending.signaled == 1 && pending.batch_count == 1 && pending.queued == 1);
      CHECK(8, "a reader is admitted at once, by try_lock and by lock, while the batch member sleeps",
            try_reader && r2_admitted);
      CHECK(9, "a writer's try_lock fails while the batch member sleeps", !try_writer);
      CHECK(10, "the sleeping reader gets the lock when it runs again", r1_in.load() && after.queued == 0 &&
            after.signaled == 0 && after.reader_active == 0);
   }

   /**
    * @brief No reader passes a writer that was signaled but is not awake yet
    *
    * @return nothing; CHECK records the results
    */
   void
   test_signaled_writer() {
      sge_fifo_rw_lock_t lock{};
      sge_fifo_lock_init(&lock);
      std::atomic<int> next{0};
      int w_order = -1;
      int r_order = -1;

      sge_fifo_lock(&lock, false);
      std::thread w([&] {
         sge_fifo_lock(&lock, false);
         w_order = next.fetch_add(1);
         sge_fifo_ulock(&lock, false);
      });
      const bool queued = wait_until([&] { return details(lock).writer_waiting == 1; });
      const bool held = hold(w);
      sge_fifo_ulock(&lock, false);
      const sge_fifo_details_t pending = details(lock);

      const bool try_reader = sge_fifo_try_lock(&lock, true);
      if (try_reader) {
         sge_fifo_ulock(&lock, true);
      }
      std::thread r([&] {
         sge_fifo_lock(&lock, true);
         r_order = next.fetch_add(1);
         sge_fifo_ulock(&lock, true);
      });
      const bool r_queued = wait_until([&] { return details(lock).reader_waiting == 1; });
      const sge_fifo_details_t blocked = details(lock);

      release_held(held);
      w.join();
      r.join();
      CHECK(11, "the writer is signaled and held asleep", queued && held && pending.signaled == 1 &&
            pending.writer_waiting == 1 && pending.writer_active == 0);
      CHECK(12, "a reader's try_lock fails and a reader's lock queues behind the signaled writer",
            !try_reader && r_queued && blocked.reader_active == 0);
      CHECK(13, "the writer gets the lock before the reader", w_order == 0 && r_order == 1);
   }

   /**
    * @brief A batch that fills the whole queue, and a thread waiting for a free position
    *
    * @return nothing; CHECK records the results
    */
   void
   test_full_ring_batch() {
      constexpr int size = MAX_TOTAL_COMPONENT_THREADS;
      sge_fifo_rw_lock_t lock{};
      sge_fifo_lock_init(&lock);
      std::atomic<int> inside{0};
      std::atomic<bool> go{false};
      std::vector<std::thread> threads;
      threads.reserve(size + 1);

      auto reader = [&] {
         sge_fifo_lock(&lock, true);
         inside.fetch_add(1);
         while (!go.load()) {
            std::this_thread::sleep_for(std::chrono::microseconds(200));
         }
         sge_fifo_ulock(&lock, true);
      };

      sge_fifo_lock(&lock, false);
      for (int i = 0; i < size; ++i) {
         threads.emplace_back(reader);
      }
      const bool full = wait_until([&] { return details(lock).queued == size; }, 30000);
      threads.emplace_back(reader);
      const bool overflow = wait_until([&] { return details(lock).waiting == 1; }, 30000);
      sge_fifo_ulock(&lock, false);
      const bool all_inside = wait_until([&] { return inside.load() == size + 1; }, 30000);
      const sge_fifo_details_t d = details(lock);
      go.store(true);
      for (auto &t : threads) {
         t.join();
      }
      const sge_fifo_details_t after = details(lock);
      CHECK(14, "the queue filled up and one more reader waited for a free position", full && overflow);
      CHECK(15, "the whole queue was woken as one batch, the extra reader was admitted after it",
            all_inside && d.reader_active == size + 1 && d.queued == 0 && d.waiting == 0);
      CHECK(16, "the lock is free and the queue empty afterwards",
            after.reader_active == 0 && after.queued == 0 && after.batch_count == 0);
   }

   /**
    * @brief Positions of a batch are not reused while one of its members sleeps
    *
    * With a batch of four readers and its first member held asleep, enough writers arrive to wrap the
    * queue around; they must wait for free positions instead of taking the sleeping reader's one.
    *
    * @return nothing; CHECK records the results
    */
   void
   test_no_reuse_while_asleep() {
      constexpr int size = MAX_TOTAL_COMPONENT_THREADS;
      constexpr int batch = 4;
      constexpr int writers = size;   // more than the free positions behind the batch
      sge_fifo_rw_lock_t lock{};
      sge_fifo_lock_init(&lock);
      std::atomic<int> done{0};
      std::vector<std::thread> readers;
      std::vector<std::thread> threads;
      bool in_order = true;

      sge_fifo_lock(&lock, false);
      for (int i = 0; i < batch; ++i) {
         readers.emplace_back([&] {
            sge_fifo_lock(&lock, true);
            sge_fifo_ulock(&lock, true);
            done.fetch_add(1);
         });
         in_order = wait_until([&] { return details(lock).reader_waiting == i + 1; }) && in_order;
      }
      const bool held = hold(readers[0]);
      sge_fifo_ulock(&lock, false);
      const bool others_done = wait_until([&] { return done.load() == batch - 1; });

      threads.reserve(writers);
      for (int i = 0; i < writers; ++i) {
         threads.emplace_back([&] {
            sge_fifo_lock(&lock, false);
            sge_fifo_ulock(&lock, false);
            done.fetch_add(1);
         });
      }
      const bool wrapped = wait_until([&] {
         const sge_fifo_details_t d = details(lock);
         return d.queued == size && d.waiting == writers - (size - batch);
      }, 30000);
      const sge_fifo_details_t during = details(lock);

      release_held(held);
      const bool all_done = wait_until([&] { return done.load() == batch + writers; }, 60000);
      for (auto &t : readers) {
         t.join();
      }
      for (auto &t : threads) {
         t.join();
      }
      const sge_fifo_details_t after = details(lock);
      CHECK(17, "the first batch member sleeps, the other members got the lock",
            in_order && held && others_done);
      CHECK(18, "the batch keeps its positions: the queue is full and the remaining writers wait",
            wrapped && during.signaled == 1 && during.batch_count == batch);
      CHECK(19, "every thread got the lock once the sleeping member ran again",
            all_done && after.queued == 0 && after.waiting == 0 && after.writer_active == 0);
   }

   /**
    * @brief A reader that needs no queue position is admitted even while the queue is full
    *
    * The queue is filled with readers, the first of them is kept from running and the writer releases:
    * the whole queue is one pending batch and stays full until that reader runs. A new reader has no
    * writer before it, so it gets the lock at once instead of waiting for a free position.
    *
    * @return nothing; CHECK records the results
    */
   void
   test_full_ring_admits_reader() {
      constexpr int size = MAX_TOTAL_COMPONENT_THREADS;
      sge_fifo_rw_lock_t lock{};
      sge_fifo_lock_init(&lock);
      std::atomic<int> done{0};
      std::vector<std::thread> readers;
      readers.reserve(size);

      auto reader = [&] {
         sge_fifo_lock(&lock, true);
         sge_fifo_ulock(&lock, true);
         done.fetch_add(1);
      };

      sge_fifo_lock(&lock, false);
      readers.emplace_back(reader);
      bool full = wait_until([&] { return details(lock).reader_waiting == 1; });
      for (int i = 1; i < size; ++i) {
         readers.emplace_back(reader);
      }
      full = wait_until([&] { return details(lock).queued == size; }, 30000) && full;
      const bool held = hold(readers[0]);
      sge_fifo_ulock(&lock, false);
      const bool others_done = wait_until([&] { return done.load() == size - 1; }, 30000);
      const sge_fifo_details_t pending = details(lock);

      std::atomic<bool> extra_in{false};
      std::thread extra([&] {
         sge_fifo_lock(&lock, true);
         extra_in.store(true);
         sge_fifo_ulock(&lock, true);
      });
      const bool admitted = wait_until([&] { return extra_in.load(); });
      const sge_fifo_details_t during = details(lock);

      release_held(held);
      extra.join();
      for (auto &t : readers) {
         t.join();
      }
      const sge_fifo_details_t after = details(lock);
      CHECK(25, "the queue is one pending batch that stays full while its first member sleeps",
            full && held && others_done && pending.queued == size && pending.signaled == 1);
      CHECK(26, "a new reader is admitted at once without waiting for a free position",
            admitted && during.waiting == 0);
      CHECK(27, "the queue is empty afterwards", after.queued == 0 && after.reader_active == 0);
   }

   /// argument of cancel_waiter()
   struct CancelArg {
      sge_fifo_rw_lock_t *lock;          ///< the lock
      std::atomic<bool> *got_lock;       ///< set when the thread holds the lock
      std::atomic<bool> *past_cancel;    ///< set if the thread was not cancelled after the lock
   };

   /**
    * @brief Thread that waits for the write lock with cancellation enabled
    *
    * @param p a CancelArg
    * @return nullptr
    */
   void *
   cancel_waiter(void *p) {
      auto *a = static_cast<CancelArg *>(p);
      pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
      pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, nullptr);
      sge_fifo_lock(a->lock, false);
      a->got_lock->store(true);
      sge_fifo_ulock(a->lock, false);
      pthread_testcancel();
      a->past_cancel->store(true);
      return nullptr;
   }

   /**
    * @brief A thread cancelled while it waits in the queue does not leave the lock unusable
    *
    * @return nothing; CHECK records the results
    */
   void
   test_cancel_in_wait() {
      sge_fifo_rw_lock_t lock{};
      sge_fifo_lock_init(&lock);
      std::atomic<bool> got_lock{false};
      std::atomic<bool> past_cancel{false};
      CancelArg arg{&lock, &got_lock, &past_cancel};

      sge_fifo_lock(&lock, false);
      pthread_t t;
      pthread_create(&t, nullptr, cancel_waiter, &arg);
      const bool queued = wait_until([&] { return details(lock).writer_waiting == 1; });
      pthread_cancel(t);
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      sge_fifo_ulock(&lock, false);
      void *res = nullptr;
      pthread_join(t, &res);

      const bool usable = sge_fifo_try_lock(&lock, false);
      if (usable) {
         sge_fifo_ulock(&lock, false);
      }
      const sge_fifo_details_t d = details(lock);
      CHECK(20, "the cancelled thread still got and released the lock, then ended at its cancellation point",
            queued && got_lock.load() && !past_cancel.load() && res == PTHREAD_CANCELED);
      CHECK(21, "the lock is free and usable afterwards", usable && d.queued == 0 && d.writer_active == 0);
   }

   /**
    * @brief Random mix of readers, writers and try locks keeps the lock exclusive
    *
    * @return nothing; CHECK records the results
    */
   void
   test_stress() {
      constexpr int readers = 8;
      constexpr int writers = 3;
      const auto duration = std::chrono::milliseconds(2000);
      sge_fifo_rw_lock_t lock{};
      sge_fifo_lock_init(&lock);
      std::atomic<int> readers_in{0};
      std::atomic<int> writers_in{0};
      std::atomic<int> violations{0};
      std::atomic<long> grants{0};
      std::atomic<bool> stop{false};
      std::vector<std::thread> threads;

      auto body = [&](const bool is_reader, const unsigned seed) {
         std::mt19937 gen(seed);
         std::uniform_int_distribution<int> pause(0, 50);
         std::uniform_int_distribution<int> coin(0, 3);
         while (!stop.load()) {
            const bool use_try = coin(gen) == 0;
            if (use_try) {
               if (!sge_fifo_try_lock(&lock, is_reader)) {
                  continue;
               }
            } else {
               sge_fifo_lock(&lock, is_reader);
            }
            if (is_reader) {
               readers_in.fetch_add(1);
               if (writers_in.load() != 0) {
                  violations.fetch_add(1);
               }
            } else {
               if (writers_in.fetch_add(1) != 0 || readers_in.load() != 0) {
                  violations.fetch_add(1);
               }
            }
            grants.fetch_add(1);
            std::this_thread::sleep_for(std::chrono::microseconds(pause(gen)));
            if (is_reader) {
               readers_in.fetch_sub(1);
            } else {
               writers_in.fetch_sub(1);
            }
            sge_fifo_ulock(&lock, is_reader);
         }
      };
      for (int i = 0; i < readers; ++i) {
         threads.emplace_back(body, true, 1000u + i);
      }
      for (int i = 0; i < writers; ++i) {
         threads.emplace_back(body, false, 2000u + i);
      }
      std::this_thread::sleep_for(duration);
      stop.store(true);
      for (auto &t : threads) {
         t.join();
      }
      const sge_fifo_details_t d = details(lock);
      printf("stress grants=%ld\n", grants.load());
      CHECK(22, "no writer ever held the lock together with another holder", violations.load() == 0);
      CHECK(23, "the lock is free and the queue empty afterwards", grants.load() > 0 && d.queued == 0 &&
            d.reader_active == 0 && d.writer_active == 0 && d.waiting == 0);
   }
}

/**
 * @brief Runs the scenarios of the FIFO lock hand-over test
 *
 * @param argc number of arguments
 * @param argv the arguments; `bench` measures with many repetitions
 * @return 0 if every scenario passed
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"FIFOBATCH-01", "hand-over latency to queued readers",
       "a writer's release reaches all readers queued behind it",
       {"hold the write lock", "let N readers queue", "release and time until the last reader holds the lock"},
       "every round completes; the latencies are printed",
       {}, {24}, test_latency},
      {"FIFOBATCH-02", "arrival order",
       "writers and the readers between them get the lock in the order they queued",
       {"hold the write lock", "queue W W R W R W one after another", "release"},
       "each thread queued in turn and got the lock in arrival order; the queue is empty afterwards",
       {}, {1, 2, 3}, test_fifo_order},
      {"FIFOBATCH-03", "batch of readers",
       "readers queued behind a writer are woken together and hold the lock at the same time",
       {"hold the write lock", "queue 8 readers that keep the lock until told", "release"},
       "all 8 hold the lock together; the batch is complete and its positions free",
       {}, {4, 5, 6}, test_batch},
      {"FIFOBATCH-04", "reader and writer while a batch member sleeps",
       "a signaled reader that is not awake yet does not hold back a new reader, but holds back a writer",
       {"queue a reader behind a writer and keep it from running", "release the write lock",
        "try_lock and lock a reader", "try_lock a writer", "let the sleeping reader run"},
       "the new reader is admitted at once, the writer's try_lock fails, the sleeping reader gets the lock later",
       {}, {7, 8, 9, 10}, test_pending_batch},
      {"FIFOBATCH-05", "no reader passes a signaled writer",
       "a writer that was signaled but is not awake yet keeps every reader out",
       {"queue a writer behind a writer and keep it from running", "release the write lock",
        "try_lock and lock a reader", "let the sleeping writer run"},
       "the reader's try_lock fails, its lock queues, and the writer gets the lock first",
       {}, {11, 12, 13}, test_signaled_writer},
      {"FIFOBATCH-06", "batch over the whole queue",
       "a batch that fills every queue position is woken as one, and a thread waiting for a position follows",
       {"hold the write lock", "queue as many readers as the queue has positions, and one more", "release"},
       "all readers hold the lock together, the queue is empty and nobody waits for a position",
       {}, {14, 15, 16}, test_full_ring_batch},
      {"FIFOBATCH-07", "positions of a sleeping batch member are not reused",
       "new waiters cannot take the queue position of a signaled thread that is not awake yet",
       {"queue 4 readers behind a writer", "keep the first from running and release the write lock",
        "let more writers arrive than positions are free", "let the sleeping reader run"},
       "the queue stays full with the batch in it, the extra writers wait for positions, and every thread "
       "gets the lock once the reader runs again",
       {}, {17, 18, 19}, test_no_reuse_while_asleep},
      {"FIFOBATCH-08", "cancellation while waiting",
       "a thread cancelled while it waits in the queue does not leave the lock unusable",
       {"queue a writer that has cancellation enabled", "cancel it", "release the write lock"},
       "the cancelled thread gets and releases the lock and ends at its next cancellation point; the lock is free",
       {}, {20, 21}, test_cancel_in_wait},
      {"FIFOBATCH-09", "random mix",
       "readers, writers and try locks in random order keep the lock exclusive",
       {"run 8 readers and 3 writers with random pauses and try locks for 2 seconds"},
       "no writer ever shares the lock; the lock is free afterwards",
       {}, {22, 23}, test_stress},
      {"FIFOBATCH-10", "reader admitted while the queue is full",
       "a reader that needs no queue position does not wait for one, even when every position is taken",
       {"fill the queue with readers behind a writer", "keep the first reader from running and release",
        "let a new reader ask for the lock", "let the sleeping reader run"},
       "the queue stays full as one pending batch, the new reader gets the lock at once, nobody waits for "
       "a position",
       {}, {25, 26, 27}, test_full_ring_admits_reader},
   });
}
