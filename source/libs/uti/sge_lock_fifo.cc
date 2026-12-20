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
 *   Copyright: 2003 by Sun Microsystems, Inc.
 * 
 *   All Rights Reserved.
 * 
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Implementation of the FIFO reader/writer lock
 *
 * The algorithm is model-checked by the testsuite check module_tests/module_test_fifo_lock_model, which
 * explores every interleaving of a few threads. Its model describes the algorithm, not this code: a
 * change of the algorithm here needs the same change in the variant 'final' of that model.
 */

#include <pthread.h>

#if defined(ENABLE_DEBUG_CHECKS)
#include <cassert>
#endif

#include "uti/sge_lock_fifo.h"

#include "ocs_cond.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_Alloc.h"

static constexpr int FIFO_LOCK_QUEUE_LENGTH = MAX_TOTAL_COMPONENT_THREADS;

namespace {
   /**
    * @brief Disables the cancellation of the calling thread for its lifetime
    *
    * The waits in sge_fifo_lock_internal() are cancellation points. A thread cancelled in one of
    * them would end holding the mutex of the lock, and as a signaled member of a batch it would leave
    * `signaled` above zero; either way the lock would hang for every other thread. The qmaster threads
    * have cancellation disabled outside of their cancellation points anyway; this guard makes the lock
    * safe for any thread. A pending cancel request takes effect at the next cancellation point after
    * the old state was restored.
    */
   class FifoCancelDisabler {
      int old_state_{PTHREAD_CANCEL_DISABLE}; ///< the cancel state before the guard

   public:
      /** @brief Disables the cancellation of the calling thread and remembers the old state */
      FifoCancelDisabler() {
         pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &old_state_);
      }

      /** @brief Restores the cancel state found by the constructor */
      ~FifoCancelDisabler() {
         pthread_setcancelstate(old_state_, nullptr);
      }

      FifoCancelDisabler(const FifoCancelDisabler &) = delete;
      FifoCancelDisabler &operator=(const FifoCancelDisabler &) = delete;
   };
}

/**
 * @brief Checks the invariants of a FIFO lock (Debug builds only)
 *
 * Called at the end of every mutex hold that releases the mutex with pthread_mutex_unlock(). An
 * unbalanced unlock, for example, drives a counter negative or lets a writer hold the lock together
 * with readers; that aborts a Debug build here instead of corrupting data silently. Without
 * `ENABLE_DEBUG_CHECKS` the function does nothing.
 *
 * - the occupied queue positions are exactly `[head, head + queued)`
 * - a pending batch: `signaled == 0` exactly when `batch_count == 0`, and `signaled <= batch_count <= queued`
 * - the threads still in the queue are the occupied positions minus the batch members already awake
 * - at most one writer, and an active writer excludes readers and a pending batch
 *
 * @param lock FIFO lock object; the caller holds its mutex
 * @return nothing
 */
static void
sge_fifo_check_invariants([[maybe_unused]] const sge_fifo_rw_lock_t *lock) {
#if defined(ENABLE_DEBUG_CHECKS)
   assert(lock->queued >= 0 && lock->queued <= lock->size);
   assert(lock->tail == (lock->head + lock->queued) % lock->size);
   assert((lock->signaled == 0) == (lock->batch_count == 0));
   assert(lock->signaled >= 0 && lock->signaled <= lock->batch_count && lock->batch_count <= lock->queued);
   assert(lock->reader_waiting >= 0 && lock->writer_waiting >= 0 && lock->waiting >= 0);
   assert(lock->reader_waiting + lock->writer_waiting == lock->queued - (lock->batch_count - lock->signaled));
   assert(lock->reader_active >= 0);
   assert(lock->writer_active == 0 || lock->writer_active == 1);
   assert(lock->writer_active == 0 || (lock->reader_active == 0 && lock->signaled == 0));
#endif
}

/**
 * @brief Initializes a FIFO read/write lock
 *
 * Allocates the queue of FIFO_LOCK_QUEUE_LENGTH positions with one condition each and, if every
 * condition could be initialized, sets all counters to zero.
 *
 * @param lock FIFO lock object
 * @return true on success, false if the mutex or a condition could not be initialized
 */
