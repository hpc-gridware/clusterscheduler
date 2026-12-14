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
 * @brief The commlib's thread wrapper
 */

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <sys/time.h>
#include <pthread.h>

#include "uti/ocs_cond.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/sge_component.h"
#include "uti/ocs_Alloc.h"
#include "uti/sge_rmon_macros.h"

#include "comm/lists/cl_lists.h"


/** @def CL_DO_THREAD_DEBUG
 * @brief Log every wait, trigger and cancel test of every thread
 *
 * Off by default; the traffic it produces is only useful when chasing a
 * thread that will not wake up or will not die.
 */
#define CL_DO_THREAD_DEBUG 0


/* this global is used to set the thread configuration data for each thread */
static pthread_mutex_t global_thread_config_key_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_key_t global_thread_config_key;
static int global_thread_config_key_done = 0;

static int cl_thread_set_default_cancel_method();

/** @brief Cancellation cleanup handler that releases the mutex of a condition wait
 *
 * A thread cancelled inside pthread_cond_wait() or pthread_cond_timedwait() holds the mutex again when its
 * cleanup handlers run (POSIX), so the handler releases it.
 *
 * @param mutex the mutex of the condition, a `pthread_mutex_t *`
 */
static void ocs_cl_thread_unlock_condition_mutex(void *mutex) {
   pthread_mutex_unlock(static_cast<pthread_mutex_t *>(mutex));
}

/** @brief Allocate a condition variable with its mutex and counter
 * @param condition receives the new condition; must point at a nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_create_thread_condition(cl_thread_condition_t **condition) {
   cl_thread_condition_t *new_condition = nullptr;
   if (condition == nullptr) {
      /* no condition pointer pointer */
      return CL_RETVAL_PARAMS;
   }
   if (*condition != nullptr) {
      /* pointer pointer is already initialized (not free) */
      return CL_RETVAL_PARAMS;
   }

   // both counters start at zero; out of memory terminates the process (CS-3105)
   new_condition = ocs::uti::create<cl_thread_condition_t>();

   // mutex and condition variable are members of the condition (CS-976)
   if (pthread_mutex_init(&new_condition->thread_mutex_lock, nullptr) != 0) {
      ocs::uti::destroy(new_condition);
      return CL_RETVAL_MUTEX_ERROR;
   }

   if (ocs::uti::condition_initialize(&new_condition->thread_cond_var) != 0) {
      pthread_mutex_destroy(&new_condition->thread_mutex_lock);
      ocs::uti::destroy(new_condition);
      return CL_RETVAL_CONDITION_ERROR;
   }

   *condition = new_condition;
   return CL_RETVAL_OK;
}

/** @brief Free a condition variable and set the pointer to nullptr
 * @param condition the condition to free
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_delete_thread_condition(cl_thread_condition_t **condition) {
   int ret_val;
   if (condition == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*condition == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ret_val = pthread_mutex_destroy(&(*condition)->thread_mutex_lock);
   if (ret_val == EBUSY) {
      return CL_RETVAL_MUTEX_CLEANUP_ERROR;
   }

   ret_val = pthread_cond_destroy(&(*condition)->thread_cond_var);
   if (ret_val == EBUSY) {
      return CL_RETVAL_CONDITION_CLEANUP_ERROR;
   }

   ocs::uti::destroy(*condition);
   return CL_RETVAL_OK;
}

/** @brief Sleep on a condition until it is triggered or the time runs out
 *
 * Returns at once when triggers are already pending, so a wake-up that
 * arrives before the wait is not lost. Otherwise it returns when a trigger
 * arrives (consuming it) or a broadcast is sent (consuming a trigger if one
 * is left), so a broadcast wakes every waiter. A wake-up without either - a
 * spurious one, or a signal from elsewhere - waits again for the rest of the
 * time; before CS-3262 it was reported as a trigger.
 *
 * The wait is a cancellation point for a thread that has cancellation enabled, an application thread for
 * example; commlib threads have it disabled outside of cl_thread_func_testcancel(). A cleanup handler releases
 * the mutex of the condition when the thread is cancelled in the wait, so that the mutex is not left locked by a
 * thread that no longer exists.
 *
 * @param condition the condition to sleep on
 * @param sec seconds to wait at most; values above about 100 years are taken as 100 years
 * @param micro_sec microseconds to add to that; @p sec and @p micro_sec both <= 0 wait without a time limit
 * @return #CL_RETVAL_OK when triggered, #CL_RETVAL_CONDITION_WAIT_TIMEOUT
 *         when the time ran out, else a `CL_RETVAL_*` code
 */
