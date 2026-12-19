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
 * @brief Controller of `sge_share_mon`: the share tree report of one call
 */

#include "uti/ocs_OutputBuffer.h"

#include "ocs_ShareMonModel.h"
#include "ocs_ShareMonParameter.h"
#include "ocs_ShareMonView.h"

namespace ocs {
   /** @brief Renders the share tree report of one `sge_share_mon` call from the model's copies (CS-3515)
    *
    * Runs after the data store lock was given up: everything it computes is computed on the copies.
    *
    * @ingroup libprocedure
    */
   class ShareMonController {
      OutputBuffer &out_;   ///< Where the view writes

   public:
      /** @brief Bind a controller to an output buffer
       * @param out the buffer the view will write to
       */
      explicit ShareMonController(OutputBuffer &out) : out_(out) {}

      virtual ~ShareMonController() = default;

      virtual void process_request(ShareMonParameter &parameter, ShareMonModel &model, ShareMonView &view);
   };
}
