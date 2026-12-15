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
 * @brief Small helpers: number widths and hex conversion
 */

#include <cctype>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "uti/ocs_parse_number.h"

#include "comm/lists/cl_util.h"
#include "comm/lists/cl_errors.h"

/** @brief How many characters the decimal form of a number needs
 * @param id the number
 * @return the number of characters
 */
int cl_util_get_ulong_number_length(unsigned long id) {
   // measured without a buffer: snprintf() returns the length of the text it would print
   return snprintf(nullptr, 0, "%lu", id);
}

/** @brief How many characters the decimal form of a number needs
 * @param id the number
 * @return the number of characters
 */
int cl_util_get_int_number_length(int id) {
   // measured without a buffer: snprintf() returns the length of the text it would print
   return snprintf(nullptr, 0, "%d", id);
}

/** @brief How many characters the decimal form of a number needs
 * @param id the number
 * @return the number of characters
 */
int cl_util_get_double_number_length(double id) {
   // measured without a buffer: snprintf() returns the length of the text it would print
   return snprintf(nullptr, 0, "%f", id);
}

/** @brief Parse an unsigned number at the start of a string
 *
 * Reads the leading number and ignores what follows (prefix, CS-3423): the XML parser of the commlib hands in
 * fields that still carry a part of the closing tag, e.g. "123</d" for `<dl>123</dl>`. Leading whitespace is
 * skipped as `%lu` did. Different from sscanf(), a sign or a value out of range give 0 (`%lu` wrapped "-1"
 * around and overflowed silently).
 *
 * @param text the text to parse, a field of a commlib message or an environment variable; may be nullptr
 * @return the value, 0 when the text is nullptr or does not start with a number
 */
unsigned long cl_util_get_ulong_value(const char *text) {
   unsigned long value = 0;
   if (text == nullptr) {
      return 0;
   }
   while (isspace(static_cast<unsigned char>(*text)) != 0) {
      text++;
   }
   size_t length = 0;
   while (isdigit(static_cast<unsigned char>(text[length])) != 0) {
      length++;
   }
   if (length == 0 || !ocs::uti::parse_number(std::string_view{text, length}, value)) {
      return 0;
   }
   return value;
}

/** @brief Render a byte buffer as hex text
 *
 * Used to get binary message content into the log, which is line based.
 *
 * @param buffer the bytes
 * @param buf_len how many
 * @param ascii_buffer receives the text, replacing what it held; untouched on an error
 * @param separator put between two bytes, may be nullptr
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if buffer or ascii_buffer is nullptr
 */
int cl_util_get_ascii_hex_buffer(const unsigned char *buffer, unsigned long buf_len, std::string *ascii_buffer,
                                 const char *separator) {
   if (buffer == nullptr || ascii_buffer == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   const std::string_view sep = separator != nullptr ? std::string_view{separator} : std::string_view{};

   std::string text;
   text.reserve(buf_len * (2 + sep.size()));
   for (unsigned long buffer_index = 0; buffer_index < buf_len; buffer_index++) {
      text.push_back(cl_util_get_ascii_hex_char((buffer[buffer_index] & 0xf0) >> 4));
      text.push_back(cl_util_get_ascii_hex_char((buffer[buffer_index] & 0x0f)));
      if ((buffer_index + 1) < buf_len) {
         text.append(sep);
      }
   }
   *ascii_buffer = std::move(text);

   return CL_RETVAL_OK;
}

/** @brief Turn hex text back into bytes
 * @param hex_buffer the text
 * @param buffer receives the bytes, replacing what it held; untouched on an error
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for a missing argument or text of odd length,
 *         #CL_RETVAL_UNEXPECTED_CHARACTERS for a character that is no hex digit
 */
int cl_util_get_binary_buffer(const char *hex_buffer, std::vector<unsigned char> *buffer) {
   if (hex_buffer == nullptr || buffer == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   const unsigned long hex_buffer_len = strlen(hex_buffer);

   if (hex_buffer_len % 2 != 0) {
      return CL_RETVAL_PARAMS;
   }

   std::vector<unsigned char> bytes;
   bytes.reserve(hex_buffer_len / 2);
   for (unsigned long hex_buffer_index = 0; hex_buffer_index < hex_buffer_len; hex_buffer_index += 2) {
      const int hi = cl_util_get_hex_value(hex_buffer[hex_buffer_index]);
      const int lo = cl_util_get_hex_value(hex_buffer[hex_buffer_index + 1]);
      if (hi == -1 || lo == -1) {
         return CL_RETVAL_UNEXPECTED_CHARACTERS;
      }
      bytes.push_back(static_cast<unsigned char>((hi << 4) + lo));
   }
   *buffer = std::move(bytes);

   return CL_RETVAL_OK;
}

/** @brief The value of a hex digit
 * @param hex_char the digit
 * @return the value, or -1 when the character is not a hex digit
 */
int cl_util_get_hex_value(char hex_char) {
   int ret_val;
   switch (hex_char) {
      case 'f':
      case 'F':
         ret_val = 15;
         break;
      case 'e':
      case 'E':
         ret_val = 14;
         break;
      case 'd':
      case 'D':
         ret_val = 13;
         break;
      case 'c':
      case 'C':
         ret_val = 12;
         break;
      case 'b':
      case 'B':
         ret_val = 11;
         break;
      case 'a':
      case 'A':
         ret_val = 10;
         break;
      case '9':
         ret_val = 9;
         break;
      case '8':
         ret_val = 8;
         break;
      case '7':
         ret_val = 7;
         break;
      case '6':
         ret_val = 6;
         break;
      case '5':
         ret_val = 5;
         break;
      case '4':
         ret_val = 4;
         break;
      case '3':
         ret_val = 3;
         break;
      case '2':
         ret_val = 2;
         break;
      case '1':
         ret_val = 1;
         break;
      case '0':
         ret_val = 0;
         break;
      default:
         ret_val = -1;
   }
   return ret_val;
}

/** @brief The hex digit for a nibble value
 * @param value the value, 0 to 15
 * @return the digit
 */
char cl_util_get_ascii_hex_char(unsigned char value) {
   char ret_val;
   switch (value) {
      case 15:
         ret_val = 'f';
         break;
      case 14:
         ret_val = 'e';
         break;
      case 13:
         ret_val = 'd';
         break;
      case 12:
         ret_val = 'c';
         break;
      case 11:
         ret_val = 'b';
         break;
      case 10:
         ret_val = 'a';
         break;
      case 9:
         ret_val = '9';
         break;
      case 8:
         ret_val = '8';
         break;
      case 7:
         ret_val = '7';
         break;
      case 6:
         ret_val = '6';
         break;
      case 5:
         ret_val = '5';
         break;
      case 4:
         ret_val = '4';
         break;
      case 3:
         ret_val = '3';
         break;
      case 2:
         ret_val = '2';
         break;
      case 1:
         ret_val = '1';
         break;
      case 0:
         ret_val = '0';
         break;
      default:
         ret_val = '?';
   }
   return ret_val;
}
