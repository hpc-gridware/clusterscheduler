#pragma once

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
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

#include <atomic>
#include <memory>
#include <string>

#include <pthread.h>
#include <sys/time.h>

#include "comm/lists/cl_list_types.h"

/** @file
 * @brief The commlib's thread wrapper
 *
 * A thin layer over pthreads that gives every thread a name, an id, a state
 * and an event condition it can sleep on, so that the commlib and the
 * qmaster can list their threads and wake one of them without knowing what
 * it does.
 *
 * ## Writing a thread function
 *
 * A thread implementation receives a #cl_thread_settings_t pointer and must
 * bracket itself:
 *
 * @code
 * void *timeout_thread_main(void *t_conf) {
 *    auto *thread_config = (cl_thread_settings_t *)t_conf;
 *    pthread_cleanup_push((void *)cl_thread_default_cleanup_function, (void *)thread_config);
 *
 *    // ... initialisation
 *
 *    cl_thread_func_startup(thread_config);
 *
 *    // ... thread main
 *
 *    cl_thread_func_cleanup(thread_config);
 *    pthread_cleanup_pop(0);
 *    return nullptr;
 * }
 * @endcode
 *
 * #cl_thread_func_startup releases the creator, which is waiting on the
 * startup condition; without it #cl_thread_setup times out. The
 * `pthread_cleanup_push` is what keeps the state correct when the thread is
 * cancelled rather than returning.
 */

/** @name Thread states
 *
 * The value of #cl_thread_settings_type::thread_state.
 * @{
 */
#define CL_THREAD_STARTING 1   ///< Created, has not reached #cl_thread_func_startup yet
#define CL_THREAD_RUNNING  2   ///< Doing work
#define CL_THREAD_WAITING  3   ///< Sleeping in #cl_thread_wait_for_event
#define CL_THREAD_EXIT     4   ///< Left its main function
#define CL_THREAD_CANCELED 5   ///< Cancelled rather than returned
#define CL_THREAD_CREATOR  6   ///< Not a created thread at all: the one that called #cl_thread_setup
/** @} */




/** @brief Called when a thread ends, however it ends
 *
 * @param thread_config the thread's settings
 */
typedef void  (*cl_thread_cleanup_func_t)(cl_thread_settings_t *thread_config);

/** @brief What kind of thread this is
 *
 * The commlib does not act on most of these; they exist so that a thread can
 * be identified in a listing, and so that the qmaster's threads can be told
 * apart in `qping -info`. Only #CL_TT_COMMLIB has behaviour attached, and it
 * must not be given to a thread created outside the commlib.
 */
typedef enum cl_thread_type_def {
   CL_TT_UNDEFINED = 0,  ///< Unset
   CL_TT_CREATOR,        ///< The `main()` thread, which created the others
   CL_TT_COMMLIB,        ///< A commlib thread - never set this on a thread created elsewhere
   CL_TT_LISTENER,       ///< qmaster: accepts GDI requests
   CL_TT_WORKER,         ///< qmaster: carries them out
   CL_TT_READER,         ///< qmaster: serves read-only requests
   CL_TT_EVENT_MASTER,   ///< qmaster: distributes events
   CL_TT_EVENT_MIRROR,   ///< qmaster: keeps a mirrored copy of the master lists
   CL_TT_SCHEDULER,      ///< qmaster: the scheduler
   CL_TT_SIGNALER,       ///< qmaster: turns signals into events
   CL_TT_UNUSED,         ///< qmaster: unused
   CL_TT_TIMER,          ///< qmaster: recurring tasks
   CL_TT_IJS,            ///< Interactive job support
   CL_TT_IJS_REGISTER,   ///< Interactive job support, registration
   CL_TT_USER1,          ///< Free for an application
   CL_TT_USER2,          ///< Free for an application
   CL_TT_USER3,          ///< Free for an application
   CL_TT_USER4,          ///< Free for an application
   CL_TT_USER5           ///< Free for an application
} cl_thread_type_t;


namespace ocs::comm {
   /** @brief Deleter of an owning thread condition pointer: cl_thread_delete_thread_condition(), whose result an
    *         owner that must know it gets from cl_thread_cleanup() instead (CS-3468) */
   struct ThreadConditionDeleter {
      /**
       * @brief Delete a thread condition
       * @param condition the condition
       * @return nothing
       */
      void operator()(cl_thread_condition_t *condition) const;
   };

   /// An owning pointer to a thread condition
   using ThreadConditionPtr = std::unique_ptr<cl_thread_condition_t, ThreadConditionDeleter>;
}

/** @brief Everything the commlib knows about one thread
 *
 * Each thread holds a pointer to its own, reachable from inside the thread
 * with #cl_thread_get_thread_config.
 */
