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
 * @brief The commlib parameters, name/value pairs on a std::vector (CS-3262)
 */

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ocs::comm {

   /**
    * @brief An ordered list of name/value pairs, at most one pair per name
    *
    * Replaces the commlib parameter list on top of the raw list. Pairs are kept as copies in the order their names
    * were first set; setting a name that is held already replaces its value. The list has no lock of its own: the
    * one instance in the commlib is reached only under `cl_com_parameter_list_mutex`, which also guards its
    * creation and deletion.
    */
   class ParameterList {
   public:
      /**
       * @brief Set the value of a name, appending the pair at the end if the name is not held yet
       * @param name the name, compared exactly
       * @param value the value
       * @return true if the pair was appended, false if the value of a held name was replaced
       */
      bool set(std::string_view name, std::string_view value);

      /**
       * @brief Remove the pair of a name
       * @param name the name, compared exactly
       * @return true if a pair was removed, false if the list holds no such name
       */
      bool remove(std::string_view name);

      /**
       * @brief The value of a name
       * @param name the name, compared exactly
       * @return a copy of the value, or no value if the list holds no such name
       */
      [[nodiscard]] std::optional<std::string> get(std::string_view name) const;

      /**
       * @brief The whole list as one string
       * @return the pairs as `name=value`, joined by `:` in list order; the empty string for an empty list
       */
      [[nodiscard]] std::string to_string() const;

      /**
       * @brief The number of pairs
       * @return the number
       */
      [[nodiscard]] std::size_t size() const noexcept;

      /**
       * @brief Whether the list holds no pair
       * @return true if it is empty
       */
      [[nodiscard]] bool empty() const noexcept;

   private:
      /** @brief One name/value pair */
      struct Parameter {
         std::string name;   ///< the name
         std::string value;  ///< the value
      };

      /**
       * @brief The pair of a name
       * @param name the name, compared exactly
       * @return the pair, or end() if the list holds no such name
       */
      std::vector<Parameter>::iterator find(std::string_view name);

      /**
       * @brief The pair of a name
       * @param name the name, compared exactly
       * @return the pair, or end() if the list holds no such name
       */
      [[nodiscard]] std::vector<Parameter>::const_iterator find(std::string_view name) const;

      std::vector<Parameter> parameters_;  ///< the pairs in the order their names were first set
   };

} // namespace ocs::comm
