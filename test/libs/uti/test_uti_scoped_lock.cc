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
 * @brief Module test of the scoped lock guards in uti/ocs_ScopedLock.h
 */

#include <pthread.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <thread>
#include <utility>

#include "comm/lists/cl_raw_list_lock.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/sge_lock.h"
#include "uti/sge_monitor.h"

#include "ocs_module_test.h"

#include <type_traits>

// a pointer that is not a monitoring_s * must not select the conditional constructor (do_lock == true)
static_assert(std::is_constructible_v<ocs::uti::ScopedLock, sge_locktype_t, sge_lockmode_t, monitoring_t *>);
static_assert(std::is_constructible_v<ocs::uti::ScopedLock, sge_locktype_t, sge_lockmode_t, bool>);
static_assert(!std::is_constructible_v<ocs::uti::ScopedLock, sge_locktype_t, sge_lockmode_t, const monitoring_t *>);
static_assert(!std::is_constructible_v<ocs::uti::ScopedLock, sge_locktype_t, sge_lockmode_t, int *>);
static_assert(std::is_constructible_v<ocs::uti::ScopedLock, sge_locktype_t, sge_lockmode_t, std::nullptr_t>);
// a second monitor in the place of the source location must not slip through to the conditional constructor
static_assert(!std::is_constructible_v<ocs::uti::ScopedLock, sge_locktype_t, sge_lockmode_t, monitoring_t *,
                                       monitoring_t *>);
static_assert(std::is_constructible_v<ocs::uti::ScopedMutex, const char *, pthread_mutex_t *, bool>);
static_assert(!std::is_constructible_v<ocs::uti::ScopedMutex, const char *, pthread_mutex_t *, int *>);
static_assert(!std::is_constructible_v<ocs::uti::ScopedMutex, const char *, pthread_mutex_t *, const char *>);

/**
 * @brief Whether another thread can take a qmaster lock right now
 *
 * The qmaster locks are per process, so asking from the calling thread would only test recursion.
 *
 * @param type the lock
 * @param mode the mode to try
 * @return true if a try lock from another thread succeeded (it is released again at once)
 */
static bool
free_for_other_thread(const sge_locktype_t type, const sge_lockmode_t mode) {
   bool taken = false;
   std::thread other([&taken, type, mode]() {
      taken = SGE_TRY_LOCK(type, mode);
      if (taken) {
         SGE_UNLOCK(type, mode);
      }
   });
   other.join();
   return taken;
}

/**
 * @brief Whether another thread can lock a mutex right now
 *
 * @param mutex the mutex
 * @return true if pthread_mutex_trylock() from another thread succeeded (it is unlocked again at once)
 */
static bool
mutex_free_for_other_thread(pthread_mutex_t *mutex) {
   bool taken = false;
   std::thread other([&taken, mutex]() {
      taken = pthread_mutex_trylock(mutex) == 0;
      if (taken) {
         pthread_mutex_unlock(mutex);
      }
   });
   other.join();
   return taken;
}

/** @brief A guard releases its qmaster lock on a normal end and on an exception, and unlock()/lock() work */
static void
test_scoped_lock() {
   bool held_inside = false;
   {
      const ocs::uti::ScopedLock guard(LOCK_GLOBAL, LOCK_WRITE);
      held_inside = guard.owns_lock() && !free_for_other_thread(LOCK_GLOBAL, LOCK_READ);
   }
   const bool free_after_scope = free_for_other_thread(LOCK_GLOBAL, LOCK_WRITE);
   CHECK(1, "the lock is held inside the scope and free after it", held_inside && free_after_scope);

   bool caught = false;
   try {
      const ocs::uti::ScopedLock guard(LOCK_GLOBAL, LOCK_WRITE);
      throw std::runtime_error("inside the locked region");
   } catch (const std::runtime_error &) {
      caught = true;
   }
   CHECK(2, "an exception inside the region leaves the lock free", caught && free_for_other_thread(LOCK_GLOBAL,
                                                                                                    LOCK_WRITE));

   ocs::uti::ScopedLock guard(LOCK_MASTER_CONF, LOCK_READ);
   guard.unlock();
   const bool released = !guard.owns_lock() && free_for_other_thread(LOCK_MASTER_CONF, LOCK_WRITE);
   guard.lock();
   const bool taken_again = guard.owns_lock() && !free_for_other_thread(LOCK_MASTER_CONF, LOCK_WRITE);
   guard.unlock();
   CHECK(3, "unlock() releases the lock and lock() takes it again", released && taken_again);
}

