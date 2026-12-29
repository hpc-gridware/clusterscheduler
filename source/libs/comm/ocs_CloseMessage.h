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
 * @brief The two messages of the commlib's close handshake: the CCM one side asks to close a connection with, and
 *        the CCRM the other side confirms it with (CS-3741)
 *
 * Both are sent behind a MIH like an application message and carry nothing but their version; their writers write
 * the message alone, the caller adds the headers.
 */

#include <optional>
#include <string>

#include "uti/ocs_ByteBuffer.h"

namespace ocs::comm {

   /**
    * @brief CCM - Connection Close Message - a request to close the connection
    *
    * The XML it is sent as, and what each placeholder stands for:
    *
    * @code
    *    <ccm version="CCM_VERSION"></ccm>
    *
    *    CCM_VERSION: version number of CCM (this side writes "0.1")
    * @endcode
    *
    * Filled by parse(); a version the message does not carry is not set. Written by format(), which writes this
    * side's protocol version, not `version`.
    */
   class CloseRequest {
   public:
      std::optional<std::string> version;   ///< Protocol version, not set if the message carries none

      /**
       * @brief Parse a close request out of a buffer into this message
       * @param buffer the received bytes, changed by the parser
       * @param buffer_length how many
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer; the message is reset to its defaults
       *         first
       */
      [[nodiscard]] int parse(unsigned char *buffer, unsigned long buffer_length);

      /**
       * @brief The payload of a close request, sized from the formatted text
       * @param[out] written receives the length of the text, -1 if it could not be formatted; may be nullptr
       * @return the payload, as long as the text; empty if it could not be formatted
       */
      [[nodiscard]] ocs::ByteBuffer format(int *written = nullptr) const;
   };

   /**
    * @brief CCRM - Connection Close Response Message - the answer confirming a close
    *
    * The XML it is sent as, and what each placeholder stands for:
    *
    * @code
    *    <ccrm version="CCRM_VERSION"></ccrm>
    *
    *    CCRM_VERSION: version number of CCRM (this side writes "0.1")
    * @endcode
    *
    * Filled by parse(); a version the message does not carry is not set. Written by format(), which writes this
    * side's protocol version, not `version`.
    */
   class CloseResponse {
   public:
      std::optional<std::string> version;   ///< Protocol version, not set if the message carries none

      /**
       * @brief Parse a close answer out of a buffer into this message
       * @param buffer the received bytes, changed by the parser
       * @param buffer_length how many
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer; the message is reset to its defaults
       *         first
       */
      [[nodiscard]] int parse(unsigned char *buffer, unsigned long buffer_length);

      /**
       * @brief The payload of a close answer, sized from the formatted text
       * @param[out] written receives the length of the text, -1 if it could not be formatted; may be nullptr
       * @return the payload, as long as the text; empty if it could not be formatted
       */
      [[nodiscard]] ocs::ByteBuffer format(int *written = nullptr) const;
   };

} // namespace ocs::comm
