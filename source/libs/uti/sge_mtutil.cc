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
 *  Portions of this software are Copyright (c) 2023-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Mutex and condition variable helpers with logging
 */

#include <cstdlib>
#include <pthread.h>
#include <cstring>
#include <sys/time.h>

#include <atomic>

/* do not compile in monitoring code */
#ifndef NO_SGE_COMPILE_DEBUG
#define NO_SGE_COMPILE_DEBUG
#endif

#include "uti/msg_utilib.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_TerminationManager.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_strerror.h"

/* enable or disable lock printing*/
/* #define PRINT_LOCK */

#if defined(ENABLE_DEBUG_CHECKS)
/// how many mutexes the bookkeeping of one thread can identify; more are counted but not identified
static constexpr int MUTEXES_HELD_MAX = 64;

/// the mutexes the calling thread holds through sge_mutex_lock(), most recent last; a plain array, so that
/// nothing is destroyed at thread or process exit before the last sge_mutex_lock() call there
static thread_local pthread_mutex_t *mutexes_held_by_thread[MUTEXES_HELD_MAX];

/// number of valid entries in mutexes_held_by_thread
static thread_local int mutexes_held_identified = 0;

/// number of mutexes the calling thread holds through sge_mutex_lock() beyond the identified ones
static thread_local int mutexes_held_unidentified = 0;

/// how many unlocks of a mutex the calling thread did not hold are still reported, per process
static std::atomic<int> foreign_unlock_reports{20};

/**
 * @brief Books a mutex the calling thread has just locked
 *
 * @param mutex the mutex
 */
static void
mutex_held_book_lock(pthread_mutex_t *mutex) {
   if (mutexes_held_identified < MUTEXES_HELD_MAX) {
      mutexes_held_by_thread[mutexes_held_identified++] = mutex;
   } else {
      mutexes_held_unidentified++;
   }
}

/**
 * @brief Books a mutex the calling thread is about to unlock, and reports an unlock by a non-owner
 *
 * Unlocking a default pthread mutex the thread does not hold is undefined behaviour. As long as raw
 * pthread_mutex_lock() calls and sge_mutex_*() calls are mixed, a mutex taken raw and released here looks
 * the same, so a mismatch is only logged as CRITICAL (the first 20 per process) instead of aborting. The
 * other mix, sge_mutex_lock() and a raw pthread_mutex_unlock(), leaves the entry booked: mutexes_held() then
 * counts it until the thread locks and unlocks that mutex through sge_mutex_*() again.
 *
 * @param mutex_name name of the mutex, for the report
 * @param func the calling function, for the report
 * @param mutex the mutex
 */
static void
mutex_held_book_unlock(const char *mutex_name, const char *func, pthread_mutex_t *mutex) {
   int i = mutexes_held_identified - 1;
   while (i >= 0 && mutexes_held_by_thread[i] != mutex) {
      i--;
   }
   if (i >= 0) {
      for (int j = i; j < mutexes_held_identified - 1; j++) {
         mutexes_held_by_thread[j] = mutexes_held_by_thread[j + 1];
      }
      mutexes_held_identified--;
   } else if (mutexes_held_unidentified > 0) {
      // one of the mutexes beyond the identified ones, its owner cannot be checked
      mutexes_held_unidentified--;
   } else if (foreign_unlock_reports.load(std::memory_order_relaxed) > 0 && foreign_unlock_reports.fetch_sub(1) > 0) {
      CRITICAL("%s unlocks mutex \"%s\" which the calling thread did not lock through sge_mutex_lock()", func,
               mutex_name);
   }
}

namespace ocs::uti {
   int
   mutexes_held() {
      return mutexes_held_identified + mutexes_held_unidentified;
   }
} // namespace ocs::uti

#define MUTEX_HELD_BOOK_LOCK(mutex) mutex_held_book_lock(mutex)
#define MUTEX_HELD_BOOK_UNLOCK(name, func, mutex) mutex_held_book_unlock(name, func, mutex)
#else
#define MUTEX_HELD_BOOK_LOCK(mutex)
#define MUTEX_HELD_BOOK_UNLOCK(name, func, mutex)
#endif

/**
 * @brief Mutex locking wrapper with rmon monitoring
 *
 * Locks the passed mutex. Before and after locking rmon DPRINTF()
 * is used to facilitate tracking of deadlocks that are caused by
 * mutexes.
 *
 * @param mutex_name The name of the mutex.
 * @param func The function where sge_mutex_lock() was called from
 * @param line The line number where sge_mutex_lock() was called from
 * @param mutex The mutex.
 *
 * @note MT-NOTE: sge_mutex_lock() is MT-safe
 *       MT-NOTE:
 *       MT-NOTE: This function is considered being MT-safe, even though is does
 *       MT-NOTE: use 'strerror()'. The error message returned from 'strerror()'
 *       MT-NOTE: is not stored and used imediately.
 *
 * @see #sge_mutex_unlock
 */
