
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
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Module test of the commlib helpers in cl_util (CS-3262)
 *
 * Pins the number widths, the number parser and the hex conversion of cl_util.cc before step 8b of the commlib
 * redesign replaces the containers around them:
 *   - UTIL-01 the decimal widths of unsigned long, int and double at their boundaries;
 *   - UTIL-02 cl_util_get_ulong_value(), prefix parsing without sscanf() since CS-3423;
 *   - UTIL-03 the hex digit helpers in both directions;
 *   - UTIL-04 a byte buffer to hex text and back, with and without a separator, and the rejected inputs.
 */

#include <climits>
#include <cstdio>
#include <cstring>
#include <string>

#include "uti/sge_stdlib.h"

#include "comm/lists/cl_errors.h"
#include "comm/lists/cl_util.h"

#include "ocs_module_test.h"

namespace {

   /**
    * @brief UTIL-01: decimal widths at the boundaries of the types
    * @return nothing
    */
   void
   test_number_length() {
      CHECK(1, "width of 0ul is 1", cl_util_get_ulong_number_length(0) == 1);
      CHECK(2, "width of 1000ul is 4", cl_util_get_ulong_number_length(1000) == 4);
      const int ulong_max_width = static_cast<int>(std::to_string(ULONG_MAX).size());
      CHECK(3, "width of ULONG_MAX is the length of its decimal form",
            cl_util_get_ulong_number_length(ULONG_MAX) == ulong_max_width);
      CHECK(4, "width of int 0 is 1", cl_util_get_int_number_length(0) == 1);
      CHECK(5, "width of int -1 counts the sign", cl_util_get_int_number_length(-1) == 2);
      CHECK(6, "width of int 1000 is 4", cl_util_get_int_number_length(1000) == 4);
      CHECK(7, "width of INT_MIN is the length of its decimal form",
            cl_util_get_int_number_length(INT_MIN) == static_cast<int>(std::to_string(INT_MIN).size()));
      CHECK(8, "width of double 1.5 is that of \"%f\", 1.500000", cl_util_get_double_number_length(1.5) == 8);
      CHECK(9, "width of double -2.0 counts the sign", cl_util_get_double_number_length(-2.0) == 9);
   }

   /**
    * @brief UTIL-02: cl_util_get_ulong_value()
    * @return nothing
    */
   void
   test_ulong_value() {
      CHECK(11, "\"1000\" is 1000", cl_util_get_ulong_value("1000") == 1000);
      CHECK(12, "\"4294967295\" is 4294967295", cl_util_get_ulong_value("4294967295") == 4294967295UL);
      CHECK(13, "nullptr is 0", cl_util_get_ulong_value(nullptr) == 0);
      CHECK(14, "text without a number is 0", cl_util_get_ulong_value("abc") == 0);
      CHECK(15, "the empty string is 0", cl_util_get_ulong_value("") == 0);
      CHECK(16, "leading blanks are skipped and trailing text is ignored", cl_util_get_ulong_value(" 42x") == 42);
      // CS-3423: sscanf("%lu") negated a leading minus sign in unsigned arithmetic, a sign is no number now
      CHECK(17, "\"-1\" is 0", cl_util_get_ulong_value("-1") == 0);
      // CS-3423: the XML parser hands in a field with the rest of the closing tag, e.g. <dl>123</dl>
      CHECK(18, "a field with the rest of its closing tag gives the number", cl_util_get_ulong_value("123</d") == 123);
      CHECK(19, "a number out of range is 0, sscanf() overflowed",
            cl_util_get_ulong_value("99999999999999999999999") == 0);
   }

   /**
    * @brief UTIL-03: the hex digit helpers
    * @return nothing
    */
   void
   test_hex_digits() {
      bool all_round_trip = true;
      for (unsigned char v = 0; v < 16; ++v) {
         all_round_trip = all_round_trip && cl_util_get_hex_value(cl_util_get_ascii_hex_char(v)) == v;
      }
      CHECK(21, "every nibble 0..15 survives digit and value", all_round_trip);
      CHECK(22, "the digits are lower case", cl_util_get_ascii_hex_char(10) == 'a' &&
                                             cl_util_get_ascii_hex_char(15) == 'f');
      CHECK(23, "a value above 15 gives '?'", cl_util_get_ascii_hex_char(16) == '?');
      CHECK(24, "upper case digits are accepted", cl_util_get_hex_value('A') == 10 && cl_util_get_hex_value('F') == 15);
      CHECK(25, "a character that is no hex digit gives -1",
            cl_util_get_hex_value('g') == -1 && cl_util_get_hex_value(' ') == -1);
   }

