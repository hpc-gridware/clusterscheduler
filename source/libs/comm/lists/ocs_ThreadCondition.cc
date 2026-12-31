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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The condition of the commlib thread layer (CS-3760)
 */

#include <algorithm>
#include <cerrno>
#include <chrono>

#include <pthread.h>

#include "uti/ocs_cond.h"
#include "uti/sge_rmon_macros.h"

#include "comm/lists/ocs_Errors.h"
#include "comm/lists/ocs_ThreadCondition.h"

/** @def CL_DO_THREAD_DEBUG
 * @brief Log every wait and clear of every condition
 *
 * Off by default, as in ocs_Thread.cc; the traffic it produces is only useful when chasing a thread that will not
 * wake up.
 */
#define CL_DO_THREAD_DEBUG 0

/** @brief Cancellation cleanup handler that releases the mutex of a condition wait
 *
 * A thread cancelled inside pthread_cond_wait() or pthread_cond_timedwait() holds the mutex again when its
 * cleanup handlers run (POSIX), so the handler releases it.
 *
 * @param mutex the mutex of the condition, a `pthread_mutex_t *`
 * @return nothing
 */
void
ocs::comm::ThreadCondition::unlock_mutex(void *mutex) {
   pthread_mutex_unlock(static_cast<pthread_mutex_t *>(mutex));
}

/** @brief Allocate a condition variable with its mutex and counter
 * @param condition receives the new condition; must point at an empty Ptr
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS without a target or for a target that already holds a
 *         condition, #CL_RETVAL_MUTEX_ERROR or #CL_RETVAL_CONDITION_ERROR when a primitive cannot be initialised
 */
int
ocs::comm::ThreadCondition::create(Ptr *condition) {
   if (condition == nullptr) {
      /* no condition pointer pointer */
      return CL_RETVAL_PARAMS;
   }
   if (*condition != nullptr) {
      /* pointer pointer is already initialized (not free) */
      return CL_RETVAL_PARAMS;
   }

   // both counters start at zero; out of memory terminates the process (CS-3105)
   // held raw until both primitives are initialised: the deleter of a Ptr would destroy uninitialised ones
   auto *new_condition = new ThreadCondition();

   // mutex and condition variable are members of the condition (CS-976)
   if (pthread_mutex_init(&new_condition->mutex_, nullptr) != 0) {
      delete new_condition;
      return CL_RETVAL_MUTEX_ERROR;
   }

   if (ocs::uti::condition_initialize(&new_condition->cond_) != 0) {
      pthread_mutex_destroy(&new_condition->mutex_);
      delete new_condition;
      return CL_RETVAL_CONDITION_ERROR;
   }

   condition->reset(new_condition);
   return CL_RETVAL_OK;
}

/** @brief Destroy the mutex and the condition variable of the condition
 *
 * The mutex first; a mutex that is still in use stops it before the condition variable is touched. A mutex
 * destroyed by an earlier call that failed on the condition variable is not destroyed again.
 *
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_MUTEX_CLEANUP_ERROR or #CL_RETVAL_CONDITION_CLEANUP_ERROR when the
 *         mutex or the condition variable is still in use (EBUSY)
 */
int
ocs::comm::ThreadCondition::release_primitives() {
   // a second call after the condition variable was busy must not destroy the mutex again
   if (!mutex_released_) {
      if (pthread_mutex_destroy(&mutex_) == EBUSY) {
         return CL_RETVAL_MUTEX_CLEANUP_ERROR;
      }
      mutex_released_ = true;
   }
   if (pthread_cond_destroy(&cond_) == EBUSY) {
      return CL_RETVAL_CONDITION_CLEANUP_ERROR;
   }
   return CL_RETVAL_OK;
}

/** @brief Free a condition and leave its Ptr empty
 *
 * A condition whose mutex or condition variable is still in use is not freed and stays in the Ptr.
 *
 * @param condition the condition to free
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS without a target or for an empty one,
 *         #CL_RETVAL_MUTEX_CLEANUP_ERROR or #CL_RETVAL_CONDITION_CLEANUP_ERROR for a condition still in use
 */
