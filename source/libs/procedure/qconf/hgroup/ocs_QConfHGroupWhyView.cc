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
 * @brief See the header (CS-2816)
 */

#include <cstdarg>
#include <string>
#include <string_view>

#include "uti/ocs_string_format.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"

#include "basis_types.h"

#include "../msg_qconf.h"
#include "ocs_QConfHGroupWhyView.h"

/** @brief Append a catalogue message to a buffer
 *
 * The message macros expand to a catalogue lookup rather than to a string
 * literal, so they cannot be streamed directly and the newline cannot be
 * concatenated onto them. The client solves this with qconf_msg(); this is the
 * same thing for the library.
 *
 * @param out buffer to write to
 * @param fmt the message, a printf format; nullptr appends nothing
 * @param ... the arguments of @p fmt
 */
static void
hgroup_msg(ocs::OutputBuffer &out, const char *fmt, ...) {
   std::string buffer;
   va_list ap;
   va_start(ap, fmt);
   ocs::uti::vsprintf_append(buffer, fmt, ap);
   va_end(ap);
   // an empty text appends nothing
   out.append(std::string_view(buffer));
}

/** @brief `qconf -shgrp_why`: word the route the model found
 *
 * @param out buffer to write to
 * @param why what the model decided
 */
void
ocs::QConfHGroupWhyView::show_why(OutputBuffer &out, const QConfModelBase::HGroupWhy &why) {
   DENTER(TOP_LAYER);

   const char *host = why.host.c_str();
   const char *in = why.found_in.empty() ? nullptr : why.found_in.c_str();

   switch (why.route) {
      case Matcher::Route::LITERAL:
         hgroup_msg(out, MSG_QCONF_WHY_LITERAL_S, host);
         break;
      case Matcher::Route::GROUP_REFERENCE:
         hgroup_msg(out, MSG_QCONF_WHY_GROUP_SS, host, in != nullptr ? in : "");
         break;
      case Matcher::Route::MATCHER:
         if (in != nullptr) {
            hgroup_msg(out, MSG_QCONF_WHY_MATCHER_GROUP_SSS, host, why.matcher.c_str(), in);
         } else {
            hgroup_msg(out, MSG_QCONF_WHY_MATCHER_SS, host, why.matcher.c_str());
         }
         break;
      case Matcher::Route::NOT_A_MEMBER:
         hgroup_msg(out, MSG_QCONF_WHY_NOT_S, host);
         break;
   }
   out.append("\n");

   DRETURN_VOID;
}
