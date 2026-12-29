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
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <sys/time.h>
#include <pthread.h>

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_component.h"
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
int cl_thread_setup(ocs::comm::Thread *thread_config,
                    const char *name,
                    int id,
                    void *(*start_routine)(void *),
                    ocs::comm::ThreadCleanupFunc cleanup_func,
                    void *user_data,
                    ocs::comm::ThreadType thread_type) {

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

   ret_val = ocs::comm::ThreadCondition::create(&thread_config->thread_event_condition);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   // published to the new thread by pthread_create()
   thread_config->thread_state.store(ocs::comm::ThreadState::STARTING, std::memory_order_relaxed);

   thread_config->thread_cleanup_func = cleanup_func;
   thread_config->thread_user_data = user_data;

   if (start_routine != nullptr) {
      thread_config->thread_pointer = std::make_unique<pthread_t>();
   }


   ret_val = ocs::comm::ThreadCondition::create(&thread_config->thread_startup_condition);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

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
      while (thread_config->thread_state.load(std::memory_order_acquire) == ocs::comm::ThreadState::STARTING) {
         thread_config->thread_startup_condition->wait(0, 100 * 1000);
         retry++;
         if (retry > 60) {
            return CL_RETVAL_THREAD_START_TIMEOUT;
         }
      }
   } else {
      /* this is creator thread setting */
      thread_config->thread_state.store(ocs::comm::ThreadState::CREATOR, std::memory_order_relaxed);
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
int cl_thread_join(ocs::comm::Thread *thread_config) {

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
ocs::comm::Thread *cl_thread_get_thread_config() {
   /* cl_thread_setup  will set the thread specific data */
   ocs::comm::Thread *settings = nullptr;
   ocs::uti::ScopedMutex config_key_lock("global_thread_config_key_mutex", &global_thread_config_key_mutex);
   if (global_thread_config_key_done != 0) {
      settings = (ocs::comm::Thread *) pthread_getspecific(global_thread_config_key);
   }
   return settings;
}

/** @brief Release what #cl_thread_setup allocated
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_cleanup(ocs::comm::Thread *thread_config) {
   // release the conditions, clear the name and free the pthread storage of the settings
   int ret_val;

   /* on CL_RETVAL_MUTEX_CLEANUP_ERROR or CL_RETVAL_CONDITION_CLEANUP_ERROR 
      the struct is NOT freed  !!! */

   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }


   for (ocs::comm::ThreadCondition::Ptr *condition :
        {&thread_config->thread_event_condition, &thread_config->thread_startup_condition}) {
      if (*condition != nullptr) {
         // destroyed here, so that its result is reported; a condition still in use is kept
         ret_val = ocs::comm::ThreadCondition::destroy(condition);
         if (ret_val != CL_RETVAL_OK) {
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
 * Only cancels the thread; it does not wake it. A thread sleeping in #cl_thread_wait_for_event acts on the cancel
 * at its next cancel test, after a trigger or the end of its wait; cl_thread_join() triggers it before it waits.
 *
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_THREAD_NOT_FOUND if no pthread was created, else a `CL_RETVAL_*`
 *         code
 */
int cl_thread_shutdown(ocs::comm::Thread *thread_config) {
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
int cl_thread_wait_for_event(ocs::comm::Thread *thread_config, long sec, long micro_sec) {

   int ret = CL_RETVAL_OK;

   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   thread_config->thread_event_count = thread_config->thread_event_count + 1;
   thread_config->thread_state.store(ocs::comm::ThreadState::WAITING, std::memory_order_release);
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_wait_for_event() start waiting ...");
#endif


   if (thread_config->thread_event_condition != nullptr) {
      ret = thread_config->thread_event_condition->wait(sec, micro_sec);
   } else {
      // settings that were never set up or are cleaned up already
      DPRINTF_LAYER(COMMT_LAYER, "thread condition is nullptr");
      ret = CL_RETVAL_PARAMS;
   }

   thread_config->thread_state.store(ocs::comm::ThreadState::RUNNING, std::memory_order_release);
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
const char *cl_thread_get_state(ocs::comm::Thread *thread_config) {

   if (thread_config == nullptr) {
      return "got no thread config";
   }

   return cl_thread_convert_state_id(thread_config->thread_state.load(std::memory_order_relaxed));
}

/** @brief Turn a thread state into the letter that is shown for it
 *
 * Only the module tests and the test programs print these letters; no daemon or client does.
 *
 * @param thread_state the state, one of the ocs::comm::ThreadState values or 0 before cl_thread_setup()
 * @return `"r"` running, `"w"` waiting, `"d"` exited, `"s"` starting,
 *         `"c"` cancelled, `"m"` the main thread, `"?"` anything else
 */
const char *cl_thread_convert_state_id(const ocs::comm::ThreadState thread_state) {


   switch (thread_state) {
      case ocs::comm::ThreadState::RUNNING:
         return "r";
      case ocs::comm::ThreadState::WAITING:
         return "w";
      case ocs::comm::ThreadState::EXIT:
         return "d";
      case ocs::comm::ThreadState::STARTING:
         return "s";
      case ocs::comm::ThreadState::CANCELED:
         return "c";
      case ocs::comm::ThreadState::CREATOR:
         return "m"; /* m for Main thread */
      default:
         return "?";
   }
}

/** @brief Throw away the events queued for this thread
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_clear_events(ocs::comm::Thread *thread_config) {
   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (thread_config->thread_event_condition == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return thread_config->thread_event_condition->clear();
}

/** @brief Wake this thread out of #cl_thread_wait_for_event
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_trigger_event(ocs::comm::Thread *thread_config) {
   int ret_val;
   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (thread_config->thread_event_condition == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   ret_val = thread_config->thread_event_condition->trigger(false);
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
int cl_thread_func_testcancel(ocs::comm::Thread *thread_config) {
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
 * of the commlib itself (ocs::comm::ThreadType::COMMLIB) also gets name and id as its component
 * thread name and id, which label its debug messages (CS-3534); the threads of an
 * application set those themselves.
 *
 * @param thread_config the thread's settings
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_func_startup(ocs::comm::Thread *thread_config) {
   int ret_val = CL_RETVAL_OK;
   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl_thread_set_default_cancel_method();
   if (thread_config->thread_type == ocs::comm::ThreadType::COMMLIB) {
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

   ret_val = thread_config->thread_startup_condition != nullptr
                ? thread_config->thread_startup_condition->trigger(false)
                : CL_RETVAL_PARAMS;

   if (ret_val == CL_RETVAL_OK) {
      // releases the creator polling in cl_thread_setup()
      thread_config->thread_state.store(ocs::comm::ThreadState::RUNNING, std::memory_order_release);
   }
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_func_startup() done");
   return ret_val;
}

/** @brief Make these settings the calling thread's own
 * @param thread_config the settings to store
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_thread_set_thread_config(ocs::comm::Thread *thread_config) {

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
int cl_thread_func_cleanup(ocs::comm::Thread *thread_config) {
   if (thread_config == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   thread_config->thread_state.store(ocs::comm::ThreadState::EXIT, std::memory_order_release);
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
void cl_thread_default_cleanup_function(ocs::comm::Thread *thread_config) {
   if (thread_config != nullptr) {
      thread_config->thread_state.store(ocs::comm::ThreadState::CANCELED, std::memory_order_release);
      DPRINTF_LAYER(COMMT_LAYER, "cl_thread_default_cleanup_function() called");
      /*  There is no need to unset thread config */
   }
}