int cl_thread_wait_for_thread_condition(cl_thread_condition_t *condition, long sec, long micro_sec) {
   int ret_val = CL_RETVAL_OK;

   if (condition == nullptr) {
      DPRINTF_LAYER(COMMT_LAYER, "thread condition is nullptr");
      return CL_RETVAL_PARAMS;
   }


   /* lock condition mutex: raw, the cond wait below needs it, a lock failure is a return code, and on a
    * cancellation in the wait the cleanup handler releases it, which a guard would do a second time */
   if (pthread_mutex_lock(&condition->thread_mutex_lock) != 0) { // OCS_RAW_LOCK: cond wait with cancel cleanup
      return CL_RETVAL_MUTEX_LOCK_ERROR;
   }
   // push and pop open and close one block: no return in between, and the guard below ends at the pop;
   // the pop argument is declared before the push, on FreeBSD the pop macro closes the block before reading it
   constexpr int execute_cleanup = 0;
   pthread_cleanup_push(ocs_cl_thread_unlock_condition_mutex, &condition->thread_mutex_lock);

   // the counters are guarded by the condition mutex, which the wait releases and takes again
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "Trigger count: %d", (int)condition->trigger_count);
#endif

   // sec and micro_sec <= 0 wait without a time limit
   const bool timed = sec > 0 || micro_sec > 0;
   // a limit far beyond any real wait keeps the deadline inside the range of the clock
   constexpr long MAX_WAIT_SEC = 100L * 365 * 24 * 3600;
   const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(std::min(sec, MAX_WAIT_SEC)) +
                         std::chrono::microseconds(std::min(micro_sec, MAX_WAIT_SEC));
   const unsigned long broadcasts_at_start = condition->broadcast_count;
   while (ret_val == CL_RETVAL_OK && condition->trigger_count == 0 &&
          condition->broadcast_count == broadcasts_at_start) {
      int retcode = 0;
      if (!timed) {
         retcode = pthread_cond_wait(&condition->thread_cond_var, &condition->thread_mutex_lock);
      } else {
         const auto remaining = std::chrono::duration_cast<std::chrono::microseconds>(
                 deadline - std::chrono::steady_clock::now()).count();
         retcode = remaining <= 0 ? ETIMEDOUT
                                  : ocs::uti::condition_timedwait(&condition->thread_cond_var,
                                                                  &condition->thread_mutex_lock,
                                                                  remaining / 1000000, remaining % 1000000);
      }
      if (retcode == ETIMEDOUT) {
         ret_val = CL_RETVAL_CONDITION_WAIT_TIMEOUT;
      } else if (retcode != 0) {
         ret_val = CL_RETVAL_CONDITION_ERROR;
         condition->trigger_count = 0;
      }
   }

   // triggered, before or during the wait, or woken by a broadcast: the wake-up uses up one pending trigger
   if (ret_val == CL_RETVAL_OK && condition->trigger_count > 0) {
      condition->trigger_count = condition->trigger_count - 1;
   }

   pthread_cleanup_pop(execute_cleanup);

   /* unlock condition mutex */
   if (pthread_mutex_unlock(&condition->thread_mutex_lock) != 0) {
      if (ret_val == CL_RETVAL_OK) {
         ret_val = CL_RETVAL_MUTEX_UNLOCK_ERROR;
      }
   }

   return ret_val;
}