/** @brief The conditional and the try constructors, move and release() */
static void
test_scoped_lock_variants() {
   bool not_taken = false;
   bool taken = false;
   {
      const ocs::uti::ScopedLock without(LOCK_GLOBAL, LOCK_READ, false);
      not_taken = !without.owns_lock() && free_for_other_thread(LOCK_GLOBAL, LOCK_WRITE);
      const ocs::uti::ScopedLock with(LOCK_GLOBAL, LOCK_READ, true);
      taken = with.owns_lock() && !free_for_other_thread(LOCK_GLOBAL, LOCK_WRITE);
   }
   CHECK(4, "the conditional constructor takes the lock only when asked to",
         not_taken && taken && free_for_other_thread(LOCK_GLOBAL, LOCK_WRITE));

   bool try_free = false;
   bool try_busy = true;
   {
      const ocs::uti::ScopedLock first(LOCK_LISTENER, LOCK_WRITE, ocs::uti::try_to_lock);
      try_free = first.owns_lock();
      std::thread other([&try_busy]() {
         const ocs::uti::ScopedLock second(LOCK_LISTENER, LOCK_READ, ocs::uti::try_to_lock);
         try_busy = second.owns_lock();
      });
      other.join();
   }
   CHECK(5, "a try guard gets a free lock and does not get a held one, and releases only what it got",
         try_free && !try_busy && free_for_other_thread(LOCK_LISTENER, LOCK_WRITE));

   bool moved = false;
   {
      ocs::uti::ScopedLock source(LOCK_GLOBAL, LOCK_WRITE);
      const ocs::uti::ScopedLock target(std::move(source));
      moved = !source.owns_lock() && target.owns_lock() && !free_for_other_thread(LOCK_GLOBAL, LOCK_READ);
   }
   CHECK(6, "a moved guard hands its lock over and the lock is released once",
         moved && free_for_other_thread(LOCK_GLOBAL, LOCK_WRITE));

   ocs::uti::ScopedLock handed(LOCK_READER, LOCK_WRITE);
   const bool was_owned = handed.release();
   const bool still_held = !handed.owns_lock() && !free_for_other_thread(LOCK_READER, LOCK_READ);
   SGE_UNLOCK(LOCK_READER, LOCK_WRITE);
   CHECK(7, "release() gives up ownership without releasing the lock", was_owned && still_held);
}

/** @brief A guard with a monitor books the time it waited for the lock */
static void
test_scoped_lock_monitor() {
   monitoring_t monitor{};
   monitor.monitor_time = 1;
   std::atomic<bool> holding{false};
   std::thread holder([&holding]() {
      const ocs::uti::ScopedLock guard(LOCK_GLOBAL, LOCK_WRITE);
      holding = true;
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
   });
   while (!holding) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
   {
      const ocs::uti::ScopedLock guard(LOCK_GLOBAL, LOCK_WRITE, &monitor);
   }
   holder.join();
   CHECK(8, "the waiting time is added to monitor->wait", monitor.wait >= 0.1);

   monitoring_t off{};
   {
      const ocs::uti::ScopedLock guard(LOCK_GLOBAL, LOCK_READ, &off);
   }
   CHECK(9, "a monitor with monitoring switched off books nothing", off.wait == 0.0);
}

