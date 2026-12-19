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

#include "uti/sge_rmon_macros.h"

#include "ocs_ShareMonController.h"

/** @brief Render the report: the header if asked for, then the nodes
 *
 * Adding the users of the default nodes, the proportions and, with -u, the decay of the usage are computed on
 * the copies of the model, see ocs_sharetree_print_append().
 *
 * @param parameter the switches of the call
 * @param model the copies, made by make_snapshot()
 * @param view writes the report
 * @return nothing
 */
void
ocs::ShareMonController::process_request(ShareMonParameter &parameter, ShareMonModel &model, ShareMonView &view) {
   DENTER(TOP_LAYER);
   if (parameter.get_header()) {
      view.show_header(out_);
   }
   view.show_tree(out_, model.get_snapshot(), parameter.get_node_names());
   DRETURN_VOID;
}
