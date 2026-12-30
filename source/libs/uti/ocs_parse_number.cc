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

#include <cctype>
#include <cstddef>
#include <string_view>

#include "uti/ocs_parse_number.h"

namespace ocs::uti {

   std::string_view
   trim_whitespace(std::string_view text) noexcept {
      const auto is_space = [](const char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
      while (!text.empty() && is_space(text.front())) {
         text.remove_prefix(1);
      }
      while (!text.empty() && is_space(text.back())) {
         text.remove_suffix(1);
      }
      return text;
   }

   unsigned long
   parse_ulong_prefix(const char *text) noexcept {
      if (text == nullptr) {
         return 0;
      }
      while (std::isspace(static_cast<unsigned char>(*text)) != 0) {
         text++;
      }
      std::size_t length = 0;
      while (std::isdigit(static_cast<unsigned char>(text[length])) != 0) {
         length++;
      }
      unsigned long value = 0;
      if (length == 0 || !parse_number(std::string_view{text, length}, value)) {
         return 0;
      }
      return value;
   }

}