struct cl_thread_settings_type {
   /** @brief When the thread last called #cl_thread_func_testcancel - a thread that stops testing can no longer be
    * cancelled. Only set with CL_DO_COMMLIB_DEBUG; a member in every build, so that the layout of the struct does not
    * depend on the flag of a translation unit (CS-3262). */
   struct timeval thread_last_cancel_test_time{};
   std::string thread_name;       ///< Name of the thread, as it appears in logs and in `qping -info`
   int thread_id{0};              ///< Id of the thread
   /** @brief One of the `CL_THREAD_*` states
    *
    * Written by the thread itself and read by others: cl_thread_setup() polls it until the new thread has left
    * #CL_THREAD_STARTING. The thread stores every state with release, cl_thread_setup() loads it with acquire, so
    * whatever state it sees, it sees what the thread initialised before; the creator's own stores and the readers
    * that only print the state are relaxed (CS-3471). The atomic makes the struct neither copyable
    * nor movable, so cl_thread_setup() resets the settings by destroying and constructing them in place. */
   std::atomic<int> thread_state{0};
   unsigned long thread_event_count{0};   ///< How often #cl_thread_wait_for_event has returned
   ocs::comm::LogList *thread_log_list{nullptr};   ///< The log list to append to, may be nullptr
   std::unique_ptr<pthread_t> thread_pointer;   ///< The pthread itself; empty for the settings of a creator thread
   /** @name Conditions
    * Made by cl_thread_create_thread_condition() and released by cl_thread_cleanup() through
    * cl_thread_delete_thread_condition(), whose failure (a condition still in use) cl_thread_cleanup() reports and
    * which then keeps the condition. Settings that are never cleaned up, such as the static settings a thread
    * registers itself with, release them when they are destroyed (CS-3468).
    * @{ */
   ocs::comm::ThreadConditionPtr thread_event_condition;   ///< What the thread sleeps on and is woken through
   /** @brief What the creator waits on until #cl_thread_func_startup signals it */
   ocs::comm::ThreadConditionPtr thread_startup_condition;
   /** @} */
   cl_thread_cleanup_func_t thread_cleanup_func{nullptr};      ///< Called when the thread ends
   cl_thread_type_t thread_type{CL_TT_UNDEFINED};   ///< What kind of thread this is
   void *thread_user_data{nullptr};    ///< Free for the thread's own use
};

/** @brief A condition variable with its mutex and a trigger counter
 *
 * The counter is what makes a wake-up that arrives before the wait not get
 * lost: #cl_thread_wait_for_thread_condition returns at once when triggers
 * are pending rather than sleeping through them.
 */
struct cl_thread_condition_type {
   pthread_mutex_t thread_mutex_lock;    ///< Guards the condition variable and both counters
   pthread_cond_t thread_cond_var;       ///< What a waiting thread sleeps on

   // both counters are guarded by thread_mutex_lock since CS-3262 step 8i; before, the trigger count had a mutex
   // of its own and a clear could slip in between the check of a waiter and its wait
   unsigned long trigger_count{0};       ///< Pending #cl_thread_trigger_thread_condition calls
   unsigned long broadcast_count{0};     ///< Broadcasts so far; a change ends every wait that began before it
};


int cl_thread_setup(cl_thread_settings_t *thread_config,
                    ocs::comm::LogList *log_list,
                    const char *name,
                    int id,
                    void *(*start_routine)(void *),
                    cl_thread_cleanup_func_t cleanup_func,
                    void *user_data,
                    cl_thread_type_t thread_type);

int cl_thread_cleanup(cl_thread_settings_t *thread_config);

cl_thread_settings_t *cl_thread_get_thread_config();

int cl_thread_set_thread_config(cl_thread_settings_t *thread_config);

int cl_thread_unset_thread_config();

int cl_thread_shutdown(cl_thread_settings_t *thread_config);

const char *cl_thread_get_state(cl_thread_settings_t *thread_config);

const char *cl_thread_convert_state_id(int thread_state);

int cl_thread_join(cl_thread_settings_t *thread_config);

void cl_thread_cleanup_global_thread_config_key();

int cl_thread_wait_for_event(cl_thread_settings_t *thread_config, long sec, long micro_sec);

int cl_thread_trigger_event(cl_thread_settings_t *thread_config);

int cl_thread_clear_events(cl_thread_settings_t *thread_config);


int cl_thread_create_thread_condition(cl_thread_condition_t **condition);

int cl_thread_delete_thread_condition(cl_thread_condition_t **condition);

int cl_thread_wait_for_thread_condition(cl_thread_condition_t *condition, long sec, long micro_sec);

int cl_thread_trigger_thread_condition(cl_thread_condition_t *condition, int do_broadcast);

int cl_thread_clear_triggered_conditions(cl_thread_condition_t *condition);


int cl_thread_func_startup(cl_thread_settings_t *thread_config);

int cl_thread_func_testcancel(cl_thread_settings_t *thread_config);

int cl_thread_func_cleanup(cl_thread_settings_t *thread_config);

void cl_thread_default_cleanup_function(cl_thread_settings_t *thread_config);

#if defined(ENABLE_DEBUG_CHECKS)
/** @brief Test hook of cl_thread_setup() (debug builds only, CS-3467)
 * @param thread_name the name of the thread about to be started
 * @return true if the start shall fail as if pthread_create() had failed
 */
using ocs_thread_start_hook_t = bool (*)(const char *thread_name);

/** @brief Install the test hook of cl_thread_setup() (debug builds only, CS-3467)
 * @param hook the hook, nullptr removes it
 * @return nothing
 */
void ocs_thread_set_start_hook(ocs_thread_start_hook_t hook);
#endif






