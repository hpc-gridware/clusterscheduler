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
 *  Portions of this software are Copyright (c) 2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Implementation of the numeric and memory-size parsing
 */

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cctype>
#include <cerrno>
#include <cfloat>
#include <cmath>
#include <cstdint>

#include "uti/sge.h"               // INFINITY_STR
#include "uti/sge_log.h"
#include "uti/sge_string.h"
#include "uti/sge_parse_num_par.h"
#include "uti/msg_utilib.h"

#include "sgeobj/ocs_CEntry.h"

#if !defined(SOLARIS64) && !defined(SOLARISAMD64)
#  define RLIM_MAX RLIM_INFINITY ///< largest representable resource limit
#else
#  define RLIM_MAX 0x7fffffffffffffff
#endif

uint32_t sge_parse_num_val(sge_rlim_t *rlimp, double *dvalp,
                           const char *str, const char *where,
                           char *err_str, int err_len);

static double get_multiplier(sge_rlim_t *rlimp, char **dptr,
                             const char *where, char *err_str, int err_len);

static sge_rlim_t add_infinity(sge_rlim_t rlim, sge_rlim_t offset);


/**
 * @brief Parse a configuration value of a given type
 *
 * Equivalent to #extended_parse_ulong_val with infinity allowed and negative
 * values accepted.
 *
 * @param[out] dvalp receives the value as a double, or nullptr if not wanted
 * @param[out] uvalp receives the value as an unsigned, or nullptr if not wanted
 * @param type how to interpret @p s — a time, a memory size, a plain number
 * @param s the text to parse
 * @param[out] err_str receives the reason on failure; a std::string since CS-3424, it was a buffer and its
 *            size
 * @return 1 when the value parsed, 0 on a parsing error
 *
 * @note MT-NOTE: parse_ulong_val() is MT safe
 */
int parse_ulong_val(double *const dvalp, uint32_t *const uvalp, const ocs::CEntry::Type type, const char *const s,
                    std::string &err_str) {
   return extended_parse_ulong_val(dvalp, uvalp, type, s, err_str, 1, false);
}

/**
 * @brief Parse a configuration value of a given type, without the reason of a failure
 *
 * For the callers that passed a nullptr buffer before CS-3424.
 *
 * @param[out] dvalp receives the value as a double, or nullptr if not wanted
 * @param[out] uvalp receives the value as an unsigned, or nullptr if not wanted
 * @param type how to interpret @p s — a time, a memory size, a plain number
 * @param s the text to parse
 * @return 1 when the value parsed, 0 on a parsing error
 *
 * @note MT-NOTE: parse_ulong_val() is MT safe
 */
int parse_ulong_val(double *const dvalp, uint32_t *const uvalp, const ocs::CEntry::Type type, const char *const s) {
   return extended_parse_ulong_val(dvalp, uvalp, type, s, 1, false);
}

/**
 * @brief Parse a configuration value, controlling what is accepted
 *
 * @param[out] dvalp receives the value as a double, or nullptr if not wanted
 * @param[out] uvalp receives the value as an unsigned, or nullptr if not wanted
 * @param type how to interpret @p s — a time, a memory size, a plain number
 * @param s the text to parse; nullptr is a parsing error
 * @param[out] err_str receives the reason on failure, it is cleared when a number parses; a std::string since
 *            CS-3424, it was an optional buffer and its size
 * @param enable_infinity 0 to reject `INFINITY` as a value
 * @param only_positive true to reject any value containing a minus sign
 * @return 1 when the value parsed, 0 on a parsing error
 *
 * @note MT-NOTE: extended_parse_ulong_val() is MT safe
 */