/** @brief ScopedUnlock gives the caller's lock up and takes it back, also on an exception */
static void
test_scoped_unlock() {
   const ocs::uti::ScopedLock outer(LOCK_GLOBAL, LOCK_WRITE);
   bool free_meanwhile = false;
   bool caught = false;
   try {
      const ocs::uti::ScopedUnlock unlock(LOCK_GLOBAL, LOCK_WRITE);
      free_meanwhile = free_for_other_thread(LOCK_GLOBAL, LOCK_WRITE);
      throw std::runtime_error("while the caller's lock is given up");
   } catch (const std::runtime_error &) {
      caught = true;
   }
   const bool held_again = !free_for_other_thread(LOCK_GLOBAL, LOCK_READ);
   CHECK(10, "the lock is free inside the ScopedUnlock scope and held again after an exception",
         free_meanwhile && caught && held_again);
}

/** @brief ScopedMutex: scope end, exception, unlock()/lock(), move and the debug bookkeeping */
static void
test_scoped_mutex() {
   pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
   bool held_inside = false;
   {
      const ocs::uti::ScopedMutex guard("test_mutex", &mutex);
      held_inside = guard.owns_lock() && !mutex_free_for_other_thread(&mutex);
   }
   CHECK(11, "the mutex is held inside the scope and free after it",
         held_inside && mutex_free_for_other_thread(&mutex));

   bool caught = false;
   try {
      const ocs::uti::ScopedMutex guard(nullptr, &mutex);
      throw std::runtime_error("inside the locked region");
   } catch (const std::runtime_error &) {
      caught = true;
   }
   CHECK(12, "an exception inside the region leaves the mutex free", caught && mutex_free_for_other_thread(&mutex));

   bool relocked = false;
   bool moved = false;
   {
      ocs::uti::ScopedMutex guard("test_mutex", &mutex);
      guard.unlock();
      const bool released = mutex_free_for_other_thread(&mutex);
      guard.lock();
      relocked = released && !mutex_free_for_other_thread(&mutex);
      const ocs::uti::ScopedMutex target(std::move(guard));
      moved = !guard.owns_lock() && target.owns_lock();
   }
   CHECK(13, "unlock()/lock() and move work and the mutex is unlocked once",
         relocked && moved && mutex_free_for_other_thread(&mutex));
   pthread_mutex_destroy(&mutex);
}

/** @brief Debug builds count the mutexes the calling thread holds */
static void
test_mutex_count() {
#if defined(ENABLE_DEBUG_CHECKS)
   pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
   const int before = ocs::uti::mutexes_held();
   int inside = 0;
   {
      const ocs::uti::ScopedMutex guard("test_mutex", &mutex);
      inside = ocs::uti::mutexes_held();
   }
   CHECK(14, "debug builds count the mutexes the thread holds",
         inside == before + 1 && ocs::uti::mutexes_held() == before);
   pthread_mutex_destroy(&mutex);
#else
   ocs::module_test::unsupported("the mutex bookkeeping exists only with ENABLE_DEBUG_CHECKS");
#endif
}

/** @brief cond_wait() and cond_timedwait() with a guard */
static void
test_cond_wait() {
   pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
   pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
   bool ready = false;

   std::thread signaller([&mutex, &cond, &ready]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      const ocs::uti::ScopedMutex guard("test_cond_mutex", &mutex);
      ready = true;
      pthread_cond_signal(&cond);
   });
   bool woken = false;
   {
      ocs::uti::ScopedMutex guard("test_cond_mutex", &mutex);
      while (!ready) {
         ocs::uti::cond_wait(&cond, guard);
      }
      woken = guard.owns_lock() && !mutex_free_for_other_thread(&mutex);
   }
   signaller.join();
   CHECK(15, "cond_wait() returns with the mutex held once the predicate is true",
         woken && mutex_free_for_other_thread(&mutex));

   int timed = 0;
   {
      ocs::uti::ScopedMutex guard("test_cond_mutex", &mutex);
      timed = ocs::uti::cond_timedwait(&cond, guard, 0, 20000);
   }
   CHECK(16, "cond_timedwait() returns ETIMEDOUT when nobody signals", timed == ETIMEDOUT);

   pthread_cond_destroy(&cond);
   pthread_mutex_destroy(&mutex);
}

