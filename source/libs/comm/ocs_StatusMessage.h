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
 * @brief The status messages of the commlib: the SIM `qping` asks a component for its status with and the SIRM
 *        the component answers with (CS-3741)
 *
 * Sent behind a MIH like an application message; the writers write the message alone, the caller adds the
 * headers.
 */

#include <optional>
#include <string>

#include "uti/ocs_ByteBuffer.h"

namespace ocs::comm {

   /**
    * @brief SIM - Status Information Message - what `qping` sends
    *
    * The XML it is sent as, and what each placeholder stands for:
    *
    * @code
    *    <sim version="SIM_VERSION">
    *    </sim>
    *
    *    SIM_VERSION: version number of SIM (this side writes "0.1")
    * @endcode
    *
    * Carries nothing but its version. Filled by parse(); a version the message does not carry is not set. Written by
    * format(), which writes this side's protocol version, not `version`.
    */
   class StatusInfoRequest {
   public:
      std::optional<std::string> version;   ///< Protocol version, not set if the message carries none

      /**
       * @brief Parse a status request out of a buffer into this message
       * @param buffer the received bytes, changed by the parser
       * @param buffer_length how many
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer; the message is reset to its defaults
       *         first
       */
      [[nodiscard]] int parse(unsigned char *buffer, unsigned long buffer_length);

      /**
       * @brief The payload of a status request, as long as its format string without parameters plus its version
       * @param[out] written receives the real length of the text; may be nullptr
       * @return the payload, its size is the computed length
       */
      [[nodiscard]] ocs::ByteBuffer format(int *written = nullptr) const;
   };

   /**
    * @brief SIRM - Status Information Response Message - what a component answers a SIM with, and what `qping`
    *        prints
    *
    * The XML it is sent as, and what each placeholder stands for:
    *
    * @code
    *    <sirm version="SIRM_VERSION">
    *       <mid>SIRM_MID</mid>
    *       <starttime>SIRM_STARTTIME</starttime>
    *       <runtime>SIRM_RUNTIME</runtime>
    *       <application>
    *          <messages>
    *             <brm>SIRM_APPLICATION_MESSAGES_BRM</brm>
    *             <bwm>SIRM_APPLICATION_MESSAGES_BWM</bwm>
    *          </messages>
    *          <connections>
    *             <noc>SIRM_APPLICATION_CONNECTIONS_NOC</noc>
    *          </connections>
    *          <status>SIRM_APPLICATION_STATUS</status>
    *       </application>
    *       <info>SIRM_INFO</info>
    *    </sirm>
    *
    *    SIRM_VERSION:                       Version number of SIRM (this side writes "0.1")
    *    SIRM_MID:                           Message Id of the SIM being answered
    *    SIRM_STARTTIME:                     (unsigned Integer) Starttime of service (Unix timestamp)
    *    SIRM_RUNTIME:                       (unsigned Integer) Runtime since starttime (in seconds)
    *    SIRM_APPLICATION_MESSAGES_BRM:      Buffered read messages for application (service)
    *    SIRM_APPLICATION_MESSAGES_BWM:      Buffered write messages from application (service)
    *    SIRM_APPLICATION_CONNECTIONS_NOC:   No. of connected clients
    *    SIRM_APPLICATION_STATUS:            (Unsigned Integer) Application status
    *    SIRM_INFO:                          Application status information string, XML escaped
    * @endcode
    *
    * The counters come from the answering side's #cl_com_handle_statistic_t. Filled by parse(); the receiving
    * commlib parses it into a value owned by a `std::unique_ptr` of the SIM message it answers
    * (cl_com_message_t::message_sirm), and cl_commlib_get_endpoint_status() hands that to the caller. A counter the
    * message does not carry is 0, an optional field it does not carry is not set. Written by format(), which writes
    * this side's protocol version, not `version`, and requires `info` to be set.
    */
   class StatusInfo {
   public:
      std::optional<std::string> version;              ///< Protocol version, not set if the message carries none
      unsigned long mid{0};                            ///< The SIM being answered
      unsigned long starttime{0};                      ///< When the answering component started
      unsigned long runtime{0};                        ///< How long it has been running
      /// Buffered read messages: received and waiting for the application
      unsigned long application_messages_brm{0};
      unsigned long application_messages_bwm{0};       ///< Buffered write messages: queued and not yet sent
      unsigned long application_connections_noc{0};    ///< Number of open connections
      unsigned long application_status{0};             ///< Whatever the application's #cl_app_status_func_t returned
      std::optional<std::string> info;                 ///< The text that came with it, not set if there is none

      /**
       * @brief Parse a status answer out of a buffer into this message
       * @param buffer the received bytes, changed by the parser
       * @param buffer_length how many
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer; the message is reset to its defaults
       *         first
       */
      [[nodiscard]] int parse(unsigned char *buffer, unsigned long buffer_length);

      /**
       * @brief The payload of this status answer
       *
       * Written from `mid`, the counters and `info`, which is escaped with XmlText::escape(); `version` is not
       * written, this side's protocol version is. Sized from the length of the format string without parameters
       * plus the lengths of the numbers and of the escaped text. The computed size is what the GMSH announces and
       * what is sent; @p written exposes what snprintf() really wrote next to it, so that a test can compare the
       * two (CS-3741). They are not checked to agree.
       *
       * @param[out] payload receives the payload, its size is the computed length; untouched on an error
       * @param[out] written receives the real length of the text; may be nullptr
       * @return #CL_RETVAL_OK, or #CL_RETVAL_PARAMS if `info` is not set - an answer without info text is not
       *         written (the former writer rejected a null info text the same way)
       */
      [[nodiscard]] int format(ocs::ByteBuffer &payload, int *written = nullptr) const;
   };

} // namespace ocs::comm
