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

#include <sys/time.h>

#include <cstdlib>
#include <utility>

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_TerminationManager.h"
#include "uti/ocs_cond.h"
#include "uti/sge_log.h"
#include "uti/sge_monitor.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"

namespace {

   /// name shown for a mutex guard created without a name
   constexpr const char *UNNAMED_MUTEX = "(unnamed)";

   /**
    * @brief Takes a qmaster lock and books the waiting time in the monitor, as `MONITOR_WAIT_TIME` does
    *
    * @param type the lock
    * @param mode the mode
    * @param func full signature of the calling function, for the lock trace
    * @param monitor monitor of the calling thread, or nullptr to book nothing
    */
   void
   lock_and_book(const sge_locktype_t type, const sge_lockmode_t mode, const char *func, monitoring_s *monitor) {
      if (monitor != nullptr && monitor->monitor_time > 0) {
         timeval before{};
         timeval after{};
         gettimeofday(&before, nullptr);
         sge_lock(type, mode, func, sge_locker_id());
         gettimeofday(&after, nullptr);
         double time = after.tv_usec - before.tv_usec;
         time = after.tv_sec - before.tv_sec + (time / 1000000);
         monitor->wait += time;
      } else {
         sge_lock(type, mode, func, sge_locker_id());
      }
   }

   /**
    * @brief Aborts on a guard used against its state, e.g. a lock() while it already holds the lock
    *
    * @param what what went wrong
    * @param name the lock or mutex
    * @param func full signature of the function that created the guard
    */
   [[noreturn]] void
   guard_misuse(const char *what, const char *name, const char *func) {
      CRITICAL("%s: %s, guard created in %s", what, name, func);
      ocs::TerminationManager::trigger_abort();
      std::abort();
   }

   /**
    * @brief Name of a qmaster lock for messages
    *
    * @param type the lock
    * @return its name
    */
   const char *
   lock_name(const sge_locktype_t type) {
      switch (type) {
         case LOCK_GLOBAL:
            return "global";
         case LOCK_SCHEDULER:
            return "scheduler";
         case LOCK_LISTENER:
            return "listener";
         case LOCK_READER:
            return "reader";
         case LOCK_MASTER_CONF:
            return "master_conf_lock";
         default:
            return "unknown";
      }
   }

} // namespace

namespace ocs::uti {

   ScopedLock::ScopedLock(const sge_locktype_t type, const sge_lockmode_t mode, monitoring_s *monitor,
                          const std::source_location &where)
      : type_(type), mode_(mode), func_(where.function_name()), owns_(false) {
      lock_and_book(type_, mode_, func_, monitor);
      owns_ = true;
   }

   ScopedLock::ScopedLock(const sge_locktype_t type, const sge_lockmode_t mode, const bool do_lock,
                          monitoring_s *monitor, const std::source_location &where)
      : type_(type), mode_(mode), func_(where.function_name()), owns_(false) {
      if (do_lock) {
         lock_and_book(type_, mode_, func_, monitor);
         owns_ = true;
      }
   }

   ScopedLock::ScopedLock(const sge_locktype_t type, const sge_lockmode_t mode, [[maybe_unused]] TryToLock tag,
                          const std::source_location &where)
      : type_(type), mode_(mode), func_(where.function_name()),
        owns_(sge_try_lock(type, mode, func_, sge_locker_id())) {
   }

   ScopedLock::~ScopedLock() noexcept {
      if (owns_) {
         sge_unlock(type_, mode_, func_, sge_locker_id());
      }
   }

   ScopedLock::ScopedLock(ScopedLock &&other) noexcept
      : type_(other.type_), mode_(other.mode_), func_(other.func_), owns_(std::exchange(other.owns_, false)) {
   }

   ScopedLock &
   ScopedLock::operator=(ScopedLock &&other) noexcept {
      if (this != &other) {
         if (owns_) {
            sge_unlock(type_, mode_, func_, sge_locker_id());
         }
         type_ = other.type_;
         mode_ = other.mode_;
         func_ = other.func_;
         owns_ = std::exchange(other.owns_, false);
      }
      return *this;
   }

   void
   ScopedLock::lock(monitoring_s *monitor) {
      if (owns_) {
         guard_misuse("lock() on a guard that already holds the lock", lock_name(type_), func_);
      }
      lock_and_book(type_, mode_, func_, monitor);
      owns_ = true;
   }