bool
sge_fifo_lock_init(sge_fifo_rw_lock_t *lock) {
   bool ret = true;
   int lret = pthread_mutex_init(&(lock->mutex), nullptr);
   if (lret == 0) {
      lock->array = ocs::uti::c_alloc<sge_fifo_elem_t>(FIFO_LOCK_QUEUE_LENGTH);

      int i;

      for (i = 0; i < FIFO_LOCK_QUEUE_LENGTH; i++) {
         lock->array[i].is_reader = false;
         lock->array[i].is_signaled = false;
         lret = ocs::uti::condition_initialize(&(lock->array[i].cond));
         if (lret != 0) {
            ret = false;
            break;
         }
      }
      if (lret == 0) {
         lret = ocs::uti::condition_initialize(&(lock->cond));
         if (lret == 0) {
            lock->head = 0;
            lock->tail = 0;
            lock->size = FIFO_LOCK_QUEUE_LENGTH;
            lock->queued = 0;
            lock->batch_count = 0;
            lock->reader_active = 0;
            lock->reader_waiting = 0;
            lock->writer_active = 0;
            lock->writer_waiting = 0;
            lock->waiting = 0;
            lock->signaled = 0;
         } else {
            ret = false;
         }
      } else {
         // has already been handled in the for loop above
      }
   } else {
      ret = false;
   }
   return ret;
}

/**
 * @brief Decides whether a thread asking for the lock has to wait in the queue
 *
 * A reader waits only for writers, active or queued. A signaled writer stays counted in
 * writer_waiting until it becomes writer_active in the same mutex hold, so a reader can never pass
 * it. Readers of a batch that is still waking up do not hold a new reader back: no writer is
 * between them.
 *
 * A writer waits for every holder and for every signaled thread that is not awake yet. It need not
 * look at the queue itself: while threads are queued, someone holds the lock or a batch is pending.
 *
 * @param lock FIFO lock object; the caller holds its mutex
 * @param is_reader true for a read lock
 * @return true if the thread has to queue, false if it gets the lock at once
 */
static bool
sge_fifo_must_queue(const sge_fifo_rw_lock_t *lock, const bool is_reader) {
   if (is_reader) {
      return lock->writer_active + lock->writer_waiting > 0;
   }
   return lock->writer_active + lock->reader_active + lock->signaled > 0;
}

/**
 * @brief Acquires a read or write lock, waiting in arrival order if it is not free
 *
 * A thread that has to wait takes the position at the tail of the queue and sleeps on the
 * condition of that position until sge_fifo_ulock() marks it signaled. If the queue is full it first
 * waits on sge_fifo_rw_lock_t::cond for a free position; a thread that does not have to wait gets
 * the lock even then.
 *
 * Every woken thread clears only its own position. The last member of a batch moves `head` behind
 * the batch and frees its positions; before that the positions stay occupied, so a new waiter can
 * never take the position of a signaled thread that is not awake yet.
 *
 * Cancellation of the calling thread is disabled while it is in here, see FifoCancelDisabler.
 *
 * A thread may hold several read locks at once and has to release each of them. A thread that
 * holds a read lock and asks for another one while a writer waits deadlocks, as before.
 *
 * The lock has to be initialized with sge_fifo_lock_init() first.
 *
 * @param lock FIFO lock object
 * @param is_reader true for a read lock, false for the write lock
 * @return true if the lock was acquired, false if the mutex of the lock could not be taken (the lock is not
 *         acquired then) or not released (the lock is acquired nevertheless)
 */
static bool
sge_fifo_lock_internal(sge_fifo_rw_lock_t *lock, const bool is_reader) {
   const FifoCancelDisabler no_cancel;
   if (pthread_mutex_lock(&lock->mutex) != 0) {
      return false;
   }

   bool must_queue = sge_fifo_must_queue(lock, is_reader);
   while (must_queue && lock->queued == lock->size) {
      lock->waiting++;
      pthread_cond_wait(&lock->cond, &lock->mutex);
      lock->waiting--;
      must_queue = sge_fifo_must_queue(lock, is_reader);
   }

   if (must_queue) {
      const int index = lock->tail;
      lock->tail = (lock->tail + 1) % lock->size;
      lock->queued++;
      lock->array[index].is_reader = is_reader;
      lock->array[index].is_signaled = false;
      if (is_reader) {
         lock->reader_waiting++;
      } else {
         lock->writer_waiting++;
      }

      // the flag decides, not the wake-up: a spurious or late wake-up finds it unset and waits again
      while (!lock->array[index].is_signaled) {
         pthread_cond_wait(&lock->array[index].cond, &lock->mutex);
      }

      if (is_reader) {
         lock->reader_waiting--;
      } else {
         lock->writer_waiting--;
      }
      lock->array[index].is_reader = false;
      lock->array[index].is_signaled = false;
      lock->signaled--;

      // the last member of the batch frees the positions of the whole batch
      if (lock->signaled == 0) {
         lock->head = (lock->head + lock->batch_count) % lock->size;
         lock->queued -= lock->batch_count;
         lock->batch_count = 0;
         if (lock->waiting > 0) {
            pthread_cond_broadcast(&lock->cond);
         }
      }
   }

   if (is_reader) {
      lock->reader_active++;
   } else {
      lock->writer_active++;
   }

   sge_fifo_check_invariants(lock);
   return pthread_mutex_unlock(&lock->mutex) == 0;
}

