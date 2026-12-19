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

#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_answer.h"

#include "msg_sharemon.h"
#include "ocs_ShareMonModel.h"

/** @brief Copy the share tree, the users, the projects and the usersets out of the data store
 *
 * The active array tasks of the jobs are counted per owner and project as well, from which the report computes
 * the job counts and the target shares of the nodes (CS-3513).
 * Reads the master lists of the data store of the calling thread, whose lock the caller holds. The format of
 * the parameters is checked first, because it is applied in qmaster, see ShareMonParameter::check_format().
 *
 * @param answer_list receives the errors: an invalid string format or a too long text (STATUS_ESYNTAX), no share
 *                    tree
 *                    (STATUS_EEXIST); the client tells them apart by the status
 * @param parameter the parameters of the call
 * @return true if the copies were made, false if there is an error in @p answer_list
 * @throw ocs::RuntimeException if there is no memory for the copies
 */
bool
ocs::ShareMonModel::make_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ShareMonParameter &parameter) {
   DENTER(TOP_LAYER);

   if (!parameter.check_format(answer_list)) {
      DRETURN(false);
   }

   const auto master_stree_list = ocs::DataStore::master_list<SGE_TYPE_SHARETREE>();
   if (master_stree_list.empty()) {
      answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR, "%s", MSG_SHAREMON_NOSHARETREE);
      DRETURN(false);
   }

   snapshot_ = ocs_sharetree_snapshot(master_stree_list, ocs::DataStore::master_list<SGE_TYPE_USER>(),
                                      ocs::DataStore::master_list<SGE_TYPE_PROJECT>(),
                                      ocs::DataStore::master_list<SGE_TYPE_USERSET>(),
                                      ocs::DataStore::master_list<SGE_TYPE_JOB>());

   DRETURN(true);
}
