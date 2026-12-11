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
 * @brief The process environment a load sensor is started with
 */

#include <string>

#include "uti/sge.h"

#include "ocs_LoadSensorEnvironment.h"

/**
 * @brief Build the environment of a load sensor process
 *
 * HOST holds the name of the execution host and SGE_JOB_SPOOL_DIR the directory of the running jobs.
 * The qidle load sensor also needs XAUTHORITY. Neither value is cut short: a host name of the
 * maximum length does not fit into a buffer of that length together with "HOST=" (CS-3475).
 *
 * @param qualified_hostname the name of the execution host
 * @param spool_dir          the spool directory of the execution daemon
 * @param with_xauthority    true to add XAUTHORITY=/tmp/.xauthority
 */
ocs::LoadSensorEnvironment::LoadSensorEnvironment(const char *qualified_hostname, const char *spool_dir,
                                                  const bool with_xauthority) {
   entries.reserve(3);
   entries.emplace_back(std::string("HOST=") + (qualified_hostname != nullptr ? qualified_hostname : ""));
   entries.emplace_back(std::string("SGE_JOB_SPOOL_DIR=") + (spool_dir != nullptr ? spool_dir : "") + "/" +
                        ACTIVE_DIR);
   if (with_xauthority) {
      entries.emplace_back("XAUTHORITY=/tmp/.xauthority");
   }

   // the pointers are taken once every entry is in place: a reallocation of the vector would move a
   // string held in its small buffer, and the pointer to it would dangle
   pointers.reserve(entries.size() + 1);
   for (auto &entry : entries) {
      pointers.push_back(entry.data());
   }
   pointers.push_back(nullptr);
}
