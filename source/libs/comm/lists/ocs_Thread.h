#pragma once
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
 * @brief A thread of the commlib thread layer: its identity, state and conditions (CS-3760)
 *
 * What a thread does from inside itself - announce its start and its end, sleep on and be woken through its event
 * condition, test for a cancel, find its own Thread - are methods of Thread. The functions that start, cancel,
 * join and clean up a thread are still the free `cl_thread_*` functions of cl_thread.h; they take a Thread.
 */

#include <atomic>
#include <memory>
#include <string>

#include <pthread.h>
#include <sys/time.h>

#include "comm/lists/ocs_ThreadCondition.h"

namespace ocs::comm {
   struct Thread;

   /** @brief The state of a thread, the value of Thread::thread_state
    *
    * The numeric values are the ones of the former `CL_THREAD_*` macros. cl_thread_convert_state_id() gives the
    * letter shown for each.
    */
   enum class ThreadState : int {
      STARTING = 1,   ///< Created, has not reached Thread::announce_startup() yet, shown as `s`
      RUNNING = 2,    ///< Doing work, shown as `r`
      WAITING = 3,    ///< Sleeping in Thread::wait_for_event(), shown as `w`
      EXIT = 4,       ///< Left its main function, shown as `d`
      CANCELED = 5,   ///< Cancelled rather than returned, shown as `c`
      CREATOR = 6     ///< Not a created thread at all: the one that called cl_thread_setup(), shown as `m`
   };

   /** @brief What kind of thread this is
    *
    * The commlib does not act on most of these; they exist so that a thread can be identified in a listing, and
    * so that the qmaster's threads can be told apart. Only #ThreadType::COMMLIB has behaviour attached, and it
    * must not be given to a thread created outside the commlib. The numeric values are the ones of the former
    * `CL_TT_*` enumerators.
    */
   enum class ThreadType : int {
      UNDEFINED = 0,  ///< Unset
      CREATOR,        ///< The `main()` thread, which created the others
      COMMLIB,        ///< A commlib thread - never set this on a thread created elsewhere
      LISTENER,       ///< qmaster: accepts GDI requests
      WORKER,         ///< qmaster: carries them out
      READER,         ///< qmaster: serves read-only requests
      EVENT_MASTER,   ///< qmaster: distributes events
      EVENT_MIRROR,   ///< qmaster: keeps a mirrored copy of the master lists
      SCHEDULER,      ///< qmaster: the scheduler
      SIGNALER,       ///< qmaster: turns signals into events
      UNUSED,         ///< qmaster: unused
      TIMER,          ///< qmaster: recurring tasks
      IJS,            ///< Interactive job support
      IJS_REGISTER,   ///< Interactive job support, registration
      USER1,          ///< Free for an application
      USER2,          ///< Free for an application
      USER3,          ///< Free for an application
      USER4,          ///< Free for an application
      USER5           ///< Free for an application
   };

   /** @brief Called when a thread ends, however it ends
    *
    * @param thread_config the thread
    * @return nothing
    */
   using ThreadCleanupFunc = void (*)(Thread *thread_config);

   /** @brief Everything the commlib knows about one thread
    *
    * Each thread holds a pointer to its own, reachable from inside the thread with Thread::current().
    * The members are still public: the free `cl_thread_*` functions and the module tests write them.
    */
   struct Thread {
      /** @brief When the thread last called Thread::test_cancel() - a thread that stops testing can no longer
       * be cancelled. Only set with CL_DO_COMMLIB_DEBUG; a member in every build, so that the layout of the struct
       * does not depend on the flag of a translation unit (CS-3262). */
      struct timeval thread_last_cancel_test_time{};
      std::string thread_name;       ///< Name of the thread, as it appears in logs and in `qping -info`
      int thread_id{0};              ///< Id of the thread
      /** @brief The state of the thread, 0 before cl_thread_setup()
       *
       * Written by the thread itself and read by others: cl_thread_setup() polls it until the new thread has left
       * ThreadState::STARTING. The thread stores every state with release, cl_thread_setup() loads it with acquire,
       * so whatever state it sees, it sees what the thread initialised before; the creator's own stores and the
       * readers that only print the state are relaxed (CS-3471). The atomic makes the struct neither copyable
       * nor movable, so cl_thread_setup() resets a thread by destroying and constructing it in place. */
      std::atomic<ThreadState> thread_state{static_cast<ThreadState>(0)};
      unsigned long thread_event_count{0};   ///< How often Thread::wait_for_event() has returned
      std::unique_ptr<pthread_t> thread_pointer;   ///< The pthread itself; empty for a creator thread
      /** @name Conditions
       * Made by ThreadCondition::create() in cl_thread_setup() and released by cl_thread_cleanup() through
       * ThreadCondition::destroy(), whose failure (a condition still in use) cl_thread_cleanup() reports and
       * which then keeps the condition. Owned through a std::unique_ptr rather than by value: a condition is made
       * with a result code, may be kept after a failed release, and a thread is reset in place by
       * cl_thread_setup(). A thread that is never cleaned up, such as the static one a thread registers itself
       * with, releases them when it is destroyed, through the deleter of the pointer (CS-3468).
       * @{ */
      ThreadCondition::Ptr thread_event_condition;   ///< What the thread sleeps on and is woken through
      /** @brief What the creator waits on until Thread::announce_startup() signals it */
      ThreadCondition::Ptr thread_startup_condition;
      /** @} */
      ThreadCleanupFunc thread_cleanup_func{nullptr};      ///< Called when the thread ends
      ThreadType thread_type{ThreadType::UNDEFINED};       ///< What kind of thread this is
      void *thread_user_data{nullptr};    ///< Free for the thread's own use

      /** @name Called by the thread itself
       * @{ */
      int announce_startup();
      int test_cancel();
      int announce_exit();
      int wait_for_event(long sec, long micro_sec);
      /** @} */

      int trigger_event();
      int clear_events();

      static void on_cancel(void *thread);

      /** @name The Thread of the calling thread
       * @{ */
      static Thread *current();
      static int set_current(Thread *thread);
      static int unset_current();
      static void create_current_key();
      static void delete_current_key();
      /** @} */

   private:
      static void set_default_cancel_method();
   };
} // namespace ocs::comm
