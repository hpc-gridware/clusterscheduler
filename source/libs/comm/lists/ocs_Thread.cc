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
 * @brief What a thread of the commlib thread layer does from inside itself (CS-3760)
 *
 * Announcing its start and its end, sleeping on its event condition, testing for a cancel, and finding its own
 * Thread through Thread::current().
 */

#include <atomic>
#include <cstdio>

#include <pthread.h>
#include <sys/time.h>

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"

#include "comm/lists/cl_errors.h"
#include "comm/lists/ocs_Thread.h"

/** @def CL_DO_THREAD_DEBUG
 * @brief Log every wait, trigger and cancel test of every thread
 *
 * Off by default, as in ocs_ThreadCondition.cc; the traffic it produces is only useful when chasing a thread that
 * will not wake up or will not die.
 */
#define CL_DO_THREAD_DEBUG 0

namespace {
   /** @brief The Thread a thread has made its own, and the key generation it was stored under
    *
    * Thread::current() returns the pointer only while its generation is the current one: a pointer stored before
    * Thread::delete_current_key() is gone afterwards, as a value stored under a deleted pthread key was, also once
    * the next Thread::create_current_key() has opened a new generation.
    */
   struct CurrentThread {
      ocs::comm::Thread *thread;   ///< the Thread of the calling thread, nullptr for none
      unsigned long generation;    ///< the key generation the pointer was stored under, 0 for none
   };

   /** @brief The Thread of the calling thread; trivial, so it needs no destructor at thread exit */
   thread_local CurrentThread current_thread{nullptr, 0};

   /** @brief The current key generation, 0 while there is no key (before the first Thread::create_current_key()
    * and after Thread::delete_current_key()) */
   std::atomic<unsigned long> current_generation{0};

   /** @brief The last generation that was handed out; only changed with current_key_mutex held */
   unsigned long last_generation = 0;

   /** @brief Serialises Thread::create_current_key() and Thread::delete_current_key() */
   pthread_mutex_t current_key_mutex = PTHREAD_MUTEX_INITIALIZER;
} // namespace

/** @brief Set the cancel state and type every commlib thread runs with
 *
 * Cancellation disabled and deferred: a commlib thread is cancelled only inside test_cancel(), which enables it
 * for the duration of one pthread_testcancel(). The threads have to call test_cancel() in their main loop.
 *
 * @return nothing
 */
void
ocs::comm::Thread::set_default_cancel_method() {
   pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);
   pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, nullptr);
}

/** @brief Announce that the thread is up
 *
 * Signals the startup condition cl_thread_setup() is blocked on. Must be the first thing a thread main function
 * does after its initialisation. Also sets the thread's commlib name, e.g. "qmaster_read", as its OS thread name,
 * so that perf, top -H and /proc tell the commlib threads apart (CS-3012). A thread of the commlib itself
 * (ThreadType::COMMLIB) also gets name and id as its component thread name and id, which label its debug messages
 * (CS-3534); the threads of an application set those themselves.
 *
 * Disables cancellation of the calling thread (deferred type) and makes this Thread its current one.
 *
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS without a startup condition, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Thread::announce_startup() {
   int ret_val = CL_RETVAL_OK;

   set_default_cancel_method();
   if (thread_type == ThreadType::COMMLIB) {
      // labels the debug messages of the thread and sets the OS thread name; the threads of an application name
      // themselves before they get here
      component_set_thread_name(thread_name.c_str());
      component_set_thread_id(thread_id);
   } else {
      ocs_set_os_thread_name(thread_name.c_str());
   }

   /* set thread config data */
   if (set_current(this) != CL_RETVAL_OK) {
      printf("cl_thread_set_thread_config() error\n");
   }
   thread_event_count = 0;

   ret_val = thread_startup_condition != nullptr ? thread_startup_condition->trigger(false) : CL_RETVAL_PARAMS;

   if (ret_val == CL_RETVAL_OK) {
      // releases the creator polling in cl_thread_setup()
      thread_state.store(ThreadState::RUNNING, std::memory_order_release);
   }
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_func_startup() done");
   return ret_val;
}

