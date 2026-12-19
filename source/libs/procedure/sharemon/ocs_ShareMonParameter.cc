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
 * @brief Parameters of `sge_share_mon`: how the share tree is to be reported
 */

#include <cctype>
#include <utility>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_SPP.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_ULNG.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "msg_sharemon.h"
#include "ocs_ShareMonParameter.h"

namespace {
   /** @brief The text of a one-text bundle entry
    *
    * An empty text travels over GDI as a null pointer, so a null pointer reads as the empty text.
    *
    * @param bundle the received bundle
    * @param name the name of the entry
    * @return the text, std::nullopt if the bundle has no such entry
    */
   std::optional<std::string>
   ocs_sharemon_bundle_text(const ocs::tom::ConstList<ocs::tom::SPP> bundle, const char *name) {
      const auto entry = bundle.find_first<SPP_name>(name);
      if (!entry) {
         return std::nullopt;
      }
      const auto value = ocs::ProcedureParameter::value_list<ocs::tom::ST>(entry).front();
      const char *text = value ? value.get<ST_name>() : nullptr;
      return text != nullptr ? std::string{text} : std::string{};
   }
}

/** @brief Build the parameters on the server, from a received bundle
 * @param bundle the marshalled parameters
 * @param packet the originating client packet
 */
ocs::ShareMonParameter::ShareMonParameter(const ocs::tom::List<ocs::tom::SPP> bundle, gdi::Packet *packet)
   : ProcedureParameter("", packet) {
   DENTER(TOP_LAYER);

   ShareMonParameter::set_bundle(bundle);

   DRETURN_VOID;
}

/** @brief Add a node to report; without any, every node is reported
 * @param name the full name of the node, e.g. /project/user
 * @return nothing
 */
void
ocs::ShareMonParameter::add_node_name(const char *name) {
   node_names_.emplace_back(name != nullptr ? name : "");
}

/** @brief The format for the share tree printing
 *
 * The texts point into this object and are valid as long as it lives and is not changed.
 *
 * @return the format; no line prefix
 */
format_t
ocs::ShareMonParameter::get_format() const {
   format_t format;
   format.name_format = name_format_;
   format.format_times = format_times_;
   format.delim = delimiter_.c_str();
   format.line_delim = line_delimiter_.c_str();
   format.rec_delim = record_delimiter_.c_str();
   format.str_format = string_format_.c_str();
   format.field_names = field_names_ ? field_names_->c_str() : nullptr;
   format.line_prefix = nullptr;
   return format;
}

/** @brief The nodes to report, as the share tree printing takes them
 *
 * The array points into this object and is valid as long as it lives and no node is added.
 *
 * @return the full node names, nullptr terminated; nullptr to report every node
 */
const char **
ocs::ShareMonParameter::get_node_names() {
   if (node_names_.empty()) {
      return nullptr;
   }
   node_name_ptrs_.clear();
   for (const auto &name : node_names_) {
      node_name_ptrs_.push_back(name.c_str());
   }
   node_name_ptrs_.push_back(nullptr);
   return node_name_ptrs_.data();
}

/** @brief Whether a string format may be handed to printf with one string argument
 *
 * The format of -s is applied in qmaster, so it must not read more arguments than the one string it is given,
 * nor write through one, nor make the report grow without bound: it may hold plain text, `%%` and at most one
 * `%s` conversion with flags, and field width and precision as digits up to MAX_FORMAT_LENGTH. A `*`, a length
 * modifier, a positional argument or any other conversion makes it invalid.
 *
 * @param format the format
 * @return true if it is valid
 */
bool
ocs::ShareMonParameter::is_valid_string_format(const std::string &format) {
   // reads a number of digits at i, false if it is larger than MAX_FORMAT_LENGTH
   const auto bounded_number = [&format](size_t &i) {
      size_t value = 0;
      while (i < format.size() && std::isdigit(static_cast<unsigned char>(format[i]))) {
         value = value * 10 + static_cast<size_t>(format[i] - '0');
         if (value > MAX_FORMAT_LENGTH) {
            return false;
         }
         ++i;
      }
      return true;
   };

   int conversions = 0;
   for (size_t i = 0; i < format.size(); ++i) {
      if (format[i] != '%') {
         continue;
      }
      ++i;
      if (i < format.size() && format[i] == '%') {
         continue;
      }
      while (i < format.size() && (format[i] == '-' || format[i] == '+' || format[i] == ' ' || format[i] == '#' ||
                                   format[i] == '0')) {
         ++i;
      }
      if (!bounded_number(i)) {
         return false;
      }
      if (i < format.size() && format[i] == '.') {
         ++i;
         if (!bounded_number(i)) {
            return false;
         }
      }
      if (i >= format.size() || format[i] != 's' || ++conversions > 1) {
         return false;
      }
   }
   return true;
}

