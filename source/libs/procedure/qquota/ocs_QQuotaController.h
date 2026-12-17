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
 * @brief Controller of `qquota`: runs the request and drives the view
 */

#include <string>

#include "tom/ocs_Types.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_RQR.h"
#include "sgeobj/tom/ocs_tom_RQRF.h"
#include "sgeobj/tom/ocs_tom_RQS.h"
#include "sgeobj/tom/ocs_tom_ST.h"

#include "ocs_QQuotaParameterClient.h"
#include "ocs_QQuotaViewBase.h"
#include "ocs_QQuotaModelBase.h"

namespace ocs {
   /** @brief Runs one `qquota` request: fetch the quota sets, report the rules that apply
    *
    * @ingroup libprocedure
    */
   class QQuotaController {
   public:
      /** @brief What the user narrowed the report to, as one value per dimension
       *
       * A rule is printed only where it matches all of these. A member is
       * nullptr when the user did not restrict that dimension.
       */
      struct qquota_filter_t {
         const char* user;      ///< The user, from `-u`
         const char* project;   ///< The project, from `-P`
         const char* pe;        ///< The parallel environment, from `-pe`
         const char* queue;     ///< The cluster queue, from `-q`
         const char* host;      ///< The host, from `-h`
      };
   private:
      OutputBuffer &out_;   ///< Where the view writes
   private:
      const char *qquota_get_next_filter(std::string &filter, const char *cp);
      void qquota_print_out_rule(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::RQS> rqs,
                                 ocs::tom::ConstElement<ocs::tom::RQR> rule, const char *limit_name,
                                 ocs::CEntry::Type type, uint64_t usage_value, uint64_t limit_value,
                                 qquota_filter_t qfilter, ocs::tom::List<ocs::tom::ST> printed_rules,
                                 QQuotaViewBase &view);
      void qquota_print_out_filter(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::RQRF> filter, const char *name,
                                   const char *value, QQuotaViewBase &view);
   public:

      /** @brief Bind a controller to an output buffer
       * @param out the buffer the view will write to
       */
      explicit QQuotaController(OutputBuffer &out) : out_(out) {};

      virtual ~QQuotaController();

      virtual void process_request(QQuotaParameter &parameter, QQuotaModelBase &model, QQuotaViewBase &view);

   };
}