/** @brief Let the thread be cancelled here, if a cancel is pending
 *
 * A thread that never calls this cannot be shut down: cl_thread_shutdown() only marks it, and the mark takes
 * effect at the next cancellation point. Enables cancellation for one pthread_testcancel() and disables it again.
 * On a cancel the cleanup handlers run in the reverse order of their push: on_cancel() first (state
 * ThreadState::CANCELED), then the user cleanup function, then the handlers the caller pushed around this call.
 *
 * @return #CL_RETVAL_OK; does not return when the thread was cancelled
 */
int
ocs::comm::Thread::test_cancel() {
#ifdef CL_DO_COMMLIB_DEBUG
   gettimeofday(&thread_last_cancel_test_time, nullptr);
#endif

   // pthread_cleanup_push() and pthread_cleanup_pop() must be used in the same { ... } context

   pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
   if (thread_cleanup_func != nullptr) {
      constexpr int execute_pop = 0;
      // push user cleanup function
      pthread_cleanup_push(reinterpret_cast<void (*)(void *)>(thread_cleanup_func), this) ;
      // push default cleanup function
      pthread_cleanup_push(on_cancel, this) ;
      // check if the thread was cancelled - if yes, pthread_testcancel() will not return
      pthread_testcancel();
      pthread_cleanup_pop(execute_pop);
      pthread_cleanup_pop(execute_pop);
   } else {
      constexpr int execute_pop = 0;
      // push default cleanup function
      pthread_cleanup_push(on_cancel, this) ;
      // check if the thread was cancelled - if yes, pthread_testcancel() will not return
      pthread_testcancel();
      pthread_cleanup_pop(execute_pop);
   }
   pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, nullptr);

   return CL_RETVAL_OK;
}

/** @brief Announce that the thread is about to end
 *
 * Sets the state ThreadState::EXIT and forgets the current Thread of the calling thread.
 *
 * @return #CL_RETVAL_OK
 */
int
ocs::comm::Thread::announce_exit() {
   thread_state.store(ThreadState::EXIT, std::memory_order_release);
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_func_cleanup() called");
   unset_current();
   return CL_RETVAL_OK;
}

/** @brief Sleep until this thread is triggered or the time runs out
 *
 * Counts the wait in #thread_event_count and shows the state ThreadState::WAITING while it lasts. A trigger that
 * arrived before the wait ends it at once.
 *
 * @param sec seconds to wait at most
 * @param micro_sec microseconds to add to that
 * @return #CL_RETVAL_OK when triggered, #CL_RETVAL_CONDITION_WAIT_TIMEOUT when the time ran out,
 *         #CL_RETVAL_PARAMS without an event condition, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Thread::wait_for_event(const long sec, const long micro_sec) {
   int ret = CL_RETVAL_OK;

   thread_event_count = thread_event_count + 1;
   thread_state.store(ThreadState::WAITING, std::memory_order_release);
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_wait_for_event() start waiting ...");
#endif

   if (thread_event_condition != nullptr) {
      ret = thread_event_condition->wait(sec, micro_sec);
   } else {
      // settings that were never set up or are cleaned up already
      DPRINTF_LAYER(COMMT_LAYER, "thread condition is nullptr");
      ret = CL_RETVAL_PARAMS;
   }

   thread_state.store(ThreadState::RUNNING, std::memory_order_release);
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_wait_for_event() wake up");
#endif

   return ret;
}

/** @brief Wake this thread out of wait_for_event()
 *
 * Called by other threads. A trigger that arrives while the thread does not wait is counted and ends its next wait.
 *
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS without an event condition, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Thread::trigger_event() {
   int ret_val;

   if (thread_event_condition == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   ret_val = thread_event_condition->trigger(false);
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "cl_thread_trigger_event() called");
#endif
   return ret_val;
}

/** @brief Throw away the triggers queued for this thread
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS without an event condition, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Thread::clear_events() {
   if (thread_event_condition == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return thread_event_condition->clear();
}

/** @brief The cleanup handler that test_cancel() pushes, and that a thread main function may push itself
 *
 * Runs whether the thread returns or is cancelled, which is what keeps the state correct in the cancelled case:
 * it sets ThreadState::CANCELED.
 *
 * @param thread the Thread, an `ocs::comm::Thread *`; nullptr is ignored
 * @return nothing
 */
