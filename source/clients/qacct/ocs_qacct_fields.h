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
 * @brief The number fields of a record of the classic (colon separated) accounting file, as qacct reads them
 *
 * Each function reads one field in the format the writer prints it with (`ACTFILE_FPRINTF_FORMAT` in
 * `daemons/qmaster/sge_rusage.cc`, unchanged since 9.0), so no line the writer produces is refused (CS-3464).
 * Before, `strtoul()` read every field: a field that was no number became 0, `5x` was 5 and the `%f` fields were
 * read up to the decimal point. A field that is no number in its format now makes the record invalid, which qacct
 * reports and skips, as it does for the floating point fields since CS-3438.
 *
 * Header-only, so that the module test reads the fields with the same code as qacct.
 */

#include <cstdint>
#include <limits>

#include "uti/ocs_parse_number.h"

/**
 * @brief Reads a field the writer prints with `sge_u32`
 * @param[in]  text  the field
 * @param[out] value receives the number
 * @return true if @p text is a decimal number from 0 to 4294967295
 */
inline bool
ocs_qacct_field_u32(const char *const text, uint32_t &value) {
   return ocs::uti::parse_number(text, value);
}

/**
 * @brief Reads a field the writer prints with `%d` into an unsigned field
 *
 * A negative number, e.g. an exit status of -1, is stored modulo 2^32, as `strtoul()` stored it.
 *
 * @param[in]  text  the field
 * @param[out] value receives the number
 * @return true if @p text is a decimal number from -2147483648 to 2147483647
 */
inline bool
ocs_qacct_field_int_as_u32(const char *const text, uint32_t &value) {
   int32_t number = 0;
   if (!ocs::uti::parse_number(text, number)) {
      return false;
   }
   value = static_cast<uint32_t>(number);
   return true;
}

/**
 * @brief Reads a field the writer prints with `%f` (e.g. `123.000000`) into an unsigned count
 *
 * The fraction is cut off, as `strtoul()` stopped at the decimal point; a negative value is 0 and a value beyond
 * 4294967295 is 4294967295.
 *
 * @param[in]  text  the field
 * @param[out] value receives the count
 * @return true if @p text is a finite number
 */
inline bool
ocs_qacct_field_double_as_u32(const char *const text, uint32_t &value) {
   double number = 0.0;
   if (!ocs::uti::parse_number(text, number)) {
      return false;
   }
   if (number <= 0.0) {
      value = 0;
   } else if (number >= static_cast<double>(std::numeric_limits<uint32_t>::max())) {
      value = std::numeric_limits<uint32_t>::max();
   } else {
      value = static_cast<uint32_t>(number);
   }
   return true;
}

/**
 * @brief Reads a time field the writer prints with `sge_u64`, in seconds since the epoch
 * @param[in]  text  the field
 * @param[out] value receives the time in microseconds since the epoch
 * @return true if @p text is a decimal number of seconds that fits into the microsecond form
 */
inline bool
ocs_qacct_field_time(const char *const text, uint64_t &value) {
   uint64_t seconds = 0;
   if (!ocs::uti::parse_number(text, seconds) || seconds > std::numeric_limits<uint64_t>::max() / 1000000) {
      return false;
   }
   value = seconds * 1000000;
   return true;
}
