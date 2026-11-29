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
 * @brief Unit tests for the visible value (key) of priority, urgency and ticket values in `libs/sgeobj` (CS-913)
 */

#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <random>
#include <string>

#include "basis_types.h"
#include "sgeobj/ocs_PriorityKey.h"

#include "ocs_module_test.h"

namespace {
   constexpr double NaN = std::numeric_limits<double>::quiet_NaN();
   constexpr double INF = std::numeric_limits<double>::infinity();

   /**
    * @brief Is the value +0.0 (not -0.0)?
    * @param value the value
    * @return true for a positive zero
    */
   bool
   is_positive_zero(const double value) {
      return value == 0.0 && !std::signbit(value);
   }

   /**
    * @brief The text qstat shows for an urgency value: integral, above the limit three significant digits
    * @param value the value
    * @return the text
    */
   std::string
   urgency_text(const double value) {
      return value > OCS_PRIORITY_KEY_URGENCY_FIXED_MAX ? std::format("{:.3g}", value) : std::format("{:.0f}", value);
   }

   /**
    * @brief Is the text a negative zero of a fixed point format, e.g. "-0.00000" or "-0"?
    * @param text the text
    * @return true if the text is a minus sign followed by zeros and a decimal point only
    */
   bool
   is_negative_zero_text(const std::string &text) {
      return text.size() > 1 && text[0] == '-' && text.find_first_not_of("0.", 1) == std::string::npos;
   }

   /**
    * @brief Compare the display of the key with the display of the value for many random values
    *
    * @param key the key function
    * @param text the display of the value class
    * @param magnitude the values are drawn uniformly from [-magnitude, magnitude] and logarithmically up to it
    * @param seed the seed of the generator, fixed so that a failure is reproducible
    * @return the number of values whose display differs (a negative zero of the value is not counted)
    */
   template <typename Key, typename Text>
   int
   count_display_mismatches(Key key, Text text, const double magnitude, const unsigned seed) {
      std::mt19937_64 generator(seed);
      std::uniform_real_distribution<double> linear(-magnitude, magnitude);
      std::uniform_real_distribution<double> exponent(-12.0, std::log10(magnitude));
      int mismatches = 0;
      for (int i = 0; i < 200000; i++) {
         const double value = (i % 2 == 0) ? linear(generator) : std::pow(10.0, exponent(generator));
         const std::string expected = text(value);
         if (is_negative_zero_text(expected)) {
            continue;
         }
         const double k = key(value);
         if (text(k) != expected || key(k) != k) {
            mismatches++;
         }
      }
      return mismatches;
   }
} // namespace

// ---------------------------------------------------------------------------

/**
 * @brief Normalized values have the 5 decimals of `{:.5f}` [T01–T08]
 * @return nothing; CHECK records the results
 */
static void
test_normalized() {
   CHECK(1, "0.123454 has the key 0.12345", ocs_priority_key_normalized(0.123454) == 0.12345);
   CHECK(2, "0.123456 has the key 0.12346", ocs_priority_key_normalized(0.123456) == 0.12346);
   CHECK(3, "1.0 and 0.5 are their own key",
         ocs_priority_key_normalized(1.0) == 1.0 && ocs_priority_key_normalized(0.5) == 0.5);
   CHECK(4, "values that differ invisibly have the same key",
         ocs_priority_key_normalized(0.5000001) == ocs_priority_key_normalized(0.4999999));
   CHECK(5, "NaN has the key 0, infinity stays infinity and shows as inf like the value",
         is_positive_zero(ocs_priority_key_normalized(NaN)) && ocs_priority_key_normalized(INF) == INF &&
         ocs_priority_key_normalized(-INF) == -INF &&
         std::format("{:.5f}", ocs_priority_key_normalized(INF)) == std::format("{:.5f}", INF));
   CHECK(6, "-0.0 and -0.000001 have the key +0.0",
         is_positive_zero(ocs_priority_key_normalized(-0.0)) && is_positive_zero(ocs_priority_key_normalized(-1e-6)));
   CHECK(7, "a negative value keeps its sign", ocs_priority_key_normalized(-0.25) == -0.25);
   CHECK(8, "for random values {:.5f} of the key is {:.5f} of the value, and a key is its own key",
         count_display_mismatches(ocs_priority_key_normalized,
                                  [](const double v) { return std::format("{:.5f}", v); }, 2.0, 913) == 0);
}

/**
 * @brief Urgency values are integral, above the limit with three significant digits [T09–T16, T27]
 * @return nothing; CHECK records the results
 */
