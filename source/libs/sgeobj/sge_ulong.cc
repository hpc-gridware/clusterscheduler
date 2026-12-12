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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Parsing and printing the numeric values users write
 *
 * A value may carry a unit (`4G`, `1:30:00`) or be the word `infinity`, and
 * which forms are accepted depends on the resource's type. These are the
 * conversions in both directions.
 *
 * @see sge_ulong.h
 */

#include <algorithm>
#include <charconv>
#include <math.h>
#include <cfloat>
#include <ctime>
#include <cstring>
#include <cerrno>
#include <climits>

#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_string_format.h"
#include "uti/sge.h"               // INFINITY_STR
#include "uti/sge_dstring.h"
#include "uti/sge_log.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_ulong.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "tom/ocs_Element.h"

#include <cinttypes>

/**
 * @brief Append the literal `INFINITY` when a double is infinite
 *
 * Nothing is appended for a finite value, so the type specific printers call this first and only render the
 * number themselves when it returns false.
 *
 * @param out the string to append to; its content is kept
 * @param value the value to render
 * @return true when the value was infinite and `INFINITY` was appended
 *
 * @note MT-NOTE: ocs_double_infinity_append() is MT safe
 */
bool ocs_double_infinity_append(std::string &out, const double value) {
   if (value == DBL_MAX) {
      // CS-2318: display unlimited as the canonical uppercase INFINITY_STR,
      // consistent with the stored token (cqueue defaults, default_duration) and
      // qconf/JSON output. Parsing stays case-insensitive, so old input works.
      out.append(INFINITY_STR);
      return true;
   }
   return false;
}

/**
 * @brief Append a double as a time span, `[d:]hh:mm:ss`, optionally with microseconds
 *
 * @param out the string to append to; its content is kept
 * @param value the value to render, in seconds
 * @param with_microseconds true to append the fractional part as `.uuuuuu`
 * @return @p out
 *
 * @note MT-NOTE: ocs_double_time_append() is MT safe
 */
std::string &ocs_double_time_append(std::string &out, double value, const bool with_microseconds) {
   if (!ocs_double_infinity_append(out, value)) {
      constexpr uint32_t minute_in_seconds = 60;
      constexpr uint32_t hour_in_seconds = minute_in_seconds * 60;
      constexpr uint32_t day_in_seconds = hour_in_seconds * 24;

      const int days = value / day_in_seconds;
      int seconds = value - days * day_in_seconds;
      const int hours = seconds / hour_in_seconds;
      seconds -= hours * hour_in_seconds;
      const int minutes = seconds / minute_in_seconds;
      seconds -= minutes * minute_in_seconds;

      if (days > 0) {
         ocs::uti::sprintf_append(out, "%d:%02d:%02d:%02d", days, hours, minutes, seconds);
      } else {
         ocs::uti::sprintf_append(out, "%2.2d:%2.2d:%2.2d", hours, minutes, seconds);
      }

      if (with_microseconds) {
         const int microseconds = int((value - floor(value)) * 1000000.0);
         ocs::uti::sprintf_append(out, ".%06d", microseconds);
      }
   }
   return out;
}

/**
 * @brief Render a double as a time span, see ocs_double_time_append()
 *
 * @param value the value to render, in seconds
 * @param with_microseconds true to append the fractional part as `.uuuuuu`
 * @return the text
 *
 * @note MT-NOTE: ocs_double_time() is MT safe
 */
std::string ocs_double_time(const double value, const bool with_microseconds) {
   std::string out;
   ocs_double_time_append(out, value, with_microseconds);
   return out;
}

/**
 * @brief Append a double as a memory size with its unit suffix, e.g. `4.000G`
 *
 * @param out the string to append to; its content is kept
 * @param value the value to render, in bytes
 * @return @p out
 *
 * @note MT-NOTE: ocs_double_memory_append() is MT safe
 */
std::string &ocs_double_memory_append(std::string &out, double value) {
   if (!ocs_double_infinity_append(out, value)) {
      constexpr double kilo_byte = 1024;
      constexpr double mega_byte = kilo_byte * 1024;
      constexpr double giga_byte = mega_byte * 1024;
      const double absolute_value = fabs(value);
      char unit = '\0';

      if (absolute_value >= giga_byte) {
         value /= giga_byte;
         unit = 'G';
      } else if (absolute_value >= mega_byte) {
         value /= mega_byte;
         unit = 'M';
      } else if (absolute_value >= kilo_byte) {
         value /= kilo_byte;
         unit = 'K';
      }
      if (unit != '\0') {
         ocs::uti::sprintf_append(out, "%.3f%c", value, unit);
      } else {
         ocs::uti::sprintf_append(out, "%.3f", absolute_value);
      }
   }
   return out;
}