   void
   ScopedLock::unlock() {
      if (!owns_) {
         guard_misuse("unlock() on a guard that does not hold the lock", lock_name(type_), func_);
      }
      sge_unlock(type_, mode_, func_, sge_locker_id());
      owns_ = false;
   }

   bool
   ScopedLock::release() noexcept {
      return std::exchange(owns_, false);
   }

   ScopedUnlock::ScopedUnlock(const sge_locktype_t type, const sge_lockmode_t mode, monitoring_s *monitor,
                              const std::source_location &where)
      : type_(type), mode_(mode), func_(where.function_name()), monitor_(monitor), released_(false) {
#if defined(ENABLE_DEBUG_CHECKS)
      if (!ocs_lock_is_held(type_)) {
         guard_misuse("ScopedUnlock of a lock the calling thread does not hold", lock_name(type_), func_);
      }
#endif
      sge_unlock(type_, mode_, func_, sge_locker_id());
      released_ = true;
   }

   ScopedUnlock::~ScopedUnlock() noexcept {
      if (released_) {
         lock_and_book(type_, mode_, func_, monitor_);
      }
   }

   void
   ScopedUnlock::relock() {
      if (!released_) {
         guard_misuse("relock() on a guard that has already taken the lock back", lock_name(type_), func_);
      }
      lock_and_book(type_, mode_, func_, monitor_);
      released_ = false;
   }

   ScopedMutex::ScopedMutex(const char *name, pthread_mutex_t *mutex, const std::source_location &where)
      : mutex_(mutex), name_(name != nullptr ? name : UNNAMED_MUTEX), func_(where.function_name()),
        line_(static_cast<int>(where.line())), owns_(false) {
      sge_mutex_lock(name_, func_, line_, mutex_);
      owns_ = true;
   }

   ScopedMutex::ScopedMutex(const char *name, pthread_mutex_t *mutex, const bool do_lock,
                            const std::source_location &where)
      : mutex_(mutex), name_(name != nullptr ? name : UNNAMED_MUTEX), func_(where.function_name()),
        line_(static_cast<int>(where.line())), owns_(false) {
      if (do_lock) {
         sge_mutex_lock(name_, func_, line_, mutex_);
         owns_ = true;
      }
   }

   ScopedMutex::~ScopedMutex() noexcept {
      if (owns_) {
         sge_mutex_unlock(name_, func_, line_, mutex_);
      }
   }

   ScopedMutex::ScopedMutex(ScopedMutex &&other) noexcept
      : mutex_(other.mutex_), name_(other.name_), func_(other.func_), line_(other.line_),
        owns_(std::exchange(other.owns_, false)) {
   }

   ScopedMutex &
   ScopedMutex::operator=(ScopedMutex &&other) noexcept {
      if (this != &other) {
         if (owns_) {
            sge_mutex_unlock(name_, func_, line_, mutex_);
         }
         mutex_ = other.mutex_;
         name_ = other.name_;
         func_ = other.func_;
         line_ = other.line_;
         owns_ = std::exchange(other.owns_, false);
      }
      return *this;
   }

   void
   ScopedMutex::lock() {
      if (owns_) {
         guard_misuse("lock() on a guard that already holds the mutex", name_, func_);
      }
      sge_mutex_lock(name_, func_, line_, mutex_);
      owns_ = true;
   }

   void
   ScopedMutex::unlock() {
      if (!owns_) {
         guard_misuse("unlock() on a guard that does not hold the mutex", name_, func_);
      }
      sge_mutex_unlock(name_, func_, line_, mutex_);
      owns_ = false;
   }

   bool
   ScopedMutex::release() noexcept {
      return std::exchange(owns_, false);
   }

   int
   cond_wait(pthread_cond_t *condition, ScopedMutex &guard) {
      if (!guard.owns_lock()) {
         guard_misuse("cond_wait() with a guard that does not hold its mutex", "condition", "cond_wait");
      }
      return pthread_cond_wait(condition, guard.native_handle());
   }

   int
   cond_timedwait(pthread_cond_t *condition, ScopedMutex &guard, const long timeout_sec, const long timeout_usec) {
      if (!guard.owns_lock()) {
         guard_misuse("cond_timedwait() with a guard that does not hold its mutex", "condition", "cond_timedwait");
      }
      return condition_timedwait(condition, guard.native_handle(), timeout_sec, timeout_usec);
   }

} // namespace ocs::uti
