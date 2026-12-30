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

#include "uti/sge_rmon_macros.h"

#include "comm/lists/cl_lists.h"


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
 * condition until the new thread calls Thread::announce_startup() - so a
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

   ocs::comm::Thread::create_current_key();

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
      // pairs with the release store of Thread::announce_startup(): what the thread initialised before is visible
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
      if (ocs::comm::Thread::set_current(thread_config) != CL_RETVAL_OK) {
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

   thread_config->trigger_event();

   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_join() waiting for thread ...");

   /* wait for thread's end of life */
   if (pthread_join(*(thread_config->thread_pointer), nullptr) != 0) {
      return CL_RETVAL_THREAD_JOIN_ERROR;
   }
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_join() done");
   return CL_RETVAL_OK;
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
 * Only cancels the thread; it does not wake it. A thread sleeping in Thread::wait_for_event() acts on the cancel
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
