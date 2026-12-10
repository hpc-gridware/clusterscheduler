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
 * @brief Escaping and unescaping strings for configuration files
 */

#include <cstring>
#include <string>
#include <string_view>
#include <ostream>

namespace ocs {
   /**
    * @brief Length of the UTF-8 sequence at the start of @p text
    *
    * Checks the lead byte, the continuation bytes and the ranges UTF-8 excludes (overlong
    * forms, surrogates, code points above U+10FFFF).
    *
    * @param text the bytes, the sequence starts at the first one
    * @return the length of a valid sequence (2 to 4), its negative length if the sequence is
    *         valid but encodes U+FFFE or U+FFFF, which XML does not allow, 0 if @p text does not
    *         start with a valid multi-byte sequence
    */
   inline int xml_utf8_sequence_length(const std::string_view text) {
      const auto byte = [&text](const std::size_t i) {
         return i < text.size() ? static_cast<unsigned char>(text[i]) : 0;
      };
      const unsigned char lead = byte(0);
      int len;
      unsigned char min = 0x80;
      unsigned char max = 0xBF;

      if (lead >= 0xC2 && lead <= 0xDF) {
         len = 2;
      } else if (lead >= 0xE0 && lead <= 0xEF) {
         len = 3;
         if (lead == 0xE0) {
            min = 0xA0;
         } else if (lead == 0xED) {
            max = 0x9F;
         }
      } else if (lead >= 0xF0 && lead <= 0xF4) {
         len = 4;
         if (lead == 0xF0) {
            min = 0x90;
         } else if (lead == 0xF4) {
            max = 0x8F;
         }
      } else {
         return 0;
      }
      if (byte(1) < min || byte(1) > max) {
         return 0;
      }
      for (int i = 2; i < len; i++) {
         if (byte(i) < 0x80 || byte(i) > 0xBF) {
            return 0;
         }
      }
      if (len == 3 && lead == 0xEF && byte(1) == 0xBF && (byte(2) == 0xBE || byte(2) == 0xBF)) {
         return -len;
      }
      return len;
   }

   /**
    * @brief Append text as XML text
    *
    * The characters XML reserves are replaced by their entities. Bytes XML does not allow are
    * replaced, so that the output stays well-formed (CS-3416):
    * - a byte that is not part of a valid UTF-8 sequence becomes the character reference of
    *   the character with the value of the byte, e.g. 0xFF becomes &#xFF;
    * - a control character other than tab, newline and carriage return, and U+FFFE and U+FFFF,
    *   become the replacement character &#xFFFD;, XML cannot represent them at all
    *
    * Runs without such characters are appended in one piece.
    *
    * @tparam Sink a type with `append(std::string_view)`, e.g. `std::string` or `ocs::OutputBuffer`
    * @param text the text to escape
    * @param[out] sink receives the escaped text
    * @return none
    */
   template<typename Sink>
   void xml_escape_to(const std::string_view text, Sink &sink) {
      static constexpr char hex[] = "0123456789ABCDEF";
      std::size_t start = 0;
      std::size_t i = 0;
      while (i < text.size()) {
         const auto c = static_cast<unsigned char>(text[i]);
         std::size_t skip = 1;
         char reference[] = "&#x00;";
         std::string_view replacement;
         switch (c) {
            case '<':
               replacement = "&lt;";
               break;
            case '>':
               replacement = "&gt;";
               break;
            case '&':
               replacement = "&amp;";
               break;
            case '\'':
               replacement = "&apos;";
               break;
            case '\"':
               replacement = "&quot;";
               break;
            default:
               if (c < 0x20) {
                  if (c == '\t' || c == '\n' || c == '\r') {
                     i++;
                     continue;
                  }
                  replacement = "&#xFFFD;";
               } else if (c < 0x80) {
                  i++;
                  continue;
               } else {
                  const int len = xml_utf8_sequence_length(text.substr(i));
                  if (len > 0) {
                     i += len;
                     continue;
                  }
                  if (len < 0) {
                     replacement = "&#xFFFD;";
                     skip = -len;
                  } else {
                     reference[3] = hex[c >> 4];
                     reference[4] = hex[c & 0x0F];
                     replacement = reference;
                  }
               }
               break;
         }
         sink.append(text.substr(start, i - start));
         sink.append(replacement);
         i += skip;
         start = i;
      }
      sink.append(text.substr(start));
   }

   /**
    * @brief Return text with the characters XML reserves replaced by their entities
    *
    * Gives what streaming an EscapedString of @p text writes.
    *
    * @param text the text to escape; nullptr gives the empty string
    * @return the escaped text
    */
   inline std::string xml_escaped(const char *text) {
      std::string escaped;
      if (text != nullptr) {
         xml_escape_to(text, escaped);
      }
      return escaped;
   }

   /**
    * @brief A string wrapper that XML-escapes itself when streamed
    *
    * Streaming it replaces `<`, `>`, `&` and friends with their entities, so a
    * value can be written into XML output without escaping it by hand.
    */
   class EscapedString {
      std::string escaped_string_; ///< the unescaped text; escaping happens on output
   public:
      /**
       * @brief Wrap a string for escaped output
       * @param string the text to wrap; nullptr becomes the empty string
       */
      EscapedString(const char *string) : escaped_string_(string ? string : "") {}

      /**
       * @brief Write the wrapped string with XML entities substituted
       * @param os the stream to write to
       * @param es the string to escape
       * @return `os`, so the calls can be chained
       */
      friend std::ostream &operator<<(std::ostream &os, const EscapedString &es) {
         // the sink xml_escape_to() needs: append() writes to the stream
         struct StreamSink {
            std::ostream &os;
            void append(const std::string_view text) {
               os << text;
            }
         } sink{os};
         xml_escape_to(es.escaped_string_, sink);
         return os;
      }
   };
}
