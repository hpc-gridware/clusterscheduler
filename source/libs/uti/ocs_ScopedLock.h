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
 * @brief Scoped guards for the qmaster read/write locks and for pthread mutexes
 *
 * A guard takes its lock in the constructor and releases it in the destructor, so an exception or an early
 * return inside the locked region cannot leave the lock held. Three rules keep the conversion of a manual
 * lock/unlock pair to a guard from changing what the code does:
 *
 * - **The hold span must not grow.** Every old release becomes an `unlock()` at the same place or the end of
 *   a scope there. Locals declared after the guard are destroyed while the lock is still held; where a region
 *   frees large lists, put the guard into its own block that ends at the old unlock.
 * - **Never declare a guard inside a macro argument.** `MONITOR_WAIT_TIME(ScopedLock g(...), monitor)`
 *   compiles, but the macro runs its argument inside an `if`/`else` block: the guard is destroyed at once and
 *   the region runs unlocked. Pass the monitor to the guard instead: `ScopedLock g(LOCK_GLOBAL, LOCK_WRITE,
 *   monitor)` books the waiting time exactly as `MONITOR_WAIT_TIME` does.
 * - **A read lock offered for early release** (`ocs_lock_offer_early_release()`) must not be held by a plain
 *   `ScopedLock`: code further down may release it, and the guard would release it a second time. The reader's
 *   early-release protocol gets a guard of its own.
 * - **No `fork()` inside a guarded region** unless the child only calls async-signal-safe functions and
 *   leaves with `exec` or `_exit()`: the child has a copy of every lock the parent's threads held.
 *
 * The lock trace and the error messages name the full signature of the function that created the guard
 * (`std::source_location::function_name()`).
 */

#include <pthread.h>
#include <source_location>

#include "uti/sge_lock.h"

struct monitoring_t;

namespace ocs::uti {

   /** @brief Tag for the constructors that try to take the lock without waiting */
   struct TryToLock {
      explicit TryToLock() = default;
   };

   /// tag value for the constructors that try to take the lock without waiting
   inline constexpr TryToLock try_to_lock{};

   /**
    * @brief Holds one qmaster read/write lock (`LOCK_GLOBAL`, `LOCK_MASTER_CONF`, ...) for its lifetime
    *
    * Replaces a `SGE_LOCK(type, mode)` ... `SGE_UNLOCK(type, mode)` pair. The mode can be chosen at run time.
    * `unlock()` and `lock()` release and re-acquire the lock in the middle of the region, `owns_lock()` says
    * whether the guard holds it now, and the destructor releases it only then. A guard can be moved, e.g. out
    * of a function that took the lock for its caller.
    */
   class ScopedLock {
      sge_locktype_t type_;    ///< the lock
      sge_lockmode_t mode_;    ///< the mode it is taken in
      const char *func_;       ///< full signature of the function that created the guard, for the lock trace
      bool owns_;              ///< whether the guard holds the lock now

   public:
      /**
       * @brief Takes the lock and waits until it gets it
       *
       * @param type the lock
       * @param mode `LOCK_READ` or `LOCK_WRITE`
       * @param monitor monitor of the calling thread, the waiting time is added to its `wait` as
       *                `MONITOR_WAIT_TIME` does; nullptr books nothing
       * @param where the caller, filled in by the compiler
       */
      ScopedLock(sge_locktype_t type, sge_lockmode_t mode, monitoring_t *monitor = nullptr,
                 const std::source_location &where = std::source_location::current());

      /**
       * @brief Takes the lock if @p do_lock is true, otherwise creates a guard that holds nothing yet
       *
       * For regions that are locked only under a condition, e.g. a `holding_lock` flag of the caller.
       *
       * @param type the lock
       * @param mode `LOCK_READ` or `LOCK_WRITE`
       * @param do_lock whether to take the lock now
       * @param monitor monitor of the calling thread for the waiting time, or nullptr
       * @param where the caller, filled in by the compiler
       */
      ScopedLock(sge_locktype_t type, sge_lockmode_t mode, bool do_lock, monitoring_t *monitor = nullptr,
                 const std::source_location &where = std::source_location::current());

      /**
       * @brief Tries to take the lock without waiting; `owns_lock()` tells whether it got it
       *
       * @param type the lock
       * @param mode `LOCK_READ` or `LOCK_WRITE`
       * @param tag `ocs::uti::try_to_lock`
       * @param where the caller, filled in by the compiler
       */
      ScopedLock(sge_locktype_t type, sge_lockmode_t mode, TryToLock tag,
                 const std::source_location &where = std::source_location::current());

