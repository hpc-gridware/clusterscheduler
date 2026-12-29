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
 * @brief The AM of the commlib: the acknowledgement of a received message (CS-3741, moved from cl_xml_parsing.h)
 *
 * Sent behind a MIH like an application message; its writer writes the message alone, the caller adds the headers.
 */

#include <optional>
#include <string>

#include "uti/ocs_ByteBuffer.h"

namespace ocs::comm {

   /**
    * @brief AM - Acknowledge Message - a received message was read
    *
    * The XML it is sent as, and what each placeholder stands for:
    *
    * @code
    *    <am version="AM_VERSION">
    *       <mid>AM_MID</mid>
    *    </am>
    *
    *    AM_VERSION: Version number of AM (this side writes "0.1")
    *    AM_MID:     Acknowledged message id
    * @endcode
    *
    * Filled by parse(); a field the message does not carry keeps its default, an optional field is not set. Written
    * by format(), which writes this side's protocol version, not `version`.
    */
   class AckMessage {
   public:
      std::optional<std::string> version;   ///< Protocol version, not set if the message carries none
      unsigned long mid{0};                 ///< The message being acknowledged, 0 if the message names none

      /**
       * @brief Parse an acknowledgement out of a buffer into this message
       *
       * The id of the acknowledged message is the text between `<mid>` and `</mid>`.
       *
       * @param buffer the received bytes, changed by the parser
       * @param buffer_length how many
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer; the message is reset to its defaults
       *         first
       */
      [[nodiscard]] int parse(unsigned char *buffer, unsigned long buffer_length);

      /**
       * @brief The payload of this acknowledgement
       *
       * Sized from the length of the format string without parameters plus the length of `mid`.
       *
       * @param[out] written receives the real length of the text; may be nullptr
       * @return the payload, its size is the computed length
       */
      [[nodiscard]] ocs::ByteBuffer format(int *written = nullptr) const;
   };

} // namespace ocs::comm
