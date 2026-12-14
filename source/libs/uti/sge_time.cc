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
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 * 
 *   Copyright: 2001 by Sun Microsystems, Inc.
 * 
 *   All Rights Reserved.
 * 
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Time formatting, parsing and monotonic time sources
 */

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>
#include <sys/times.h>

#include <sys/time.h>

#include "uti/ocs_strerror.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"

/** @brief Current time as microseconds since the epoch
 * @return the current time in the 64 bit microsecond representation
 */
uint64_t sge_get_gmt64() {
   const auto now = std::chrono::system_clock::now();
   const auto epoch = now.time_since_epoch();
   const auto us = duration_cast<std::chrono::microseconds>(epoch);
   return us.count();
}

/** @brief Convert the 64 bit microsecond form to whole seconds
 * @param timestamp the instant in microseconds
 * @return seconds since the epoch, truncated
 */
uint32_t sge_gmt64_to_gmt32(uint64_t timestamp) {
   uint64_t ret = timestamp / 1000000;
   if (ret > std::numeric_limits<uint32_t>::max()) {
      ret = std::numeric_limits<uint32_t>::max();
   }
   return (uint32_t)ret;
}

/** @brief Convert the 64 bit microsecond form to a `time_t`
 * @param timestamp the instant in microseconds
 * @return the same instant as a `time_t`
 */
time_t sge_gmt64_to_time_t(uint64_t timestamp) {
   uint64_t ret = timestamp / 1000000;
   return (time_t)ret;
}

/** @brief Convert the 64 bit microsecond form to fractional seconds
 * @param timestamp the instant in microseconds
 * @return seconds, with the sub second part preserved
 */
double sge_gmt64_to_gmt32_double(uint64_t timestamp) {
   auto ret = (double)timestamp;
   return ret / 1000000.0;
}

/** @brief Convert a `time_t` to the 64 bit microsecond form
 * @param timestamp the instant as a `time_t`
 * @return the same instant in microseconds
 */
uint64_t sge_time_t_to_gmt64(time_t timestamp) {
   uint64_t ret = timestamp;
   return ret * 1000000;
}

/** @brief Convert the 64 bit microsecond form to a `struct timespec`
 * @param timestamp the instant in microseconds
 * @param[out] ts receives the same instant
 */
void sge_gmt64_to_timespec(uint64_t timestamp, struct timespec &ts) {
   ts.tv_sec = (time_t)(timestamp / 1000000);
   ts.tv_nsec = (long)(timestamp % 1000000) * 1000;
}

/** @brief Split a timestamp into the broken down local time
 * @param timestamp the instant in microseconds, 0 for now
 * @param[out] tm receives the local time
 * @param[out] micro receives the microsecond part
 * @return true on success, false if localtime_r() failed (errno is set)
 */
static bool
ctime64_local(uint64_t timestamp, struct tm &tm, long &micro) {
   if (timestamp == 0) {
      timestamp = sge_get_gmt64();
   }
   const std::chrono::microseconds us{timestamp};
   const std::chrono::seconds s = duration_cast<std::chrono::seconds>(us);
   const auto t = static_cast<time_t>(s.count());
   micro = static_cast<long>(us.count() % 1000000);
   return localtime_r(&t, &tm) != nullptr;
}

/** @brief Format a timestamp into a fixed buffer, without heap allocation
 *
 * For paths that must not allocate, e.g. a child after fork() or the panic path of the shepherd. The text is the
 * same as the one of ocs_ctime64(); a text that does not fit is cut at @p size - 1 characters, like the former
 * sge_dstring buffer on a stack buffer of @p size bytes did.
 *
 * @param buffer receives the text, always terminated if @p size > 0
 * @param size the size of @p buffer in bytes
 * @param timestamp the instant in microseconds, 0 for now
 * @param is_xml use the XML date layout (`YYYY-MM-DDThh:mm:ss`) instead of `YYYY-MM-DD hh:mm:ss`
 * @param with_micro append the microsecond part (`.uuuuuu`)
 * @return the length of the full text, as snprintf() returns it; the text was cut if it is >= @p size
 *
 * @note MT-NOTE: ocs_ctime64_to() is MT safe
 */
