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
 * @brief Module test of the hex conversion of uti/ocs_hex.h and of ocs::uti::parse_ulong_prefix() (CS-3787)
 *
 * The scenarios came over from test_cl_util (CS-3262) when the commlib helpers in cl_util moved into uti:
 *   - HEX-01 ocs::uti::parse_ulong_prefix(), prefix parsing without sscanf() since CS-3423;
 *   - HEX-02 the hex digit helpers in both directions;
 *   - HEX-03 a byte buffer to hex text and back, with and without a separator, and the rejected inputs.
 */

#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "uti/ocs_hex.h"
#include "uti/ocs_parse_number.h"

#include "ocs_module_test.h"

namespace {

   /**
    * @brief HEX-01: ocs::uti::parse_ulong_prefix()
    * @return nothing; CHECK records the results
    */
   void
   test_parse_ulong_prefix() {
      using ocs::uti::parse_ulong_prefix;
      CHECK(11, "\"1000\" is 1000", parse_ulong_prefix("1000") == 1000);
      CHECK(12, "\"4294967295\" is 4294967295", parse_ulong_prefix("4294967295") == 4294967295UL);
      CHECK(13, "nullptr is 0", parse_ulong_prefix(nullptr) == 0);
      CHECK(14, "text without a number is 0", parse_ulong_prefix("abc") == 0);
      CHECK(15, "the empty string is 0", parse_ulong_prefix("") == 0);
      CHECK(16, "leading blanks are skipped and trailing text is ignored", parse_ulong_prefix(" 42x") == 42);
      // CS-3423: sscanf("%lu") negated a leading minus sign in unsigned arithmetic, a sign is no number now
      CHECK(17, "\"-1\" is 0", parse_ulong_prefix("-1") == 0);
      // CS-3423: the XML parser hands in a field with the rest of the closing tag, e.g. <dl>123</dl>
      CHECK(18, "a field with the rest of its closing tag gives the number", parse_ulong_prefix("123</d") == 123);
      CHECK(19, "a number out of range is 0, sscanf() overflowed", parse_ulong_prefix("99999999999999999999999") == 0);
   }

   /**
    * @brief HEX-02: the hex digit helpers
    * @return nothing; CHECK records the results
    */
   void
   test_hex_digits() {
      using ocs::uti::hex_digit;
      using ocs::uti::hex_value;
      bool all_round_trip = true;
      for (unsigned v = 0; v < 16; ++v) {
         all_round_trip = all_round_trip && hex_value(hex_digit(v)) == static_cast<int>(v);
      }
      CHECK(21, "every nibble 0..15 survives digit and value", all_round_trip);
      CHECK(22, "the digits are lower case", hex_digit(10) == 'a' && hex_digit(15) == 'f');
      CHECK(23, "a value above 15 gives '?'", hex_digit(16) == '?' && hex_digit(255) == '?');
      CHECK(24, "upper case digits are accepted", hex_value('A') == 10 && hex_value('F') == 15);
      CHECK(25, "a character that is no hex digit gives -1",
            hex_value('g') == -1 && hex_value(' ') == -1 && hex_value('\0') == -1);
   }

   /**
    * @brief HEX-03: a byte buffer to hex text and back
    * @return nothing; CHECK records the results
    */
   void
   test_hex_buffer() {
      using ocs::uti::from_hex;
      using ocs::uti::to_hex;
      const unsigned char bytes[] = {0x00, 0x01, 0x7f, 0x80, 0xab, 0xff};
      constexpr std::size_t n_bytes = sizeof(bytes);

      const std::string plain = to_hex(bytes, n_bytes);
      CHECK(31, "without a separator the bytes become \"00017f80abff\"", plain == "00017f80abff");

      const std::string separated = to_hex(bytes, n_bytes, ":");
      CHECK(32, "the separator goes between two bytes only, \"00:01:7f:80:ab:ff\"", separated == "00:01:7f:80:ab:ff");

      std::vector<unsigned char> back;
      bool ok = from_hex(plain, back);
      CHECK(33, "the hex text gives back the same bytes",
            ok && back.size() == n_bytes && memcmp(back.data(), bytes, n_bytes) == 0);

      back.clear();
      ok = from_hex("00017F80ABFF", back);
      CHECK(34, "upper case hex text gives the same bytes",
            ok && back.size() == n_bytes && memcmp(back.data(), bytes, n_bytes) == 0);

      CHECK(35, "hex text of odd length is rejected and leaves the output untouched",
            !from_hex("abc", back) && back.size() == n_bytes && memcmp(back.data(), bytes, n_bytes) == 0);
      CHECK(36, "a character that is no hex digit is rejected and leaves the output untouched",
            !from_hex("0g", back) && back.size() == n_bytes && memcmp(back.data(), bytes, n_bytes) == 0);
      CHECK(37, "a part of the buffer renders only that part", to_hex(bytes, 2) == "0001");
      CHECK(38, "no bytes give the empty text, also with a separator and for a nullptr buffer",
            to_hex(bytes, 0).empty() && to_hex(bytes, 0, ":").empty() && to_hex(nullptr, n_bytes).empty());
      CHECK(39, "the empty hex text is no bytes and replaces a filled output",
            from_hex(std::string_view{}, back) && back.empty());
      CHECK(40, "a single byte gets no separator", to_hex(bytes + 5, 1, ":") == "ff");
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
      {"HEX-01", "parsing an unsigned number at the start of a text (CS-3262, CS-3423, CS-3787)",
       "ocs::uti::parse_ulong_prefix() parses the leading number and returns 0 for text that does not start with one",
       {"parse numbers, nullptr, the empty string, text with blanks and trailing characters, and \"-1\"",
        "parse a field with the rest of its closing tag and a number out of range"},
       "the values are those of sscanf(\"%lu\"), 0 where it parses nothing; a sign or an overflow give 0",
       {}, {11, 12, 13, 14, 15, 16, 17, 18, 19}, test_parse_ulong_prefix},
      {"HEX-02", "hex digits (CS-3262, CS-3787)",
       "ocs::uti::hex_digit() and ocs::uti::hex_value() convert between nibble and hex digit",
       {"convert every nibble to its digit and back", "convert out of range values and non-digits"},
       "every nibble survives, digits are lower case, both cases are read, anything else is '?' or -1",
       {}, {21, 22, 23, 24, 25}, test_hex_digits},
      {"HEX-03", "byte buffer to hex text and back (CS-3262, CS-3787)",
       "ocs::uti::to_hex() renders bytes as hex text with an optional separator between them, and "
       "ocs::uti::from_hex() turns hex text back into the same bytes",
       {"render six bytes without and with a separator", "turn the text back, also in upper case",
        "pass text of odd length, a non-digit, no bytes, a nullptr buffer and the empty text"},
       "the texts are exact, the bytes come back unchanged, the bad inputs are rejected and leave the output as it was",
       {}, {31, 32, 33, 34, 35, 36, 37, 38, 39, 40}, test_hex_buffer},
   });
}