/// state shared between test_cancellation() and its thread
struct CancelProbe {
   pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER; ///< mutex the thread waits with
   pthread_cond_t cond = PTHREAD_COND_INITIALIZER;    ///< condition nobody signals
   std::atomic<bool> waiting{false};                  ///< set once the thread holds the guard
   std::atomic<bool> destructor_ran{false};           ///< set by the destructor of the thread's local object
};

/** @brief Sets a flag when it is destroyed */
struct DestructorFlag {
   std::atomic<bool> &flag; ///< the flag to set

   /** @brief Sets the flag */
   ~DestructorFlag() {
      flag = true;
   }
};

/**
 * @brief Thread of test_cancellation(): holds a guard and waits on a condition until it is cancelled
 *
 * @param arg the CancelProbe
 * @return never returns normally
 */
static void *
cancel_probe_thread(void *arg) {
   auto *probe = static_cast<CancelProbe *>(arg);
   pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
   pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, nullptr);
   const DestructorFlag flag{probe->destructor_ran};
   ocs::uti::ScopedMutex guard("cancel_probe_mutex", &probe->mutex);
   probe->waiting = true;
   while (true) {
      ocs::uti::cond_wait(&probe->cond, guard);
   }
   return nullptr;
}

/**
 * @brief Probe: does a thread cancelled in a condition wait run the destructors of its locals?
 *
 * On glibc a cancel unwinds the stack like an exception, so the guard releases the mutex. Other C libraries
 * may end the thread without running destructors; there the result is only printed.
 */
static void
test_cancellation() {
   CancelProbe probe;
   pthread_t thread;
   pthread_create(&thread, nullptr, cancel_probe_thread, &probe);
   while (!probe.waiting) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
   }
   pthread_cancel(thread);
   pthread_join(thread, nullptr);
   const bool released = mutex_free_for_other_thread(&probe.mutex);
   std::printf("cancellation probe: destructor ran: %s, mutex released: %s\n",
               probe.destructor_ran ? "yes" : "no", released ? "yes" : "no");
#if defined(__GLIBC__)
   CHECK(17, "glibc: a cancelled thread runs its destructors and the guard releases the mutex",
         probe.destructor_ran && released);
#else
   ocs::module_test::unsupported("destructors on cancellation are only guaranteed on glibc; result printed above");
#endif
}

/** @brief cl::RawListLock keeps the commlib error-code idiom and unlocks on every way out */
static void
test_raw_list_lock() {
   cl_raw_list_t *list = nullptr;
   cl_raw_list_setup(&list, "test_list", 1);
   bool held_inside = false;
   bool ok_inside = false;
   {
      const cl::RawListLock guard(list);
      ok_inside = guard.ok() && guard.error() == CL_RETVAL_OK;
      held_inside = guard.owns_lock() && !mutex_free_for_other_thread(list->list_mutex);
   }
   CHECK(18, "the list lock is held inside the scope and free after it",
         ok_inside && held_inside && mutex_free_for_other_thread(list->list_mutex));

   bool caught = false;
   try {
      const cl::RawListLock guard(list);
      throw std::runtime_error("inside the locked region");
   } catch (const std::runtime_error &) {
      caught = true;
   }
   int unlocked = -1;
   int unlocked_twice = -1;
   {
      cl::RawListLock guard(list);
      unlocked = guard.unlock();
      unlocked_twice = guard.unlock();
   }
   CHECK(19, "an exception leaves the list free, unlock() returns the commlib result once",
         caught && unlocked == CL_RETVAL_OK && unlocked_twice == CL_RETVAL_OK &&
         mutex_free_for_other_thread(list->list_mutex));
   cl_raw_list_cleanup(&list);

   const cl::RawListLock no_list(nullptr);
   CHECK(20, "a guard on no list holds nothing and reports CL_RETVAL_PARAMS",
         !no_list.ok() && !no_list.owns_lock() && no_list.error() == CL_RETVAL_PARAMS);
}