size_t
ocs_ctime64_to(char *buffer, const size_t size, const uint64_t timestamp, const bool is_xml, const bool with_micro) {
   struct tm tm{};
   long micro = 0;
   int length;
   if (!ctime64_local(timestamp, tm, micro)) {
      length = snprintf(buffer, size, "%s", ocs_strerror(errno));
   } else {
      // date and time are separated by 'T' in the XML layout, by a blank otherwise
      const char separator = is_xml ? 'T' : ' ';
      if (with_micro) {
         length = snprintf(buffer, size, "%04d-%02d-%02d%c%02d:%02d:%02d.%06ld", 1900 + tm.tm_year, tm.tm_mon + 1,
                           tm.tm_mday, separator, tm.tm_hour, tm.tm_min, tm.tm_sec, micro);
      } else {
         length = snprintf(buffer, size, "%04d-%02d-%02d%c%02d:%02d:%02d", 1900 + tm.tm_year, tm.tm_mon + 1,
                           tm.tm_mday, separator, tm.tm_hour, tm.tm_min, tm.tm_sec);
      }
   }
   return length < 0 ? 0 : static_cast<size_t>(length);
}

/** @brief Append the text of a timestamp to a string
 *
 * The replacement for sge_ctime64() and append_time(): `YYYY-MM-DD hh:mm:ss[.uuuuuu]` in local time, or the XML
 * layout. If the local time cannot be determined, the text of the error is appended instead.
 *
 * @param out the string to append to; its content is kept
 * @param timestamp the instant in microseconds, 0 for now
 * @param is_xml use the XML date layout
 * @param with_micro append the microsecond part
 * @return @p out
 *
 * @note MT-NOTE: ocs_ctime64_append() is MT safe
 */
std::string &
ocs_ctime64_append(std::string &out, const uint64_t timestamp, const bool is_xml, const bool with_micro) {
   // one formatting pass on the stack; 128 bytes hold every date, the microseconds and the text of an error
   char buffer[128];
   const size_t length = ocs_ctime64_to(buffer, sizeof(buffer), timestamp, is_xml, with_micro);
   return out.append(buffer, std::min(length, sizeof(buffer) - 1));
}

/** @brief The text of a timestamp
 *
 * Use the result within the expression, e.g. as `ocs_ctime64(t).c_str()` argument of a message; never keep a
 * pointer into it.
 *
 * @param timestamp the instant in microseconds, 0 for now
 * @param is_xml use the XML date layout
 * @param with_micro append the microsecond part
 * @return the text, see ocs_ctime64_append()
 *
 * @note MT-NOTE: ocs_ctime64() is MT safe
 */
std::string
ocs_ctime64(const uint64_t timestamp, const bool is_xml, const bool with_micro) {
   std::string text;
   ocs_ctime64_append(text, timestamp, is_xml, with_micro);
   return text;
}

/** @brief The text of a timestamp without the microsecond part
 * @param timestamp the instant in microseconds, 0 for now
 * @return the text, see ocs_ctime64_append()
 *
 * @note MT-NOTE: ocs_ctime64_short() is MT safe
 */
std::string
ocs_ctime64_short(const uint64_t timestamp) {
   return ocs_ctime64(timestamp, false, false);
}

/** @brief The text of a timestamp in the XML layout, with the microsecond part
 * @param timestamp the instant in microseconds, 0 for now
 * @return the text, see ocs_ctime64_append()
 *
 * @note MT-NOTE: ocs_ctime64_xml() is MT safe
 */
std::string
ocs_ctime64_xml(const uint64_t timestamp) {
   return ocs_ctime64(timestamp, true, true);
}

/** @brief Append a timestamp as `YYYYMMDDhhmm.ss`, the date and time form of the command line options
 * @param out the string to append to; its content is kept
 * @param timestamp the instant in microseconds, 0 for now
 * @return @p out; the text of the error if the local time cannot be determined
 *
 * @note MT-NOTE: ocs_ctime64_date_time_append() is MT safe
 */
