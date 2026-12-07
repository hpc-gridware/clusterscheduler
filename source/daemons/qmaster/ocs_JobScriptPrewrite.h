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
 * @brief Writing job scripts before the global lock is taken (CS-3388)
 */

#include <cstdint>

#include "uti/sge_monitor.h"

#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_JB.h"

#include "gdi/ocs_gdi_Packet.h"
#include "gdi/ocs_gdi_Task.h"

namespace ocs {
   /**
    * @brief Job scripts written before the worker thread takes the global lock (CS-3388)
    *
    * A job submission used to write the job script under the global lock. The script belongs to the job alone,
    * so the worker thread writes it before it takes the lock: it hands out the job number, writes the script in a
    * short spooling transaction of its own and records both with the task (`ocs::gdi::Task::prewritten_scripts`),
    * never with the job. Under the lock the job add takes the number over and does not write the script again.
    * The script of a job that is not added is removed after the request, outside the lock, and its number is given
    * back if no other number was handed out meanwhile.
    *
    * A job number a client sent is never used here: such a job is left alone and is refused under the lock, as
    * before. A job whose script cannot be written here keeps the number it was handed and gets its script under the
    * lock. After the job numbers started over with 1 for the first time, every job is handled under the lock as
    * before until the next qmaster start, because a job that is still there may hold the number then.
    */
   class JobScriptPrewrite {
   public:
      static void
      write(ocs::gdi::Packet *packet);

      static uint32_t
      claim(ocs::gdi::Task *task, ocs::tom::ConstElement<ocs::tom::JB> job,
            ocs::tom::ConstList<ocs::tom::JB> master_job_list);

      static bool
      is_claimed(const ocs::gdi::Task *task, uint32_t job_number);

      static void
      set_added(ocs::gdi::Task *task, uint32_t job_number);

      static void
      remove_unused(ocs::gdi::Packet *packet);

      static void
      remove_orphans();

   private:
      static bool
      is_candidate(ocs::tom::Element<ocs::tom::JB> job);

      static bool
      write_script(ocs::tom::Element<ocs::tom::JB> job, uint32_t job_number);

      static bool
      delete_script(uint32_t job_number, bool report);
   };
}
