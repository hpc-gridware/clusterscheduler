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

#include <algorithm>
#include <utility>

#include "comm/lists/ocs_StringList.h"

namespace ocs::comm {

   /** @brief Append a copy of a string at the end
    * @param text the string
    * @return nothing
    * @throw std::bad_alloc if the copy cannot be had
    */
   void
   StringList::append(const std::string_view text) {
      const std::lock_guard<std::mutex> guard(mutex_);
      strings_.emplace_back(text);
   }

   /** @brief Remove the first string equal to a text
    * @param text the text to look for
    * @return true if a string was removed, false if the list holds no such string
    */
   bool
   StringList::remove(const std::string_view text) {
      const std::lock_guard<std::mutex> guard(mutex_);
      const auto it = std::find(strings_.begin(), strings_.end(), text);
      if (it == strings_.end()) {
         return false;
      }
      strings_.erase(it);
      return true;
   }

   /** @brief Whether the list holds a string equal to a text
    * @param text the text to look for
    * @return true if it does
    */
   bool
   StringList::contains(const std::string_view text) const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return std::find(strings_.begin(), strings_.end(), text) != strings_.end();
   }

   /** @brief The number of strings
    * @return the number
    */
   std::size_t
   StringList::size() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return strings_.size();
   }

   /** @brief Whether the list holds no string
    * @return true if it is empty
    */
   bool
   StringList::empty() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return strings_.empty();
   }

   /** @brief A copy of every string, in list order
    * @return the copies
    * @throw std::bad_alloc if the copies cannot be had
    */
   std::vector<std::string>
   StringList::snapshot() const {
      const std::lock_guard<std::mutex> guard(mutex_);
      return strings_;
   }

   /** @brief Take every string out of the list
    * @return the strings in list order; the list is empty afterwards
    */
   std::vector<std::string>
   StringList::take_all() {
      std::vector<std::string> taken;
      const std::lock_guard<std::mutex> guard(mutex_);
      taken.swap(strings_);
      return taken;
   }

} // namespace ocs::comm
