/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief XML escaping and the shared scanner helpers of the commlib (CS-3741); the MIH value names are defined in
 *        ocs_MessageHeader.cc
 */

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <optional>
#include <string>

#include "comm/lists/ocs_Errors.h"
#include "uti/ocs_parse_number.h"
#include "comm/ocs_XmlText.h"
#include "comm/ocs_XmlTypes.h"

namespace {

   /** @brief One entry of the XML escape table
    *
    * The length is stored rather than measured because the table is walked for
    * every character of every message.
    */
   struct XmlSequence {
      char character;          ///< The character in a plain string
      const char *sequence;    ///< What it is written as in XML
      int sequence_length;     ///< Length of `sequence`, precomputed
   };

   /** @brief The XML escape table, used by ocs::comm::XmlText::unescape() and ocs::comm::XmlText::escape()
    *
    * The first character of every sequence has to be an "&", because unescape() only checks for "&" characters
    * when it looks for sequences.
    */
   constexpr XmlSequence XML_SEQUENCES[] = {
           {'\n', "&#x0D;", 6}, /* carriage return */
           {'\r', "&#x0A;", 6}, /* linefeed */
           {'\t', "&#x09;", 6}, /* tab */
           {'&',  "&amp;",  5}, /* amp */
           {'<',  "&lt;",   4}, /* lower than */
           {'>',  "&gt;",   4}, /* greater than */
           {'"',  "&quot;", 6}, /* quote */
           {'\'', "&apos;", 6}  /* apostrophe */
   };

   /** @brief Number of entries in the XML escape table */
   constexpr int XML_SEQUENCE_COUNT = static_cast<int>(std::size(XML_SEQUENCES));

} // namespace

namespace ocs::comm {

   /**
    * @brief Convert xml escape sequences to string
    *
    * Converts an XML string into a plain string without XML escape sequences.
    *
    * @code
    * Character      XML escape sequence        name
    *   '\n'         "&#x0D;"                   carriage return
    *   '\r'         "&#x0A;"                   linefeed
    *   '\t'         "&#x09;"                   tab
    *   '&'          "&amp;"                    amp
    *   '<'          "&lt;"                     lower than
    *   '>'          "&gt;"                     greater than
    *   '"'          "&quot;"                   quote
    *   '\''         "&apos;"                   apostrophe
    * @endcode
    *
    * @warning The first two rows are **swapped**, here and in
    *          `XML_SEQUENCES` that they describe: `'\n'` is linefeed
    *          (0x0A) and `'\r'` is carriage return (0x0D), but the array maps
    *          `'\n'` to `&#x0D;` and `'\r'` to `&#x0A;`. Two commlib peers
    *          round-trip correctly because both ends use the same table, which
    *          is why this has never shown up - but the XML on the wire carries
    *          the wrong character, and anything else reading it sees a carriage
    *          return where a newline was meant.
    *
    * An `&` that starts none of the sequences is dropped, the characters after it are kept.
    *
    * @param input xml sequence string
    * @param[out] output receives the input with the xml escape sequences converted to standard string characters,
    *        replacing what it held
    *
    * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if input is nullptr
    *
    * @note MT-NOTE: unescape() is MT safe
    *
    * @see escape()
    */
   int XmlText::unescape(const char *input, std::string &output) {
      if (input == nullptr) {
         return CL_RETVAL_PARAMS;
      }

      const int input_length = strlen(input);

      output.clear();
      /* since output is shorter than input we don't calculate the output length */
      output.reserve(input_length);

      for (int i = 0; i < input_length; i++) {
         if (input[i] == '&') {
            /* found possible escape sequence */
            for (int s = 0; s < XML_SEQUENCE_COUNT; s++) {
               int matched = 0;
               for (int seq_count = 0;
                    i + seq_count < input_length && seq_count < XML_SEQUENCES[s].sequence_length; seq_count++) {
                  if (input[i + seq_count] != XML_SEQUENCES[s].sequence[seq_count]) {
                     break;
                  }
                  if (seq_count + 1 == XML_SEQUENCES[s].sequence_length) {
                     /* match */
                     output.push_back(XML_SEQUENCES[s].character);
                     i += XML_SEQUENCES[s].sequence_length - 1;
                     matched = 1;
                     break;
                  }
               }
               if (matched == 1) {
                  break;
               }
            }
            continue;
         }
         output.push_back(input[i]);
      }
      return CL_RETVAL_OK;
   }

