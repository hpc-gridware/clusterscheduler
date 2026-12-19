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

/** @file
 * @brief Model of `sge_share_mon`: the copy of the share tree and the objects it refers to
 */

#include "gdi/ocs_gdi_Request.h"
#include "sched/sge_sharetree_printing.h"
#include "sgeobj/sge_answer.h"

#include "ocs_ShareMonParameter.h"

namespace ocs {
   /** @brief The share tree, users, projects and usersets a share tree report is computed from (CS-3515)
    *
    * make_snapshot() runs under the data store lock of the calling qmaster thread and only copies the four
    * lists. Adding the users of the default nodes, the proportions and the rendering then work on the copy,
    * after the reader thread has given its lock up (ocs_lock_release_early() in exec_procedure()).
    *
    * @ingroup libprocedure
    */
   class ShareMonModel {
      ShareTreeSnapshot snapshot_;   ///< The copies

   public:
      /** @brief Build the model of a procedure call
       * @param packet the originating client packet, unused
       * @param task the GDI task being answered, unused
       */
      ShareMonModel([[maybe_unused]] gdi::Packet *packet, [[maybe_unused]] gdi::Task *task) {}

      virtual ~ShareMonModel() = default;

      virtual bool make_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ShareMonParameter &parameter);

      /** @brief The copies, which the report changes
       * @return the snapshot
       */
      [[nodiscard]] ShareTreeSnapshot &get_snapshot() { return snapshot_; }
   };
}
