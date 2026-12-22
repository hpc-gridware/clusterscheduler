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
 * @brief The rendering of `qconf -sep` (CS-2820), plain and JSON (CS-3679)
 */

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <string>

#include "../ocs_QConfModelBase.h"
#include "../ocs_QConfViewBase.h"

#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_HL.h"
#include "tom/ocs_Element.h"
#include "uti/ocs_parse_number.h"
#include "tom/ocs_List.h"

#include "../msg_qconf.h"

namespace ocs {
   /** @brief `qconf -sep`: the processor table, with a total, or its JSON form
    *
    * Not the table sub-procedure of `-sc`, and not a record list either: this
    * one carries a hand written header, two rule lines of fixed length and a
    * SUM row that is an aggregate over the rows rather than one of them. The
    * format strings are carried over character for character, because the
    * widths are the one thing a consumer parses and a characterisation test
    * cannot forgive a change in them. Only the width of the host name column can
    * be changed, with SGE_LONG_HOSTNAMES (CS-3211); it is 24 characters without it.
    *
    * One view for all three factories, as the thread pool and event client
    * tables are. `-fmt json` (CS-3679) writes an enveloped array of one object
    * per host, described by `ocs-qconf-processors-list.schema.json`. It has no
    * SUM row - the total is an aggregate, not a record, and a consumer adds up
    * the array itself - and its shape depends on no flag: the socket and core
    * fields are always there, `null` where the plain table shows `-`, with or
    * without `-cb`, so one schema validates every call. Host names are never cut.
    *
    * An empty list writes nothing in the plain form, which is what the hand
    * written switch did; the JSON form writes its envelope with an empty array,
    * because an empty document is not a document.
    *
    * @ingroup libprocedure
    */
   class QConfProcessorView : public QConfViewBase {
      /** @brief The client's SGE_LONG_HOSTNAMES, empty if it is not set */
      std::string long_hostnames_;

   public:
      /** @brief The environment variable that sets the width of the host name column (CS-3211)
       *
       * The table is rendered in qmaster, so the client ships the variable with the request,
       * the way qstat ships SGE_LONG_QNAMES.
       */
      static constexpr auto LONG_HOSTNAMES_VARIABLE = "SGE_LONG_HOSTNAMES";

      /** @brief Build the view for one `qconf -sep` call
       * @param parameter what the call asked for, with the client's SGE_LONG_HOSTNAMES
       */
      explicit QConfProcessorView(const QConfParameter &parameter) : QConfViewBase(parameter) {
         const char *long_hostnames = parameter.get_variable(LONG_HOSTNAMES_VARIABLE);
         if (long_hostnames != nullptr) {
            long_hostnames_ = long_hostnames;
         }
      }
      ~QConfProcessorView() override = default;

      /** @brief Not reached: the table is written by show_processors() */
      void show_name_list([[maybe_unused]] OutputBuffer &out, [[maybe_unused]] ocs::tom::ConstRawList list,
                          [[maybe_unused]] int key_nm,
                          [[maybe_unused]] const qconf_object_desc &desc) override {
      }

