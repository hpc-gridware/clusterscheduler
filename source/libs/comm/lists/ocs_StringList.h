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
 * @brief A thread safe list of strings for the commlib (CS-3262)
 */

#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ocs::comm {

   /**
    * @brief A list of strings guarded by its own mutex
    *
    * Replaces the commlib string list on top of the raw list: the allowed host list of a handle and the queue of
    * lines for a debug client. Strings are kept as copies in append order, a string can be held more than once,
    * and every member function takes the list's mutex for its whole duration, so no caller ever holds an element
    * across calls. Walking is done on a snapshot, draining with take_all().
    */
   class StringList {
   public:
      /**
       * @brief Append a copy of a string at the end
       * @param text the string
       * @return nothing
       */
      void append(std::string_view text);

      /**
       * @brief Remove the first string equal to a text
       * @param text the text to look for
       * @return true if a string was removed, false if the list holds no such string
       */
      bool remove(std::string_view text);

      /**
       * @brief Whether the list holds a string equal to a text
       * @param text the text to look for
       * @return true if it does
       */
      [[nodiscard]] bool contains(std::string_view text) const;

      /**
       * @brief The number of strings
       * @return the number
       */
      [[nodiscard]] std::size_t size() const;

      /**
       * @brief Whether the list holds no string
       * @return true if it is empty
       */
      [[nodiscard]] bool empty() const;

      /**
       * @brief A copy of every string, in list order
       * @return the copies
       */
      [[nodiscard]] std::vector<std::string> snapshot() const;

      /**
       * @brief Take every string out of the list
       * @return the strings in list order; the list is empty afterwards
       */
      [[nodiscard]] std::vector<std::string> take_all();

   private:
      mutable std::mutex mutex_;          ///< guards strings_
      std::vector<std::string> strings_;  ///< the strings in append order
   };

} // namespace ocs::comm
