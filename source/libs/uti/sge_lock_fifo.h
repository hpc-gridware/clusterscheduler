#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2023-2024,2026 HPC-Gridware GmbH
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
 * @brief A reader/writer lock that serves waiters in arrival order
 */

#include <pthread.h>

#include <cinttypes>

#include "uti/sge_lock.h"

/// One thread waiting in the queue of a @ref sge_fifo_rw_lock_t
struct sge_fifo_elem_t {
   bool is_reader; ///< is the waiting thread a reader or writer
   bool is_signaled; ///< has this thread already been signaled
   pthread_cond_t cond; ///< condition to wake up a waiting thread
};

/**
 * @brief A reader/writer lock that hands the lock out in arrival order
 *
 * Unlike `pthread_rwlock_t`, waiters are queued, so a steady stream of readers
 * cannot starve a waiting writer. Threads that have to queue while the queue is
 * full wait on sge_fifo_rw_lock_t::cond instead and take a position as one frees up.
 *
 * The queue is a ring of `size` positions; the occupied ones are exactly
 * `[head, head + queued)`. A release hands the lock to the thread at `head` or,
 * if that is a reader, to all readers that follow each other from `head` on: a
 * batch of `batch_count` positions. The positions of a batch stay occupied until
 * its last member is awake; only then does `head` move behind the batch.
 */
struct sge_fifo_rw_lock_t {
   pthread_mutex_t mutex; ///< mutex to guard this structure
   pthread_cond_t cond; ///< condition to wake up a waiting thread which got no position in the queue of waiting threads
   sge_fifo_elem_t *array; ///< fifo array where information about waiting threads is stored.
   int head; ///< position of the first occupied queue position (the oldest waiting or signaled thread)
   int tail; ///< position in the array where the next thread will be placed which has to wait
   int size; ///< maximum array size
   int queued; ///< number of occupied queue positions, including those of signaled threads not awake yet
   int batch_count; ///< number of positions from head on that were signaled together; 0 if no batch is pending
   int reader_active; ///< number of reader threads currently active
   int reader_waiting; ///< number of reader threads in the queue, including signaled ones not awake yet
   int writer_active; ///< number of writer threads currently active (maximum is 1)
   int writer_waiting; ///< number of writer threads in the queue, including a signaled one not awake yet
   int waiting; ///< number of threads which do neither get a lock nor get a free position in the array
   int signaled; ///< number of signaled threads of the pending batch which are not awake yet
};

/// Largest thread count of any OCS component (e.g. qmaster); sizes the waiting queue
constexpr int MAX_TOTAL_COMPONENT_THREADS = 512;

bool
sge_fifo_lock_init(sge_fifo_rw_lock_t *lock);

bool
sge_fifo_lock(sge_fifo_rw_lock_t *lock, bool is_reader);

bool
sge_fifo_try_lock(sge_fifo_rw_lock_t *lock, bool is_reader);

bool
sge_fifo_ulock(sge_fifo_rw_lock_t *lock, bool is_reader);

/// Snapshot of the counters of a @ref sge_fifo_rw_lock_t, see sge_fifo_get_details()
struct sge_fifo_details_t {
   int reader_active;  ///< threads holding a read lock
   int reader_waiting; ///< readers in the queue, including signaled ones not awake yet
   int writer_active;  ///< threads holding the write lock (0 or 1)
   int writer_waiting; ///< writers in the queue, including a signaled one not awake yet
   int waiting;        ///< threads waiting for a free queue position
   int signaled;       ///< signaled threads of the pending batch not awake yet
   int queued;         ///< occupied queue positions
   int batch_count;    ///< size of the pending batch, 0 if none
};

void
sge_fifo_get_details(sge_fifo_rw_lock_t *lock, sge_fifo_details_t *details);

/**
 * @brief Log how long one lock has been held and waited for
 *
 * @param aType which lock to report on
 */
void
sge_debug_time(sge_locktype_t aType);