/** @brief Throw away the pending triggers of a condition
 *
 * Takes the condition mutex, which guards the trigger count, so that a waiter between its check of the count and
 * its wait cannot lose a trigger to the clear.
 *
 * @param condition the condition to clear
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_clear_triggered_conditions(cl_thread_condition_t *condition) {
   if (condition == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   /* clear trigger count; raw, lock and unlock failures are return codes */
   if (pthread_mutex_lock(&condition->thread_mutex_lock) == 0) { // OCS_RAW_LOCK: failures are return codes
      condition->trigger_count = 0;
#if CL_DO_THREAD_DEBUG
      DPRINTF_LAYER(COMMT_LAYER, "cleared trigger count");
#endif
      if (pthread_mutex_unlock(&condition->thread_mutex_lock) != 0) {
         DPRINTF_LAYER(COMMT_LAYER, "could not unlock thread_mutex_lock");
         return CL_RETVAL_MUTEX_UNLOCK_ERROR;
      }
   } else {
      DPRINTF_LAYER(COMMT_LAYER, "could not lock thread_mutex_lock");
      return CL_RETVAL_MUTEX_LOCK_ERROR;
   }
   return CL_RETVAL_OK;
}

/** @brief Wake a thread sleeping on a condition
 * @param condition the condition to trigger
 * @param do_broadcast wake every waiter rather than one
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_trigger_thread_condition(cl_thread_condition_t *condition, int do_broadcast) {
   int ret_val = CL_RETVAL_OK;

   if (condition == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* first lock condition mutex: raw, lock and unlock failures are return codes */
   if (pthread_mutex_lock(&condition->thread_mutex_lock) != 0) { // OCS_RAW_LOCK: failures are return codes
      return CL_RETVAL_MUTEX_LOCK_ERROR;
   }

   /* increase trigger count, guarded by the condition mutex held here */
   condition->trigger_count = condition->trigger_count + 1;
   if (do_broadcast != 0) {
      condition->broadcast_count = condition->broadcast_count + 1;
   }

   if (do_broadcast != 0) {
      /* signal condition with broadcast */
      if (pthread_cond_broadcast(&condition->thread_cond_var) != 0) {
         ret_val = CL_RETVAL_CONDITION_SIGNAL_ERROR;
      }
   } else {
      /* signal condition with signal */
      if (pthread_cond_signal(&condition->thread_cond_var) != 0) {
         ret_val = CL_RETVAL_CONDITION_SIGNAL_ERROR;
      }
   }

   /* unlock condition mutex */
   if (pthread_mutex_unlock(&condition->thread_mutex_lock) != 0) {
      if (ret_val == CL_RETVAL_OK) {
         ret_val = CL_RETVAL_MUTEX_UNLOCK_ERROR;
      }
   }
   return ret_val;
}

/** @brief Release the thread specific key that carries the thread settings
 *
 * Called once at process shutdown, after every thread is gone.
 */
void cl_thread_cleanup_global_thread_config_key() {
   ocs::uti::ScopedMutex config_key_lock("global_thread_config_key_mutex", &global_thread_config_key_mutex);
   if (global_thread_config_key_done == 1) {
      pthread_key_delete(global_thread_config_key);
      global_thread_config_key_done = 0;
   }
}


#if defined(ENABLE_DEBUG_CHECKS)
namespace {
   std::atomic<ocs_thread_start_hook_t> ocs_thread_start_hook{nullptr};   ///< see ocs_thread_set_start_hook()
}

/** @brief Install the test hook of cl_thread_setup() (debug builds only, CS-3467)
 * @param hook the hook, nullptr removes it
 * @return nothing
 */
void
ocs_thread_set_start_hook(const ocs_thread_start_hook_t hook) {
   ocs_thread_start_hook.store(hook, std::memory_order_release);
}
#endif

/** @brief Create a thread and wait until it has started
 *
 * Without a start routine the settings are filled for the calling thread (a creator), and no thread is started.
 *
 * Fills `thread_config`, creates the pthread and blocks on the startup
 * condition until the new thread calls #cl_thread_func_startup - so a
 * successful return means the thread is really running, not merely created.
 *
 * @param thread_config receives the settings; allocated by the caller. Previous contents are replaced, the name,
 *        the pthread storage and the conditions they owned are released; conditions another thread may still use
 *        are released with cl_thread_cleanup() first, which reports a failure (CS-3468)
 * @param name name of the thread, copied
 * @param id id of the thread
 * @param start_routine the thread's main function
 * @param cleanup_func called when the thread ends, may be nullptr
 * @param user_data free for the thread's own use
 * @param thread_type what kind of thread this is
 * @return #CL_RETVAL_OK when the thread is up,
 *         #CL_RETVAL_THREAD_START_TIMEOUT when it never signalled, else a
 *         `CL_RETVAL_*` code
 */