/**
 * @brief Blocks the calling thread till it gets the requested lock
 *
 * See sge_fifo_lock_internal() for the order in which waiting threads get the lock.
 *
 * @param lock FIFO lock object
 * @param is_reader true for a read lock, false for the write lock
 * @return true if the lock was acquired
 */
bool
sge_fifo_lock(sge_fifo_rw_lock_t *lock, bool is_reader) {
   return sge_fifo_lock_internal(lock, is_reader);
}

/**
 * @brief Acquires the lock only if that is possible without waiting
 *
 * Takes the lock under the same condition under which sge_fifo_lock() would not queue, and never
 * takes a queue position.
 *
 * @param lock FIFO lock object
 * @param is_reader true for a read lock, false for the write lock
 * @return true if the lock was acquired, false if it is not free now or the mutex of the lock could not be
 *         taken; also false if the mutex could not be released after the lock was acquired
 */
bool
sge_fifo_try_lock(sge_fifo_rw_lock_t *lock, bool is_reader) {
   if (pthread_mutex_lock(&lock->mutex) != 0) {
      return false;
   }
   bool ret = false;
   if (!sge_fifo_must_queue(lock, is_reader)) {
      if (is_reader) {
         lock->reader_active++;
      } else {
         lock->writer_active++;
      }
      ret = true;
   }
   sge_fifo_check_invariants(lock);
   if (pthread_mutex_unlock(&lock->mutex) != 0) {
      ret = false;
   }
   return ret;
}

/**
 * @brief Releases a read or write lock and hands it to the next waiters
 *
 * If the lock becomes free and threads are queued, the thread at `head` is signaled; if it is a
 * reader, all readers that follow it up to the first writer are signaled with it, as one batch. The
 * positions are chosen and marked under the mutex; the condition variables are signaled after the
 * mutex has been released, so a woken thread does not run into the still held mutex. A late signal
 * can only cause a spurious wake-up: the woken thread checks its flag.
 *
 * @param lock FIFO lock object
 * @param is_reader true for a read lock, false for the write lock
 * @return true on success, false if the mutex of the lock could not be taken or released
 */
bool
sge_fifo_ulock(sge_fifo_rw_lock_t *lock, bool is_reader) {
   if (pthread_mutex_lock(&lock->mutex) != 0) {
      return false;
   }

   if (is_reader) {
      lock->reader_active--;
   } else {
      lock->writer_active--;
   }

   // with no batch pending all queued positions belong to waiting, not yet signaled threads
   const int first = lock->head;
   int count = 0;
   if (lock->reader_active + lock->writer_active + lock->signaled == 0 && lock->queued > 0) {
      if (!lock->array[first].is_reader) {
         count = 1;
      } else {
         int index = first;
         while (count < lock->queued && lock->array[index].is_reader) {
            count++;
            index = (index + 1) % lock->size;
         }
      }
      for (int i = 0; i < count; i++) {
         lock->array[(first + i) % lock->size].is_signaled = true;
      }
      lock->signaled = count;
      lock->batch_count = count;
   }

   sge_fifo_check_invariants(lock);
   const bool ret = pthread_mutex_unlock(&lock->mutex) == 0;

   // signal even if the unlock failed, or the signaled threads would never wake up
   for (int i = 0; i < count; i++) {
      pthread_cond_signal(&lock->array[(first + i) % lock->size].cond);
   }
   return ret;
}

/**
 * @brief Copies the counters of a FIFO lock
 *
 * Meant for tests and diagnosis. The values are a consistent snapshot taken under the mutex of the
 * lock; they may be outdated as soon as the function returns. If the mutex cannot be taken,
 * @p details is left unchanged.
 *
 * @param lock FIFO lock object
 * @param details receives the counters
 * @return nothing
 */
void
sge_fifo_get_details(sge_fifo_rw_lock_t *lock, sge_fifo_details_t *details) {
   if (pthread_mutex_lock(&lock->mutex) == 0) {
      details->reader_active = lock->reader_active;
      details->reader_waiting = lock->reader_waiting;
      details->writer_active = lock->writer_active;
      details->writer_waiting = lock->writer_waiting;
      details->waiting = lock->waiting;
      details->signaled = lock->signaled;
      details->queued = lock->queued;
      details->batch_count = lock->batch_count;
      pthread_mutex_unlock(&lock->mutex);
   }
}
