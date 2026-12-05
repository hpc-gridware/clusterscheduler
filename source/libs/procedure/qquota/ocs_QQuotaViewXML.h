#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2023-2026 HPC-Gridware GmbH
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
 * @brief XML rendering of `qquota`
 */

#include <ostream>

#include "ocs_QQuotaParameterClient.h"
#include "ocs_QQuotaViewBase.h"

namespace ocs {
   /** @brief Renders the `qquota` report as XML
    *
    * @ingroup libprocedure
    */
   class QQuotaViewXML : public QQuotaViewBase {
   public:
      explicit QQuotaViewXML(const QQuotaParameter &parameter);
      ~QQuotaViewXML() override;

      void report_started(OutputBuffer &out) override;
      void report_finished(OutputBuffer &out) override;
      void report_limit_rule_begin(OutputBuffer &out, const char* rqs_name, const char *rule_name) override;
      void report_limit_string_value(OutputBuffer &out, const char *name, const char *value, bool exclude) override;
      void report_limit_rule_finished(OutputBuffer &out) override;
      void report_resource_value(OutputBuffer &out, const char* resource, CEntry::Type type, uint64_t max,
                                 uint64_t used) override;
   };
}