int
ocs::comm::ThreadCondition::destroy(Ptr *condition) {
   if (condition == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*condition == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   const int ret_val = (*condition)->release_primitives();
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   // the primitives are gone: freed directly, the deleter of the Ptr would destroy them a second time
   delete condition->release();
   return CL_RETVAL_OK;
}

/** @brief Release and free a condition, keep it when its mutex or condition variable is still in use
 * @param condition the condition, never nullptr
 * @return nothing
 */
void
ocs::comm::ThreadCondition::Deleter::operator()(ThreadCondition *condition) const {
   // a condition still in use is kept (leaked) rather than freed under a thread that may still use it
   if (condition->release_primitives() == CL_RETVAL_OK) {
      delete condition;
   }
}

/** @brief Sleep on the condition until it is triggered or the time runs out
 *
 * Returns at once when triggers are already pending, so a wake-up that
 * arrives before the wait is not lost. Otherwise it returns when a trigger
 * arrives (consuming it) or a broadcast is sent (consuming a trigger if one
 * is left), so a broadcast wakes every waiter. A wake-up without either - a
 * spurious one, or a signal from elsewhere - waits again for the rest of the
 * time; before CS-3262 it was reported as a trigger.
 *
 * The wait is a cancellation point for a thread that has cancellation enabled, an application thread for
 * example; commlib threads have it disabled outside of Thread::test_cancel(). A cleanup handler releases
 * the mutex of the condition when the thread is cancelled in the wait, so that the mutex is not left locked by a
 * thread that no longer exists.
 *
 * @param sec seconds to wait at most; values above about 100 years are taken as 100 years
 * @param micro_sec microseconds to add to that; @p sec and @p micro_sec both <= 0 wait without a time limit
 * @return #CL_RETVAL_OK when triggered, #CL_RETVAL_CONDITION_WAIT_TIMEOUT
 *         when the time ran out, else a `CL_RETVAL_*` code
 */
int
ocs::comm::ThreadCondition::wait(long sec, long micro_sec) {
   int ret_val = CL_RETVAL_OK;

   /* lock condition mutex: raw, the cond wait below needs it, a lock failure is a return code, and on a
    * cancellation in the wait the cleanup handler releases it, which a guard would do a second time */
   if (pthread_mutex_lock(&mutex_) != 0) { // OCS_RAW_LOCK: cond wait with cancel cleanup
      return CL_RETVAL_MUTEX_LOCK_ERROR;
   }
   // push and pop open and close one block: no return in between, and the guard below ends at the pop;
   // the pop argument is declared before the push, on FreeBSD the pop macro closes the block before reading it
   constexpr int execute_cleanup = 0;
   pthread_cleanup_push(unlock_mutex, &mutex_);

   // the counters are guarded by the condition mutex, which the wait releases and takes again
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "Trigger count: %d", (int)trigger_count_);
#endif

   // sec and micro_sec <= 0 wait without a time limit
   const bool timed = sec > 0 || micro_sec > 0;
   // a limit far beyond any real wait keeps the deadline inside the range of the clock
   constexpr long MAX_WAIT_SEC = 100L * 365 * 24 * 3600;
   const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(std::min(sec, MAX_WAIT_SEC)) +
                         std::chrono::microseconds(std::min(micro_sec, MAX_WAIT_SEC));
   const unsigned long broadcasts_at_start = broadcast_count_;
   while (ret_val == CL_RETVAL_OK && trigger_count_ == 0 && broadcast_count_ == broadcasts_at_start) {
      int retcode = 0;
      if (!timed) {
         retcode = pthread_cond_wait(&cond_, &mutex_);
      } else {
         const auto remaining = std::chrono::duration_cast<std::chrono::microseconds>(
                 deadline - std::chrono::steady_clock::now()).count();
         retcode = remaining <= 0 ? ETIMEDOUT
                                  : ocs::uti::condition_timedwait(&cond_, &mutex_, remaining / 1000000,
                                                                  remaining % 1000000);
      }
      if (retcode == ETIMEDOUT) {
         ret_val = CL_RETVAL_CONDITION_WAIT_TIMEOUT;
      } else if (retcode != 0) {
         ret_val = CL_RETVAL_CONDITION_ERROR;
         trigger_count_ = 0;
      }
   }

   // triggered, before or during the wait, or woken by a broadcast: the wake-up uses up one pending trigger
   if (ret_val == CL_RETVAL_OK && trigger_count_ > 0) {
      trigger_count_ = trigger_count_ - 1;
   }

   pthread_cleanup_pop(execute_cleanup);

   /* unlock condition mutex */
   if (pthread_mutex_unlock(&mutex_) != 0) {
      if (ret_val == CL_RETVAL_OK) {
         ret_val = CL_RETVAL_MUTEX_UNLOCK_ERROR;
      }
   }

   return ret_val;
}

/** @brief Throw away the pending triggers of the condition
 *
 * Takes the condition mutex, which guards the trigger count, so that a waiter between its check of the count and
 * its wait cannot lose a trigger to the clear.
 *
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_MUTEX_LOCK_ERROR or #CL_RETVAL_MUTEX_UNLOCK_ERROR
 */
int
ocs::comm::ThreadCondition::clear() {
   /* clear trigger count; raw, lock and unlock failures are return codes */
   if (pthread_mutex_lock(&mutex_) == 0) { // OCS_RAW_LOCK: failures are return codes
      trigger_count_ = 0;
#if CL_DO_THREAD_DEBUG
      DPRINTF_LAYER(COMMT_LAYER, "cleared trigger count");
#endif
      if (pthread_mutex_unlock(&mutex_) != 0) {
         DPRINTF_LAYER(COMMT_LAYER, "could not unlock thread_mutex_lock");
         return CL_RETVAL_MUTEX_UNLOCK_ERROR;
      }
   } else {
      DPRINTF_LAYER(COMMT_LAYER, "could not lock thread_mutex_lock");
      return CL_RETVAL_MUTEX_LOCK_ERROR;
   }
   return CL_RETVAL_OK;
}

/** @brief Wake a thread sleeping on the condition
 * @param broadcast wake every waiter rather than one
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::ThreadCondition::trigger(const bool broadcast) {
   int ret_val = CL_RETVAL_OK;

   /* first lock condition mutex: raw, lock and unlock failures are return codes */
   if (pthread_mutex_lock(&mutex_) != 0) { // OCS_RAW_LOCK: failures are return codes
      return CL_RETVAL_MUTEX_LOCK_ERROR;
   }

   /* increase trigger count, guarded by the condition mutex held here */
   trigger_count_ = trigger_count_ + 1;
   if (broadcast) {
      broadcast_count_ = broadcast_count_ + 1;
   }

   if (broadcast) {
      /* signal condition with broadcast */
      if (pthread_cond_broadcast(&cond_) != 0) {
         ret_val = CL_RETVAL_CONDITION_SIGNAL_ERROR;
      }
   } else {
      /* signal condition with signal */
      if (pthread_cond_signal(&cond_) != 0) {
         ret_val = CL_RETVAL_CONDITION_SIGNAL_ERROR;
      }
   }

   /* unlock condition mutex */
   if (pthread_mutex_unlock(&mutex_) != 0) {
      if (ret_val == CL_RETVAL_OK) {
         ret_val = CL_RETVAL_MUTEX_UNLOCK_ERROR;
      }
   }
   return ret_val;
}
