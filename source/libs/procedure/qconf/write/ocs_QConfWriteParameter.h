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
 * @brief The parameters of the qconf write procedure
 *
 * Shared by both halves: the client fills them, qmaster reads them back. The
 * model, the view and the provider belong to qmaster alone and live in
 * ocs_QConfWriteServer.h, so a client that only sends a request pulls neither
 * them nor the monitoring structure they use.
 *
 * One procedure writes every object type and any number of objects, which is
 * why there is one parameter class and not one per type:
 *
 *  - **what** is written comes from the request's GDI target, which the dispatch
 *    table binds to the entry (CS-2822), and the target leads to the object's
 *    row in the qconf descriptor table - descriptor, field list, spooling
 *    instruction, validator.
 *  - **how much** is a list. A single interactive modify is a set of one, a
 *    directory of files is a set of many, and nothing in between needs a second
 *    code path.
 *
 * Each item is a (label, payload) pair. The payload is the object's text, as a
 * read rendered it - not typed fields, because only qmaster knows which values
 * it masked when the output was reduced, and a client that parsed the text
 * would hand a placeholder back as if it were a value.
 *
 * The label is the **client's** and opaque to qmaster, which echoes it in the
 * answer. That is what lets the client report "file X failed because Y" without
 * parsing anything: the file name is the client's business, the object's name is
 * inside the text and the server's.
 */

#include <cstdint>
#include <string>

#include "tom/ocs_Types.h"
#include "gdi/ocs_gdi_Packet.h"
#include "sgeobj/tom/ocs_tom_SPP.h"
#include "uti/ocs_Bits.h"
#include "uti/ocs_ProgName.h"
#include "uti/sge_rmon_macros.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_VA.h"

#include "../../ocs_ProcedureParameter.h"

namespace ocs {

   /** @brief What to write, and under which batch policy
    * @ingroup libprocedure
    */
   class QConfWriteParameter : public ProcedureParameter {
   public:
      static constexpr auto OBJECT_WRITE = "object_write";  ///< The sub-procedure name
      static constexpr auto OBJECT_SET = "object_set";      ///< The items, as VA_variable/VA_value pairs
      static constexpr auto WRITE_MODE = "write_mode";      ///< The batch policy, a mask of MODE_*
      static constexpr auto OBJECT_SELECT = "object_select";///< Which objects of a list item to write
      static constexpr auto OBJECT_NAME = "object_name";    ///< The name to give what the text holds

      /* The policies qconf already has, with the meaning they already have -
       * see the design note. MODE_STRICT is parse level, as -strict is today:
       * one item that cannot be read rejects the batch. MODE_DRY stops after
       * the reading and reports what it would have done. */
      static constexpr uint32_t MODE_NONE = 0;    ///< apply what is usable, report what is not
      static constexpr uint32_t MODE_STRICT = 1;  ///< apply nothing unless every item reads
      static constexpr uint32_t MODE_DRY = 2;     ///< report only, change nothing

      /** @brief The text came back from a read, not out of a file (CS-2823)
       *
       * It matters for a type whose text holds a list, and only there. A file
       * says "write these objects", so a name the caller selected and the file
       * does not hold is an error. A round trip says "this is what you were
       * shown": an object missing from the returned text is one the
       * administrator deleted in the editor, and a modify does not delete - it
       * is reported as still being there instead of being written or refused.
       */
      static constexpr uint32_t MODE_ROUND_TRIP = 4;

      /** @brief The item text holds a list of objects, not one (CS-2823)
       *
       * A property of the request and not of the type, because the complex list
       * is both: "qconf -mce <name>" edits one complex entry and "qconf -mc"
       * edits the whole table, and the two are one QConfObj::CE with one
       * descriptor row. The caller knows which switch it serves, so the caller
       * says it. qconf_object_desc::as_list keeps describing how a *read*
       * renders the type, which is a different question and was only ever the
       * same one because the resource quota sets answered both the same way.
       */
      static constexpr uint32_t MODE_LIST = 8;

      /** @brief What the text does not hold is deleted (CS-2823)
       *
       * The complex list is the type whose text is the whole truth: a complex
       * is removed from a file-managed configuration by removing its row, and
       * "qconf -mc" and "-Mc" have always deleted what the text left out. The
       * resource quota sets now do the opposite on purpose, so this cannot be a
       * property of "a text that holds a list" - it has to be a mode.
       *
       * Only a list request may carry it. MODE_REPLACE without MODE_LIST is a
       * request error: a single object text names one object, and "everything
       * the text does not hold" would then be the whole rest of the type.
       *
       * What may *not* be deleted this way is the descriptor's business - see
       * qconf_write_desc::retain_on_replace, which for the complex list answers
       * for the built-in attributes (CS-2523).
       */
      static constexpr uint32_t MODE_REPLACE = 16;

