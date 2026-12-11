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
#pragma once

/** @file
 * @brief The process environment a load sensor is started with
 */

#include <string>
#include <vector>

namespace ocs {
   /**
    * @brief The environment of a load sensor process, built in the parent before it forks
    *
    * The strings are owned by the object. envp() points into them, so the object has to outlive the
    * call which starts the process. It can be neither copied nor moved, which would leave the pointers
    * behind.
    */
   class LoadSensorEnvironment {
      std::vector<std::string> entries;   ///< the "NAME=value" strings
      std::vector<char *> pointers;       ///< pointers into #entries, terminated by nullptr

   public:
      LoadSensorEnvironment(const char *qualified_hostname, const char *spool_dir, bool with_xauthority);

      LoadSensorEnvironment(const LoadSensorEnvironment &) = delete;
      LoadSensorEnvironment &operator=(const LoadSensorEnvironment &) = delete;

      /**
       * @brief The environment in the form execve() takes
       * @return the nullptr terminated array of "NAME=value" strings, valid as long as this object
       */
      char **
      envp() {
         return pointers.data();
      }

      /**
       * @brief The entries of the environment
       * @return the "NAME=value" strings, in the order envp() has them
       */
      const std::vector<std::string> &
      get_entries() const {
         return entries;
      }
   };
}