int cl_thread_setup(cl_thread_settings_t *thread_config,
                    const char *name,
                    int id,
                    void *(*start_routine)(void *),
                    cl_thread_cleanup_func_t cleanup_func,
                    void *user_data,
                    cl_thread_type_t thread_type) {

   int retry = 0;
   int ret_val;

   if (thread_config == nullptr || name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   // copied before the reset, in case name points into the settings; out of memory terminates the process
   // (CS-3105), here and below
   std::string thread_name{name};
   // the atomic thread_state makes the settings neither copyable nor movable (CS-3471): destroying and
   // constructing them in place releases what they owned and resets every member, like assigning fresh settings
   std::destroy_at(thread_config);
   std::construct_at(thread_config);

   thread_config->thread_name = std::move(thread_name);

   thread_config->thread_id = id;

   thread_config->thread_type = thread_type;

   cl_thread_condition_t *event_condition = nullptr;
   ret_val = cl_thread_create_thread_condition(&event_condition);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }
   thread_config->thread_event_condition.reset(event_condition);

   // published to the new thread by pthread_create()
   thread_config->thread_state.store(CL_THREAD_STARTING, std::memory_order_relaxed);

   thread_config->thread_cleanup_func = cleanup_func;
   thread_config->thread_user_data = user_data;

   if (start_routine != nullptr) {
      thread_config->thread_pointer = std::make_unique<pthread_t>();
   }


   cl_thread_condition_t *startup_condition = nullptr;
   ret_val = cl_thread_create_thread_condition(&startup_condition);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }
   thread_config->thread_startup_condition.reset(startup_condition);

   {
      ocs::uti::ScopedMutex config_key_lock("global_thread_config_key_mutex", &global_thread_config_key_mutex);
      if (global_thread_config_key_done == 0) {
         pthread_key_create(&global_thread_config_key, nullptr);
         global_thread_config_key_done = 1;
      }
   }

   if (start_routine != nullptr) {
      /* startup thread */
#if defined(ENABLE_DEBUG_CHECKS)
      if (const ocs_thread_start_hook_t hook = ocs_thread_start_hook.load(std::memory_order_acquire);
          hook != nullptr && hook(thread_config->thread_name.c_str())) {
         // a start failure forced by a module test: the same path as a failing pthread_create()
         thread_config->thread_pointer.reset();
         return CL_RETVAL_THREAD_CREATE_ERROR;
      }
#endif
      if (pthread_create(thread_config->thread_pointer.get(), nullptr, start_routine, thread_config) != 0) {
         // no thread to cancel or join
         thread_config->thread_pointer.reset();
         return CL_RETVAL_THREAD_CREATE_ERROR;
      }


      /* wait for thread startup condition variable set */
      // pairs with the release store of cl_thread_func_startup(): what the thread initialised before is visible
      while (thread_config->thread_state.load(std::memory_order_acquire) == CL_THREAD_STARTING) {
         cl_thread_wait_for_thread_condition(thread_config->thread_startup_condition.get(), 0, 100 * 1000);
         retry++;
         if (retry > 60) {
            return CL_RETVAL_THREAD_START_TIMEOUT;
         }
      }
   } else {
      /* this is creator thread setting */
      thread_config->thread_state.store(CL_THREAD_CREATOR, std::memory_order_relaxed);
      if (cl_thread_set_thread_config(thread_config) != CL_RETVAL_OK) {
         DPRINTF_LAYER(COMMT_LAYER, "cl_thread_set_thre_config() error for thread -> %s",
                       thread_config->thread_name.c_str());
      }
   }

   DPRINTF_LAYER(COMMT_LAYER, "setup complete for thread -> %s", thread_config->thread_name.c_str());
   return CL_RETVAL_OK;
}

/** @brief Wait for a thread to end
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_THREAD_NOT_FOUND if no pthread was created, else a `CL_RETVAL_*`
 *         code
 */
