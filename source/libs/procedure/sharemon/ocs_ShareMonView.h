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
 * @brief View of `sge_share_mon`: the share tree report as text
 */

#include "uti/ocs_OutputBuffer.h"

#include "procedure/ocs_ProcedureView.h"

#include "ocs_ShareMonParameter.h"

namespace ocs {
   /** @brief Renders the share tree report as sge_share_mon prints it (CS-3515)
    *
    * Plain text only, in the format the switches of the command line ask for; -fmt does not apply. The
    * rendering itself is the share tree printing of libsched, which the sharelog of the reporting file uses as
    * well.
    *
    * @ingroup libprocedure
    */
   class ShareMonView : public ProcedureView {
      const ShareMonParameter &parameter_;   ///< The switches of the call

   public:
      /** @brief Build the view of a procedure call
       * @param parameter the switches of the call, which outlive the view
       */
      explicit ShareMonView(const ShareMonParameter &parameter) : ProcedureView(parameter), parameter_(parameter) {}

      ~ShareMonView() override = default;

      void show_header(OutputBuffer &out) const;

      void show_tree(OutputBuffer &out, ShareTreeSnapshot &snapshot, const char **node_names) const;
   };
}
