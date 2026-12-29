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
 * @brief The text of the commlib's XML messages: escaping free text and scanning the parts several messages share
 *        (CS-3741). The name functions declared in ocs_XmlTypes.h are defined in ocs_MessageHeader.cc.
 */

#include <cstddef>
#include <optional>
#include <string>

#include "comm/ocs_Endpoint.h"
#include "uti/ocs_ByteBuffer.h"

namespace ocs::comm {

   /**
    * @brief XML escaping of the free text a control message carries
    *
    * Host and component names of a CM and a CRM, the status text and the parameters of a CRM and the info text of a
    * SIRM are escaped by the writers and unescaped by the parsers (CS-3743). format_payload() writes the text of
    * the messages that go behind a MIH.
    */
   class XmlText {
   public:
      XmlText() = delete;

      /** @brief Length of the longest escape sequence: an escaped text is at most this many times longer than the
       *         plain one
       */
      static constexpr std::size_t LONGEST_SEQUENCE = 6;

      /**
       * @brief Convert special characters to XML escape sequences
       * @param input the plain string
       * @param[out] output receives the escaped string, replacing what it held
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if @p input is nullptr
       */
      [[nodiscard]] static int escape(const char *input, std::string &output);

      /**
       * @brief Convert XML escape sequences back to the characters they stand for
       * @param input the escaped string
       * @param[out] output receives the plain string, replacing what it held
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if @p input is nullptr; not [[nodiscard]], because a
       *         caller that passes a non-null input, like the SIRM parser, may ignore it
       */
      static int unescape(const char *input, std::string &output);

      /**
       * @brief Escape the host and the component name of an endpoint for the attributes of a CM or CRM
       * @param endpoint the endpoint
       * @param[out] host receives the escaped host name
       * @param[out] comp receives the escaped component name
       * @return #CL_RETVAL_OK, or the error of escape()
       */
      [[nodiscard]] static int escape_endpoint(const cl_com_endpoint_t &endpoint, std::string &host,
                                               std::string &comp);

      /**
       * @brief Format the text of a protocol message into a payload
       *
       * The callers compute the length from the format and its arguments, as the protocol defines it. The payload
       * has exactly that length, whatever vsnprintf() wrote: a longer text is cut, a shorter one leaves the rest of
       * the payload behind its NUL as the allocation left it. Used by the writers of the AM, the SIM, the SIRM, the
       * CCM and the CCRM; they pass the format as a literal, so that -Wformat checks their arguments.
       *
       * @param size the length of the text, without the terminating NUL; more than 0
       * @param[out] written receives what vsnprintf() returned, the real length of the text; may be nullptr
       * @param format the printf() format of the message
       * @param ... its arguments
       * @return the payload of @p size bytes; out of memory terminates the process
       */
      [[nodiscard]] static ocs::ByteBuffer format_payload(unsigned long size, int *written, const char *format, ...)
         __attribute__((format(printf, 3, 4)));
   };

   /**
    * @brief Scanner helpers shared by several message parsers of the commlib
    *
    * Internal to the message parsers of the commlib; not meant for other users. A helper that only one parser needs
    * stays a file local function beside that parser.
    */
   class XmlScanner {
   public:
      XmlScanner() = delete;

      /**
       * @brief Test whether the tag starting at @p start contains "version"
       * @param buffer the message buffer
       * @param start index of the first character after the opening '<'
       * @param buffer_length number of valid bytes in @p buffer
       * @return true if a "version" attribute name is present in the tag
       */
      [[nodiscard]] static bool is_version(const char *buffer, unsigned long start, unsigned long buffer_length);

      /**
       * @brief Extract the value of an XML version="..." attribute from a buffer
       * @param charptr pointer to the first character after version="
       * @param buffer_length number of valid bytes available at charptr
       * @return the value, which may be empty, or no value if there is no closing quote or no byte to read
       */
      [[nodiscard]] static std::optional<std::string> version(char *charptr, unsigned long buffer_length);

      /**
       * @brief A parsed text field for the log
       * @param value the field
       * @return the text, or nullptr if the field is not set
       */
      [[nodiscard]] static const char *text(const std::optional<std::string> &value);

      /**
       * @brief Read the next quoted value of an endpoint tag
       * @param buffer the message
       * @param[in,out] i the position to start at; set behind the value
       * @param end the last position that belongs to the tag
       * @param[out] value the value
       * @param max_length the most characters the value may have on the wire
       * @param[out] wire_length if not nullptr, the length of the value on the wire, before it is cut at a NUL
       * @return true if a value was read, false if it is longer than @p max_length characters
       */
      [[nodiscard]] static bool quoted_value(const unsigned char *buffer, unsigned long &i, unsigned long end,
                                             std::string &value, std::size_t max_length = ENDPOINT_MAX_NAME_LENGTH,
                                             std::size_t *wire_length = nullptr);

      /**
       * @brief Read an escaped name of an endpoint tag and resolve its XML escape sequences
       * @param buffer the message
       * @param[in,out] i the position to start at; set behind the value
       * @param end the last position that belongs to the tag
       * @param[out] name the name, unescaped with XmlText::unescape()
       * @return true on success, false if the name is longer than #ENDPOINT_MAX_NAME_LENGTH characters, or if it
       *         was cut at a NUL and is longer than that on the wire
       */
      [[nodiscard]] static bool escaped_name(const unsigned char *buffer, unsigned long &i, unsigned long end,
                                             std::string &name);

      /**
       * @brief Read the host, the component name and the component id of an endpoint tag
       * @param buffer the message
       * @param begin the first position of the tag's attributes
       * @param end the last position of the tag's attributes
       * @param[out] parsed receives host, name and id
       * @return true on success, false if a name is longer than #ENDPOINT_MAX_NAME_LENGTH characters once
       *         unescaped, or the id longer than that on the wire
       */
      [[nodiscard]] static bool endpoint(const unsigned char *buffer, unsigned long begin, unsigned long end,
                                         cl_com_endpoint_t &parsed);
   };

} // namespace ocs::comm
