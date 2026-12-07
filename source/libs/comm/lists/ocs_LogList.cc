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

#include <utility>

#include "comm/lists/cl_errors.h"
#include "comm/lists/ocs_LogList.h"

namespace ocs::comm {

   namespace {
      /** @brief The log list whose flush function this thread is running, nullptr outside of a flush function */
      thread_local LogList *flushing_list = nullptr;

      /** @brief Marks the calling thread as running the flush function of a list for the lifetime of the object */
      class FlushingMark {
      public:
         /**
          * @brief Mark the calling thread as flushing a list
          * @param list the list
          */
         explicit FlushingMark(LogList *list) noexcept : previous_(flushing_list) {
            flushing_list = list;
         }

         /** @brief Not copyable: the mark is restored once */
         FlushingMark(const FlushingMark &) = delete;

         /**
          * @brief Not copyable: the mark is restored once
          * @return nothing, deleted
          */
         FlushingMark &operator=(const FlushingMark &) = delete;

         /** @brief Restore the mark the calling thread had before */
         ~FlushingMark() {
            flushing_list = previous_;
         }

      private:
         LogList *previous_; ///< the list flushed further out in this thread, normally nullptr
      };
   } // namespace

   /** @brief Create an empty log list
    * @param flush_type when queued entries are written out
    * @param flush_function the application's writer, must not be nullptr
    * @param creator_settings the settings of the thread that created the list, owned by the caller
    */
   LogList::LogList(const cl_log_list_flush_method_t flush_type, const cl_log_func_t flush_function,
                    cl_thread_settings_t *const creator_settings)
      : flush_type_(flush_type), flush_function_(flush_function), creator_settings_(creator_settings) {
   }

   /** @brief Whether a message of a level is to be queued
    * @param type the level of the message
    * @return true if the list's level is not CL_LOG_OFF and at least @p type
    */
   bool
   LogList::passes(const cl_log_t type) const noexcept {
      const cl_log_t current = level_.load();
      return current != CL_LOG_OFF && current >= type;
   }

   /** @brief The level up to which messages are queued
    * @return the level
    */
   cl_log_t
   LogList::level() const noexcept {
      return level_.load();
   }

   /** @brief Set the level up to which messages are queued
    * @param level the new level
    * @return nothing
    */
   void
   LogList::set_level(const cl_log_t level) noexcept {
      level_.store(level);
   }

   /** @brief When queued entries are written out
    * @return the flush method given at creation
    */
   cl_log_list_flush_method_t
   LogList::flush_type() const noexcept {
      return flush_type_;
   }

   /** @brief The settings of the thread that created the list
    * @return the settings given at creation
    */
   cl_thread_settings_t *
   LogList::creator_settings() const noexcept {
      return creator_settings_;
   }

   /** @brief Queue one entry at the end
    * @param entry the entry
    * @return nothing
    * @throw std::bad_alloc if the list cannot grow
    */
   void
   LogList::append(LogEntry &&entry) {
      const std::lock_guard<std::mutex> guard(mutex_);
      entries_.push_back(std::move(entry));
   }

   /** @brief The number of queued entries
    * @return the number
    */
   std::size_t
   LogList::size() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return entries_.size();
   }

   /** @brief Hand every queued entry to the flush function
    *
    * The flush mutex is taken before the entries are swapped out and held until the flush function returns, so
    * batches reach the flush function in the order their entries were logged. The list mutex is held only for the
    * swaps. A call from inside the flush function of this list in the same thread returns at once: the flush
    * mutex is not recursive, and the entry the flush function logged is written by the next flush. The emptied
    * batch goes back into the list when nothing was queued meanwhile, so the list keeps its capacity.
    *
    * @return #CL_RETVAL_OK if nothing was queued or called nested, else the result of the flush function
    */
   int
   LogList::flush() {
      if (flushing_list == this) {
         return CL_RETVAL_OK;
      }

      const std::lock_guard<std::mutex> flush_guard(flush_mutex_);
      std::vector<LogEntry> batch;
      {
         const std::lock_guard<std::mutex> guard(mutex_);
         batch.swap(entries_);
      }
      if (batch.empty()) {
         return CL_RETVAL_OK;
      }

      int ret_val;
      {
         const FlushingMark mark(this);
         ret_val = flush_function_(batch);
      }

      batch.clear();
      const std::lock_guard<std::mutex> guard(mutex_);
      if (entries_.empty()) {
         entries_.swap(batch);
      }
      return ret_val;
   }

   /** @brief The log list whose flush function the calling thread is running
    * @return the list, or nullptr when the calling thread is not inside a flush function
    */
   LogList *
   LogList::current_flush() noexcept {
      return flushing_list;
   }

} // namespace ocs::comm
