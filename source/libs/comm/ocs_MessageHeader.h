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
 * @brief The two headers of the commlib's wire protocol: the GMSH, the length prefix in front of every message, and
 *        the MIH, the header of every message (CS-3741). The name functions declared in
 *        ocs_XmlTypes.h are defined in ocs_MessageHeader.cc.
 *
 * Reading order on the wire is always the same - a GMSH giving the byte length, then the message itself. That is
 * why GeneralHeader::parse() is the first step of every read.
 */

#include <optional>
#include <string>

#include "comm/ocs_XmlTypes.h"

namespace ocs::comm {

   /** @brief What a writer of a GMSH and its message computed, and what it wrote
    *
    * Every writer formats its message first and sizes it from what was formatted; that size is what the GMSH
    * announces and what is sent. The writers expose it next to what snprintf() wrote, so that a test can compare
    * the two (CS-3741).
    */
   struct FormatResult {
      unsigned long gmsh_size{0};    ///< Length of the formatted GMSH; the message is written at this offset
      unsigned long message_size{0}; ///< Length of the formatted message - the `dl` written into the GMSH
      int gmsh_written{-1};          ///< What snprintf() returned for the GMSH, its real length; -1: not written
      int message_written{-1};       ///< What snprintf() returned for the message, its real length; -1: not written
   };

   /**
    * @brief GMSH - the length prefix every message is preceded by
    *
    * The XML it is sent as, and what the placeholder stands for:
    *
    * @code
    *    <gmsh>
    *       <dl>GMSH_DL</dl>
    *    </gmsh>
    *
    *    GMSH_DL:     Data Length of the following XML struct in byte. (1 Byte = 8 bit)
    * @endcode
    */
   class GeneralHeader {
   public:
      /** @brief Length of the GMSH format string without its parameter: the number of bytes a reader takes before it
       *         looks for the end of the GMSH
       */
      static constexpr unsigned long MIN_SIZE = 22;

      unsigned long dl{0};   ///< Byte length of the message that follows

      /**
       * @brief Parse the length prefix out of a buffer into this header
       *
       * The parser reads one byte beyond @p buffer_length, so the buffer must hold it. It writes NULs into the
       * buffer. Without a buffer nothing is changed; otherwise `dl` and @p used_buffer_length are reset to 0
       * first, `dl` is set once a complete `<dl>...</dl>` was seen, @p used_buffer_length once the closing
       * `</gmsh>` was seen.
       *
       * @param buffer the received bytes
       * @param buffer_length how many
       * @param[out] used_buffer_length receives how much of the buffer was consumed, 0 if the GMSH is not closed
       * @return #CL_RETVAL_OK, also for a damaged GMSH; #CL_RETVAL_PARAMS for no buffer
       */
      [[nodiscard]] int parse(unsigned char *buffer, unsigned long buffer_length, unsigned long &used_buffer_length);

      /**
       * @brief Write a GMSH announcing a message of the given length into a buffer
       * @param buffer the write buffer; nullptr with a @p buffer_size of 0 only measures the GMSH
       * @param buffer_size its size
       * @param message_length the byte length of the message that follows, written as `dl`
       * @return what snprintf() returned: the length of the GMSH, negative on a formatting error
       */
      [[nodiscard]] static int format(unsigned char *buffer, unsigned long buffer_size, unsigned long message_length);
   };

   /**
    * @brief MIH - Message Information Header - what follows the GMSH of every message
    *
    * The XML it is sent as, and what each placeholder stands for:
    *
    * @code
    *    <mih version="MIH_VERSION">
    *       <mid>MIH_MID</mid>
    *       <dl>MIH_DL</dl>
    *       <df>MIH_DF</df>
    *       <mat>MIH_MAT</mat>
    *       <tag>MIH_TAG</tag>
    *       <rid>MIH_RID</rid>
    *    </mih>
    *
    *    MIH_VERSION: Version number of MIH (e.g. "0.4")
    *    MIH_MID:     Message ID (unsigned)
    *    MIH_DL:      Data Length of the following XML struct in byte
    *    MIH_DF:      Data Format of the following message:
    *                    "bin"  = binary message  "xml" (Binary or XML data encoding)
    *                    "xml"  = general xml message
    *                    "am"   = acknowledge message (AM)
    *                    "sim"  = status information message (SIM)
    *                    "sirm" = status information response message (SIRM)
    *                    "ccm"  = connection close message (CCM)
    *                    "ccrm" = connection close response message (CCRM)
    *    MIH_MAT:     Message Acknowledge Type:
    *                    "nak"  = not acknowledged
    *                    "ack"  = acknowledged after commlib has read the message
    *                    "sync" = acknowledged after application has read the message from NGC AND processed the
    *                             message
    *    MIH_TAG:     User defined
    *    MIH_RID:     Response ID
    * @endcode
    *
    * Filled by parse(); a field the header does not carry keeps its default. Written by format_with_gmsh() and
    * format(), which write this side's protocol version, not `version`.
    */
   class MessageInfoHeader {
   public:
      std::optional<std::string> version;          ///< Protocol version
      unsigned long mid{0};                        ///< Message id
      unsigned long dl{0};                         ///< Byte length of the payload
      cl_xml_mih_data_format_t df{CL_MIH_DF_UNDEFINED}; ///< Whether payload follows, and in what form
      cl_xml_ack_type_t mat{CL_MIH_MAT_UNDEFINED}; ///< What acknowledgement the sender wants
      unsigned long tag{0};                        ///< The application's own tag, passed through untouched
      unsigned long rid{0};                        ///< The message id this one answers, or 0

      /**
       * @brief Parse a message information header out of a buffer into this header
       * @param buffer the received bytes, changed by the parser
       * @param buffer_length how many
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for no buffer, #CL_RETVAL_MAX_MESSAGE_LENGTH_ERROR
       *         for a `dl` above #ocs::comm::MAX_MESSAGE_LENGTH; the header is reset to its defaults first, a
       *         failed parse may leave it partly filled
       */
      [[nodiscard]] int parse(unsigned char *buffer, unsigned long buffer_length);

      /**
       * @brief Write this MIH into a buffer
       *
       * The second half of sending a message header, see format_with_gmsh(). The caller sends the returned
       * length, which is the `dl` the GMSH announced: both come from the same formatting of the same header.
       *
       * @param buffer the write buffer of the connection
       * @param buffer_size its size
       * @return the length of the MIH; -1 if it could not be formatted or does not fit with a terminating NUL,
       *         the buffer then holds no MIH
       */
      [[nodiscard]] int format(unsigned char *buffer, unsigned long buffer_size) const;

      /**
       * @brief Size this MIH and write the GMSH announcing it into a buffer
       *
       * The first half of sending a message header: the GMSH goes out on its own, the MIH is written into the same
       * buffer by format() once the GMSH is sent, and then sent with the length format() returns. The MIH length
       * is measured by formatting it without a buffer; the GMSH is sized the same way.
       *
       * @param buffer the write buffer of the connection
       * @param buffer_size its size
       * @param[out] result receives the formatted sizes, also on an overflow, and the snprintf() result of the
       *             GMSH; `message_written` stays -1
       * @return #CL_RETVAL_OK, #CL_RETVAL_STREAM_BUFFER_OVERFLOW if the MIH or the GMSH does not fit with a
       *         terminating NUL, #CL_RETVAL_UNKNOWN if either could not be formatted; nothing is written then
       */
      [[nodiscard]] int format_with_gmsh(unsigned char *buffer, unsigned long buffer_size, FormatResult &result) const;
   };

} // namespace ocs::comm