int cl_thread_join(cl_thread_settings_t *thread_config) {

   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (!thread_config->thread_pointer) {
      // no pthread was created: a creator's settings, or a setup that failed before pthread_create()
      return CL_RETVAL_THREAD_NOT_FOUND;
   }

   cl_thread_trigger_event(thread_config);

   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_join() waiting for thread ...");

   /* wait for thread's end of life */
   if (pthread_join(*(thread_config->thread_pointer), nullptr) != 0) {
      return CL_RETVAL_THREAD_JOIN_ERROR;
   }
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_join() done");
   return CL_RETVAL_OK;
}

/** @brief The settings of the calling thread
 *
 * Read from the thread specific key, so a thread can find itself without
 * being passed anything.
 *
 * @return the settings, or nullptr when called from a thread that was not
 *         set up through this module
 */
cl_thread_settings_t *cl_thread_get_thread_config() {
   /* cl_thread_setup  will set the thread specific data */
   cl_thread_settings_t *settings = nullptr;
   ocs::uti::ScopedMutex config_key_lock("global_thread_config_key_mutex", &global_thread_config_key_mutex);
   if (global_thread_config_key_done != 0) {
      settings = (cl_thread_settings_t *) pthread_getspecific(global_thread_config_key);
   }
   return settings;
}

/** @brief Release what #cl_thread_setup allocated
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_cleanup(cl_thread_settings_t *thread_config) {
   // release the conditions, clear the name and free the pthread storage of the settings
   int ret_val;

   /* on CL_RETVAL_MUTEX_CLEANUP_ERROR or CL_RETVAL_CONDITION_CLEANUP_ERROR 
      the struct is NOT freed  !!! */

   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }


   for (ocs::comm::ThreadConditionPtr *condition :
        {&thread_config->thread_event_condition, &thread_config->thread_startup_condition}) {
      if (*condition != nullptr) {
         // deleted here, so that its result is reported; a condition still in use is kept
         cl_thread_condition_t *raw = condition->release();
         ret_val = cl_thread_delete_thread_condition(&raw);
         if (ret_val != CL_RETVAL_OK) {
            condition->reset(raw);
            return ret_val;
         }
      }
   }

   if (!thread_config->thread_name.empty()) {
      DPRINTF_LAYER(COMMT_LAYER, "cleanup for thread -> %s", thread_config->thread_name.c_str());
   }

   thread_config->thread_name.clear();
   thread_config->thread_pointer.reset();

   return CL_RETVAL_OK;
}

/** @brief Ask a thread to end
 *
 * Cancels the thread and wakes it, so that a thread sleeping in
 * #cl_thread_wait_for_event notices at its next cancel test.
 *
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_THREAD_NOT_FOUND if no pthread was created, else a `CL_RETVAL_*`
 *         code
 */
int cl_thread_shutdown(cl_thread_settings_t *thread_config) {
   int ret_val;

   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (!thread_config->thread_pointer) {
      // no pthread was created: a creator's settings, or a setup that failed before pthread_create()
      return CL_RETVAL_THREAD_NOT_FOUND;
   }

   ret_val = pthread_cancel(*(thread_config->thread_pointer));

   switch (ret_val) {
      case 0:
         return CL_RETVAL_OK;
      case ESRCH:
         return CL_RETVAL_THREAD_NOT_FOUND;
      default:
         return CL_RETVAL_UNKNOWN;
   }
}

/** @brief Sleep until this thread is triggered or the time runs out
 * @param thread_config the thread's settings
 * @param sec seconds to wait at most
 * @param micro_sec microseconds to add to that
 * @return #CL_RETVAL_OK when triggered, #CL_RETVAL_CONDITION_WAIT_TIMEOUT
 *         when the time ran out, else a `CL_RETVAL_*` code
 */
int cl_thread_wait_for_event(cl_thread_settings_t *thread_config, long sec, long micro_sec) {

   int ret = CL_RETVAL_OK;

   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   thread_config->thread_event_count = thread_config->thread_event_count + 1;
   thread_config->thread_state.store(CL_THREAD_WAITING, std::memory_order_release);
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_wait_for_event() start waiting ...");
#endif


   ret = cl_thread_wait_for_thread_condition(thread_config->thread_event_condition.get(), sec, micro_sec);

   thread_config->thread_state.store(CL_THREAD_RUNNING, std::memory_order_release);
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_wait_for_event() wake up");
#endif


   return ret;
}