/**
 * @brief Runs the scenarios of the scoped lock guards
 *
 * @param argc number of arguments
 * @param argv the arguments
 * @return 0 if all checks passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"SCOPEDLOCK-01", "ScopedLock holds a qmaster lock for its scope",
       "the lock is released at the end of the scope, on an exception, and by unlock()",
       {"take a write lock with a guard and leave the scope", "throw inside a guarded region",
        "unlock() and lock() a guard"},
       "another thread can take the lock after the scope and after the exception, and between unlock() and "
       "lock()",
       {}, {1, 2, 3}, test_scoped_lock},
      {"SCOPEDLOCK-02", "ScopedLock variants",
       "the conditional and try constructors, move and release() keep the lock held exactly once",
       {"conditional constructor with false and true", "try lock on a free and on a held lock",
        "move a guard", "release() a guard and unlock by hand"},
       "every lock is held while expected and free once afterwards",
       {}, {4, 5, 6, 7}, test_scoped_lock_variants},
      {"SCOPEDLOCK-03", "ScopedLock books the waiting time",
       "a guard given a monitor adds its waiting time to monitor->wait as MONITOR_WAIT_TIME does",
       {"wait 200 ms for a lock another thread holds, with monitoring on", "take a lock with monitoring off"},
       "the waiting time is booked, and nothing is booked with monitoring off",
       {}, {8, 9}, test_scoped_lock_monitor},
      {"SCOPEDLOCK-04", "ScopedUnlock",
       "a callee gives the caller's lock up and gets it back on every way out",
       {"hold a write lock", "give it up with ScopedUnlock and throw"},
       "the lock is free inside and held again after the exception",
       {}, {10}, test_scoped_unlock},
      {"SCOPEDLOCK-05", "ScopedMutex",
       "a mutex guard unlocks on scope end and exception, and unlock()/lock() and move work",
       {"lock with a guard and leave the scope", "throw inside", "unlock(), lock(), move"},
       "another thread can lock the mutex afterwards",
       {}, {11, 12, 13}, test_scoped_mutex},
      {"SCOPEDLOCK-08", "mutex bookkeeping in debug builds",
       "sge_mutex_lock()/sge_mutex_unlock() count the mutexes the calling thread holds, guards included",
       {"lock a mutex with a guard", "leave the scope"},
       "the count goes up by one inside and back afterwards",
       {}, {14}, test_mutex_count},
      {"SCOPEDLOCK-06", "condition wait with a guard",
       "cond_wait() and cond_timedwait() wait with the guard's mutex",
       {"wait until another thread sets the predicate", "wait 20 ms without a signal"},
       "the wait returns with the mutex held, the timed wait returns ETIMEDOUT",
       {}, {15, 16}, test_cond_wait},
      {"SCOPEDLOCK-07", "cancellation probe",
       "whether a thread cancelled in a condition wait runs its destructors (the guard then releases the mutex)",
       {"a thread holds a guard and waits on a condition", "cancel and join it"},
       "on glibc the destructor ran and the mutex is free; elsewhere the result is printed",
       {}, {17}, test_cancellation},
      {"SCOPEDLOCK-09", "cl::RawListLock",
       "the commlib list guard records the lock result, returns the unlock result and unlocks on every way out",
       {"lock a list with a guard and leave the scope", "throw inside", "unlock() twice", "guard on nullptr"},
       "the list is free afterwards, the results are CL_RETVAL_OK, and nullptr gives CL_RETVAL_PARAMS",
       {}, {18, 19, 20}, test_raw_list_lock},
   });
}
