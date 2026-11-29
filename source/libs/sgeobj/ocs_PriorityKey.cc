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
 * @brief The visible value of the priority, urgency and ticket values of jobs and tasks
 *
 * The keys are derived from the text std::format produces for the value, not from
 * arithmetic rounding: `round(value * 10^n)` and the formatter round values close to a
 * half differently, and only the formatter's rounding is what the user sees.
 */

#include <cmath>
#include <cstdint>
#include <format>

#include "sgeobj/ocs_PriorityKey.h"

namespace {
   /**
    * @brief Values of this magnitude or more are their own key
    *
    * Below it the number of units (value * 10^5) stays below 2^53, so the conversion of the
    * units back to a double is exact. Above it the values have no fraction a display
    * would show anyway.
    */
   constexpr double KEY_EXACT_LIMIT = 1e9;

   /**
    * @brief The key of a value shown with a fixed number of decimals
    *
    * The value is formatted like `{:.<decimals>f}`, the digits of the text are read as an
    * integer number of units of 10^-decimals and converted back to a double. Without decimals
    * the value is rounded to the nearest integer, ties to even, as the formatter rounds it, in
    * every magnitude.
    *
    * @param value the value
    * @param decimals the number of decimals the output shows
    * @param scale 10^decimals
    * @return the key; 0 for NaN and a value that rounds to zero, infinity for infinity
    */
   double
   fixed_point_key(const double value, const int decimals, const double scale) {
      if (std::isnan(value)) {
         return 0.0;
      }
      if (std::isinf(value)) {
         return value;
      }
      if (decimals == 0) {
         const double key = std::nearbyint(value);
         return key == 0.0 ? 0.0 : key;
      }
      if (std::fabs(value) >= KEY_EXACT_LIMIT) {
         return value;
      }

      char buffer[64];
      const auto result = std::format_to_n(buffer, sizeof(buffer), "{:.{}f}", value, decimals);
      bool negative = false;
      int64_t units = 0;
      for (const char *p = buffer; p < result.out; ++p) {
         if (*p == '-') {
            negative = true;
         } else if (*p >= '0' && *p <= '9') {
            units = units * 10 + (*p - '0');
         }
      }
      if (units == 0) {
         return 0.0;
      }
      const double key = static_cast<double>(units) / scale;
      return negative ? -key : key;
   }

   /**
    * @brief The key of a value shown with three significant digits (`{:.3g}`)
    *
    * @param value the value, finite and positive
    * @return the key: the three significant digits times the power of ten of the value
    */
   double
   three_digit_key(const double value) {
      constexpr double exact_power_limit = 1e22;   // 10^n is exact as a double up to 10^22
      if (value >= exact_power_limit) {
         return value;
      }

      // "d.dde+XX": three significant digits, then the exponent
      char buffer[64];
      const auto result = std::format_to_n(buffer, sizeof(buffer), "{:.2e}", value);
      int64_t digits = 0;
      int exponent = 0;
      bool in_exponent = false;
      bool negative_exponent = false;
      for (const char *p = buffer; p < result.out; ++p) {
         if (*p == 'e') {
            in_exponent = true;
         } else if (in_exponent && *p == '-') {
            negative_exponent = true;
         } else if (*p >= '0' && *p <= '9') {
            if (in_exponent) {
               exponent = exponent * 10 + (*p - '0');
            } else {
               digits = digits * 10 + (*p - '0');
            }
         }
      }
      exponent = (negative_exponent ? -exponent : exponent) - 2;

      double power = 1.0;
      for (int i = 0; i < std::abs(exponent); i++) {
         power *= 10.0;
      }
      return exponent >= 0 ? static_cast<double>(digits) * power : static_cast<double>(digits) / power;
   }
} // namespace

/**
 * @brief The key of a normalized value (0.0 - 1.0): prio, nurg, nppri, ntix
 *
 * The outputs show 5 decimals.
 *
 * @param value the value
 * @return the value rounded to 5 decimals as `{:.5f}` rounds it; 0 for NaN and -0, infinity for infinity
 */
double
ocs_priority_key_normalized(const double value) {
   return fixed_point_key(value, 5, 1e5);
}

/**
 * @brief The key of an urgency value or contribution: urg, rrcontr, wtcontr, dlcontr
 *
 * The outputs show these values integral (`{:.0f}`) and, above #OCS_PRIORITY_KEY_URGENCY_FIXED_MAX,
 * with three significant digits (`{:.3g}`). A key above the limit comes from a value above the limit,
 * a key below or at the limit from a value below or at it, so an output may choose the format by
 * the key.
 *
 * @param value the value
 * @return the visible value; 0 for NaN and -0, infinity for infinity
 */
double
ocs_priority_key_urgency(const double value) {
   if (std::isnan(value)) {
      return 0.0;
   }
   if (value > OCS_PRIORITY_KEY_URGENCY_FIXED_MAX) {
      return three_digit_key(value);
   }
   return fixed_point_key(value, 0, 1.0);
}

/**
 * @brief The key of a ticket value: tix, oticket, fticket, sticket
 *
 * The outputs show tickets as an unsigned integer and truncate like a cast to `u_long`.
 * Negative values, which the cast would not define, map to 0; infinity stays infinity.
 *
 * @param value the value
 * @return the value truncated to an integer; 0 for NaN, -0 and negative values, infinity for infinity
 */
double
ocs_priority_key_tickets(const double value) {
   if (std::isnan(value) || value <= 0.0) {
      return 0.0;
   }
   return std::trunc(value);
}

/**
 * @brief The key of a share value
 *
 * The outputs show 2 decimals.
 *
 * @param value the value
 * @return the value rounded to 2 decimals as `{:.2f}` rounds it; 0 for NaN and -0, infinity for infinity
 */
double
ocs_priority_key_share(const double value) {
   return fixed_point_key(value, 2, 1e2);
}