      /** @brief Write the processor table of every execution host, or its JSON form
       *
       * A value the host has not reported is printed as `-`, which is what makes
       * the row keep its five fields under `-cb` even on a host without topology
       * information - the check relies on that to tell a dropped column from a
       * missing value.
       *
       * @param out buffer to write to
       * @param list    the execution hosts (`EH`, reduced to name, processors and load values), already
       *                sorted by name
       * @param binding true for `-cb`: also show the socket and core columns; the JSON form ignores it
       * @return none
       */
      void show_processors(OutputBuffer &out, const ocs::tom::ConstList<ocs::tom::EH> list, const bool binding) {
         if (output_format_ == ProcedureParameter::OutputFormat::JSON) {
            write_json(out, list);
            return;
         }
         // the hand written switch wrote no table at all for an empty cluster, only the diagnostic
         if (list.empty()) {
            return;
         }

         uint32_t sum = 0;
         uint32_t socket_sum = 0;
         uint32_t core_sum = 0;

         // a host name longer than the column is cut, unless SGE_LONG_HOSTNAMES widens it
         const int width = host_width(list);

         if (binding) {
            out.format("{:<{}.{}}{:>10.9}{:>6.5}{:>6.5}{:>12.11}\n", MSG_TABLE_HOST, width + 1, width,
                       MSG_TABLE_PROCESSORS, MSG_TABLE_SOCKETS, MSG_TABLE_CORES, MSG_TABLE_ARCH);
         } else {
            out.format("{:<{}.{}}{:>10.9}{:>12.11}\n", MSG_TABLE_HOST, width + 1, width,
                       MSG_TABLE_PROCESSORS, MSG_TABLE_ARCH);
         }
         write_rule(out, width, binding);

         for (const auto host : list) {
            const auto arch_elem = host.find_first_in<EH_load_list, HL_name>("arch");
            const char *hostname = host.get<EH_name>();

            out.format("{:<{}.{}}", (hostname != nullptr) ? hostname : "", width + 1, width);
            out.format("{:>10}", static_cast<int32_t>(host.get<EH_processors>()));

            if (binding) {
               socket_sum += write_load_value(out, host, "m_socket");
               core_sum += write_load_value(out, host, "m_core");
            }
            if (arch_elem != nullptr) {
               const char *arch = arch_elem.get<HL_value>();
               out.format("{:>12.11}", (arch != nullptr) ? arch : "");
            }
            out.append("\n");
            sum += host.get<EH_processors>();
         }

         write_rule(out, width, binding);
         out.format("{:<{}.{}}{:>10}", MSG_TABLE_SUM_F, width + 1, width, static_cast<int32_t>(sum));
         if (binding) {
            write_sum_or_dash(out, socket_sum);
            write_sum_or_dash(out, core_sum);
         }
         out.append("\n");
      }

   private:
      /** @brief The schema the JSON form is described by */
      static constexpr auto JSON_SCHEMA_ID =
         "https://raw.githubusercontent.com/hpc-gridware/clusterscheduler/master/source/dist/util/resources/"
         "json-schemas/v9.2/ocs-qconf-processors-list.schema.json";