/**
 * @brief Render a double as a memory size, see ocs_double_memory_append()
 *
 * @param value the value to render, in bytes
 * @return the text
 *
 * @note MT-NOTE: ocs_double_memory() is MT safe
 */
std::string ocs_double_memory(const double value) {
   std::string out;
   ocs_double_memory_append(out, value);
   return out;
}

/**
 * @brief Append a double as an int
 *
 * @param out the string to append to; its content is kept
 * @param value the value to render
 * @return false if the value is out of range for an int, `integer_overflow` is appended then; true otherwise
 *
 * @note MT-NOTE: ocs_double_int_append() is MT safe
 */
bool ocs_double_int_append(std::string &out, const double value) {
   if (!ocs_double_infinity_append(out, value)) {
      constexpr double min_as_dbl = INT_MIN;
      constexpr double max_as_dbl = INT_MAX;

      if (value > max_as_dbl || value < min_as_dbl) {
         out.append("integer_overflow");
         return false;
      }
      ocs::uti::append_number(out, static_cast<int>(value));
   }
   return true;
}

/**
 * @brief Append a double in the `%f` format
 *
 * @param out the string to append to; its content is kept
 * @param value the value to render
 * @return @p out
 *
 * @note MT-NOTE: ocs_double_append() is MT safe
 */
std::string &ocs_double_append(std::string &out, const double value) {
   if (!ocs_double_infinity_append(out, value)) {
      ocs::uti::sprintf_append(out, "%f", value);
   }
   return out;
}

/**
 * @brief Append a double the way its resource type is written
 *
 * A time as ocs_double_time_append() without microseconds, a memory size as ocs_double_memory_append(),
 * anything else as ocs_double_append().
 *
 * @param out the string to append to; its content is kept
 * @param value the value to render
 * @param type the resource type deciding the format
 * @return @p out
 *
 * @note MT-NOTE: ocs_double_append() is MT safe
 */
std::string &ocs_double_append(std::string &out, const double value, const ocs::CEntry::Type type) {
   switch (type) {
      case ocs::CEntry::Type::TIME:
         return ocs_double_time_append(out, value);
      case ocs::CEntry::Type::MEM:
         return ocs_double_memory_append(out, value);
      default:
         return ocs_double_append(out, value);
   }
}

/**
 * @brief Append a time span to a dstring, a bridge over ocs_double_time_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param value the value to render, in seconds
 * @param[out] string receives the text, appended; nothing happens for nullptr
 * @return true
 */
bool double_print_time_to_dstring(const double value, dstring *string) {
   return double_print_time_to_dstring(value, string, false);
}

/**
 * @brief Append a time span to a dstring, a bridge over ocs_double_time_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param value the value to render, in seconds
 * @param[out] string receives the text, appended; nothing happens for nullptr
 * @param with_microseconds true to append the fractional part
 * @return true
 */
bool double_print_time_to_dstring(const double value, dstring *string, const bool with_microseconds) {
   if (string != nullptr) {
      std::string text;
      sge_dstring_append(string, ocs_double_time_append(text, value, with_microseconds).c_str());
   }
   return true;
}

/**
 * @brief Append a memory size to a dstring, a bridge over ocs_double_memory_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param value the value to render, in bytes
 * @param[out] string receives the text, appended; nothing happens for nullptr
 * @return true
 */
bool double_print_memory_to_dstring(const double value, dstring *string) {
   if (string != nullptr) {
      std::string text;
      sge_dstring_append(string, ocs_double_memory_append(text, value).c_str());
   }
   return true;
}

/**
 * @brief Append a double as an int to a dstring, a bridge over ocs_double_int_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param value the value to render
 * @param[out] string receives the text, appended; nothing happens for nullptr
 * @return false if the value is out of range for an int, true otherwise and for nullptr
 */
