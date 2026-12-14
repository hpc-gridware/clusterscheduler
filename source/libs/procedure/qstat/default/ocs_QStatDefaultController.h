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
 * @brief Controller of plain `qstat`: runs the request and drives the view
 */

#include <string>

#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_PET.h"
#include "sgeobj/tom/ocs_tom_QU.h"

#include "qstat/ocs_QStatParameter.h"
#include "qstat/ocs_QStatModelClient.h"
#include "ocs_QStatDefaultViewBase.h"

namespace ocs {
   /** @brief Runs one plain `qstat` request: queues, then the jobs in them, then the waiting jobs
    *
    * The walk lives here rather than in the view, so that all three output
    * formats report the same structure.
    *
    * @ingroup libprocedure
    */
   class QStatDefaultController {
      OutputBuffer &out_;   ///< Where the view writes

      void remove_tagged_jobs(ocs::tom::List<ocs::tom::JB> job_list);

      void process_queues_with_its_jobs(OutputBuffer &out, QStatParameter &parameter, QStatModelBase &model,
                                        QStatDefaultViewBase &view);
      void process_queue(OutputBuffer &out, ocs::tom::Element<ocs::tom::QU> queue, QStatParameter &parameter,
                         QStatModelBase &model, QStatDefaultViewBase &view);
      void process_jobs_in_queue(OutputBuffer &out, ocs::tom::Element<ocs::tom::QU> queue, bool print_jobs_of_queue,
                                 QStatParameter &parameter, QStatModelBase &model, QStatDefaultViewBase &view);

      void process_jobs_pending_state(OutputBuffer &out, QStatParameter &parameter, QStatModelBase &model,
                                      QStatDefaultViewBase &view);
      void process_jobs_finished_state(OutputBuffer &out, QStatParameter &parameter, QStatModelBase &model,
                                       QStatDefaultViewBase &view);
      void process_jobs_error_state(OutputBuffer &out, QStatParameter &parameter, QStatModelBase &model,
                                    QStatDefaultViewBase &view);
      void process_jobs_not_enrolled(OutputBuffer &out, ocs::tom::Element<ocs::tom::JB> job, bool print_jobid,
                                     char *master, int slots, int slot, int *count, QStatParameter &parameter,
                                     QStatModelBase &model, QStatDefaultViewBase &view);

      void process_job(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                       ocs::tom::ConstElement<ocs::tom::JAT> jatep, ocs::tom::ConstElement<ocs::tom::QU> qep,
                       ocs::tom::ConstElement<ocs::tom::JG> gdil_ep, bool print_jobid, const char *master,
                       const std::string &dyn_task_str, int slots, int slot, int slots_per_line,
                       QStatParameter &parameter, QStatModelBase &model, QStatDefaultViewBase &view);
      void process_subtask(OutputBuffer &out, ocs::tom::ConstElement<ocs::tom::JB> job,
                           ocs::tom::ConstElement<ocs::tom::JAT> ja_task, ocs::tom::ConstElement<ocs::tom::PET> pe_task,
                           QStatDefaultViewBase &view);
      void process_resources(OutputBuffer &out, ocs::tom::ConstList<ocs::tom::CE> cel,
                             ocs::tom::ConstList<ocs::tom::CE> centry_list, int slots, int scope, bool is_hard_resource,
                             QStatDefaultViewBase &view);


   public:
      /** @brief Bind a controller to an output buffer
       * @param out the buffer the view will write to
       */
      explicit QStatDefaultController(OutputBuffer &out) : out_(out) {
      }

      ~QStatDefaultController() = default;

      void process_request(QStatParameter &parameter, QStatModelBase &model, QStatDefaultViewBase &view);
   };
}