      /**
       * @brief Any other pointer as third argument is an error, not a `do_lock` of true
       *
       * Without this overload a pointer that is not a non-const `monitoring_t *` (a `const monitoring_t *`, a context
       * pointer passed by mistake) would convert to `bool` and silently select the conditional constructor.
       *
       * @tparam T the pointee type
       */
      template <typename T>
      ScopedLock(sge_locktype_t, sge_lockmode_t, T *, ...) = delete;

      /** @brief Releases the lock if the guard holds it */
      ~ScopedLock() noexcept;

      ScopedLock(const ScopedLock &) = delete;
      ScopedLock &operator=(const ScopedLock &) = delete;

      /**
       * @brief Takes over the lock of another guard, which holds nothing afterwards
       *
       * @param other the guard to move from
       */
      ScopedLock(ScopedLock &&other) noexcept;

      /**
       * @brief Releases the lock this guard holds and takes over the one of @p other
       *
       * @param other the guard to move from
       * @return this guard
       */
      ScopedLock &operator=(ScopedLock &&other) noexcept;

      /**
       * @brief Takes the lock again after an `unlock()`, or for the first time after a conditional constructor
       *
       * Taking a lock the guard already holds aborts: the qmaster locks are not recursive.
       *
       * @param monitor monitor of the calling thread for the waiting time, or nullptr
       */
      void lock(monitoring_t *monitor = nullptr);

      /**
       * @brief Releases the lock in the middle of the region; the destructor then releases nothing
       *
       * Releasing a lock the guard does not hold aborts.
       */
      void unlock();

      /**
       * @brief Gives up ownership without releasing the lock
       *
       * For a hand-over to code that releases the lock itself. The guard holds nothing afterwards.
       *
       * @return true if the guard held the lock, which the caller now has to release
       */
      bool release() noexcept;

      /**
       * @brief Whether the guard holds the lock now
       *
       * @return true if the lock is held through this guard
       */
      [[nodiscard]] bool owns_lock() const noexcept {
         return owns_;
      }

      /**
       * @brief The mode the guard takes the lock in
       *
       * @return `LOCK_READ` or `LOCK_WRITE`
       */
      [[nodiscard]] sge_lockmode_t mode() const noexcept {
         return mode_;
      }

      /**
       * @brief The lock the guard is for
       *
       * @return the lock type
       */
      [[nodiscard]] sge_locktype_t type() const noexcept {
         return type_;
      }
   };

   /**
    * @brief Gives up a qmaster lock the caller holds for its lifetime and takes it back at the end
    *
    * For a callee that has to let other threads have the caller's lock while it waits, e.g. the JSV
    * verification, which releases `LOCK_GLOBAL` while it talks to the JSV script. The lock is taken back on
    * every way out of the scope, also on an exception, so the caller's guard holds it again as it expects.
    */
   class ScopedUnlock {
      sge_locktype_t type_;    ///< the lock
      sge_lockmode_t mode_;    ///< the mode the caller holds it in
      const char *func_;       ///< full signature of the function that created the guard, for the lock trace
      monitoring_t *monitor_;  ///< monitor that books the waiting time when the lock is taken back, or nullptr
      bool released_;          ///< whether the lock is released now and has to be taken back

   public:
      /**
       * @brief Releases a lock the calling thread holds
       *
       * Debug builds abort if the calling thread does not hold the lock.
       *
       * @param type the lock
       * @param mode the mode the caller holds it in
       * @param monitor monitor of the calling thread; the time spent taking the lock back is added to its
       *                `wait`, as `MONITOR_WAIT_TIME` did around the old manual `SGE_LOCK()`; nullptr books nothing
       * @param where the caller, filled in by the compiler
       */
      ScopedUnlock(sge_locktype_t type, sge_lockmode_t mode, monitoring_t *monitor = nullptr,
                   const std::source_location &where = std::source_location::current());

      /** @brief Takes the lock back if it is still released */
      ~ScopedUnlock() noexcept;

      ScopedUnlock(const ScopedUnlock &) = delete;
      ScopedUnlock &operator=(const ScopedUnlock &) = delete;
      ScopedUnlock(ScopedUnlock &&) = delete;
      ScopedUnlock &operator=(ScopedUnlock &&) = delete;

      /** @brief Takes the lock back before the end of the scope, booking the waiting time in the monitor */
      void relock();
   };

