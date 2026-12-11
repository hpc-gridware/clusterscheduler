#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2024-2026 HPC-Gridware GmbH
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
 * @brief Talking to systemd: running as a service, and scoping the shepherds
 */

#include <cstdint>
#include <string>

#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "tom/ocs_Element.h"
// nothing declared here needs it any more (CS-3463); kept for the files including this header which may rely on it
#include "uti/sge_dstring.h"

namespace ocs::execd {

   bool
   execd_use_systemd();
   bool
   execd_use_pdc_for_usage_collection();
   bool
   execd_use_systemd_for_usage_collection();
   bool
   execd_is_hybrid_usage_collection();

#if defined(OCS_WITH_SYSTEMD)

   void
   execd_systemd_init();

   void
   execd_check_systemd_features();

   uint64_t
   systemd_call_timeout();

   bool
   execd_move_shepherd_to_scope(uint64_t call_timeout, std::string &error_text);

   void
   execd_store_tight_pe_slice(ocs::tom::ConstElement<ocs::tom::JB> job, ocs::tom::Element<ocs::tom::JAT> ja_task,
                              const char *slice_name = nullptr);

   void
   execd_delete_tight_pe_slice(uint32_t job_id, uint32_t ja_task_id, const char *pe_task_id);

   void
   execd_cleanup_stale_job_slices();

   void
   ptf_get_usage_from_systemd();

   bool
   execd_finish_job_scope(const char *scope);

#endif
}