bool double_print_int_to_dstring(const double value, dstring *string) {
   bool ret = true;
   if (string != nullptr) {
      std::string text;
      ret = ocs_double_int_append(text, value);
      sge_dstring_append(string, text.c_str());
   }
   return ret;
}

/**
 * @brief Append a double in the `%f` format to a dstring, a bridge over ocs_double_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param value the value to render
 * @param[out] string receives the text, appended; nothing happens for nullptr
 * @return true
 */
bool double_print_to_dstring(const double value, dstring *string) {
   if (string != nullptr) {
      std::string text;
      sge_dstring_append(string, ocs_double_append(text, value).c_str());
   }
   return true;
}

/**
 * @brief Append a double the way its resource type is written to a dstring, a bridge over ocs_double_append()
 *
 * Goes with its last caller (CS-3463).
 *
 * @param value the value to render
 * @param[out] string receives the text, appended; nothing happens for nullptr
 * @param type the resource type deciding the format
 * @return true
 */
bool double_print_to_dstring(const double value, dstring *string, const ocs::CEntry::Type type) {
   if (string != nullptr) {
      std::string text;
      sge_dstring_append(string, ocs_double_append(text, value, type).c_str());
   }
   return true;
}

/**
 * @brief Parse a date/time specifier into seconds since the epoch.
 *
 * Parses a string of the form [[CC]YY]MMDDhhmm[.SS] (as accepted by the
 * qsub/qalter "-a" option, qacct "-b"/"-e" and DRMAA start time). The input is
 * attacker-controlled and is copied into a fixed-size stack buffer of
 * sizeof(stringT) bytes, so its length must be strictly less than the buffer
 * capacity to leave room for the terminating NUL. Oversized, empty or malformed
 * input is rejected. MT-NOTE: this function is MT safe.
 *
 * @param[out] this_ulong  parsed time in seconds since the epoch, or -1 (cast to
 *                         uint32_t) on any error
 * @param[out] answer_list error answer on failure; if nullptr the message is
 *                         printed to stderr instead
 * @param[in]  string      the date/time string to parse
 * @return true on success, false on error (NULL/empty/too long/malformed)
 */
