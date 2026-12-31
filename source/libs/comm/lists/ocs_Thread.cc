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
 * @brief The lifecycle of a thread of the commlib thread layer and what it does from inside itself (CS-3760)
 *
 * Starting, cancelling, joining and releasing a thread; announcing its start and its end, sleeping on its event
 * condition, testing for a cancel, and finding its own Thread through Thread::current().
 */

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>

#include <pthread.h>
#include <sys/time.h>

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"

#include "comm/lists/ocs_Errors.h"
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

#if defined(ENABLE_DEBUG_CHECKS)
   std::atomic<ocs::comm::Thread::StartHook> start_hook{nullptr};   ///< see Thread::set_start_hook()
#endif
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
 * Signals the startup condition start() is blocked on. Must be the first thing a thread main function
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
   if (type_ == ThreadType::COMMLIB) {
      // labels the debug messages of the thread and sets the OS thread name; the threads of an application name
      // themselves before they get here
      component_set_thread_name(name_.c_str());
      component_set_thread_id(id_);
   } else {
      ocs_set_os_thread_name(name_.c_str());
   }

   /* set thread config data */
   if (set_current(this) != CL_RETVAL_OK) {
      printf("ocs::comm::Thread::set_current() error\n");
   }
   event_count_ = 0;

   ret_val = startup_condition_ != nullptr ? startup_condition_->trigger(false) : CL_RETVAL_PARAMS;

   if (ret_val == CL_RETVAL_OK) {
      // releases the creator polling in start()
      state_.store(ThreadState::RUNNING, std::memory_order_release);
   }
   DPRINTF_LAYER(COMMT_LAYER, "Thread::announce_startup() done");
   return ret_val;
}

/** @brief Let the thread be cancelled here, if a cancel is pending
 *
 * A thread that never calls this cannot be shut down: cancel() only marks it, and the mark takes
 * effect at the next cancellation point. Enables cancellation for one pthread_testcancel() and disables it again.
 * On a cancel the cleanup handlers run in the reverse order of their push: on_cancel() first (state
 * ThreadState::CANCELED), then the user cleanup function, then the handlers the caller pushed around this call.
 *
 * @return #CL_RETVAL_OK; does not return when the thread was cancelled
 */
int
ocs::comm::Thread::test_cancel() {
#ifdef CL_DO_COMMLIB_DEBUG
   gettimeofday(&last_cancel_test_time_, nullptr);
#endif

   // pthread_cleanup_push() and pthread_cleanup_pop() must be used in the same { ... } context

   pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, nullptr);
   if (cleanup_func_ != nullptr) {
      constexpr int execute_pop = 0;
      // push user cleanup function
      pthread_cleanup_push(reinterpret_cast<void (*)(void *)>(cleanup_func_), this) ;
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
   state_.store(ThreadState::EXIT, std::memory_order_release);
   DPRINTF_LAYER(COMMT_LAYER, "Thread::announce_exit() called");
   unset_current();
   return CL_RETVAL_OK;
}

/** @brief Sleep until this thread is triggered or the time runs out
 *
 * Counts the wait in #event_count_ and shows the state ThreadState::WAITING while it lasts. A trigger that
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

   event_count_ = event_count_ + 1;
   state_.store(ThreadState::WAITING, std::memory_order_release);
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "Thread::wait_for_event() start waiting ...");
#endif

   if (event_condition_ != nullptr) {
      ret = event_condition_->wait(sec, micro_sec);
   } else {
      // settings that were never set up or are cleaned up already
      DPRINTF_LAYER(COMMT_LAYER, "thread condition is nullptr");
      ret = CL_RETVAL_PARAMS;
   }

   state_.store(ThreadState::RUNNING, std::memory_order_release);
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "Thread::wait_for_event() wake up");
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

   if (event_condition_ == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   ret_val = event_condition_->trigger(false);
#if CL_DO_THREAD_DEBUG
   DPRINTF_LAYER(COMMT_LAYER, "Thread::trigger_event() called");
#endif
   return ret_val;
}

/** @brief Throw away the triggers queued for this thread
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS without an event condition, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Thread::clear_events() {
   if (event_condition_ == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return event_condition_->clear();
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
      thread_config->state_.store(ThreadState::CANCELED, std::memory_order_release);
      DPRINTF_LAYER(COMMT_LAYER, "Thread::on_cancel() called");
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
 *         start() or adopt_calling_thread() or after delete_current_key())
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
 *         start() or adopt_calling_thread() or after delete_current_key())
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
 * Called by start() and adopt_calling_thread(). The key is a generation number: a new one makes every Thread stored
 * before the last delete_current_key() invisible, as a newly created pthread key starts empty in every thread.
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
 * until the next start() or adopt_calling_thread().
 *
 * @return nothing
 */
