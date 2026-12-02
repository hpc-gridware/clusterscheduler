/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024-2025 HPC-Gridware GmbH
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
 * @brief qmaster's own monitoring snapshots
 */

#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_log.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

#include "ocs_MonitoringFileWriter.h"
#include "ocs_JsonUtil.h"
#include "sgeobj/sge_answer.h"

namespace ocs {
   /** @brief Accounting records are not part of the monitoring file: does nothing
    * @param answer_list receives error messages, unused
    * @param job_report the job report (`JR`), unused
    * @param job the job (`JB`), unused
    * @param ja_task the array task (`JAT`), unused
    * @param intermediate whether this is an interim record, unused
    * @return true
    */
   bool MonitoringFileWriter::create_acct_record(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                                 const ocs::tom::Element<ocs::tom::JR> job_report,
                                                 const ocs::tom::Element<ocs::tom::JB> job,
                                                 const ocs::tom::Element<ocs::tom::JAT> ja_task, bool intermediate) {
      return true;
   }

   /**
    * @brief Append a monitoring snapshot to the buffer that the next flush writes out
    *
    * @param json_data the snapshot, already rendered as JSON
    * @return true
    */
   bool
   MonitoringFileWriter::create_monitoring_record(const char *json_data) {
      DENTER(TOP_LAYER);

      // append data to buffer
      ocs::uti::ScopedMutex buffer_lock(typeid(*this).name(), &buffer_mutex);
      this->buffer += json_data;
      this->buffer += "\n";
      buffer_lock.unlock();

      DRETURN(true);
   }
}