bool ulong_parse_date_time_from_string(uint32_t *this_ulong,
                                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *string) {
   DENTER(TOP_LAYER);

   int i;
   int year_fieldlen=2;
   const char *seconds;
   const char *non_seconds;
   stringT inp_date_str;

   time_t gmt_secs;
   struct tm res;
   struct tm *tmp_timeptr,timeptr;

   if (!string || string[0] == '\0') {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_NODATE);
      if (answer_list) {
         answer_list_add(answer_list, SGE_EVENT, 
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      } else {
         fprintf(stderr,"\n%s\n", SGE_EVENT);
      }
      *this_ulong = -1;   
      DRETURN(false);
   }

   // Reject before the strcpy below if the string does not fit together with
   // its NUL terminator: a string of length sizeof(stringT) would need one
   // extra byte for the terminator, so the bound is '>=', not '>' (CS-2349,
   // CWE-193/CWE-787 off-by-one stack overflow).
   if (strlen(string) >= sizeof(stringT)) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_STARTTIMETOOLONG);
      if (answer_list) {
         answer_list_add(answer_list, SGE_EVENT, 
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      } else {
         fprintf(stderr,"\n%s\n", SGE_EVENT);
      }
      *this_ulong = -1;
      DRETURN(false);
   }

   sge_strlcpy(inp_date_str, string, sizeof(inp_date_str));
   // both parts are needed as C strings: their length is checked and the date part is read field by field
   ocs::uti::Tokenizer tok{inp_date_str, "."};
   const std::optional<std::string> non_seconds_token = tok.next_string();
   const std::optional<std::string> seconds_token = tok.next_string();
   non_seconds = non_seconds_token ? non_seconds_token->c_str() : nullptr;
   seconds = seconds_token ? seconds_token->c_str() : nullptr;

   if (seconds) {
      i=strlen(seconds);
   } else {
      i = 0;
   }

   if ((i != 0) && (i != 2)) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_INVALIDSECONDS);
      if (answer_list) {
         answer_list_add(answer_list, SGE_EVENT, 
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      } else {
         fprintf(stderr,"\n%s\n", SGE_EVENT);
      }
      *this_ulong = -1;
      DRETURN(false);
   }

   // CS-3144: an input of dots only ("." or "..") has no token at all
   i = non_seconds != nullptr ? strlen(non_seconds) : 0;

   if ((i != 8) && (i != 10) && (i != 12)) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_INVALIDHOURMIN);
      if (answer_list) {
         answer_list_add(answer_list, SGE_EVENT, 
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      } else {
         fprintf(stderr,"\n%s\n", SGE_EVENT);
      }
      *this_ulong = -1;
      DRETURN(false);
   }

   /**
    * @brief A field of fixed width, strict since CS-3438: atoi() took "1a" or " 1" as 1 and "ab" as 0
    * @param text the start of the field
    * @param width the number of characters of the field
    * @return the number, -1 if the field is not digits only, which the range checks below reject
    */
   const auto field = [](const char *text, const size_t width) {
      const char *const end = text + width;
      int value = 0;
      if (!std::all_of(text, end, [](const char c) { return isdigit(static_cast<unsigned char>(c)) != 0; }) ||
          std::from_chars(text, end, value).ec != std::errc{}) {
         return -1;
      }
      return value;
   };

   memset((char *)&timeptr, 0, sizeof(timeptr));

   if (i==12) {
      year_fieldlen=4;
   }

   if (i>=10) {
      timeptr.tm_year = field(non_seconds, year_fieldlen);
      if (timeptr.tm_year < 0) {
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_NODATEFROMINPUT);
         if (answer_list) {
            answer_list_add(answer_list, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         } else {
            fprintf(stderr, "\n%s\n", SGE_EVENT);
         }
         *this_ulong = -1;
         DRETURN(false);
      }
      if (i==12) {
         timeptr.tm_year -= 1900;
      }
      else {
         /* the date is before 1970, thus we assume, that
            20XX is ment. This works only till 2069, but
            that should be sufficent for now */
         if (timeptr.tm_year < 70)
            timeptr.tm_year += 100;
      }
      non_seconds+=year_fieldlen;
   } else {
      gmt_secs = time(nullptr);
      tmp_timeptr=localtime_r(&gmt_secs, &res);
      timeptr.tm_year=tmp_timeptr->tm_year;
   }

   timeptr.tm_mon = field(non_seconds, 2) - 1; /* 00==Jan, we don't like that do we */
   if ((timeptr.tm_mon>11)||(timeptr.tm_mon<0)) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_INVALIDMONTH);
      if (answer_list) {
         answer_list_add(answer_list, SGE_EVENT, 
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      } else {
         fprintf(stderr,"\n%s\n", SGE_EVENT);
      }
      *this_ulong = -1;
      DRETURN(false);
   }

   non_seconds+=2;

   timeptr.tm_mday = field(non_seconds, 2);
   non_seconds+=2;

   /* yea, we should do it by mon ths */
   if ((timeptr.tm_mday > 31) || (timeptr.tm_mday < 1)) {
      /* actually mktime() should frigging do it */
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_INVALIDDAY);
      if (answer_list) {
         answer_list_add(answer_list, SGE_EVENT, 
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      } else {
         fprintf(stderr,"\n%s\n", SGE_EVENT);
      }
      *this_ulong = -1;
      DRETURN(false);
   }

   timeptr.tm_hour = field(non_seconds, 2);
   non_seconds+=2;

   if ((timeptr.tm_hour > 23) || (timeptr.tm_hour < 0)) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_INVALIDHOUR);
      if (answer_list) {
         answer_list_add(answer_list, SGE_EVENT, 
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      } else {
         fprintf(stderr,"\n%s\n", SGE_EVENT);
      }
      *this_ulong = -1;
      DRETURN(false);
   }

   timeptr.tm_min = field(non_seconds, 2);

   if ((timeptr.tm_min > 59)||(timeptr.tm_min < 0)) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_INVALIDMINUTE);
      if (answer_list) {
         answer_list_add(answer_list, SGE_EVENT, 
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      } else {
         fprintf(stderr,"\n%s\n", SGE_EVENT);
      }
      *this_ulong = -1;
      DRETURN(false);
   }

   if (seconds != nullptr && seconds[0] != '\0') {
      timeptr.tm_sec = field(seconds, 2);
   }
   if ((timeptr.tm_sec>59)||(timeptr.tm_sec<0)) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_INVALIDSECOND);
      if (answer_list) {
         answer_list_add(answer_list, SGE_EVENT, 
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      } else {
         fprintf(stderr,"\n%s\n", SGE_EVENT);
      }
      *this_ulong = -1;
      DRETURN(false);
   }

   /*
   ** for daylight saving corrections
   */
   timeptr.tm_isdst = -1;

   gmt_secs=mktime(&timeptr);

   DPRINTF("mktime returned: %ld\n",gmt_secs);

   if (gmt_secs < 0) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, SFNMAX, MSG_PARSE_NODATEFROMINPUT);
      if (answer_list) {
         answer_list_add(answer_list, SGE_EVENT, 
                         STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      } else {
         fprintf(stderr,"\n%s\n", SGE_EVENT);
      }
      *this_ulong = -1;
      DRETURN(false);
   }


   *this_ulong = gmt_secs;
   DRETURN(true);
}