int extended_parse_ulong_val(double *const dvalp, uint32_t *uvalp, const ocs::CEntry::Type type, const char *const s,
                             std::string &err_str, const int enable_infinity, const bool only_positive) {
   int retval = 0; /* error */
   uint32_t dummy_uval;

   if (s == nullptr) {
      return 0;
   }

   if (only_positive && (strchr(s, '-') != nullptr)) {
      err_str = MSG_GDI_NUMERICALVALUENOTPOSITIVE;
      return 0;
   }

   if ((enable_infinity == 0) && (strcasecmp(s, INFINITY_STR) == 0)) {
      err_str = MSG_GDI_VALUETHATCANBESETTOINF;
      return 0;
   }

   if (uvalp == nullptr) {
      uvalp = &dummy_uval;
   }

   /*
      here we have to convert from string
      representation of the request value
      into an ulong value
   */
   switch (type) {
      case ocs::CEntry::Type::TYPE_LOG:
         retval = sge_parse_loglevel_val(uvalp, s);
         if (retval != 1) {
            err_str = "loglevel value";
         }
         break;

      case ocs::CEntry::Type::RSMAP:
      case ocs::CEntry::Type::INT:
      case ocs::CEntry::Type::TIME:
      case ocs::CEntry::Type::MEM:
      case ocs::CEntry::Type::BOOL:
      case ocs::CEntry::Type::DOUBLE: {
         // sge_parse_num_val() only tells by a written message that it failed; the message itself is replaced
         char parse_error[256];
         *uvalp = sge_parse_num_val(nullptr, dvalp, s, s, parse_error, sizeof(parse_error));
         if (parse_error[0] == '\0') {
            err_str.clear();
            retval = 1; /* no error */
         } else {
            if (type == ocs::CEntry::Type::RSMAP)
               err_str = "rsmap value";
            if (type == ocs::CEntry::Type::INT)
               err_str = "integer value";
            else if (type == ocs::CEntry::Type::TIME)
               err_str = "time value";
            else if (type == ocs::CEntry::Type::BOOL)
               err_str = "boolean value";
            else if (type == ocs::CEntry::Type::DOUBLE)
               err_str = "double value";
            else
               err_str = "memory value";
         }
         break;
      }

      default:
         break;
   }
   return retval;
}

/**
 * @brief Parse a configuration value, controlling what is accepted, without the reason of a failure
 *
 * For the callers that passed a nullptr buffer before CS-3424.
 *
 * @param[out] dvalp receives the value as a double, or nullptr if not wanted
 * @param[out] uvalp receives the value as an unsigned, or nullptr if not wanted
 * @param type how to interpret @p s — a time, a memory size, a plain number
 * @param s the text to parse; nullptr is a parsing error
 * @param enable_infinity 0 to reject `INFINITY` as a value
 * @param only_positive true to reject any value containing a minus sign
 * @return 1 when the value parsed, 0 on a parsing error
 *
 * @note MT-NOTE: extended_parse_ulong_val() is MT safe
 */
int extended_parse_ulong_val(double *const dvalp, uint32_t *const uvalp, const ocs::CEntry::Type type,
                             const char *const s, const int enable_infinity, const bool only_positive) {
   std::string ignored;
   return extended_parse_ulong_val(dvalp, uvalp, type, s, ignored, enable_infinity, only_positive);
}

/*----------------------------------------------------------------------*/
/*    MT-NOTE: sge_parse_loglevel_val() is MT safe */
/**
 * @brief Parse a log level name such as `log_warning`
 *
 * @param[out] uval receives the matching syslog level
 * @param s the level name, matched case-insensitively
 * @return true when @p s named a known level
 *
 * @note MT-NOTE: sge_parse_loglevel_val() is MT safe
 */
bool sge_parse_loglevel_val(uint32_t *uval, const char *s) {
   bool ret = true;

   if (s == nullptr) {
      ret = false;
   } else {
      if (!strcasecmp("log_crit", s)) {
         *uval = LOG_CRIT;
      } else if (!strcasecmp("log_err", s)) {
         *uval = LOG_ERR;
      } else if (!strcasecmp("log_warning", s)) {
         *uval = LOG_WARNING;
      } else if (!strcasecmp("log_notice", s)) {
         *uval = LOG_NOTICE;
      } else if (!strcasecmp("log_info", s)) {
         *uval = LOG_INFO;
      } else if (!strcasecmp("log_debug", s)) {
         *uval = LOG_DEBUG;
      } else {
         ret = false;
      }
   }
   return ret;
}

/* 
 * return rlim multiplied with muli 
 * 
 * if the result would exceed sge_rlim_t
 * the result is set to RLIM_INFINITY
 *
 * NOTES
 *     MT-NOTE: mul_infinity() is MT safe
 */
/**
 * @brief Multiply a resource limit, saturating instead of overflowing
 *
 * @param rlim the limit to scale
 * @param muli the multiplier
 * @return the product, or `RLIM_INFINITY` when either argument is infinite or
 *         the product would overflow
 */
