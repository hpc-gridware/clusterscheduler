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
 * @brief The status messages of the commlib: the SIM `qping` asks a component for its status with (CS-3741, moved
 *        from cl_xml_parsing.h)
 *
 * Sent behind a MIH like an application message; the writer writes the message alone, the caller adds the
 * headers. The SIRM answering a SIM is still #cl_com_SIRM_t in cl_xml_parsing.h.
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

} // namespace ocs::comm