#ifdef SGE_LOCK_DEBUG
void sge_mutex_lock(const char *mutex_name, const char *func, int line, pthread_mutex_t *mutex) {
   DENTER(BASIS_LAYER);

   int res = -1;

   DPRINTF("%s line %d: about to lock mutex \"%s\" : " sge_u64 "\n", func, line, mutex_name, sge_get_gmt64());

#ifdef PRINT_LOCK
   {
      struct timeval now;
      gettimeofday(&now, nullptr);
      printf("%ld lock %lu:%lus %s\n", (long int) pthread_self(),now.tv_sec, (long unsigned)now.tv_usec, mutex_name); 
   }   
#endif  
  
   if (( res = pthread_mutex_lock(mutex)) != 0) {
      CRITICAL(MSG_LCK_MUTEXLOCKFAILED_SSS, func, mutex_name, ocs_strerror(res));
      ocs::TerminationManager::trigger_abort();
   }
   MUTEX_HELD_BOOK_LOCK(mutex);
 
   DPRINTF("%s line %d: locked mutex \"%s\" : " sge_u64 "\n", func, line, mutex_name, sge_get_gmt64());
 
#ifdef PRINT_LOCK
   {
      struct timeval now;
      gettimeofday(&now, nullptr);
      printf("%ld got lock %lu:%lu %s\n", (long int) pthread_self(),now.tv_sec, now.tv_usec, mutex_name); 
   }   
#endif  

   DRETURN_VOID;
} /* sge_mutex_lock() */
#else

void sge_mutex_lock(const char *mutex_name, const char *func, int line, pthread_mutex_t *mutex) {
   DENTER(BASIS_LAYER);

   int res = pthread_mutex_lock(mutex);
   if (res != 0) {
      CRITICAL(MSG_LCK_MUTEXLOCKFAILED_SSS, func, mutex_name, ocs_strerror(res));
      ocs::TerminationManager::trigger_abort();
   }
   MUTEX_HELD_BOOK_LOCK(mutex);

   DRETURN_VOID;
} /* sge_mutex_lock() */

#endif

/**
 * @brief Mutex unlocking wrapper with rmon monitoring
 *
 * Unlocks the passed mutex. Before and after unlocking rmon DPRINTF()
 * is used to facilitate tracking of deadlocks that are caused by
 * mutexes.
 *
 * @param mutex_name The name of the mutex.
 * @param func The function where sge_unmutex_unlock() was called from
 * @param line The line number where sge_unmutex_lock() was called from
 * @param mutex The mutex.
 *
 * @note MT-NOTE: sge_mutex_unlock() is MT-safe
 *       MT-NOTE:
 *       MT-NOTE: This function is considered being MT-safe, even though is does
 *       MT-NOTE: use 'strerror()'. The error message returned from 'strerror()'
 *       MT-NOTE: is not stored and used imediately.
 *
 * @see #sge_mutex_lock
 */
#ifdef SGE_LOCK_DEBUG
void sge_mutex_unlock(const char *mutex_name, const char *func, int line, pthread_mutex_t *mutex) {
   DENTER(BASIS_LAYER);

   int res = -1;

   MUTEX_HELD_BOOK_UNLOCK(mutex_name, func, mutex);
   if (( res = pthread_mutex_unlock(mutex)) != 0)
   {
      CRITICAL(MSG_LCK_MUTEXUNLOCKFAILED_SSS, func, mutex_name, ocs_strerror(res));
      ocs::TerminationManager::trigger_abort();
   }

#ifdef PRINT_LOCK
   {
      struct timeval now;
      gettimeofday(&now, nullptr);
      printf("%ld unlock %lu:%lu %s\n", (long int) pthread_self(),now.tv_sec, now.tv_usec, mutex_name); 
   }   
#endif  
   
   DPRINTF("%s line %d: unlocked mutex \"%s\"\n", func, line, mutex_name);
   
   DRETURN_VOID;
} /* sge_mutex_unlock() */
#else

void sge_mutex_unlock(const char *mutex_name, const char *func, int line, pthread_mutex_t *mutex) {
   DENTER(BASIS_LAYER);

   int res = -1;

   MUTEX_HELD_BOOK_UNLOCK(mutex_name, func, mutex);
   if ((res = pthread_mutex_unlock(mutex)) != 0) {
      CRITICAL(MSG_LCK_MUTEXUNLOCKFAILED_SSS, func, mutex_name, ocs_strerror(res));
      ocs::TerminationManager::trigger_abort();
   }

   DRETURN_VOID;
} /* sge_mutex_unlock() */
#endif


/**
 * @brief Set timespec to now plus timeout
 *
 * Based on the relative timeout passed an absolute timespec is
 * returned. The timespec can e.g. be used for pthread_cond_timedwait().
 * Also a timout of 0 can be used. However if the timespec returned is then
 * used with pthread_cond_timedwait() this requires the predicate is checked
 * once at least.
 *
 * @param timeout A relative timeout interval or 0
 * @param ts An abstime timespec value
 *
 * @note MT-NOTE: sge_relative_timespec() is MT safe
 */
void sge_relative_timespec(signed long timeout, struct timespec *ts) {
   struct timeval now;

   /* in examples also clock_gettime(CLOCK_REALTIME, &ts) was used */
   gettimeofday(&now, nullptr);
   ts->tv_sec = now.tv_sec;
   ts->tv_nsec = now.tv_usec * 1000;

   if (timeout != 0)
      ts->tv_sec += timeout;
   /* in case of DRMAA_TIMEOUT_NO_WAIT the current system time 
      can be used assumed the predicate is checked once at least */

   return;
}

