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
    * @brief Append text with the characters XML reserves replaced by their entities
    *
    * Runs without a reserved character are appended in one piece.
    *
    * @tparam Sink a type with `append(std::string_view)`, e.g. `std::string` or `ocs::OutputBuffer`
    * @param text the text to escape
    * @param[out] sink receives the escaped text
    * @return none
    */
   template<typename Sink>
   void xml_escape_to(const std::string_view text, Sink &sink) {
      std::size_t start = 0;
      for (std::size_t i = 0; i < text.size(); i++) {
         std::string_view entity;
         switch (text[i]) {
            case '<':
               entity = "&lt;";
               break;
            case '>':
               entity = "&gt;";
               break;
            case '&':
               entity = "&amp;";
               break;
            case '\'':
               entity = "&apos;";
               break;
            case '\"':
               entity = "&quot;";
               break;
            default:
               continue;
         }
         sink.append(text.substr(start, i - start));
         sink.append(entity);
         start = i + 1;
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
         const size_t len = strlen(es.escaped_string_.c_str());
         for (size_t i = 0; i < len; i++){
            switch(es.escaped_string_[i]){
               case '<' :
                  os << "&lt;";
                  break;
               case '>' :
                  os << "&gt;";
                  break;
               case '&' :
                  os << "&amp;";
                  break;
               case '\'' :
                  os << "&apos;";
                  break;
               case '\"' :
                  os << "&quot;";
                  break;
               default :
                  os << es.escaped_string_[i];
                  break;
            }
         }
         return os;
      }
   };
}