void
ocs::comm::Thread::delete_current_key() {
   ocs::uti::ScopedMutex key_lock("current_key_mutex", &current_key_mutex);
   current_generation.store(0, std::memory_order_release);
}

#if defined(ENABLE_DEBUG_CHECKS)
/** @brief Install the test hook of start() (debug builds only, CS-3467)
 * @param hook the hook, nullptr removes it
 * @return nothing
 */
void
ocs::comm::Thread::set_start_hook(const StartHook hook) {
   start_hook.store(hook, std::memory_order_release);
}
#endif

/** @brief Fill the Thread and, with a start routine, create the pthread and wait until it has started
 *
 * Without a start routine the Thread is filled for the calling thread (a creator), and no thread is started.
 *
 * With one, fills the Thread, creates the pthread and blocks on the startup condition until the new thread calls
 * announce_startup() - so a successful return means the thread is really running, not merely created. The startup
 * is polled 60 times for 100 ms before it is given up.
 *
 * Previous contents are replaced, the name and the conditions they owned are released; conditions another thread
 * may still use are released with release() first, which reports a failure (CS-3468).
 *
 * @param name name of the thread, copied
 * @param id id of the thread
 * @param start_routine the thread's main function, nullptr for a creator
 * @param cleanup_func called when the thread ends, may be nullptr
 * @param user_data free for the thread's own use
 * @param thread_type what kind of thread this is
 * @return #CL_RETVAL_OK when the thread is up, #CL_RETVAL_PARAMS without a name,
 *         #CL_RETVAL_THREAD_START_TIMEOUT when it never signalled, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Thread::setup(const char *name, const int id, void *(*start_routine)(void *),
                         const ThreadCleanupFunc cleanup_func, void *user_data, const ThreadType thread_type) {
   int retry = 0;
   int ret_val;

   if (name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   // copied before the reset, in case name points into this Thread; out of memory terminates the process
   // (CS-3105), here and below
   std::string thread_name{name};
   // the atomic state_ makes the Thread neither copyable nor movable (CS-3471): destroying and constructing it in
   // place releases what it owned and resets every member, like assigning a fresh Thread
   std::destroy_at(this);
   std::construct_at(this);

   name_ = std::move(thread_name);

   id_ = id;

   type_ = thread_type;

   ret_val = ThreadCondition::create(&event_condition_);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   // published to the new thread by pthread_create()
   state_.store(ThreadState::STARTING, std::memory_order_relaxed);

   cleanup_func_ = cleanup_func;
   user_data_ = user_data;

   if (start_routine != nullptr) {
      has_pthread_ = true;
   }


   ret_val = ThreadCondition::create(&startup_condition_);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   create_current_key();

   if (start_routine != nullptr) {
      /* startup thread */
#if defined(ENABLE_DEBUG_CHECKS)
      if (const StartHook hook = start_hook.load(std::memory_order_acquire);
          hook != nullptr && hook(name_.c_str())) {
         // a start failure forced by a module test: the same path as a failing pthread_create()
         has_pthread_ = false;
         return CL_RETVAL_THREAD_CREATE_ERROR;
      }
#endif
      if (pthread_create(&pthread_, nullptr, start_routine, this) != 0) {
         // no thread to cancel or join
         has_pthread_ = false;
         return CL_RETVAL_THREAD_CREATE_ERROR;
      }


      /* wait for thread startup condition variable set */
      // pairs with the release store of announce_startup(): what the thread initialised before is visible
      while (state_.load(std::memory_order_acquire) == ThreadState::STARTING) {
         startup_condition_->wait(0, 100 * 1000);
         retry++;
         if (retry > 60) {
            return CL_RETVAL_THREAD_START_TIMEOUT;
         }
      }
   } else {
      /* this is creator thread setting */
      state_.store(ThreadState::CREATOR, std::memory_order_relaxed);
      if (set_current(this) != CL_RETVAL_OK) {
         DPRINTF_LAYER(COMMT_LAYER, "Thread::set_current() error for thread -> %s", name_.c_str());
      }
   }

   DPRINTF_LAYER(COMMT_LAYER, "setup complete for thread -> %s", name_.c_str());
   return CL_RETVAL_OK;
}

