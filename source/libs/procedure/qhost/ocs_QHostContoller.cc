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
 * @brief Controller of `qhost`: runs the request and drives the view
 */

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_host.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "qhost/ocs_QHostContoller.h"
#include "qhost/ocs_QHostModelBase.h"

/** @brief Run the request
 * @param parameter the parsed parameters
 * @param model the model, client or server side
 * @param view the view for the requested output format
 * @return none
 */
void
ocs::QHostController::process_request(QHostParameter &parameter, QHostModelBase &model, QHostViewBase &view) {
   DENTER(TOP_LAYER);

   // start report
   view.start(out_);
   for (const auto ep : model.get_exec_host_list()) {

      // @todo when we have the code running as stored procedure we should find an early exit so that reader
      //       threads can shutdown fast
      // early termination if termination signal was received
      //if (shut_me_down) {
      //   DRETURN_VOID;
      //}

      // start host entry
      view.host_start(out_, ep.get<EH_name>());

      // print host section
      view.show_host(out_, ep, parameter, model, view);

      // print resource section
      view.show_host_resources(out_, ep, parameter, model, view);

      // print queues and jobs of the host
      view.show_host_queues(out_, ep, parameter, model, view);

      // end host entry
      view.host_end(out_);
   }

   // end report
   view.end(out_);
   DRETURN_VOID;
}
