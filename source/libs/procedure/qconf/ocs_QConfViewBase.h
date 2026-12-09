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
 * @brief Rendering what a `qconf` read operation fetched
 */

#include "uti/ocs_OutputBuffer.h"

#include "tom/ocs_Types.h"
#include "spool/flatfile/sge_flatfile.h"
#include "tom/ocs_Raw.h"

#include "ocs_ProcedureView.h"
#include "ocs_QConfObject.h"
#include "ocs_QConfParameter.h"

namespace ocs {
   /** @brief Renders the result of one `qconf` read operation
    *
    * `qconf` has two output formats, `-fmt plain` and `-fmt json`, and no XML -
    * QConfViewXML exists only because the traits struct in the server dispatch
    * asks every procedure for one. A call that somehow requests XML is refused
    * in QConfModelBase::make_snapshot(), where there is an answer list to say
    * so in; by the time a view is chosen it is too late to report anything.
    *
    * @ingroup libprocedure
    */
   class QConfViewBase : public ProcedureView {
   private:
      /** @brief The errors of the rendering, taken by the caller with take_answer_list() (CS-3229)
       *
       * A view is handed no answer list: the writers it calls report into this one, and the caller of the
       * controller passes it on to the client, where `qconf` shows it.
       */
      ocs::tom::ListPtr<ocs::tom::AN> answer_list_;

   protected:
      /** @brief The format this call renders in
       *
       * ProcedureView takes the parameter and keeps nothing, so the one thing
       * the qconf views need from it is kept here.
       */
      ProcedureParameter::OutputFormat output_format_;
      spool_flatfile_line_breaks line_breaks_;   ///< the client's SGE_SINGLE_LINE, see QConfParameter::get_single_line()
      bool for_edit_;   ///< render the editable form, see QConfParameter::get_for_edit()
      bool for_export_; ///< render the export form, see QConfParameter::get_for_export()
      bool more_info_;  ///< the client's MORE_INFO, see QConfParameter::get_more_info()

   public:
      /** @brief Build a view for one procedure call
       * @param parameter what the call asked for
       */
      explicit QConfViewBase(const QConfParameter &parameter)
         : ProcedureView(parameter), output_format_(parameter.get_output_format()),
           line_breaks_(parameter.get_single_line() ? SP_LINE_BREAKS_OFF : SP_LINE_BREAKS_ON),
           for_edit_(parameter.get_for_edit()), for_export_(parameter.get_for_export()),
           more_info_(parameter.get_more_info()) {}
      ~QConfViewBase() override = default;

      /** @brief Write the names of the fetched objects
       *
       * Takes the descriptor since CS-2820, as show_object() and
       * show_object_list() always have: the JSON envelope of a list whose
       * elements are not a registered object type has to be named explicitly,
       * and the plain form of the reserved host groups renders matchers last.
       *
       * @param out buffer to write to
       * @param list   the objects, already sorted; of an object type known only at run time
       * @param key_nm the field holding the name
       * @param desc   the descriptor of the type the names belong to
       * @return none
       */
      virtual void show_name_list(OutputBuffer &out, ocs::tom::ConstRawList list, int key_nm,
                                  const qconf_object_desc &desc) = 0;

      /** @brief Write one object in the layout of its descriptor
       *
       * Virtual since CS-2816: a sub-procedure whose output the descriptor
       * cannot express overrides this. The host group JSON form is the first,
       * because it adds keys derived from the member list.
       *
       * @param out buffer to write to
       * @param ep   the object, of an object type known only at run time
       * @param desc its row in the descriptor table
       * @return none
       */
      virtual void show_object(OutputBuffer &out, ocs::tom::ConstRawElement ep, const qconf_object_desc &desc);

      /** @brief Write several objects of one type
       * @param out buffer to write to
       * @param list the objects, in the order they are to appear; of an object type known only at run time
       * @param desc the descriptor of their type
       * @return none
       */
      void show_object_list(OutputBuffer &out, ocs::tom::ConstRawList list, const qconf_object_desc &desc);

      /** @brief Keep the messages of a writer call if it failed (CS-3229)
       *
       * Called with the answer list a writer reported into. When it holds an error, all its messages are moved
       * into the view's answer list, so the reason given with the error is not lost; the warnings of a write
       * that succeeded are dropped, as they always were.
       *
       * @param answer_list the writer's answer list; empty afterwards
       * @return none
       */
      void keep_errors(ocs::tom::ListPtr<ocs::tom::AN> &answer_list);

      /** @brief Take the errors of the rendering
       * @return the messages of the writer calls that failed, an empty handle if none failed
       */
      [[nodiscard]] ocs::tom::ListPtr<ocs::tom::AN> take_answer_list() {
         return std::move(answer_list_);
      }
   };
}