sge_rlim_t mul_infinity(sge_rlim_t rlim, sge_rlim_t muli) {
   if (rlim == RLIM_INFINITY ||
       muli == RLIM_INFINITY)
      return RLIM_INFINITY;

   if ((sge_rlim_t) (RLIM_MAX / muli) < rlim)
      rlim = RLIM_INFINITY;
   else
      rlim *= muli;
   return rlim;
}

/* 
 * return rlim added to offset 
 * 
 * if the result would exceed sge_rlim_t
 * the result is set to RLIM_INFINITY
 *
 * NOTES
 *     MT-NOTE: add_infinity() is MT safe
 */
static sge_rlim_t add_infinity(sge_rlim_t rlim, sge_rlim_t offset) {
   if (rlim == RLIM_INFINITY || offset == RLIM_INFINITY) {
      return RLIM_INFINITY;
   }

   if ((sge_rlim_t) (RLIM_MAX - offset) < rlim) {
      rlim = RLIM_INFINITY;
   } else {
      rlim += offset;
   }

   return rlim;
}

/***********************************************************************
 * get_multiplier -
 *       get a multiplier for number value attribute requests
 *
 *       Attribute requests may look like -l sc=123x,...
 *       with x being one of
 *
 *                k : Multiplier = 1000
 *                K : Multiplier = 1024
 *                m : Multiplier = 1000*1000
 *                M : Multiplier = 1024*1024
 *                g : Multiplier = 1000*1000*1000
 *                G : Multiplier = 1024*1024*1024
 *
 * NOTES
 *     MT-NOTE: get_multiplier() is MT safe
 **********************************************************************/

static double get_multiplier(sge_rlim_t *rlimp, char **dptr,
                             const char *where, char *err_str, int err_len) {
   double mul = 1;
   *rlimp = 1;

   /* parse for k,K,m,M multipliers at the end of the value
    * string; strtod returns dptr to point to this location
    */
   switch (**dptr) {
      case 'k':
         mul = 1000;
         *rlimp = 1000;
         (*dptr)++;
         break;
      case 'K':
         mul = 1024;
         *rlimp = 1024;
         (*dptr)++;
         break;
      case 'm':
         mul = 1000 * 1000;
         *rlimp = 1000 * 1000;
         (*dptr)++;
         break;
      case 'M':
         mul = 1024 * 1024;
         *rlimp = 1024 * 1024;
         (*dptr)++;
         break;
      case 'g':
         mul = 1000 * 1000 * 1000;
         *rlimp = mul_infinity(mul_infinity(1000, 1000), 1000);
         (*dptr)++;
         break;
      case 'G':
         mul = 1024 * 1024 * 1024;
         *rlimp = mul_infinity(mul_infinity(1024, 1024), 1024);
         (*dptr)++;
         break;
      case ',':                    /* no multiplier */
      case '\0':                   /* no multiplier */
      case '/':                    /* no multiplier */
      case ' ':                    /* no multiplier */
         break;
      default:
         snprintf(err_str, err_len, MSG_GDI_UNRECOGNIZEDVALUETRAILER_SS, *dptr, where);
         return 0;
   }

   if ((**dptr != ',') && (**dptr != '\0') && (**dptr != '/')) {
      snprintf(err_str, err_len, MSG_GDI_UNEXPECTEDENDOFNUMERICALVALUE_SC, where, **dptr);
      return 0;
   }

   return mul;
}

/**
 * @brief Converts the value of sge_parse_num_val() to its unsigned 32 bit return value
 *
 * The plain cast was undefined behaviour for a negative value and for one beyond 32 bit. This gives what that
 * cast gave on x86-64, where the value went through a 64 bit integer: the value modulo 2^32, so `-10` is
 * 4294967286 and `4G` is 0, and 0 beyond the 64 bit range.
 *
 * @param value the parsed value, finite
 * @return @p value modulo 2^32, 0 if it is beyond the range of a signed 64 bit integer
 */
static uint32_t
ocs_num_val_to_uint32(const double value) {
   // 2^63, the first value beyond int64_t
   constexpr double int64_limit = 9223372036854775808.0;
   if (!(value > -int64_limit && value < int64_limit)) {
      return 0;
   }
   return static_cast<uint32_t>(static_cast<int64_t>(value));
}