void
ocs::comm::Thread::on_cancel(void *thread) {
   if (auto *thread_config = static_cast<Thread *>(thread); thread_config != nullptr) {
      thread_config->thread_state.store(ThreadState::CANCELED, std::memory_order_release);
      DPRINTF_LAYER(COMMT_LAYER, "cl_thread_default_cleanup_function() called");
      /*  There is no need to unset thread config */
   }
}

/** @brief The Thread of the calling thread
 *
 * Lets a thread find itself without being passed anything.
 *
 * @return the Thread, or nullptr when the calling thread has none: it never made one its own, it called
 *         unset_current() or announce_exit(), or the key was deleted by delete_current_key() since it stored it
 */
ocs::comm::Thread *
ocs::comm::Thread::current() {
   const unsigned long generation = current_generation.load(std::memory_order_acquire);
   if (generation != 0 && current_thread.generation == generation) {
      return current_thread.thread;
   }
   return nullptr;
}

/** @brief Make a Thread the calling thread's own
 *
 * Also disables cancellation of the calling thread (deferred type), like announce_startup().
 *
 * @param thread the Thread to store, nullptr forgets it
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_NOT_THREAD_SPECIFIC_INIT while there is no key (before the first
 *         cl_thread_setup() or after delete_current_key())
 */
int
ocs::comm::Thread::set_current(Thread *thread) {
   set_default_cancel_method();

   const unsigned long generation = current_generation.load(std::memory_order_acquire);
   if (generation == 0) {
      return CL_RETVAL_NOT_THREAD_SPECIFIC_INIT;
   }
   current_thread = {thread, generation};
   return CL_RETVAL_OK;
}

/** @brief Forget the calling thread's Thread
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_NOT_THREAD_SPECIFIC_INIT while there is no key (before the first
 *         cl_thread_setup() or after delete_current_key())
 */
int
ocs::comm::Thread::unset_current() {
   const unsigned long generation = current_generation.load(std::memory_order_acquire);
   if (generation == 0) {
      return CL_RETVAL_NOT_THREAD_SPECIFIC_INIT;
   }
   current_thread = {nullptr, generation};
   return CL_RETVAL_OK;
}

/** @brief Create the key the current Thread of every thread is stored under, if there is none
 *
 * Called by cl_thread_setup(). The key is a generation number: a new one makes every Thread stored before the
 * last delete_current_key() invisible, as a newly created pthread key starts empty in every thread.
 *
 * @return nothing
 */
void
ocs::comm::Thread::create_current_key() {
   ocs::uti::ScopedMutex key_lock("current_key_mutex", &current_key_mutex);
   if (current_generation.load(std::memory_order_relaxed) == 0) {
      current_generation.store(++last_generation, std::memory_order_release);
   }
}

/** @brief Delete the key the current Thread of every thread is stored under
 *
 * Called once at process shutdown by cl_com_cleanup_commlib(), after every thread is gone. Afterwards current()
 * is nullptr in every thread, and set_current() and unset_current() are #CL_RETVAL_NOT_THREAD_SPECIFIC_INIT
 * until the next cl_thread_setup().
 *
 * @return nothing
 */
void
ocs::comm::Thread::delete_current_key() {
   ocs::uti::ScopedMutex key_lock("current_key_mutex", &current_key_mutex);
   current_generation.store(0, std::memory_order_release);
}
