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
 * @brief The rendering of `qconf -sep` (CS-2820)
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
   /** @brief `qconf -sep`: the processor table, with a total
    *
    * Not the table sub-procedure of `-sc`, and not a record list either: this
    * one carries a hand written header, two rule lines of fixed length and a
    * SUM row that is an aggregate over the rows rather than one of them. The
    * format strings are carried over character for character, because the
    * widths are the one thing a consumer parses and a characterisation test
    * cannot forgive a change in them. Only the width of the host name column can
    * be changed, with SGE_LONG_HOSTNAMES (CS-3211); it is 24 characters without it.
    *
    * `-fmt json` is deliberately not honoured. The hand written switch never
    * looked at the format, and `object/host/exec_host_processors` pins that; a
    * JSON form is CS-2845, which is also where the question belongs whether the
    * SUM row survives into it.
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

      /** @brief Write the processor table of every execution host
       *
       * A value the host has not reported is printed as `-`, which is what makes
       * the row keep its five fields under `-cb` even on a host without topology
       * information - the check relies on that to tell a dropped column from a
       * missing value.
       *
       * @param out buffer to write to
       * @param list    the execution hosts (`EH`, reduced to name, processors and load values), already
       *                sorted by name
       * @param binding true for `-cb`: also show the socket and core columns
       * @return none
       */
      void show_processors(OutputBuffer &out, const ocs::tom::ConstList<ocs::tom::EH> list, const bool binding) {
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
       */
      static void write_sum_or_dash(OutputBuffer &out, uint32_t value) {
         if (value > 0) {
            out.format("{:>6}", static_cast<int32_t>(value));
         } else {
            out.format("{:>6.5}", "-");
         }
      }
   };
}