std::string &
ocs_ctime64_date_time_append(std::string &out, const uint64_t timestamp) {
   struct tm tm{};
   long micro = 0;
   if (!ctime64_local(timestamp, tm, micro)) {
      return out.append(ocs_strerror(errno));
   }
   char buffer[64];
   snprintf(buffer, sizeof(buffer), "%04d%02d%02d%02d%02d.%02d", 1900 + tm.tm_year, tm.tm_mon + 1, tm.tm_mday,
            tm.tm_hour, tm.tm_min, tm.tm_sec);
   return out.append(buffer);
}

/** @brief A timestamp as `YYYYMMDDhhmm.ss`
 * @param timestamp the instant in microseconds, 0 for now
 * @return the text, see ocs_ctime64_date_time_append()
 *
 * @note MT-NOTE: ocs_ctime64_date_time() is MT safe
 */
std::string
ocs_ctime64_date_time(const uint64_t timestamp) {
   std::string text;
   ocs_ctime64_date_time_append(text, timestamp);
   return text;
}

/** @brief Append a time_t in local time, `MM/DD/YYYY hh:mm:ss` or the XML layout
 *
 * The replacement for append_time() with a time_t. Unlike ocs_ctime64_append() the date is in the US order, as
 * the accounting and qstat outputs print it.
 *
 * @param out the string to append to; its content is kept
 * @param timestamp the time in seconds since the epoch
 * @param is_xml use the XML layout `YYYY-MM-DDThh:mm:ss`
 * @return @p out; the text of the error if the local time cannot be determined
 *
 * @note MT-NOTE: ocs_time_append() is MT safe
 */
std::string &
ocs_time_append(std::string &out, const time_t timestamp, const bool is_xml) {
   struct tm tm{};
   if (localtime_r(&timestamp, &tm) == nullptr) {
      return out.append(ocs_strerror(errno));
   }
   char buffer[64];
   if (is_xml) {
      snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02d", 1900 + tm.tm_year, tm.tm_mon + 1,
               tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
   } else {
      snprintf(buffer, sizeof(buffer), "%02d/%02d/%04d %02d:%02d:%02d", tm.tm_mon + 1, tm.tm_mday,
               1900 + tm.tm_year, tm.tm_hour, tm.tm_min, tm.tm_sec);
   }
   return out.append(buffer);
}

/**
 * @brief Add function for time add
 *
 * add function to catch ulong overflow. Returns max ulong value if necessary
 *
 * @param duration duration in seconds
 * @param offset offset in seconds
 *
 * @return value < std::numeric_limits<uint32_t>::max()
 *
 * @note MT-NOTE: duration_add_offset() is not MT safe
 */
uint64_t duration_add_offset(uint64_t duration, uint64_t offset) {
   if (duration == std::numeric_limits<uint64_t>::max() || offset == std::numeric_limits<uint64_t>::max()) {
      return std::numeric_limits<uint64_t>::max();
   }

   if ((std::numeric_limits<uint64_t>::max() - offset) < duration) {
      duration = std::numeric_limits<uint64_t>::max();
   } else {
      duration += offset;
   }

   return duration;
}

/**
 * @brief Mimiks a non-iterruptable usleep()
 *
 * Mimiks a non-iterruptable usleep() to the caller.
 *
 * @param sleep_time requested sleep time
 *
 * @note None.
 */
void sge_usleep(int sleep_time) {
   struct timeval wake_tv{}, sleep_tv{}, snooze_tv{};
   int time_to_sleep = sleep_time;

   do {
      gettimeofday(&sleep_tv, nullptr);
      usleep(time_to_sleep);
      gettimeofday(&wake_tv, nullptr);
      if (wake_tv.tv_usec < sleep_tv.tv_usec) {
         wake_tv.tv_sec--;
         wake_tv.tv_usec = wake_tv.tv_usec + 1000000;
      }
      snooze_tv.tv_sec = wake_tv.tv_sec - sleep_tv.tv_sec;
      snooze_tv.tv_usec = wake_tv.tv_usec - sleep_tv.tv_usec;

      time_to_sleep = time_to_sleep - (snooze_tv.tv_sec * 1000000 + snooze_tv.tv_usec);
   } while (time_to_sleep > 0);

   return;
}