/**
 * @brief Reads one field of a time value `h:m:s`
 *
 * The field is read as a prefix, the caller checks the `:` or the end after it. An empty field is 0, as
 * configurations written so far contain `:5:0` or `1:2:`.
 *
 * @param[in]  text  the field, followed by `:` or the end of the time value
 * @param[out] end   receives the first character after the number, @p text for an empty field
 * @param[out] value receives the number, 0 for an empty field
 * @return false if the field has a sign, is not finite (`nan`, `inf`) or overflows, true otherwise; an underflow
 *         (`1e-400`) is 0 or a tiny number, as in the other number forms
 */
static bool
ocs_parse_time_field(const char *const text, const char **const end, double *const value) {
   const char *start = text;
   while (isspace(static_cast<unsigned char>(*start)) != 0) {
      start++;
   }
   if (*start == '-' || *start == '+') {
      return false;
   }
   char *number_end = nullptr;
   const double number = strtod(start, &number_end);
   if (number_end == start) {
      // an empty field, or one that is no number - the caller refuses the latter at the separator
      *value = 0.0;
      *end = text;
      return true;
   }
   // an overflow gives HUGE_VAL, which is not finite
   if (!std::isfinite(number)) {
      return false;
   }
   *value = number;
   *end = number_end;
   return true;
}

/**
 * @brief Parse a numeric attribute value from a command line
 *
 * Accepts `<num><multiplier>` as written after `-l <attr>=`, where `<num>` is
 * decimal (integer or fixed point), hexadecimal or octal, and the optional
 * multiplier is a suffix such as `k`, `M` or `G`; a time `h:m:s`, where an
 * empty field is 0; `true`, `false` and `INFINITY`.
 *
 * A decimal number has to be finite and may be negative, a hexadecimal or
 * octal one has to fit into 32 bit, a field of a time has no sign (CS-3464).
 *
 * @param[out] rlimp receives the value as a resource limit, or nullptr
 * @param[out] dvalp receives the value as a double, or nullptr
 * @param str the text to parse
 * @param where context named in the error message, e.g. the attribute name
 * @param[out] err_str receives the reason on failure, cleared when the value
 *        parses; the only way to tell a failure, so callers pass a buffer
 * @param err_len size of @p err_str
 * @return the value as an unsigned 32 bit number (modulo 2^32 for a negative
 *         or larger value, see ocs_num_val_to_uint32()); also 0 for `0`,
 *         `false` and on a parsing error, which only @p err_str tells apart
 *
 * @note MT-NOTE: sge_parse_num_val() is MT safe
 */
