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
 * @brief The commlib parameters, name/value pairs on a std::vector (CS-3262)
 */

#include <algorithm>

#include "comm/lists/ocs_ParameterList.h"

namespace ocs::comm {

   /** @brief The pair of a name
    * @param name the name, compared exactly
    * @return the pair, or end() if the list holds no such name
    */
   std::vector<ParameterList::Parameter>::iterator
   ParameterList::find(const std::string_view name) {
      return std::find_if(parameters_.begin(), parameters_.end(),
                          [name](const Parameter &parameter) { return parameter.name == name; });
   }

   /** @brief The pair of a name
    * @param name the name, compared exactly
    * @return the pair, or end() if the list holds no such name
    */
   std::vector<ParameterList::Parameter>::const_iterator
   ParameterList::find(const std::string_view name) const {
      return std::find_if(parameters_.begin(), parameters_.end(),
                          [name](const Parameter &parameter) { return parameter.name == name; });
   }

   /** @brief Set the value of a name, appending the pair at the end if the name is not held yet
    * @param name the name, compared exactly
    * @param value the value
    * @return true if the pair was appended, false if the value of a held name was replaced
    * @throw std::bad_alloc if a copy cannot be had
    */
   bool
   ParameterList::set(const std::string_view name, const std::string_view value) {
      const auto it = find(name);
      if (it != parameters_.end()) {
         it->value = value;
         return false;
      }
      parameters_.push_back(Parameter{std::string(name), std::string(value)});
      return true;
   }

   /** @brief Remove the pair of a name
    * @param name the name, compared exactly
    * @return true if a pair was removed, false if the list holds no such name
    */
   bool
   ParameterList::remove(const std::string_view name) {
      const auto it = find(name);
      if (it == parameters_.end()) {
         return false;
      }
      parameters_.erase(it);
      return true;
   }

   /** @brief The value of a name
    * @param name the name, compared exactly
    * @return a copy of the value, or no value if the list holds no such name
    * @throw std::bad_alloc if the copy cannot be had
    */
   std::optional<std::string>
   ParameterList::get(const std::string_view name) const {
      const auto it = find(name);
      if (it == parameters_.end()) {
         return std::nullopt;
      }
      return it->value;
   }

   /** @brief The whole list as one string
    * @return the pairs as `name=value`, joined by `:` in list order; the empty string for an empty list
    * @throw std::bad_alloc if the string cannot be had
    */
   std::string
   ParameterList::to_string() const {
      std::string result;
      for (const Parameter &parameter : parameters_) {
         if (!result.empty()) {
            result += ':';
         }
         result += parameter.name;
         result += '=';
         result += parameter.value;
      }
      return result;
   }

   /** @brief The number of pairs
    * @return the number
    */
   std::size_t
   ParameterList::size() const noexcept {
      return parameters_.size();
   }

   /** @brief Whether the list holds no pair
    * @return true if it is empty
    */
   bool
   ParameterList::empty() const noexcept {
      return parameters_.empty();
   }

} // namespace ocs::comm