   /**
    * @brief UTIL-04: a byte buffer to hex text and back
    * @return nothing
    */
   void
   test_hex_buffer() {
      unsigned char bytes[] = {0x00, 0x01, 0x7f, 0x80, 0xab, 0xff};
      constexpr unsigned long n_bytes = sizeof(bytes);

      char *plain = nullptr;
      int ret = cl_util_get_ascii_hex_buffer(bytes, n_bytes, &plain, nullptr);
      CHECK(31, "without a separator the bytes become \"00017f80abff\"",
            ret == CL_RETVAL_OK && plain != nullptr && strcmp(plain, "00017f80abff") == 0);

      char separator[] = ":";
      char *separated = nullptr;
      ret = cl_util_get_ascii_hex_buffer(bytes, n_bytes, &separated, separator);
      CHECK(32, "the separator goes between two bytes only, \"00:01:7f:80:ab:ff\"",
            ret == CL_RETVAL_OK && separated != nullptr && strcmp(separated, "00:01:7f:80:ab:ff") == 0);

      unsigned char *back = nullptr;
      unsigned long back_len = 0;
      ret = cl_util_get_binary_buffer(plain, &back, &back_len);
      CHECK(33, "the hex text gives back the same bytes",
            ret == CL_RETVAL_OK && back != nullptr && back_len == n_bytes && memcmp(back, bytes, n_bytes) == 0);
      sge_free(&back);

      char upper[] = "00017F80ABFF";
      ret = cl_util_get_binary_buffer(upper, &back, &back_len);
      CHECK(34, "upper case hex text gives the same bytes",
            ret == CL_RETVAL_OK && back != nullptr && back_len == n_bytes && memcmp(back, bytes, n_bytes) == 0);
      sge_free(&back);

      char odd[] = "abc";
      CHECK(35, "hex text of odd length is CL_RETVAL_PARAMS",
            cl_util_get_binary_buffer(odd, &back, &back_len) == CL_RETVAL_PARAMS && back == nullptr);
      char bad[] = "0g";
      CHECK(36, "a character that is no hex digit is CL_RETVAL_UNEXPECTED_CHARACTERS",
            cl_util_get_binary_buffer(bad, &back, &back_len) == CL_RETVAL_UNEXPECTED_CHARACTERS && back == nullptr);
      CHECK(37, "an output pointer that is already set is CL_RETVAL_PARAMS",
            cl_util_get_ascii_hex_buffer(bytes, n_bytes, &plain, nullptr) == CL_RETVAL_PARAMS);
      CHECK(38, "a missing buffer is CL_RETVAL_PARAMS",
            cl_util_get_ascii_hex_buffer(nullptr, n_bytes, &separated, nullptr) == CL_RETVAL_PARAMS &&
            cl_util_get_binary_buffer(nullptr, &back, &back_len) == CL_RETVAL_PARAMS);

      sge_free(&plain);
      sge_free(&separated);
   }

} // namespace

/** @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"UTIL-01", "decimal widths of numbers (CS-3262)",
       "cl_util_get_ulong_number_length(), cl_util_get_int_number_length() and cl_util_get_double_number_length() "
       "return the length of the printf form of the number",
       {"take the width of 0, 1000 and the type's extreme value", "take the width of two doubles"},
       "every width is the length of the decimal form, a sign included",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9}, test_number_length},
      {"UTIL-02", "parsing an unsigned number (CS-3262, CS-3423)",
       "cl_util_get_ulong_value() parses the leading number and returns 0 for text that does not start with one",
       {"parse numbers, nullptr, the empty string, text with blanks and trailing characters, and \"-1\"",
        "parse a field with the rest of its closing tag and a number out of range"},
       "the values are those of sscanf(\"%lu\"), 0 where it parses nothing; a sign or an overflow give 0",
       {}, {11, 12, 13, 14, 15, 16, 17, 18, 19}, test_ulong_value},
      {"UTIL-03", "hex digits (CS-3262)",
       "cl_util_get_ascii_hex_char() and cl_util_get_hex_value() convert between nibble and hex digit",
       {"convert every nibble to its digit and back", "convert an out of range value and non-digits"},
       "every nibble survives, digits are lower case, both cases are read, anything else is '?' or -1",
       {}, {21, 22, 23, 24, 25}, test_hex_digits},
      {"UTIL-04", "byte buffer to hex text and back (CS-3262)",
       "cl_util_get_ascii_hex_buffer() renders bytes as hex text with an optional separator between them, and "
       "cl_util_get_binary_buffer() turns hex text back into the same bytes",
       {"render six bytes without and with a separator", "turn the text back, also in upper case",
        "pass text of odd length, a non-digit, an output pointer already set and a missing buffer"},
       "the texts are exact, the bytes come back unchanged, the bad inputs are rejected and allocate nothing",
       {}, {31, 32, 33, 34, 35, 36, 37, 38}, test_hex_buffer},
   });
}
