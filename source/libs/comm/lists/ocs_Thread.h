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
 * @brief A thread of the commlib thread layer: its identity, state, conditions and lifecycle (CS-3760)
 *
 * A thin layer over pthreads that gives every thread a name, an id, a state and an event condition it can sleep
 * on, so that the commlib and the qmaster can list their threads and wake one of them without knowing what it does.
 * Starting, cancelling, joining and releasing a thread are methods of Thread, and so is what a thread does from
 * inside itself - announce its start and its end, sleep on and be woken through its event condition, test for a
 * cancel, find its own Thread.
 *
 * ## Writing a thread function
 *
 * A thread implementation receives an ocs::comm::Thread pointer and must bracket itself:
 *
 * @code
 * void *timeout_thread_main(void *t_conf) {
 *    auto *thread_config = (ocs::comm::Thread *)t_conf;
 *    pthread_cleanup_push(ocs::comm::Thread::on_cancel, (void *)thread_config);
 *
 *    // ... initialisation
 *
 *    thread_config->announce_startup();
 *
 *    // ... thread main
 *
 *    thread_config->announce_exit();
 *    pthread_cleanup_pop(0);
 *    return nullptr;
 * }
 * @endcode
 *
 * Thread::announce_startup() releases the creator, which is waiting on the startup condition; without it
 * Thread::start() times out. The `pthread_cleanup_push` is what keeps the state correct when the thread is
 * cancelled rather than returning.
 */

#include <atomic>
#include <memory>
#include <string>

#include <pthread.h>
#include <sys/time.h>

#include "comm/lists/ocs_ThreadCondition.h"

namespace ocs::comm {
   class Thread;
   struct ThreadTestAccess;

   /** @brief The state of a thread, the value of Thread::state()
    *
    * The numeric values are the ones of the former `CL_THREAD_*` macros. Thread::state_letter() gives the letter
    * shown for each.
    */
   enum class ThreadState : int {
      STARTING = 1,   ///< Created, has not reached Thread::announce_startup() yet, shown as `s`
      RUNNING = 2,    ///< Doing work, shown as `r`
      WAITING = 3,    ///< Sleeping in Thread::wait_for_event(), shown as `w`
      EXIT = 4,       ///< Left its main function, shown as `d`
      CANCELED = 5,   ///< Cancelled rather than returned, shown as `c`
      CREATOR = 6     ///< Not a created thread at all: one set up by Thread::adopt_calling_thread(), shown as `m`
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
    *
    * A Thread is started with start() (or set up for the calling thread with adopt_calling_thread()), asked to end
    * with cancel(), waited for with join() and has its conditions released with release(). The destructor never
    * cancels or joins; it only frees what release() did not.
    */
   class Thread {
   public:
      /** @brief An empty Thread, state 0 and without conditions or pthread, filled by start() or
       * adopt_calling_thread() */
      Thread() = default;

      /** @name Lifecycle, called by the creator or another thread
       * @{ */
      int start(const char *name, int id, void *(*start_routine)(void *), ThreadCleanupFunc cleanup_func,
                void *user_data, ThreadType thread_type);
      int adopt_calling_thread(const char *name, int id, ThreadType thread_type);
      int cancel();
      int join();
      int release();
      /** @} */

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

      /** @name Identity and state
       * @{ */

      /** @brief The name of the thread, as it appears in logs and in `qping -info`
       * @return the name, empty before start() and after release()
       */
      [[nodiscard]] const std::string &name() const {
         return name_;
      }

      /** @brief The id of the thread
       * @return the id given to start() or adopt_calling_thread(), 0 before
       */
      [[nodiscard]] int id() const {
         return id_;
      }

      /** @brief What kind of thread this is
       * @return the type given to start() or adopt_calling_thread(), ThreadType::UNDEFINED before
       */
      [[nodiscard]] ThreadType type() const {
         return type_;
      }

      /** @brief The state of the thread
       *
       * Loaded with acquire, so that what the thread did before it stored the state is visible to the caller.
       *
       * @return the state, 0 before start() or adopt_calling_thread()
       */
      [[nodiscard]] ThreadState state() const {
         return state_.load(std::memory_order_acquire);
      }

      [[nodiscard]] const char *state_letter() const;
      static const char *state_letter(ThreadState thread_state);