/**
 * @brief Parse a complex entry type name, e.g. `INT` or `MEMORY`
 *
 * @param[out] this_ulong receives the parsed value
 * @param[out] answer_list receives the message naming the bad text
 * @param string the text to parse
 * @return true when the text was understood
 */
bool ulong_parse_centry_type_from_string(uint32_t *this_ulong,
                                         ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *string) {
   DENTER(TOP_LAYER);

   bool ret = true;
   int i;
   *this_ulong = 0;
   for (i = static_cast<int>(ocs::CEntry::Type::FIRST); i <= static_cast<int>(ocs::CEntry::Type::CE_LAST); i++) {
      if (strcasecmp(string, map_type2str(static_cast<ocs::CEntry::Type>(i))) == 0) {
         *this_ulong = i;
         break;
      }
   }
   if (strcasecmp(string, map_type2str(ocs::CEntry::Type::RSMAP)) == 0) {
      *this_ulong = i;
   }
   if (*this_ulong == 0) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_INVALID_CENTRY_TYPE_S, string);
      ret = false;
   }
   DRETURN(ret);
}

/**
 * @brief Parse a complex entry relational operator, e.g. `>=`
 *
 * @param[out] this_ulong receives the parsed value
 * @param[out] answer_list receives the message naming the bad text
 * @param string the text to parse
 * @return true when the text was understood
 */
bool ulong_parse_centry_relop_from_string(uint32_t *this_ulong,
                                          ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *string) {
   DENTER(TOP_LAYER);

   bool ret = true;
   int i;
   *this_ulong = 0;
   for (i = CMPLXEQ_OP; i <= CMPLXNE_OP; i++) {
      if (!strcasecmp(string, map_op2str(i))) {
         *this_ulong = i;
         break;
      }
   }
   if (*this_ulong == 0) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_INVALID_CENTRY_RELOP_S, string);
      ret = false;
   }
   DRETURN(ret);
}

/**
 * @brief Parse a plain unsigned integer
 *
 * @param[out] this_ulong receives the parsed value
 * @param[out] answer_list receives the message naming the bad text
 * @param string the text to parse
 * @return true when the text was understood
 */