/** @brief The one letter state of a thread
 * @param thread_config the thread's settings
 * @return the letter, see #cl_thread_convert_state_id, or a message when
 *         `thread_config` is nullptr
 */
const char *cl_thread_get_state(cl_thread_settings_t *thread_config) {

   if (thread_config == nullptr) {
      return "got no thread config";
   }

   return cl_thread_convert_state_id(thread_config->thread_state.load(std::memory_order_relaxed));
}

/** @brief Turn a thread state into the letter that is shown for it
 *
 * These letters are what `qping -info` prints in its thread listing.
 *
 * @param thread_state one of the `CL_THREAD_*` states
 * @return `"r"` running, `"w"` waiting, `"d"` exited, `"s"` starting,
 *         `"c"` cancelled, `"m"` the main thread, `"?"` anything else
 */
const char *cl_thread_convert_state_id(int thread_state) {


   switch (thread_state) {
      case CL_THREAD_RUNNING:
         return "r";
      case CL_THREAD_WAITING:
         return "w";
      case CL_THREAD_EXIT:
         return "d";
      case CL_THREAD_STARTING:
         return "s";
      case CL_THREAD_CANCELED:
         return "c";
      case CL_THREAD_CREATOR:
         return "m"; /* m for Main thread */
      default:
         return "?";
   }
}

/** @brief Throw away the events queued for this thread
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_clear_events(cl_thread_settings_t *thread_config) {
   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return cl_thread_clear_triggered_conditions(thread_config->thread_event_condition.get());
}

/** @brief Wake this thread out of #cl_thread_wait_for_event
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_trigger_event(cl_thread_settings_t *thread_config) {
   int ret_val;
   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   ret_val = cl_thread_trigger_thread_condition(thread_config->thread_event_condition.get(), 0);
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_trigger_event() called");
#endif
   return ret_val;
}

/** @brief Let the thread be cancelled here, if a cancel is pending
 *
 * A thread that never calls this cannot be shut down: #cl_thread_shutdown
 * only marks it, and the mark takes effect at the next cancellation point.
 *
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_func_testcancel(cl_thread_settings_t *thread_config) {
   if (thread_config == nullptr) {
      return CL_RETVAL_THREAD_CANCELSTATE_ERROR;
   }

#ifdef CL_DO_COMMLIB_DEBUG
   gettimeofday(&(thread_config->thread_last_cancel_test_time), nullptr);
#endif

   // pthread_cleanup_push() and pthread_cleanup_pop() must be used in the same { ... } context

   pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
   if (thread_config->thread_cleanup_func != nullptr) {
      constexpr int execute_pop = 0;
      // push user cleanup function
      pthread_cleanup_push(reinterpret_cast<void (*)(void *)>(thread_config->thread_cleanup_func), thread_config) ;
      // push default cleanup function
      pthread_cleanup_push(reinterpret_cast<void (*)(void *)>(cl_thread_default_cleanup_function), thread_config) ;
      // check if the thread was cancelled - if yes, pthread_testcancel() will not return
      pthread_testcancel();
      pthread_cleanup_pop(execute_pop);
      pthread_cleanup_pop(execute_pop);
   } else {
      constexpr int execute_pop = 0;
      // push default cleanup function
      pthread_cleanup_push(reinterpret_cast<void (*)(void *)>(cl_thread_default_cleanup_function), thread_config) ;
      // check if the thread was cancelled - if yes, pthread_testcancel() will not return
      pthread_testcancel();
      pthread_cleanup_pop(execute_pop);
   }
   pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);

   return CL_RETVAL_OK;
}

static int cl_thread_set_default_cancel_method() {
   /*
    * Setting thread cancel state and type to default values.
    * Commlib threads have a cancelation point:
    * The threads * have to call cl_thread_func_testcancel() in their mainloop!
    */
   pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);
   pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, nullptr);
   return CL_RETVAL_OK;
}

