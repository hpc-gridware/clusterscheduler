#pragma once
#include <rapidjson/internal/meta.h>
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
 * @brief JSON rendering of `qselect`
 */

#include "ocs_QStatSelectViewBase.h"
#include "../ocs_QStatParameter.h"

namespace ocs {
   /** @brief Renders the `qselect` answer as JSON
    *
    * @ingroup libprocedure
    */
   class QStatSelectViewJSON : public QStatSelectViewBase {
      int indent = 0;             ///< Current indentation depth
      bool first_queue = true;    ///< Whether no queue instance has been written yet, so no comma is needed
   public:
      explicit QStatSelectViewJSON(const QStatParameter &parameter);

      ~QStatSelectViewJSON() override = default;

      void report_started(OutputBuffer &out) override;
      void report_finished(OutputBuffer &out) override;
      void report_queue(OutputBuffer &out, const char* qname) override;
   };
}