bool ulong_parse_from_string(uint32_t *this_ulong,
                             ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *string) {
   DENTER(TOP_LAYER);

   bool ret = true;
      
   if (this_ulong != nullptr && string != nullptr) {
      if (!parse_ulong_val(nullptr, this_ulong, ocs::CEntry::Type::INT, string)) {
         answer_list_add(answer_list, MSG_PARSE_INVALID_ID_MUSTBEUINT,
                         STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
         ret = false;
      }
   }
   DRETURN(ret);
}


/**
 * @brief Parse a delimited list of unsigned integers
 *
 * A value given twice is kept once. On a parse error the values read before
 * the bad one are returned with false.
 *
 * @param[out] answer_list receives the message naming the bad text
 * @param string the text to parse
 * @param delimitor the characters separating two values
 * @return true when the whole text was understood, and the parsed values; an empty handle if "string" or
 *         "delimitor" is nullptr or no value was read
 */
std::pair<bool, ocs::tom::ListPtr<ocs::tom::ULNG>>
ulong_list_parse_from_string(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *string, const char *delimitor) {
   DENTER(TOP_LAYER);

   bool ret = true;
   ocs::tom::ListPtr<ocs::tom::ULNG> list;

   if (string != nullptr && delimitor != nullptr) {
      std::string token;
      for (const std::string_view token_view : ocs::uti::Tokens(string, delimitor)) {
         uint32_t value;

         token.assign(token_view);
         ret = ulong_parse_from_string(&value, answer_list, token.c_str());
         if (ret) {
            if (!list) {
               list = ocs::tom::ListPtr<ocs::tom::ULNG>::create("ulong_sublist");
            }
            // ULNG_value is unique: a value given twice is kept once (CS-3053)
            if (list->find_first<ULNG_value>(value) == nullptr) {
               list->emplace_back<ULNG_value>(value);
            }
         } else {
            break;
         }
      }
   }
   DRETURN(std::make_pair(ret, std::move(list)));
}

/**
 * @brief Parse a POSIX job priority
 *
 * The accepted range is -1023 to 1024. A text that is not a whole number, also one with trailing
 * characters, is rejected (CS-3143), and so is a number that does not fit into an int.
 *
 * @param[out] answer_list receives the message naming the bad value
 * @param[out] valp receives the parsed value
 * @param priority_str the text to parse
 * @return true when the text was understood
 */
bool ulong_parse_priority(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, int *valp, const char *priority_str) {
   DENTER(TOP_LAYER);

   bool ret = true;
   char *s;

   // parse wide and check the range before narrowing, an int would wrap 4294967306 to 10
   errno = 0;
   const long long value = strtoll(priority_str, &s, 10);
   if (s == priority_str || *s != '\0' || errno == ERANGE || value > INT_MAX || value < INT_MIN) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_ULNG_INVALIDPRIO_S, priority_str);
      answer_list_add(answer_list, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
      ret = false;
   } else {
      *valp = static_cast<int>(value);
      if (*valp > 1024 || *valp < -1023) {
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_ULNG_INVALIDPRIO_I, *valp);
         answer_list_add(answer_list, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
         ret = false;
      }
   }
   DRETURN(ret);
}

/**
 * @brief Parse the number of cores a binding request asks for
 *
 * A negative value is rejected, and so is a text that is not a whole number, also one with
 * trailing characters (CS-3143), and a number that does not fit into an int.
 *
 * @param[out] answer_list receives the message naming the bad value
 * @param[out] valp receives the parsed value
 * @param bamount_str the text to parse
 * @return true when the text was understood
 */
bool ulong_parse_binding_amount(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, int *valp, const char *bamount_str) {
   DENTER(TOP_LAYER);

   bool ret = true;
   char *s;

   // parse wide and check the range before narrowing, an int would wrap 4294967300 to 4
   errno = 0;
   const long long value = strtoll(bamount_str, &s, 10);
   if (s == bamount_str || *s != '\0' || errno == ERANGE || value > INT_MAX || value < INT_MIN) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_ULNG_INVALID_BAMOUNT_S, bamount_str);
      answer_list_add(answer_list, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
      ret = false;
   } else {
      *valp = static_cast<int>(value);
      if (*valp < 0) {
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_ULNG_INVALID_BAMOUNT_I, *valp);
         answer_list_add(answer_list, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
         ret = false;
      }
   }
   DRETURN(ret);
}

/**
 * @brief Parse the array task concurrency limit
 *
 * A negative value is rejected, and so is a text that is not a whole number, also one with trailing
 * characters, and a number that does not fit into an int (CS-3219).
 *
 * @param[out] answer_list receives the message naming the bad value
 * @param[out] valp receives the parsed value, unchanged on an error
 * @param task_concurrency_str the text to parse
 * @return true when the text was understood
 */
bool ulong_parse_task_concurrency(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, int *valp,
                                  const char *task_concurrency_str) {
   DENTER(TOP_LAYER);

   bool ret = true;
   char *s = nullptr;

   // parse wide and check the range before narrowing, an int would wrap 4294967301 to 5
   errno = 0;
   const long long value = task_concurrency_str != nullptr ? strtoll(task_concurrency_str, &s, 10) : 0;
   if (task_concurrency_str == nullptr || s == task_concurrency_str || *s != '\0' || errno == ERANGE ||
       value < 0 || value > INT_MAX) {
      snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_ULNG_INVALID_TASK_CONCURRENCY_S,
               task_concurrency_str != nullptr ? task_concurrency_str : "");
      answer_list_add(answer_list, SGE_EVENT, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
      ret = false;
   } else {
      *valp = static_cast<int>(value);
   }
   DRETURN(ret);
}