      /** @brief Write the JSON form: one object per execution host, no SUM row
       *
       * Indented by three blanks per level, as the other qconf JSON documents are. Every object carries
       * all five fields, `null` for a value the host has not reported.
       *
       * @param out  buffer to write to
       * @param list the execution hosts, already sorted by name
       * @return none
       */
      static void write_json(OutputBuffer &out, const ocs::tom::ConstList<ocs::tom::EH> list) {
         out.append("{\n");
         out.indent(1).append(R"("$schema": "https://json-schema.org/draft/2020-12/schema",)").append("\n");
         out.indent(1).append(R"("$id": )").append(raw2quotedJSON(JSON_SCHEMA_ID)).append(",\n");
         out.indent(1).append(R"("processors": [)");
         if (list.empty()) {
            out.append("]\n}\n");
            return;
         }

         bool first = true;
         for (const auto host : list) {
            out.append(first ? "\n" : ",\n");
            first = false;

            const auto arch_elem = host.find_first_in<EH_load_list, HL_name>("arch");
            const char *arch = (arch_elem != nullptr) ? arch_elem.get<HL_value>() : nullptr;

            out.indent(2).append("{\n");
            out.indent(3).append(R"("hostname": )").append(raw2quotedJSON(host.get<EH_name>())).append(",\n");
            out.indent(3).append(R"("processors": )").format("{}", host.get<EH_processors>()).append(",\n");
            out.indent(3).append(R"("arch": )").append((arch != nullptr) ? raw2quotedJSON(arch) : "null")
               .append(",\n");
            out.indent(3).append(R"("sockets": )");
            write_json_count(out, host, "m_socket");
            out.append(",\n");
            out.indent(3).append(R"("cores": )");
            write_json_count(out, host, "m_core");
            out.append("\n");
            out.indent(2).append("}");
         }
         out.append("\n");
         out.indent(1).append("]\n");
         out.append("}\n");
      }

      /** @brief Write one load value of a host as a JSON integer, or `null` when it is not a count
       *
       * `null` stands for what the plain table shows as `-` (the host has not reported the value), and also
       * for a value that is not a non-negative whole number - the schema promises an integer, and a value
       * like "4x" or "2.5" would not be one. A load sensor's "4.0" is 4, as in the SUM row of the table.
       *
       * @param out  buffer to write to
       * @param host the execution host
       * @param name the load value to look up
       * @return none
       */
      static void write_json_count(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::EH> host,
                                   const char *name) {
         const auto elem = host.find_first_in<EH_load_list, HL_name>(name);
         const char *value = (elem != nullptr) ? elem.get<HL_value>() : nullptr;
         if (double number = 0.0; value != nullptr && ocs::uti::parse_number(value, number) && number >= 0.0 &&
                                  number <= static_cast<double>(UINT32_MAX) &&
                                  number == static_cast<double>(static_cast<uint32_t>(number))) {
            out.format("{}", static_cast<uint32_t>(number));
         } else {
            out.append("null");
         }
      }

      /** @brief The default width of the host name column */
      static constexpr int HOST_WIDTH_DEFAULT = 24;
      /** @brief The smallest width of the host name column SGE_LONG_HOSTNAMES may set */
      static constexpr int HOST_WIDTH_MIN = 10;

      /** @brief The width of the host name column
       *
       * Taken from the client's SGE_LONG_HOSTNAMES (CS-3211), as qstat takes the width of its
       * queue name column from SGE_LONG_QNAMES:
       * - a positive number is the width, but at least #HOST_WIDTH_MIN
       * - -1 is the length of the longest host name in @p list, but at least #HOST_WIDTH_MIN
       * - anything else, or the variable not set, is #HOST_WIDTH_DEFAULT
       *
       * @param list the execution hosts that are shown
       * @return the width
       */
      int host_width(const ocs::tom::ConstList<ocs::tom::EH> list) const {
         if (long_hostnames_.empty()) {
            return HOST_WIDTH_DEFAULT;
         }

         char *end = nullptr;
         const long value = strtol(long_hostnames_.c_str(), &end, 10);
         if (*end != '\0' || value == 0 || value < -1) {
            return HOST_WIDTH_DEFAULT;
         }

         int width = HOST_WIDTH_MIN;
         if (value == -1) {
            for (const auto host : list) {
               const char *hostname = host.get<EH_name>();
               if (hostname != nullptr) {
                  width = std::max(width, static_cast<int>(strlen(hostname)));
               }
            }
         } else {
            width = static_cast<int>(std::max(value, static_cast<long>(width)));
         }
         return width;
      }

      /** @brief Write the rule line that frames the rows
       *
       * As long as the header: the host name column with its blank, the processor
       * and the arch column, and under `-cb` the socket and core columns. With the
       * default width that is 47 equal signs, and twelve more under `-cb`.
       *
       * @param out buffer to write to
       * @param width   the width of the host name column
       * @param binding true for the wider table of `-cb`
       * @return none
       */
      static void write_rule(OutputBuffer &out, const int width, const bool binding) {
         int length = width + 1 + 10 + 12;
         if (binding) {
            length += 6 + 6;
         }
         out.append(length, '=').append("\n");
      }

      /** @brief Write one load value right aligned, or `-` when the host has none
       * @param out buffer to write to
       * @param host the execution host
       * @param name the load value to look up
       * @return the value as a number, or 0 when it is missing or no number (strict since CS-3438, atol() took
       *         "4x" as 4; parsed as double, so that "4.0" of a load sensor is 4)
       */
      static uint32_t write_load_value(OutputBuffer &out, const ocs::tom::ConstElement<ocs::tom::EH> host,
                                       const char *name) {
         const auto elem = host.find_first_in<EH_load_list, HL_name>(name);
         if (elem == nullptr) {
            out.format("{:>6.5}", "-");
            return 0;
         }
         const char *value = elem.get<HL_value>();
         out.format("{:>6.5}", (value != nullptr) ? value : "");
         if (double number = 0.0; value != nullptr && ocs::uti::parse_number(value, number) && number >= 0.0 &&
                                  number <= static_cast<double>(UINT32_MAX)) {
            return static_cast<uint32_t>(number);
         }
         return 0;
      }

      /** @brief Write a total, or `-` when nothing contributed to it
       * @param out buffer to write to
       * @param value the total
       * @return none
       */
      static void write_sum_or_dash(OutputBuffer &out, const uint32_t value) {
         if (value > 0) {
            out.format("{:>6}", static_cast<int32_t>(value));
         } else {
            out.format("{:>6.5}", "-");
         }
      }
   };
}
