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
 * @brief The commlib log message queue on a std::vector (CS-3262)
 */

#include <atomic>
#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

#include "comm/lists/cl_list_types.h"

namespace ocs::comm {

   /**
    * @brief One queued log message
    *
    * Logging does not write; it appends one of these and returns, so that a thread holding a connection lock
    * never blocks on the log file. A flush hands the queued entries to the application's flush function.
    */
   struct LogEntry {
      std::string parameter;    ///< additional text appended to the message, empty when there is none
      std::string message;      ///< the message itself
      std::string thread_name;  ///< name of the thread that logged it
      int thread_id{0};         ///< id of that thread
      int thread_state{0};      ///< the thread's state at the time
      cl_log_t type{CL_LOG_OFF};  ///< the level it was logged at
      std::string module_name;  ///< where it came from, `function [file/line]`
   };

   /**
    * @brief The commlib log list: a queue of log entries and the function that writes them out
    *
    * Replaces the log list on top of the raw list. Two mutexes:
    *   - the list mutex guards the entries only. Appending holds it for one push_back, a flush holds it only to
    *     swap the entries out, so a slow flush function never slows down a thread that logs;
    *   - the flush mutex is held around taking the entries out and calling the flush function. It serialises
    *     the flushes, so two threads flushing at once hand their batches to the flush function in the order the
    *     entries were logged.
    *
    * The flush function runs without the list mutex. A log call it makes itself, directly or through a function
    * it calls, only queues: the nested flush of the same list in the same thread returns at once instead of
    * taking the flush mutex again (which is not recursive), and the entry is written by the next flush.
    * current_flush() tells the logging functions that the calling thread is inside a flush function.
    *
    * A flush function must not set up or clean up a log list. An application thread (one without commlib thread
    * settings) logs to and flushes the global log list under the global log list mutex of cl_log_list.cc, so a
    * slow flush function there still delays the other application threads; commlib threads are not delayed.
    */
   class LogList {
   public:
      /**
       * @brief Create an empty log list
       * @param flush_type when queued entries are written out
       * @param flush_function the application's writer, must not be nullptr
       * @param creator_settings the settings of the thread that created the list, owned by the caller
       */
      LogList(cl_log_list_flush_method_t flush_type, cl_log_func_t flush_function,
              cl_thread_settings_t *creator_settings);

      /** @brief Not copyable: the list owns its mutexes */
      LogList(const LogList &) = delete;

      /**
       * @brief Not copyable: the list owns its mutexes
       * @return nothing, deleted
       */
      LogList &operator=(const LogList &) = delete;

      /**
       * @brief Whether a message of a level is to be queued
       * @param type the level of the message
       * @return true if the list's level is not CL_LOG_OFF and at least @p type
       */
      [[nodiscard]] bool passes(cl_log_t type) const noexcept;

      /**
       * @brief The level up to which messages are queued
       * @return the level
       */
      [[nodiscard]] cl_log_t level() const noexcept;

      /**
       * @brief Set the level up to which messages are queued
       * @param level the new level
       * @return nothing
       */
      void set_level(cl_log_t level) noexcept;

      /**
       * @brief When queued entries are written out
       * @return the flush method given at creation
       */
      [[nodiscard]] cl_log_list_flush_method_t flush_type() const noexcept;

      /**
       * @brief The settings of the thread that created the list
       * @return the settings given at creation
       */
      [[nodiscard]] cl_thread_settings_t *creator_settings() const noexcept;

      /**
       * @brief Queue one entry at the end
       * @param entry the entry
       * @return nothing
       */
      void append(LogEntry &&entry);

      /**
       * @brief The number of queued entries
       * @return the number
       */
      [[nodiscard]] std::size_t size() const;

      /**
       * @brief Hand every queued entry to the flush function
       *
       * Serialised with every other flush of this list. Called from inside the flush function of this list in the
       * same thread it returns at once and leaves the entries queued.
       *
       * @return #CL_RETVAL_OK if nothing was queued or called nested, else the result of the flush function
       */
      int flush();

      /**
       * @brief The log list whose flush function the calling thread is running
       * @return the list, or nullptr when the calling thread is not inside a flush function
       */
      [[nodiscard]] static LogList *current_flush() noexcept;

   private:
      mutable std::mutex mutex_;                     ///< guards entries_
      std::vector<LogEntry> entries_;                ///< the queued entries in the order they were logged
      std::mutex flush_mutex_;                       ///< serialises the flushes, held around the flush function
      std::atomic<cl_log_t> level_{CL_LOG_WARNING};  ///< the level up to which messages are queued
      const cl_log_list_flush_method_t flush_type_;  ///< when queued entries are written out
      const cl_log_func_t flush_function_;           ///< the application's writer
      cl_thread_settings_t *const creator_settings_; ///< settings of the creating thread, owned by the caller
   };

} // namespace ocs::comm
