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
#include <cfloat>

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
 * @brief Parse a numeric attribute value from a command line
 *
 * Accepts `<num><multiplier>` as written after `-l <attr>=`, where `<num>` is
 * decimal (integer or fixed point), hexadecimal or octal, and the optional
 * multiplier is a suffix such as `k`, `M` or `G`.
 *
 * @param[out] rlimp receives the value as a resource limit, or nullptr
 * @param[out] dvalp receives the value as a double, or nullptr
 * @param str the text to parse
 * @param where context named in the error message, e.g. the attribute name
 * @param[out] err_str receives the reason on failure. **Passing nullptr makes a
 *        parsing error fatal** — the daemon is aborted. Pass a buffer to get an
 *        error back instead.
 * @param err_len size of @p err_str
 * @return non-zero when the value parsed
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

      /* find the hours first */
      double t = strtod(str, &dptr);
      if (t > 0x7fffffff) {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEFORHOUREXCEEDED_SS, where, str);
         return 0;
      }
      ldummy = (uint32_t) (3600 * t);
      *rlimp = (sge_rlim_t) (long) mul_infinity(t, 3600.0);
      *dvalp = 3600 * t;

      if ((*dptr) != ':') {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALID_SS, where, str);
         return 0;
      }
      /* now go for the minutes */
      dptr++;
      t = strtod(dptr, &dptr);
      if (t > 0x7fffffff) {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEFORMINUTEEXCEEDED_SS, where, str);
         return 0;
      }
      ldummy += (uint32_t) (60 * t);
      *rlimp = add_infinity(*rlimp, (sge_rlim_t) (60 * t));
      *dvalp += 60 * t;

      if ((*dptr) != ':') {
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALID_SS, where, str);
         return 0;
      }
      /* the seconds finally */
      dptr++;

      t = strtod(dptr, &dptr);
      ldummy += (uint32_t) t;
      *rlimp = (sge_rlim_t) (long) add_infinity(*rlimp, t);
      *dvalp += t;

      while (*dptr) {
         if (!isspace((int) *dptr)) {
            snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALID_SS, where, str);
            return 0;
         }
         dptr++;
      }

      return (ldummy);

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

      /* OK, we got it */
      if (!(muli = get_multiplier(&rlmuli, &dptr, where, err_str, err_len)))
         return 0;
      dummy = (uint32_t) (dummy * muli);
      *dvalp = t * muli;

      if (t > (double) RLIM_MAX || rlmuli >= RLIM_MAX || ((double) RLIM_MAX / muli) < t)
         *rlimp = RLIM_INFINITY;
      else
         *rlimp = (sge_rlim_t) (t * rlmuli);

      return (uint32_t) dummy;

   } else { /* if (strchr(str, '.') || *str != '0') */
      /* This is either a hex or an octal ==> no fixed float allowed;
       * just use strtol
       */
      uint32_t t = strtol(str, &dptr, 0);   /* base=0 will handle both hex and oct */
      ldummy = t;
      *rlimp = t;
      *dvalp = t;

      if (dptr == str) {        /* no valid number ==> bail */
         snprintf(err_str, err_len, MSG_GDI_NUMERICALVALUEINVALIDNOHEXOCTNUMBER_SS, where, str);
         return 0;
      }
      /* OK, we got it */
      if (!(muli = get_multiplier(&rlmuli, &dptr, where, err_str, err_len)))
         return 0;
      ldummy *= (uint32_t) muli;
      *rlimp = mul_infinity(*rlimp, rlmuli);
      *dvalp *= muli;

      return (uint32_t) ldummy;
   }
}
