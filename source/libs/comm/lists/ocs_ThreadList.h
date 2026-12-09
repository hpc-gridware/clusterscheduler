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
 * @brief The thread list of the commlib and of its users (CS-3262 step 8i)
 *
 * Replaces the thread list on the raw list. The list owns the settings of its threads; a pointer to them stays
 * valid as long as the thread is in the list, which is why the entries are held by std::unique_ptr in a std::list
 * (Q4 of the commlib redesign).
 */

#include <cstddef>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <vector>

#include <pthread.h>

#include "comm/lists/cl_thread.h"

namespace ocs::comm {

   class LogList;

   /**
    * @brief A list of threads, each started by the list and owning its settings
    *
    * Every member call holds the list's own mutex. Starting, shutting down and joining a thread happen outside it,
    * so a thread may look itself or others up in the list while it starts or ends.
    */
   class ThreadList {
      using Entries = std::list<std::unique_ptr<cl_thread_settings_t>>;

      mutable std::mutex mutex_;   ///< guards entries_
      Entries entries_;            ///< the threads, in the order they were added

      /**
       * @brief The entry of a thread; the caller holds the mutex
       * @param thread the settings of the thread
       * @return the entry, or entries_.end()
       */
      Entries::iterator find_locked(const cl_thread_settings_t *thread);

      /**
       * @brief Shut a thread down, wait for it and free it
       * @param thread the thread, no longer in the list
       * @param join whether to shut the thread down and wait for its end; without, it is only cleaned up
       * @return #CL_RETVAL_OK, else the first error of shutdown, join and cleanup
       */
      static int finish_thread(std::unique_ptr<cl_thread_settings_t> thread, bool join);

   public:
      ThreadList() = default;

      /**
       * @brief Free the list; threads still in it are left alone, their settings are not freed
       *
       * A thread still in the list may run, so freeing its settings could pull them away under it. The old
       * cl_thread_list_cleanup() refused a list that was not empty and kept everything for the same reason.
       */
      ~ThreadList();

      ThreadList(const ThreadList &) = delete;
      ThreadList &operator=(const ThreadList &) = delete;

      /**
       * @brief Start a thread and put it in the list
       *
       * Wraps cl_thread_setup(), so it returns only once the new thread has reached cl_thread_func_startup().
       *
       * @param new_thread receives the settings of the new thread, nullptr on failure
       * @param log_list the commlib log list, may be nullptr
       * @param name the thread name
       * @param id the thread id
       * @param start_routine what the thread runs
       * @param cleanup_func called when the thread ends, may be nullptr
       * @param user_data handed to the thread
       * @param thread_type what kind of thread it is
       * @return #CL_RETVAL_OK, #CL_RETVAL_PARAMS, or the error of cl_thread_setup()
       */
      int create_thread(cl_thread_settings_t **new_thread, LogList *log_list, const char *name, int id,
                        void *(*start_routine)(void *), cl_thread_cleanup_func_t cleanup_func, void *user_data,
                        cl_thread_type_t thread_type);

      /**
       * @brief Take a thread out of the list, shut it down, wait for it and free it
       * @param thread the thread
       * @return #CL_RETVAL_OK, #CL_RETVAL_PARAMS for nullptr, #CL_RETVAL_THREAD_NOT_FOUND, or the first error of
       *         shutdown, join and cleanup
       */
      int delete_thread(cl_thread_settings_t *thread);

      /**
       * @brief Take a thread out of the list and free it without shutting it down or waiting for it
       *
       * For a thread that has ended or may be blocked in a call that does not return; waiting would hang the
       * caller. As before, the thread is not cancelled.
       *
       * @param thread the thread
       * @return #CL_RETVAL_OK, #CL_RETVAL_PARAMS for nullptr, #CL_RETVAL_THREAD_NOT_FOUND, or the error of cleanup
       */
      int delete_thread_without_join(cl_thread_settings_t *thread);

      /**
       * @brief Take the thread with an id out of the list, shut it down, wait for it and free it
       * @param id the thread id
       * @return #CL_RETVAL_OK, #CL_RETVAL_PARAMS if no thread has the id, or the first error of shutdown, join and
       *         cleanup
       */
      int delete_thread_by_id(int id);

      /**
       * @brief Take a thread out of the list without shutting it down
       *
       * The caller owns the settings afterwards and must call cl_thread_cleanup() before it frees them.
       *
       * @param thread the thread
       * @return the settings, nullptr if the thread is not in the list
       */
      std::unique_ptr<cl_thread_settings_t> remove(const cl_thread_settings_t *thread);

      /**
       * @brief Find a thread by its id
       * @param id the thread id
       * @return the settings, valid while the thread is in the list, or nullptr
       */
      [[nodiscard]] cl_thread_settings_t *find_by_id(int id) const;

      /**
       * @brief Find a thread by its name
       * @param name the thread name, may be nullptr
       * @return the settings, valid while the thread is in the list, or nullptr
       */
      [[nodiscard]] cl_thread_settings_t *find_by_name(const char *name) const;

      /**
       * @brief Find a thread by its pthread
       * @param thread the pthread, may be nullptr
       * @return the settings, valid while the thread is in the list, or nullptr
       */
      [[nodiscard]] cl_thread_settings_t *find_by_self(const pthread_t *thread) const;

      /**
       * @brief The first thread of the list
       * @return the settings, valid while the thread is in the list, or nullptr for an empty list
       */
      [[nodiscard]] cl_thread_settings_t *first() const;

      /**
       * @brief The threads of the list, in order
       * @return the settings, each valid while its thread is in the list
       */
      [[nodiscard]] std::vector<cl_thread_settings_t *> threads() const;

      /**
       * @brief Call a function for each thread under the list mutex, so that no thread can be deleted meanwhile
       *
       * The function must not call the list.
       *
       * @param fn called with the settings of each thread, in order
       * @return nothing
       */
      void for_each(const std::function<void(const cl_thread_settings_t &)> &fn) const;

      /**
       * @brief Number of threads
       * @return the number of threads in the list
       */
      [[nodiscard]] std::size_t size() const;
   };

} // namespace ocs::comm