   /**
    * @brief Convert special chars to escape sequences
    *
    * This function will parse the input char string and replace the character
    * by escape sequences in the output string. The mapping it applies:
    *
    * @code
    * Character      XML escape sequence        name
    *   '\n'         "&#x0D;"                   carriage return
    *   '\r'         "&#x0A;"                   linefeed
    *   '\t'         "&#x09;"                   tab
    *   '&'          "&amp;"                    amp
    *   '<'          "&lt;"                     lower than
    *   '>'          "&gt;"                     greater than
    *   '"'          "&quot;"                   quote
    *   '\''         "&apos;"                   apostrophe
    * @endcode
    *
    * @warning The first two rows are **swapped**, here and in
    *          `XML_SEQUENCES` that they describe: `'\n'` is linefeed
    *          (0x0A) and `'\r'` is carriage return (0x0D), but the array maps
    *          `'\n'` to `&#x0D;` and `'\r'` to `&#x0A;`. Two commlib peers
    *          round-trip correctly because both ends use the same table, which
    *          is why this has never shown up - but the XML on the wire carries
    *          the wrong character, and anything else reading it sees a carriage
    *          return where a newline was meant.
    *
    * @param input input string without xml escape sequences
    * @param[out] output receives the escaped string, replacing what it held
    *
    * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if input is nullptr
    *
    * @note MT-NOTE: escape() is MT safe
    *
    * @see unescape()
    */
   int XmlText::escape(const char *input, std::string &output) {
      if (input == nullptr) {
         return CL_RETVAL_PARAMS;
      }

      const int input_length = strlen(input);

      output.clear();
      /* reserve the double size of the original string and hope that it does not have to grow */
      output.reserve(input_length * 2);
      for (int i = 0; i < input_length; i++) {
         const char *sequence = nullptr;
         for (const XmlSequence &entry : XML_SEQUENCES) {
            if (input[i] == entry.character) {
               sequence = entry.sequence;
               break;
            }
         }

         if (sequence != nullptr) {
            output.append(sequence);
         } else {
            output.push_back(input[i]);
         }
      }
      return CL_RETVAL_OK;
   }

   /**
    * @brief Escape the host and the component name of an endpoint for the attributes of a CM or CRM
    *
    * Both are escaped with escape(), the counterpart of XmlScanner::endpoint() (CS-3743).
    *
    * @param endpoint the endpoint
    * @param[out] host receives the escaped host name
    * @param[out] comp receives the escaped component name
    * @return #CL_RETVAL_OK, or the error of escape()
    */
   int XmlText::escape_endpoint(const cl_com_endpoint_t &endpoint, std::string &host, std::string &comp) {
      int ret_val = escape(endpoint.comp_host.c_str(), host);
      if (ret_val == CL_RETVAL_OK) {
         ret_val = escape(endpoint.comp_name.c_str(), comp);
      }
      return ret_val;
   }

   /**
    * @brief Format the text of a protocol message into a payload
    *
    * Two passes over the same arguments: the first measures the text, the second writes it into a payload of that
    * size. The payload is exactly the text, without the NUL vsnprintf() writes behind it. Used by the writers of
    * every control message; the sizes they announce are the sizes of these payloads.
    *
    * @param[out] written receives the length of the text, -1 if it could not be formatted; may be nullptr
    * @param format the printf() format of the message
    * @param ... its arguments
    * @return the payload, as long as the text; empty if vsnprintf() failed; out of memory terminates the process
    */
   ocs::ByteBuffer XmlText::format_payload(int *written, const char *format, ...) {
      ocs::ByteBuffer payload;
      va_list args;
      va_list args_again;
      va_start(args, format);
      va_copy(args_again, args);
      int length = vsnprintf(nullptr, 0, format, args);
      va_end(args);
      if (length >= 0) {
         const auto text_size = static_cast<std::size_t>(length);
         payload = ocs::ByteBuffer(text_size + 1);   // room for the NUL vsnprintf() writes; it is not sent
         if (vsnprintf(payload.data(), text_size + 1, format, args_again) == length) {
            payload.resize(text_size);
         } else {
            payload = ocs::ByteBuffer{};
            length = -1;
         }
      }
      va_end(args_again);
      if (written != nullptr) {
         *written = length < 0 ? -1 : length;
      }
      return payload;
   }

   /** @brief Test whether the tag starting at @p start contains "version".
    *
    * Scans the tag (until '>' or the end of the buffer) for the literal
    * "version". The 7-byte compare is bounded by @p buffer_length so it cannot
    * read past the end of the untrusted buffer (CWE-125, CS-2343).
    *
    * @param buffer         the message buffer
    * @param start          index of the first character after the opening '<'
    * @param buffer_length  number of valid bytes in @p buffer
    * @return true if a "version" attribute name is present in the tag
    */
   bool XmlScanner::is_version(const char *buffer, unsigned long start, unsigned long buffer_length) {
      unsigned long i = 0;
      bool found = false;

      if (buffer != nullptr) {
         for (i = start; (i < buffer_length) && (buffer[i] != '>'); i++) {
            /* check for version string in tag - bound the 7-byte compare */
            if (i + 7 <= buffer_length && strncmp(&buffer[i], "version", 7) == 0) {
               found = true;
               break;
            }
         }
      }
      return found;
   }

