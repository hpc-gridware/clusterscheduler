/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024,2026 HPC-Gridware GmbH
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
 * @brief What the two reporting file writers share
 */

#include <typeinfo>

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_time.h"

#include "sgeobj/sge_conf.h"

#include "ocs_BaseReportingFileWriter.h"

namespace ocs {

   /** @brief Run the periodic actions of this writer
    *
    * The sharelog itself is not written here: trigger_all() renders it outside of writer_mutex and hands it in
    * through add_sharelog() before calling this function (CS-3509).
    *
    * @param monitor the thread monitoring
    * @return when this writer wants to be triggered next
    */
   uint64_t BaseReportingFileWriter::trigger(monitoring_t *monitor) {
      uint64_t next_trigger = std::numeric_limits<uint64_t>::max();

      // next sharelog
      if (sharelog_interval > 0) {
         next_trigger = next_sharelog;
      }

      // trigger
      uint64_t base_trigger = ReportingFileWriter::trigger(monitor);
      if (base_trigger < next_trigger) {
         next_trigger = base_trigger;
      }

      return next_trigger;
   }

   /** @brief Tell whether a share tree snapshot is due
    * @param now the current time
    * @return the renderer of this writer's format when a snapshot is due, else nullptr
    */
   ReportingFileWriter::SharelogRenderer
   BaseReportingFileWriter::get_due_sharelog_renderer(const uint64_t now) const {
      if (sharelog_interval > 0 && next_sharelog <= now) {
         return get_sharelog_renderer();
      }
      return nullptr;
   }

   /** @brief Append a rendered share tree snapshot and schedule the next one
    *
    * The snapshot is dropped when the sharelog was switched off since it was asked for.
    *
    * @param data the rendered snapshot; empty when there is no share tree
    * @param now the time the snapshot was asked for
    */
   void BaseReportingFileWriter::add_sharelog(const std::string &data, const uint64_t now) {
      if (sharelog_interval == 0) {
         return;
      }
      if (!data.empty()) {
         ocs::uti::ScopedMutex buffer_lock(typeid(*this).name(), &buffer_mutex);
         buffer += data;
         buffer_lock.unlock();
      }
      next_sharelog = now + sharelog_interval;
   }

   /** @brief Re-read the reporting configuration into this writer */
   void BaseReportingFileWriter::update_config() {
      ReportingFileWriter::update_config();
      do_joblog = mconf_get_do_joblog();
      log_consumables = mconf_get_log_consumables();
      uint64_t new_sharelog_interval = sge_gmt32_to_gmt64(mconf_get_sharelog_time());
      if (new_sharelog_interval != sharelog_interval) {
         if (new_sharelog_interval == 0) {
            next_sharelog = 0;
         } else {
            if (next_sharelog != 0) {
               next_sharelog = next_sharelog - sharelog_interval + new_sharelog_interval;
            }
         }
         sharelog_interval = new_sharelog_interval;
      }
   }
}
