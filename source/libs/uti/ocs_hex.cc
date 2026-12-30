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
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Conversion between bytes and hex text
 */

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "uti/ocs_hex.h"

namespace ocs::uti {

   char
   hex_digit(const unsigned value) noexcept {
      constexpr std::string_view digits{"0123456789abcdef"};
      return value < digits.size() ? digits[value] : '?';
   }

   int
   hex_value(const char c) noexcept {
      if (c >= '0' && c <= '9') {
         return c - '0';
      }
      if (c >= 'a' && c <= 'f') {
         return c - 'a' + 10;
      }
      if (c >= 'A' && c <= 'F') {
         return c - 'A' + 10;
      }
      return -1;
   }

   std::string
   to_hex(const unsigned char *const bytes, const std::size_t length, const std::string_view separator) {
      std::string text;
      if (bytes == nullptr) {
         return text;
      }
      text.reserve(length * (2 + separator.size()));
      for (std::size_t i = 0; i < length; i++) {
         text.push_back(hex_digit((bytes[i] & 0xf0U) >> 4));
         text.push_back(hex_digit(bytes[i] & 0x0fU));
         if (i + 1 < length) {
            text.append(separator);
         }
      }
      return text;
   }

   bool
   from_hex(const std::string_view text, std::vector<unsigned char> &bytes) {
      if (text.size() % 2 != 0) {
         return false;
      }
      std::vector<unsigned char> parsed;
      parsed.reserve(text.size() / 2);
      for (std::size_t i = 0; i < text.size(); i += 2) {
         const int hi = hex_value(text[i]);
         const int lo = hex_value(text[i + 1]);
         if (hi == -1 || lo == -1) {
            return false;
         }
         parsed.push_back(static_cast<unsigned char>((hi << 4) + lo));
      }
      bytes = std::move(parsed);
      return true;
   }

}