/** @brief Announce that the thread is up
 *
 * Signals the startup condition #cl_thread_setup is blocked on. Must be the
 * first thing a thread main function does after its initialisation. Also sets
 * the thread's commlib name, e.g. "qmaster_read", as its OS thread name, so
 * that perf, top -H and /proc tell the commlib threads apart (CS-3012). A thread
 * of the commlib itself (#CL_TT_COMMLIB) also gets name and id as its component
 * thread name and id, which label its debug messages (CS-3534); the threads of an
 * application set those themselves.
 *
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_func_startup(cl_thread_settings_t *thread_config) {
   int ret_val = CL_RETVAL_OK;
   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl_thread_set_default_cancel_method();
   if (thread_config->thread_type == CL_TT_COMMLIB) {
      // labels the debug messages of the thread and sets the OS thread name; the threads of an application name
      // themselves before they get here
      component_set_thread_name(thread_config->thread_name.c_str());
      component_set_thread_id(thread_config->thread_id);
   } else {
      ocs_set_os_thread_name(thread_config->thread_name.c_str());
   }

   /* set thread config data */
   if (cl_thread_set_thread_config(thread_config) != CL_RETVAL_OK) {
      printf("cl_thread_set_thread_config() error\n");
   }
   thread_config->thread_event_count = 0;

   ret_val = cl_thread_trigger_thread_condition(thread_config->thread_startup_condition.get(), 0);

   if (ret_val == CL_RETVAL_OK) {
      // releases the creator polling in cl_thread_setup()
      thread_config->thread_state.store(CL_THREAD_RUNNING, std::memory_order_release);
   }
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_func_startup() done");
   return ret_val;
}

/** @brief Make these settings the calling thread's own
 * @param thread_config the settings to store
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_set_thread_config(cl_thread_settings_t *thread_config) {

   cl_thread_set_default_cancel_method();

   ocs::uti::ScopedMutex config_key_lock("global_thread_config_key_mutex", &global_thread_config_key_mutex);
   if (global_thread_config_key_done != 0) {
      if (pthread_setspecific(global_thread_config_key, thread_config) != 0) {
         return CL_RETVAL_THREAD_SETSPECIFIC_ERROR;
      }
      return CL_RETVAL_OK;
   }
   return CL_RETVAL_NOT_THREAD_SPECIFIC_INIT;
}

/** @brief Forget the calling thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_unset_thread_config() {

   ocs::uti::ScopedMutex config_key_lock("global_thread_config_key_mutex", &global_thread_config_key_mutex);
   if (global_thread_config_key_done != 0) {
      if (pthread_setspecific(global_thread_config_key, nullptr) != 0) {
         return CL_RETVAL_THREAD_SETSPECIFIC_ERROR;
      }
      return CL_RETVAL_OK;
   }
   return CL_RETVAL_NOT_THREAD_SPECIFIC_INIT;
}

/** @brief Announce that the thread is about to end
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_func_cleanup(cl_thread_settings_t *thread_config) {
   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   thread_config->thread_state.store(CL_THREAD_EXIT, std::memory_order_release);
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_func_cleanup() called");
   cl_thread_unset_thread_config();
   return CL_RETVAL_OK;
}

/** @brief The cleanup handler a thread main function pushes
 *
 * Runs whether the thread returns or is cancelled, which is what keeps the
 * state correct in the cancelled case.
 *
 * @param thread_config the thread's settings
 * @return nothing
 */
void cl_thread_default_cleanup_function(cl_thread_settings_t *thread_config) {
   if (thread_config != nullptr) {
      thread_config->thread_state.store(CL_THREAD_CANCELED, std::memory_order_release);
      DPRINTF_LAYER(COMMT_LAYER, "cl_thread_default_cleanup_function() called");
      /*  There is no need to unset thread config */
#if 0
      cl_thread_unset_thread_config();
#endif
   }
}

/**
 * @brief Delete a thread condition owned by a ocs::comm::ThreadConditionPtr
 * @param condition the condition
 * @return nothing
 */
void
ocs::comm::ThreadConditionDeleter::operator()(cl_thread_condition_t *condition) const {
   cl_thread_delete_thread_condition(&condition);
}