   /**
    * @brief Holds a pthread mutex for its lifetime
    *
    * Replaces a `sge_mutex_lock()` ... `sge_mutex_unlock()` pair and raw `pthread_mutex_lock()` pairs. Locking
    * and unlocking go through `sge_mutex_lock()`/`sge_mutex_unlock()`, so a failure aborts as before and debug
    * builds book the mutex for the calling thread. A condition wait takes the guard: `ocs::uti::cond_wait()`.
    */
   class ScopedMutex {
      pthread_mutex_t *mutex_; ///< the mutex
      const char *name_;       ///< name of the mutex in the lock trace and in error messages
      const char *func_;       ///< full signature of the function that created the guard
      int line_;               ///< line of the guard, for the lock trace
      bool owns_;              ///< whether the guard holds the mutex now

   public:
      /**
       * @brief Locks the mutex and waits until it gets it
       *
       * @param name name of the mutex in the lock trace and in error messages; nullptr shows as "(unnamed)"
       * @param mutex the mutex
       * @param where the caller, filled in by the compiler
       */
      ScopedMutex(const char *name, pthread_mutex_t *mutex,
                  const std::source_location &where = std::source_location::current());

      /**
       * @brief Locks the mutex if @p do_lock is true, otherwise creates a guard that holds nothing yet
       *
       * @param name name of the mutex in the lock trace and in error messages; nullptr shows as "(unnamed)"
       * @param mutex the mutex
       * @param do_lock whether to lock it now
       * @param where the caller, filled in by the compiler
       */
      ScopedMutex(const char *name, pthread_mutex_t *mutex, bool do_lock,
                  const std::source_location &where = std::source_location::current());

      /**
       * @brief Any pointer as third argument is an error, not a `do_lock` of true
       *
       * @tparam T the pointee type
       */
      template <typename T>
      ScopedMutex(const char *, pthread_mutex_t *, T *, ...) = delete;

      /** @brief Unlocks the mutex if the guard holds it */
      ~ScopedMutex() noexcept;

      ScopedMutex(const ScopedMutex &) = delete;
      ScopedMutex &operator=(const ScopedMutex &) = delete;

      /**
       * @brief Takes over the mutex of another guard, which holds nothing afterwards
       *
       * @param other the guard to move from
       */
      ScopedMutex(ScopedMutex &&other) noexcept;

      /**
       * @brief Unlocks the mutex this guard holds and takes over the one of @p other
       *
       * @param other the guard to move from
       * @return this guard
       */
      ScopedMutex &operator=(ScopedMutex &&other) noexcept;

      /** @brief Locks the mutex again after an `unlock()`; locking it while holding it aborts */
      void lock();

      /** @brief Unlocks the mutex in the middle of the region; unlocking it while not holding it aborts */
      void unlock();

      /**
       * @brief Gives up ownership without unlocking
       *
       * @return true if the guard held the mutex, which the caller now has to unlock
       */
      bool release() noexcept;

      /**
       * @brief Whether the guard holds the mutex now
       *
       * @return true if the mutex is held through this guard
       */
      [[nodiscard]] bool owns_lock() const noexcept {
         return owns_;
      }

      /**
       * @brief The mutex, for `pthread_cond_wait()` and similar calls that take it directly
       *
       * @return the mutex
       */
      [[nodiscard]] pthread_mutex_t *native_handle() const noexcept {
         return mutex_;
      }
   };

   /**
    * @brief Waits on a condition variable with the mutex of a guard
    *
    * The mutex is released while waiting and held again when the call returns, as with
    * `pthread_cond_wait()`; the guard holds it throughout from the caller's point of view. Waiting with a
    * guard that does not hold its mutex aborts.
    *
    * @param condition the condition variable
    * @param guard the guard holding the mutex that protects the predicate
    * @return the result of `pthread_cond_wait()`
    */
   int cond_wait(pthread_cond_t *condition, ScopedMutex &guard);

   /**
    * @brief Waits on a condition variable with the mutex of a guard, at most for a given time
    *
    * @param condition the condition variable
    * @param guard the guard holding the mutex that protects the predicate
    * @param timeout_sec seconds to wait at most
    * @param timeout_usec additional microseconds to wait at most
    * @return 0 when woken up, `ETIMEDOUT` when the time expired, otherwise the error of
    *         `pthread_cond_timedwait()`
    */
   int cond_timedwait(pthread_cond_t *condition, ScopedMutex &guard, long timeout_sec, long timeout_usec = 0);

#if defined(ENABLE_DEBUG_CHECKS)
   /**
    * @brief Number of mutexes the calling thread holds through `sge_mutex_lock()` and `ScopedMutex`
    *
    * Only in builds with ENABLE_DEBUG_CHECKS. Raw `pthread_mutex_lock()` calls are not counted.
    *
    * @return the number of mutexes the calling thread holds
    */
   int mutexes_held();
#endif

} // namespace ocs::uti
