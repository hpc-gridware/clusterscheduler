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

/** @file
 * @brief Parameters of `sge_share_mon`: how the share tree is to be reported
 */

#include <optional>
#include <string>
#include <vector>

#include "sched/sge_sharetree_printing.h"

#include "procedure/ocs_ProcedureParameter.h"

namespace ocs {
   /** @brief Everything one `sge_share_mon` call asks of the share tree report (CS-3515)
    *
    * The formatting switches of the command line (-d, -f, -h, -l, -n, -r, -s, -t, -u, -x and the node names)
    * travel to qmaster, which renders the report. What only the client can do stays there: how often and how
    * long apart the report is asked for (-c, -i) and where it is written (-o, -m).
    *
    * @ingroup libprocedure
    */
   class ShareMonParameter : public ProcedureParameter {
#pragma region Constants

   private:
      /** @name Names of this command's entries in the marshalled bundle
       * @{
       */
      static constexpr auto DELIMITER = "delimiter";                ///< -d, between two fields
      static constexpr auto LINE_DELIMITER = "line_delimiter";      ///< -l, between two nodes
      static constexpr auto RECORD_DELIMITER = "record_delimiter";  ///< -r, after the header
      static constexpr auto STRING_FORMAT = "string_format";        ///< -s, the format of the strings
      static constexpr auto FIELD_NAMES = "field_names";            ///< -f, absent for all fields
      static constexpr auto NODE_NAMES = "node_names";              ///< the nodes to report, absent for all
      static constexpr auto FLAGS = "flags";                        ///< the switches without argument
      /** @} */

      /** @name The bits of the FLAGS entry
       * @{
       */
      static constexpr uint32_t FLAG_NAME_FORMAT = 0x01;   ///< -n
      static constexpr uint32_t FLAG_FORMAT_TIMES = 0x02;  ///< -t
      static constexpr uint32_t FLAG_DECAY_USAGE = 0x04;   ///< -u
      static constexpr uint32_t FLAG_GROUP_NODES = 0x08;   ///< not -x
      static constexpr uint32_t FLAG_HEADER = 0x10;        ///< -h, and this is the first report
      /** @} */

   public:
      /// The longest text -d, -l, -r and -f may give, and the largest field width or precision of -s: the report
      /// is rendered in qmaster, where these multiply with the number of nodes
      static constexpr size_t MAX_FORMAT_LENGTH = 256;

#pragma endregion

#pragma region Data

   private:
      std::string delimiter_ = "\t";               ///< -d
      std::string line_delimiter_ = "\n";          ///< -l
      std::string record_delimiter_ = "\n";        ///< -r
      std::string string_format_ = "%s";           ///< -s
      std::optional<std::string> field_names_;     ///< -f, empty for all fields
      std::vector<std::string> node_names_;        ///< the nodes to report, empty for all
      std::vector<const char *> node_name_ptrs_;   ///< node_names_ for the printing, nullptr terminated
      bool name_format_ = false;                   ///< -n
      bool format_times_ = false;                  ///< -t
      bool decay_usage_ = false;                   ///< -u
      bool group_nodes_ = true;                    ///< not -x
      bool header_ = false;                        ///< -h, and this is the first report

   public:
      /** @brief Set the delimiter between two fields (-d)
       * @param value the delimiter
       */
      void set_delimiter(const char *value) { delimiter_ = value; }

      /** @brief Set the delimiter between two nodes (-l)
       * @param value the delimiter
       */
      void set_line_delimiter(const char *value) { line_delimiter_ = value; }

      /** @brief Set the delimiter after the header and between two reports (-r)
       * @param value the delimiter
       */
      void set_record_delimiter(const char *value) { record_delimiter_ = value; }

      /** @brief Set the format of the string values (-s)
       * @param value a printf format with at most one %s conversion, see is_valid_string_format()
       */
      void set_string_format(const char *value) { string_format_ = value; }

      /** @brief Set the fields to report (-f)
       * @param value the comma separated field names
       */
      void set_field_names(const char *value) { field_names_ = value; }

      /** @brief Report the field names with the values (-n)
       * @param value true to report them
       */
      void set_name_format(const bool value) { name_format_ = value; }

      /** @brief Report the times as dates (-t)
       * @param value true for dates
       */
      void set_format_times(const bool value) { format_times_ = value; }

      /** @brief Decay the usage up to now before reporting it (-u)
       * @param value true to decay it
       */
      void set_decay_usage(const bool value) { decay_usage_ = value; }

      /** @brief Report the inner nodes as well (not -x)
       * @param value false to report only the leaves
       */
      void set_group_nodes(const bool value) { group_nodes_ = value; }

      /** @brief Put the header with the field names in front of the report (-h)
       * @param value true for the header
       */
      void set_header(const bool value) { header_ = value; }

      void add_node_name(const char *name);

      /** @brief The delimiter after the header and between two reports
       * @return the delimiter
       */
      [[nodiscard]] const std::string &get_record_delimiter() const { return record_delimiter_; }

      /** @brief Whether the usage is decayed up to now
       * @return true if it is decayed
       */
      [[nodiscard]] bool get_decay_usage() const { return decay_usage_; }

      /** @brief Whether the inner nodes are reported as well
       * @return false if only the leaves are reported
       */
      [[nodiscard]] bool get_group_nodes() const { return group_nodes_; }

      /** @brief Whether the header with the field names comes first
       * @return true for the header
       */
      [[nodiscard]] bool get_header() const { return header_; }

      [[nodiscard]] format_t get_format() const;

      [[nodiscard]] const char **get_node_names();

      [[nodiscard]] bool check_format(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) const;

      [[nodiscard]] static bool is_valid_string_format(const std::string &format);

#pragma endregion

#pragma region Marshaling

   protected:
      void set_bundle(ocs::tom::List<ocs::tom::SPP> bundle) override;

   public:
      [[nodiscard]] ocs::tom::ListPtr<ocs::tom::SPP> get_bundle() override;

#pragma endregion

#pragma region Constructor/Destructor

   public:
      explicit ShareMonParameter(ocs::tom::List<ocs::tom::SPP> bundle, gdi::Packet *packet);

      /** @brief Build the default parameters, to be filled in by the client
       * @param procedure_name the command being run
       */
      explicit ShareMonParameter(std::string procedure_name)
         : ProcedureParameter(std::move(procedure_name), nullptr) {
      }

      ~ShareMonParameter() override = default;

#pragma endregion
   };
}