   private:
      ocs::tom::ListPtr<ocs::tom::VA> items_;   ///< VA_variable the label, VA_value the text
      uint32_t mode_ = MODE_NONE;     ///< mask of MODE_*
      std::string select_;            ///< the names of get_select(), empty for all of them
      std::string name_;              ///< the name of set_name(), empty when the text carries it

   public:
      /** @brief Build the parameters on the client side
       *
       * The procedure name has to be the program's: it is the first half of the
       * key the dispatch table is looked up by.
       */
      QConfWriteParameter() : ProcedureParameter(to_cstr(QCONF), nullptr) {
         set_sub_procedure_name(OBJECT_WRITE);
      }

      /** @brief Rebuild the parameters inside qmaster from the request bundle
       * @param bundle the request bundle received over GDI
       * @param packet the client request
       */
      explicit QConfWriteParameter(const ocs::tom::List<ocs::tom::SPP> bundle, gdi::Packet *packet)
         : ProcedureParameter("", packet) {
         QConfWriteParameter::set_bundle(bundle);
      }

      ~QConfWriteParameter() override = default;

      /** @brief Add one object to write
       * @param label how the caller wants this item named in the answer, e.g. a file path
       * @param text the object in the form a read renders it
       */
      void add_item(const char *label, const std::string &text);

      /// @return the items; owned by this object, an empty handle when none were added
      [[nodiscard]] ocs::tom::ConstList<ocs::tom::VA> get_items() const { return *items_; }

      /// @return how many objects are to be written
      [[nodiscard]] int get_item_count() const { return static_cast<int>(items_->size()); }

      /** @brief Set the batch policy
       * @param mode a mask of MODE_*
       */
      void set_mode(const uint32_t mode) { mode_ = mode; }

      /** @brief Write only the named objects of an item whose text holds a list
       *
       * "qconf -Mrqs <file> <names>" changes the named rule sets and leaves
       * every other one alone, which used to be a filter the client applied to
       * what it had parsed. The client parses nothing any more, so the names
       * travel with the request and the filter runs where the parse is. A name
       * the text does not contain is an error, as it was.
       *
       * The string is passed on as the caller received it and split on the
       * server, so the separators stay the ones qconf always accepted.
       *
       * @param names comma or space separated object names, empty for all of them
       */
      void set_select(const std::string &names) { select_ = names; }

      /** @brief Name what the text holds, for a type whose text does not (CS-2823)
       *
       * A configuration is the one object whose name is not part of its text:
       * "qconf -sconf <host>" renders the host as a *comment* (read.name_header)
       * and the writer sets CONF_name from the argument afterwards - the host
       * list entry for "-mconf", the file's basename for "-Mconf". So the name
       * is an argument of the request, like the path it came from, and it is set
       * here rather than guessed from the text. One name per request, because
       * the client sends one request per host and per file.
       *
       * Ignored by a type whose key field is NoName, and by one whose text names
       * its objects - for those this must stay empty, or a text holding several
       * objects would have them all renamed to the same thing.
       *
       * @param name the name to set on every object the texts hold
       */
      void set_name(const std::string &name) { name_ = name; }

      /// @return the name set_name() was given, empty when the text carries it
      [[nodiscard]] const std::string &get_name() const { return name_; }

      /// @return the names set_select() was given, empty when every object is to be written
      [[nodiscard]] const std::string &get_select() const { return select_; }

      /** @brief Say which form the item texts are in
       *
       * The same value that decided how a read rendered the object decides how
       * qmaster parses it back, so the caller sets it from its own `-fmt`. The
       * base class takes it from the command line for a read and has no setter
       * for it; a write is told by its caller, which is why this one is here.
       *
       * @param format plain text or JSON, as the texts were rendered
       */
      void set_output_format(const OutputFormat format) { output_format_ = format; }

      /// @return true when one unreadable item must reject the whole batch
      [[nodiscard]] bool is_strict() const { return ocs::uti::has_all(mode_, MODE_STRICT); }

      /// @return true when nothing may be changed
      [[nodiscard]] bool is_dry() const { return ocs::uti::has_all(mode_, MODE_DRY); }

      /// @return true when the text is what a read handed out, see MODE_ROUND_TRIP
      [[nodiscard]] bool is_round_trip() const { return ocs::uti::has_all(mode_, MODE_ROUND_TRIP); }

      /// @return true when an item's text holds a list of objects, see MODE_LIST
      [[nodiscard]] bool is_list() const { return ocs::uti::has_all(mode_, MODE_LIST); }

      /// @return true when what the text omits is to be deleted, see MODE_REPLACE
      [[nodiscard]] bool is_replace() const { return ocs::uti::has_all(mode_, MODE_REPLACE); }

      ocs::tom::ListPtr<ocs::tom::SPP> get_bundle() override;

      void set_bundle(ocs::tom::List<ocs::tom::SPP> bundle) override;
   };
}