static void
test_urgency() {
   CHECK(9, "1234.4 has the key 1234", ocs_priority_key_urgency(1234.4) == 1234.0);
   CHECK(10, "a half rounds like {:.0f}: 1234.5 to 1234, 1235.5 to 1236",
         ocs_priority_key_urgency(1234.5) == 1234.0 && ocs_priority_key_urgency(1235.5) == 1236.0);
   CHECK(11, "99999998.6 has the key 99999999, shown integral like the value",
         ocs_priority_key_urgency(99999998.6) == 99999999.0 && urgency_text(99999998.6) == "99999999" &&
         urgency_text(ocs_priority_key_urgency(99999998.6)) == "99999999");
   CHECK(12, "99999999.4 is above the limit and has the key 1e8, shown as 1e+08 like the value",
         ocs_priority_key_urgency(99999999.4) == 1e8 && urgency_text(99999999.4) == "1e+08" &&
         urgency_text(ocs_priority_key_urgency(99999999.4)) == "1e+08");
   CHECK(13, "123456789 has the key 1.23e8", ocs_priority_key_urgency(123456789.0) == 1.23e8);
   CHECK(14, "123499999.6 keeps three digits of the value (1.23e8), no double rounding over the integer",
         ocs_priority_key_urgency(123499999.6) == 1.23e8);
   CHECK(15, "NaN and -0.3 have the key +0.0, infinity stays infinity and shows as inf like the value",
         is_positive_zero(ocs_priority_key_urgency(NaN)) && is_positive_zero(ocs_priority_key_urgency(-0.3)) &&
         ocs_priority_key_urgency(INF) == INF && ocs_priority_key_urgency(-INF) == -INF &&
         urgency_text(ocs_priority_key_urgency(INF)) == urgency_text(INF) &&
         urgency_text(ocs_priority_key_urgency(-INF)) == urgency_text(-INF));
   CHECK(16, "for random values the display of the key is the display of the value, and a key is its own key",
         count_display_mismatches(ocs_priority_key_urgency, urgency_text, 1e15, 3046) == 0);
   CHECK(27, "a negative value of 1e9 or more is rounded to its visible integer like a positive one: "
             "-1234567890.6 has the key -1234567891, -2500000000.5 the key -2500000000 (ties to even)",
         ocs_priority_key_urgency(-1234567890.6) == -1234567891.0 &&
         urgency_text(ocs_priority_key_urgency(-1234567890.6)) == urgency_text(-1234567890.6) &&
         ocs_priority_key_urgency(-2500000000.5) == -2500000000.0 &&
         ocs_priority_key_urgency(-1234567890.4) == ocs_priority_key_urgency(-1234567890.1));
}

/**
 * @brief Tickets are truncated like the cast to u_long [T17–T21]
 * @return nothing; CHECK records the results
 */
static void
test_tickets() {
   CHECK(17, "12.9 has the key 12", ocs_priority_key_tickets(12.9) == 12.0);
   CHECK(18, "0.99 has the key 0", is_positive_zero(ocs_priority_key_tickets(0.99)));
   CHECK(19, "the key is the cast to u_long", static_cast<u_long>(ocs_priority_key_tickets(123456.789)) ==
                                                 static_cast<u_long>(123456.789));
   CHECK(20, "negative values, NaN and -0.0 have the key 0, infinity stays infinity",
         is_positive_zero(ocs_priority_key_tickets(-3.0)) && is_positive_zero(ocs_priority_key_tickets(NaN)) &&
         is_positive_zero(ocs_priority_key_tickets(-0.0)) && ocs_priority_key_tickets(INF) == INF);
   CHECK(21, "values that differ invisibly have the same key",
         ocs_priority_key_tickets(1000.01) == ocs_priority_key_tickets(1000.99));
}

/**
 * @brief Shares have the 2 decimals of `{:.2f}` [T22–T26]
 * @return nothing; CHECK records the results
 */
static void
test_share() {
   CHECK(22, "0.123 has the key 0.12", ocs_priority_key_share(0.123) == 0.12);
   CHECK(23, "0.125 is an exact half and rounds like {:.2f} (to even): 0.12", ocs_priority_key_share(0.125) == 0.12);
   CHECK(24, "0.005 is slightly above a half as a double and rounds to 0.01", ocs_priority_key_share(0.005) == 0.01);
   CHECK(25, "NaN, -0.0 and -0.001 have the key +0.0, infinity stays infinity",
         is_positive_zero(ocs_priority_key_share(NaN)) && is_positive_zero(ocs_priority_key_share(-0.0)) &&
         is_positive_zero(ocs_priority_key_share(-0.001)) && ocs_priority_key_share(INF) == INF);
   CHECK(26, "for random values {:.2f} of the key is {:.2f} of the value, and a key is its own key",
         count_display_mismatches(ocs_priority_key_share,
                                  [](const double v) { return std::format("{:.2f}", v); }, 100.0, 2026) == 0);
}

// ---------------------------------------------------------------------------

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"PRIOKEY-01", "normalized values have 5 decimals (CS-913)",
       "ocs_priority_key_normalized() rounds like {:.5f}, maps NaN and -0 to 0 and keeps infinity",
       {"compute keys of chosen values", "compute keys of NaN, infinity and negative zeros",
        "compare the display of the key with the display of the value for random values"},
       "every key has the expected value, the displays are equal",
       {}, {1, 2, 3, 4, 5, 6, 7, 8}, test_normalized},
      {"PRIOKEY-02", "urgency values are integral, above 99999999 with three digits (CS-913)",
       "ocs_priority_key_urgency() rounds like {:.0f} in every magnitude and above the limit like {:.3g}",
       {"compute keys of chosen values around the limit, of halves and of large negative values",
        "compute keys of NaN, infinity and negative zeros",
        "compare the display of the key with the display of the value for random values"},
       "every key has the expected value, the displays are equal",
       {}, {9, 10, 11, 12, 13, 14, 15, 16, 27}, test_urgency},
      {"PRIOKEY-03", "tickets are truncated (CS-913)",
       "ocs_priority_key_tickets() truncates like the cast to u_long, maps NaN and negative values to 0",
       {"compute keys of chosen values", "compute keys of negative values, NaN and infinity"},
       "every key has the expected value",
       {}, {17, 18, 19, 20, 21}, test_tickets},
      {"PRIOKEY-04", "shares have 2 decimals (CS-913)",
       "ocs_priority_key_share() rounds like {:.2f}, maps NaN and -0 to 0 and keeps infinity",
       {"compute keys of chosen values and halves", "compute keys of NaN and negative zeros",
        "compare the display of the key with the display of the value for random values"},
       "every key has the expected value, the displays are equal",
       {}, {22, 23, 24, 25, 26}, test_share},
   });
}