/** @brief Check what qmaster applies when it renders the report
 *
 * The string format of -s must be valid, see is_valid_string_format(), and the texts of -d, -l, -r and -f must
 * not be longer than MAX_FORMAT_LENGTH: each of them is written once per field or node.
 *
 * @param answer_list receives the error, with status STATUS_ESYNTAX
 * @return true if the parameters may be applied
 */
bool
ocs::ShareMonParameter::check_format(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) const {
   DENTER(TOP_LAYER);
   if (!is_valid_string_format(string_format_)) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_SHAREMON_STRINGFORMAT_S,
                              string_format_.c_str());
      DRETURN(false);
   }
   const std::pair<const char *, const std::string *> texts[] = {
      {"-d", &delimiter_}, {"-l", &line_delimiter_}, {"-r", &record_delimiter_},
      {"-f", field_names_ ? &*field_names_ : nullptr}};
   for (const auto &[option, text] : texts) {
      if (text != nullptr && text->size() > MAX_FORMAT_LENGTH) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_SHAREMON_TOOLONG_SI, option,
                                 static_cast<int>(MAX_FORMAT_LENGTH));
         DRETURN(false);
      }
   }
   DRETURN(true);
}

/** @brief Fill the parameters from a received bundle
 *
 * An entry that is missing leaves the default of the command line.
 *
 * @param bundle the marshalled parameters
 * @return nothing
 */
void
ocs::ShareMonParameter::set_bundle(const ocs::tom::List<ocs::tom::SPP> bundle) {
   DENTER(TOP_LAYER);

   // procedure name, output format, ...
   ProcedureParameter::set_bundle(bundle);

   if (auto text = ocs_sharemon_bundle_text(bundle, DELIMITER); text) {
      delimiter_ = std::move(*text);
   }
   if (auto text = ocs_sharemon_bundle_text(bundle, LINE_DELIMITER); text) {
      line_delimiter_ = std::move(*text);
   }
   if (auto text = ocs_sharemon_bundle_text(bundle, RECORD_DELIMITER); text) {
      record_delimiter_ = std::move(*text);
   }
   if (auto text = ocs_sharemon_bundle_text(bundle, STRING_FORMAT); text) {
      string_format_ = std::move(*text);
   }
   field_names_ = ocs_sharemon_bundle_text(bundle, FIELD_NAMES);

   node_names_.clear();
   if (const auto entry = bundle.find_first<SPP_name>(NODE_NAMES); entry) {
      for (const auto name : value_list<ocs::tom::ST>(entry)) {
         add_node_name(name.get<ST_name>());
      }
   }

   if (const auto entry = bundle.find_first<SPP_name>(FLAGS); entry) {
      if (const auto value = value_list<ocs::tom::ULNG>(entry).front(); value) {
         const uint32_t flags = value.get<ULNG_value>();
         name_format_ = (flags & FLAG_NAME_FORMAT) != 0;
         format_times_ = (flags & FLAG_FORMAT_TIMES) != 0;
         decay_usage_ = (flags & FLAG_DECAY_USAGE) != 0;
         group_nodes_ = (flags & FLAG_GROUP_NODES) != 0;
         header_ = (flags & FLAG_HEADER) != 0;
      }
   }

   DRETURN_VOID;
}

/** @brief Marshal the parameters into a bundle for the server
 * @return the bundle, which the caller owns
 */
ocs::tom::ListPtr<ocs::tom::SPP>
ocs::ShareMonParameter::get_bundle() {
   DENTER(TOP_LAYER);

   // Parent: -fmt, procedure name
   auto bundle = ProcedureParameter::get_bundle();

   add_parameter_bundle(*bundle, DELIMITER, string_value_list(delimiter_.c_str()));
   add_parameter_bundle(*bundle, LINE_DELIMITER, string_value_list(line_delimiter_.c_str()));
   add_parameter_bundle(*bundle, RECORD_DELIMITER, string_value_list(record_delimiter_.c_str()));
   add_parameter_bundle(*bundle, STRING_FORMAT, string_value_list(string_format_.c_str()));
   if (field_names_) {
      add_parameter_bundle(*bundle, FIELD_NAMES, string_value_list(field_names_->c_str()));
   }
   if (!node_names_.empty()) {
      auto names = ocs::tom::ListPtr<ocs::tom::ST>::create("");
      for (const auto &name : node_names_) {
         names->emplace_back<ST_name>(name.c_str());
      }
      add_parameter_bundle(*bundle, NODE_NAMES, std::move(names));
   }

   uint32_t flags = 0;
   flags |= name_format_ ? FLAG_NAME_FORMAT : 0;
   flags |= format_times_ ? FLAG_FORMAT_TIMES : 0;
   flags |= decay_usage_ ? FLAG_DECAY_USAGE : 0;
   flags |= group_nodes_ ? FLAG_GROUP_NODES : 0;
   flags |= header_ ? FLAG_HEADER : 0;
   add_parameter_bundle(*bundle, FLAGS, ulong_value_list(flags));

   DRETURN(bundle);
}