uint32_t
sge_parse_num_val(sge_rlim_t *rlimp, double *dvalp,
                  const char *str, const char *where,
                  char *err_str, int err_len) {
   double dummy;
   sge_rlim_t rlim, rlmuli;
   double dval;
   uint32_t ldummy;
   char *dptr;
   double muli;

   if (!rlimp)
      rlimp = &rlim;
   if (!dvalp)
      dvalp = &dval;

   if (err_str)
      err_str[0] = '\0';

   if (!strcasecmp(str, "true")) {
      /* C-language says bool is a numeric. For reasons of simplicity we 
         agree. */
      *dvalp = 1;
      *rlimp = 1;
      return 1;
   } else if (!strcasecmp(str, "false")) {
      *dvalp = 0;
      *rlimp = 0;
      return 0;
   } else if (!strcasecmp(str, INFINITY_STR)) {
      *dvalp = DBL_MAX;       /* use this for comparing limits */
      *rlimp = RLIM_INFINITY; /* use this for limit setting */
      return 0xFFFFFFFF;      /* return max ulong in 32 bit */
   } else if (strchr(str, ':')) {
      /* This is a time value in the format hr:min:sec */
      // strict (CS-3464): strtod() took a sign, "nan" and "inf" in every field and the seconds without a limit,
      // and the casts to uint32_t and sge_rlim_t were undefined for them -> each field is read with
      // ocs_parse_time_field(), which refuses a sign, nan, inf and an overflow; an empty field stays 0
      const char *field_end = nullptr;
      double t = 0.0;

      /* find the hours first */
      if (!ocs_parse_time_field(str, &field_end, &t)) {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALID_SS, where, str);
         return 0;
      }
      if (t > 0x7fffffff) {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEFORHOUREXCEEDED_SS, where, str);
         return 0;
      }
      // each field adds its whole seconds, as the per-field casts to uint32_t did
      double seconds = std::trunc(3600 * t);
      *rlimp = (sge_rlim_t) (long) mul_infinity(t, 3600.0);
      *dvalp = 3600 * t;

      if (*field_end != ':') {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALID_SS, where, str);
         return 0;
      }
      /* now go for the minutes */
      if (!ocs_parse_time_field(field_end + 1, &field_end, &t)) {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALID_SS, where, str);
         return 0;
      }
      if (t > 0x7fffffff) {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEFORMINUTEEXCEEDED_SS, where, str);
         return 0;
      }
      seconds += std::trunc(60 * t);
      *rlimp = add_infinity(*rlimp, (sge_rlim_t) (60 * t));
      *dvalp += 60 * t;

      if (*field_end != ':') {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALID_SS, where, str);
         return 0;
      }
      /* the seconds finally, with the limit of the hours and the minutes */
      if (!ocs_parse_time_field(field_end + 1, &field_end, &t) || t > 0x7fffffff) {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALID_SS, where, str);
         return 0;
      }
      seconds += std::trunc(t);
      *rlimp = (sge_rlim_t) (long) add_infinity(*rlimp, t);
      *dvalp += t;

      while (*field_end) {
         if (!isspace((int) *field_end)) {
            snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALID_SS, where, str);
            return 0;
         }
         field_end++;
      }

      return ocs_num_val_to_uint32(seconds);

   } else if (strchr(str, '.') || *str != '0') {
      /* obviously this is no hex and no oct
       * ==> allow for both decimal and fixed float
       */

      double t = strtod(str, &dptr);

      if (t > 0x7fffffff)
         dummy = 0x7fffffff;
      else
         dummy = t;

      if ((dummy == 0.0) && (dptr == str)) {    /* no valid number ==> bail */
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALIDNONUMBER_SS, where, str);
         return 0;
      }
      // strict (CS-3464): strtod() also read "nan", "inf" and an overflow ("1e999"), which made the value nan or
      // infinite and the cast to uint32_t undefined -> they are no number; a negative value stays valid, as
      // complexes of type INT and DOUBLE, load thresholds and the like take one ("td=-10", "np_load_avg=-1")
      if (!std::isfinite(t)) {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALIDNONUMBER_SS, where, str);
         return 0;
      }

      /* OK, we got it */
      if (!(muli = get_multiplier(&rlmuli, &dptr, where, err_str, err_len)))
         return 0;
      dummy = ocs_num_val_to_uint32(dummy * muli);
      *dvalp = t * muli;

      if (t > (double) RLIM_MAX || rlmuli >= RLIM_MAX || ((double) RLIM_MAX / muli) < t)
         *rlimp = RLIM_INFINITY;
      else
         *rlimp = (sge_rlim_t) (t * rlmuli);

      return static_cast<uint32_t>(dummy);

   } else { /* if (strchr(str, '.') || *str != '0') */
      /* This is either a hex or an octal ==> no fixed float allowed;
       * just use strtol
       */
      // strict (CS-3464): the long of strtol() was cut to 32 bit, "0x100000000" became 0 -> a number beyond
      // 4294967295 or one that overflows is no number; the text starts with "0", so it cannot carry a sign
      errno = 0;
      const long long number = strtoll(str, &dptr, 0);   /* base=0 will handle both hex and oct */

      if (dptr == str || errno == ERANGE || number < 0 || number > static_cast<long long>(UINT32_MAX)) {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALIDNOHEXOCTNUMBER_SS, where, str);
         return 0;
      }
      const auto t = static_cast<uint32_t>(number);
      ldummy = t;
      *rlimp = t;
      *dvalp = t;
      /* OK, we got it */
      if (!(muli = get_multiplier(&rlmuli, &dptr, where, err_str, err_len)))
         return 0;
      ldummy *= (uint32_t) muli;
      *rlimp = mul_infinity(*rlimp, rlmuli);
      *dvalp *= muli;

      return (uint32_t) ldummy;
   }
}