   /** @brief Extract the value of an XML version="..." attribute from a buffer
    *
    * The last byte of the given range is set to `'\0'`, and the characters up to the next double quote are the value.
    * Hardened against a zero/underflowed @p buffer_length, which once caused an out-of-bounds write at
    * charptr[buffer_length - 1] (CWE-787/CWE-191, CS-2343); the callers additionally clamp version_begin <
    * buffer_length so the length can never underflow.
    *
    * @param charptr       pointer to the first character after version="
    * @param buffer_length number of valid bytes available at charptr
    * @return the value, which may be empty, or no value if there is no closing quote or no byte to read
    */
   std::optional<std::string> XmlScanner::version(char *charptr, const unsigned long buffer_length) {
      if (charptr == nullptr || buffer_length == 0) {
         return std::nullopt;
      }
      charptr[buffer_length - 1] = '\0';
      if (const char *sign = strchr(charptr, '"'); sign != nullptr) {
         return std::string(charptr, sign - charptr);
      }
      return std::nullopt;
   }

   /** @brief A parsed text field for the log
    *
    * Used by the parsers only when they are built with `CL_DO_XML_DEBUG`.
    *
    * @param value the field
    * @return the text, or nullptr if the field is not set
    */
   const char *XmlScanner::text(const std::optional<std::string> &value) {
      return value ? value->c_str() : nullptr;
   }

   /**
    * @brief Read the next quoted value of an endpoint tag
    *
    * Skips the text up to the next `"`, then reads up to the closing `"`, which is consumed. A value without its
    * closing quote ends at @p end. Like the C strings it replaces, a value ends at a NUL in it. The value is returned
    * as it is on the wire, XML escape sequences are not resolved.
    *
    * @param buffer the message
    * @param[in,out] i the position to start at; set behind the value
    * @param end the last position that belongs to the tag
    * @param[out] value the value
    * @param max_length the most characters the value may have on the wire
    * @param[out] wire_length if not nullptr, the length of the value on the wire, before it is cut at a NUL
    * @return true if a value was read, false if it is longer than @p max_length characters
    */
   bool XmlScanner::quoted_value(const unsigned char *const buffer, unsigned long &i, const unsigned long end,
                                 std::string &value, const std::size_t max_length, std::size_t *const wire_length) {
      value.clear();
      bool in_value = false;
      while (i <= end) {
         const char c = static_cast<char>(buffer[i]);
         i++;
         if (c == '\"') {
            if (in_value) {
               break;
            }
            in_value = true;
            continue;
         }
         if (in_value) {
            if (value.size() >= max_length) {
               return false;
            }
            value.push_back(c);
         }
      }
      if (wire_length != nullptr) {
         *wire_length = value.size();
      }
      // the value ends at a NUL in it, the parser writes one over every '>' it passes
      value.resize(strnlen(value.c_str(), value.size()));
      return true;
   }

   /**
    * @brief Read an escaped name of an endpoint tag and resolve its XML escape sequences
    *
    * The limit applies to the name as it is meant, not to its escaped form on the wire, which may be up to
    * XmlText::LONGEST_SEQUENCE times longer (CS-3743). A name cut at a NUL, which the parser writes over a '>',
    * keeps the limit on its form on the wire, as before CS-3743: only escape sequences may make it longer.
    *
    * @param buffer the message
    * @param[in,out] i the position to start at; set behind the value
    * @param end the last position that belongs to the tag
    * @param[out] name the name, unescaped with XmlText::unescape()
    * @return true on success, false if the name is longer than ocs::comm::ENDPOINT_MAX_NAME_LENGTH characters, or if
    *         it was cut at a NUL and is longer than that on the wire
    */
   bool XmlScanner::escaped_name(const unsigned char *const buffer, unsigned long &i, const unsigned long end,
                                 std::string &name) {
      std::string escaped;
      std::size_t wire_length = 0;
      if (!quoted_value(buffer, i, end, escaped, ocs::comm::ENDPOINT_MAX_NAME_LENGTH * XmlText::LONGEST_SEQUENCE,
                        &wire_length) ||
          XmlText::unescape(escaped.c_str(), name) != CL_RETVAL_OK) {
         return false;
      }
      if (wire_length != escaped.size() && wire_length > ocs::comm::ENDPOINT_MAX_NAME_LENGTH) {
         return false;
      }
      return name.size() <= ocs::comm::ENDPOINT_MAX_NAME_LENGTH;
   }

   /**
    * @brief Read the host, the component name and the component id of an endpoint tag
    *
    * Until CS-3574 a value was cut at 254 characters and its rest shifted the following values. Host and component
    * name are unescaped since CS-3743, the writers escape them.
    *
    * @param buffer the message
    * @param begin the first position of the tag's attributes
    * @param end the last position of the tag's attributes
    * @param[out] parsed receives host, name and id
    * @return true on success, false if a name is longer than ocs::comm::ENDPOINT_MAX_NAME_LENGTH characters once
    *         unescaped, or the id longer than that on the wire
    */
   bool XmlScanner::endpoint(const unsigned char *const buffer, const unsigned long begin, const unsigned long end,
                             cl_com_endpoint_t &parsed) {
      unsigned long i = begin;
      std::string id;
      if (!escaped_name(buffer, i, end, parsed.comp_host) ||
          !escaped_name(buffer, i, end, parsed.comp_name) ||
          !quoted_value(buffer, i, end, id)) {
         return false;
      }
      parsed.comp_id = ocs::uti::parse_ulong_prefix(id.c_str());
      return true;
   }

} // namespace ocs::comm