/** @brief Create a thread and wait until it has started
 *
 * Fills this Thread, creates the pthread with the Thread as its argument and blocks until the new thread has
 * called announce_startup(), at most about 6 s.
 *
 * @param name name of the thread, copied
 * @param id id of the thread
 * @param start_routine the thread's main function
 * @param cleanup_func called when the thread ends, may be nullptr
 * @param user_data free for the thread's own use
 * @param thread_type what kind of thread this is
 * @return #CL_RETVAL_OK when the thread is up, #CL_RETVAL_PARAMS without a name or a start routine,
 *         #CL_RETVAL_THREAD_START_TIMEOUT when it never signalled, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Thread::start(const char *name, const int id, void *(*start_routine)(void *),
                         const ThreadCleanupFunc cleanup_func, void *user_data, const ThreadType thread_type) {
   if (start_routine == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   return setup(name, id, start_routine, cleanup_func, user_data, thread_type);
}

/** @brief Fill this Thread for the calling thread, which becomes a creator
 *
 * No thread is started: the Thread gets the state ThreadState::CREATOR, no pthread, and becomes the current
 * Thread of the calling thread, which may then be triggered through it. The interactive job support registers its
 * main thread like this and calls announce_startup() on it afterwards.
 *
 * @param name name of the thread, copied
 * @param id id of the thread
 * @param thread_type what kind of thread this is
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS without a name, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Thread::adopt_calling_thread(const char *name, const int id, const ThreadType thread_type) {
   return setup(name, id, nullptr, nullptr, nullptr, thread_type);
}

/** @brief Wait for the thread to end
 *
 * Triggers the event of the thread first, so that a thread sleeping in wait_for_event() wakes up and reaches its
 * next cancel test or its end.
 *
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_THREAD_NOT_FOUND if no pthread was created, else a `CL_RETVAL_*`
 *         code
 */
int
ocs::comm::Thread::join() {
   if (!has_pthread_) {
      // no pthread was created: a creator, or a setup that failed before pthread_create()
      return CL_RETVAL_THREAD_NOT_FOUND;
   }

   trigger_event();

   DPRINTF_LAYER(COMMT_LAYER, "Thread::join() waiting for thread ...");

   /* wait for thread's end of life */
   if (pthread_join(pthread_, nullptr) != 0) {
      return CL_RETVAL_THREAD_JOIN_ERROR;
   }
   DPRINTF_LAYER(COMMT_LAYER, "Thread::join() done");
   return CL_RETVAL_OK;
}

/** @brief Release the conditions setup() made, clear the name and forget the pthread
 *
 * On #CL_RETVAL_MUTEX_CLEANUP_ERROR or #CL_RETVAL_CONDITION_CLEANUP_ERROR (a condition still in use) the condition
 * is kept and nothing after it is released.
 *
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
ocs::comm::Thread::release() {
   int ret_val;

   for (ThreadCondition::Ptr *condition : {&event_condition_, &startup_condition_}) {
      if (*condition != nullptr) {
         // destroyed here, so that its result is reported; a condition still in use is kept
         ret_val = ThreadCondition::destroy(condition);
         if (ret_val != CL_RETVAL_OK) {
            return ret_val;
         }
      }
   }

   if (!name_.empty()) {
      DPRINTF_LAYER(COMMT_LAYER, "cleanup for thread -> %s", name_.c_str());
   }

   name_.clear();
   has_pthread_ = false;
   pthread_ = pthread_t{};

   return CL_RETVAL_OK;
}

/** @brief Ask the thread to end
 *
 * Only cancels the thread; it does not wake it. A thread sleeping in wait_for_event() acts on the cancel at its next
 * cancel test, after a trigger or the end of its wait; join() triggers it before it waits.
 *
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_THREAD_NOT_FOUND if no pthread was created or the thread is gone,
 *         else #CL_RETVAL_UNKNOWN
 */
int
ocs::comm::Thread::cancel() {
   if (!has_pthread_) {
      // no pthread was created: a creator, or a setup that failed before pthread_create()
      return CL_RETVAL_THREAD_NOT_FOUND;
   }

   switch (pthread_cancel(pthread_)) {
      case 0:
         return CL_RETVAL_OK;
      case ESRCH:
         return CL_RETVAL_THREAD_NOT_FOUND;
      default:
         return CL_RETVAL_UNKNOWN;
   }
}

/** @brief The one letter state of this thread
 * @return the letter, see state_letter(ThreadState)
 */
const char *
ocs::comm::Thread::state_letter() const {
   return state_letter(state_.load(std::memory_order_relaxed));
}

/** @brief Turn a thread state into the letter that is shown for it
 *
 * Only the module tests and the test programs print these letters; no daemon or client does.
 *
 * @param thread_state the state, one of the ThreadState values or 0 before start()
 * @return `"r"` running, `"w"` waiting, `"d"` exited, `"s"` starting, `"c"` cancelled, `"m"` the main thread,
 *         `"?"` anything else
 */
const char *
ocs::comm::Thread::state_letter(const ThreadState thread_state) {
   switch (thread_state) {
      case ThreadState::RUNNING:
         return "r";
      case ThreadState::WAITING:
         return "w";
      case ThreadState::EXIT:
         return "d";
      case ThreadState::STARTING:
         return "s";
      case ThreadState::CANCELED:
         return "c";
      case ThreadState::CREATOR:
         return "m"; /* m for Main thread */
      default:
         return "?";
   }
}