      /** @brief The data given to start(), free for the thread's own use
       * @return the data, nullptr if none
       */
      [[nodiscard]] void *user_data() const {
         return user_data_;
      }

      /** @brief Replace the data of the thread
       * @param user_data the new data, may be nullptr
       * @return nothing
       */
      void set_user_data(void *user_data) {
         user_data_ = user_data;
      }

      /** @brief When the thread last called test_cancel(); only set with CL_DO_COMMLIB_DEBUG
       * @return the time, zero if never set
       */
      [[nodiscard]] const struct timeval &last_cancel_test_time() const {
         return last_cancel_test_time_;
      }

      /** @brief The pthread of the thread, for a caller that signals, cancels or joins it itself
       *
       * Only meaningful while has_pthread() is true; the scheduler copies it to join its thread after the Thread
       * was freed, the signaler sends it a signal.
       *
       * @return the pthread, a value-initialised pthread_t if there is none
       */
      [[nodiscard]] pthread_t native_handle() const {
         return pthread_;
      }

      /** @brief Whether start() created a pthread for this thread that release() has not forgotten yet
       * @return true if there is a pthread; false for a creator thread and before start() or after release()
       */
      [[nodiscard]] bool has_pthread() const {
         return has_pthread_;
      }
      /** @} */

#if defined(ENABLE_DEBUG_CHECKS)
      /** @brief Test hook of start() (debug builds only, CS-3467)
       * @param thread_name the name of the thread about to be started
       * @return true if the start shall fail as if pthread_create() had failed
       */
      using StartHook = bool (*)(const char *thread_name);

      static void set_start_hook(StartHook hook);
#endif

   private:
      friend struct ThreadTestAccess;   ///< module tests look at the event counter and the conditions

      int setup(const char *name, int id, void *(*start_routine)(void *), ThreadCleanupFunc cleanup_func,
                void *user_data, ThreadType thread_type);
      static void set_default_cancel_method();

      /** @brief When the thread last called test_cancel() - a thread that stops testing can no longer be
       * cancelled. Only set with CL_DO_COMMLIB_DEBUG; a member in every build, so that the layout of the class
       * does not depend on the flag of a translation unit (CS-3262). */
      struct timeval last_cancel_test_time_{};
      std::string name_;   ///< Name of the thread, as it appears in logs and in `qping -info`
      int id_{0};          ///< Id of the thread
      /** @brief The state of the thread, 0 before setup()
       *
       * Written by the thread itself and read by others: setup() polls it until the new thread has left
       * ThreadState::STARTING. The thread stores every state with release, setup() loads it with acquire, so
       * whatever state it sees, it sees what the thread initialised before; the creator's own stores and
       * state_letter() are relaxed (CS-3471). The atomic makes the class neither copyable nor movable, so setup()
       * resets a thread by destroying and constructing it in place. */
      std::atomic<ThreadState> state_{static_cast<ThreadState>(0)};
      unsigned long event_count_{0};   ///< How often wait_for_event() has returned
      pthread_t pthread_{};            ///< The pthread itself; only valid while has_pthread_ is set
      bool has_pthread_{false};        ///< Whether pthread_ holds a pthread; never for a creator thread
      /** @name Conditions
       * Made by ThreadCondition::create() in setup() and released by release() through ThreadCondition::destroy(),
       * whose failure (a condition still in use) release() reports and which then keeps the condition. Owned
       * through a std::unique_ptr rather than by value: a condition is made with a result code, may be kept after
       * a failed release, and a thread is reset in place by setup(). A thread that is never released, such as the
       * static one a thread registers itself with, releases them when it is destroyed, through the deleter of the
       * pointer (CS-3468).
       * @{ */
      ThreadCondition::Ptr event_condition_;     ///< What the thread sleeps on and is woken through
      ThreadCondition::Ptr startup_condition_;   ///< What the creator waits on until announce_startup() signals it
      /** @} */
      ThreadCleanupFunc cleanup_func_{nullptr};   ///< Called when the thread ends
      ThreadType type_{ThreadType::UNDEFINED};    ///< What kind of thread this is
      void *user_data_{nullptr};                  ///< Free for the thread's own use
   };
} // namespace ocs::comm
