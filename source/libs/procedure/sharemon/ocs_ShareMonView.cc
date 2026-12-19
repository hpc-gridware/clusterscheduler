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

#include <string>

#include "uti/sge_rmon_macros.h"

#include "ocs_ShareMonView.h"

/** @brief Write the header with the names of the reported fields
 * @param out receives the header, followed by the line and the record delimiter
 * @return nothing
 */
void
ocs::ShareMonView::show_header(OutputBuffer &out) const {
   DENTER(TOP_LAYER);
   const format_t format = parameter_.get_format();
   std::string text;
   ocs_sharetree_print_hdr_append(text, &format);
   out.append(text);
   DRETURN_VOID;
}

/** @brief Write one line per reported node
 * @param out receives the lines
 * @param snapshot the copies the report is computed from; they are changed, see ocs_sharetree_print_append()
 * @param node_names the nodes to report, nullptr terminated; nullptr for every node
 * @return nothing
 */
void
ocs::ShareMonView::show_tree(OutputBuffer &out, ShareTreeSnapshot &snapshot, const char **node_names) const {
   DENTER(TOP_LAYER);
   const format_t format = parameter_.get_format();
   std::string text;
   ocs_sharetree_print_append(text, snapshot, parameter_.get_group_nodes(), parameter_.get_decay_usage(),
                              node_names, &format);
   out.append(text);
   DRETURN_VOID;
}
