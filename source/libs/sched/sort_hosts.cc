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
 *  Portions of this software are Copyright (c) 2023-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <string>

#if !defined(DARWIN) && !defined(FREEBSD)
#   include <malloc.h>
#endif

#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"

#include "sgeobj/sge_host.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_schedd_conf.h"

#include "sched/sge_select_queue.h"
#include "sched/sge_complex_schedd.h"

#include "sort_hosts.h"
#include "uti/sge.h"

static const char load_ops[]={
        '+',
        '-',
        '*',
        '/',
        '&',
        '|',
        '^',
        '\0'
};


enum {
        LOAD_OP_NONE=-1,
        LOAD_OP_PLUS,
        LOAD_OP_MINUS,
        LOAD_OP_TIMES,
        LOAD_OP_DIV,
        LOAD_OP_AND,
        LOAD_OP_OR,
        LOAD_OP_XOR
};

/* prototypes */
static int get_load_value(double *dvalp, lListElem *global, lListElem *host, const lList *centry_list, const char *attrname);

/**
 * @brief Reads one operand of a load formula term, either a number or the name of a complex
 *
 * An operand is a number only when it starts with a digit or a point; the number is read as a prefix,
 * the operator after it ends it. Everything else is the name of a complex, which ends at the next
 * operator or at the end of the term.
 *
 * @param[in]  text        the operand, followed by an operator or the end of the term
 * @param[out] end         receives the first character after the operand
 * @param[out] val         receives the value of the operand
 * @param[in]  global      the global host (`EH_Type`), may be nullptr
 * @param[in]  host        the host (`EH_Type`)
 * @param[in]  centry_list the complex entry list (`CE_Type`)
 *
 * @return true if the operand has a value, false if a number is malformed or not finite, or the host
 *         has no value for the complex
 */
static bool
ocs_load_formula_operand(const char *const text, const char **const end, double *const val, lListElem *global,
                         lListElem *host, const lList *centry_list) {
   // strict (CS-3472): strtod() was tried on every operand, so a complex named "infiniband" or "nancy" was read
   // as the number inf or nan and the formula failed on the rest of its name, and a weight "nan" or "inf" made
   // the load nan or inf -> only an operand starting with a digit or a point is a number, and it must be finite
   if (std::isdigit(static_cast<unsigned char>(text[0])) != 0 || text[0] == '.') {
      char *number_end = nullptr;
      const double number = strtod(text, &number_end);
      if (number_end == text || !std::isfinite(number)) {
         return false;
      }
      *val = number;
      *end = number_end;
      return true;
   }

   const size_t length = strcspn(text, load_ops);
   const std::string name(text, length);
   if (get_load_value(val, global, host, centry_list, name.c_str()) != 0) {
      return false;
   }
   *end = text + length;
   return true;
}

/*************************************************************************

   sort_host_list

   purpose:
      sort host list according to a load evaluation formula.

   return values:
      0 on success; -1 otherwise

   input parameters:
      hl             :  the host list to be sorted (EH_Type)
      centry_list    :  the complex entry list (CE_Type)
      formula        :  the load evaluation formula (containing no blanks)

   output parameters:
      hl             :  the sorted host list

*************************************************************************/
int sort_host_list(lList *hl, const lList *centry_list)
{
   lListElem *hlp = nullptr;
   lListElem *global = host_list_locate(hl, SGE_GLOBAL_NAME);
   const char *load_formula = sconf_get_load_formula();
   double load;

   DENTER(TOP_LAYER);

   for_each_rw (hlp, hl) {
      if (hlp == global) {
         continue;
      }

      /* build complexes for that host */
      load = scaled_mixed_load(load_formula, global, hlp, centry_list);
      lSetDouble(hlp, EH_sort_value, load);
      DPRINTF("%s: %f\n", lGetHost(hlp, EH_name), load);
   }
   sge_free(&load_formula);

   if (lPSortList(hl,"%I+", EH_sort_value)) {
      DRETURN(-1);
   } else {
      DRETURN(0);
   }
}


/**
 * @brief Applies a bit operator of the load formula to two operands
 *
 * Both operands are taken as unsigned 64 bit integers, their fraction cut off (CS-3479): the cast to u_long32 cut
 * larger values such as a memory size in bytes, and was undefined for a negative value. A negative operand or one
 * of 2^64 or more has no such value. The result is a double again, so above 2^53 it is rounded, as the operands
 * are already.
 *
 * @param[in]  op     #LOAD_OP_AND, #LOAD_OP_OR or #LOAD_OP_XOR
 * @param[in]  left   the left operand
 * @param[in]  right  the right operand
 * @param[out] result receives the result; it may be the same variable as an operand
 * @return true if both operands are in [0, 2^64), false otherwise
 */
static bool
ocs_load_formula_bit_op(const int op, const double left, const double right, double &result) {
   // 2^64, the first value beyond uint64_t
   constexpr double uint64_limit = 18446744073709551616.0;
   if (!(left >= 0.0 && left < uint64_limit && right >= 0.0 && right < uint64_limit)) {
      return false;
   }
   const auto l = static_cast<uint64_t>(left);
   const auto r = static_cast<uint64_t>(right);
   uint64_t bits = 0;
   if (op == LOAD_OP_AND) {
      bits = l & r;
   } else if (op == LOAD_OP_OR) {
      bits = l | r;
   } else {
      bits = l ^ r;
   }
   result = static_cast<double>(bits);
   return true;
}

/**
 * @brief Computes the scaled and weighted load of one host
 *
 * Evaluates a load formula, e.g. the load_formula of the scheduler configuration or a dynamic limit of a
 * resource quota set, for a host from its load values, consumables and complex values.
 *
 * @param load_formula the formula (containing no blanks)
 * @param global       the global host (`EH_Type`), may be nullptr
 * @param host         the host (`EH_Type`)
 * @param centry_list  the complex entry list (`CE_Type`)
 *
 * @return the load value the host list is sorted by, or #ERROR_LOAD_VAL on error - which sorts a host with
 *         incorrect load reporting to the end instead of to the front; also for an operand that is a number
 *         not starting with a digit or a point, not finite, or followed by text (CS-3472); also for a division
 *         by 0, a bit operator on an operand outside [0, 2^64) and a result that is not finite (CS-3479)
 */
double scaled_mixed_load(const char* load_formula, lListElem *global,
                         lListElem *host, const lList *centry_list)
{
   char *cp = nullptr;
   char *tf = nullptr;
   const char *ptr = nullptr;
   const char *ptr2 = nullptr;
   const char *op_ptr = nullptr;

   double val=0, val2=0;
   double load=0;
   int op_pos, next_op=LOAD_OP_NONE;
   char *lasts = nullptr;

   DENTER(TOP_LAYER);

   /* we'll use strtok ==> we need a safety copy */
   if ((tf = strdup(load_formula)) == nullptr) {
      DRETURN(ERROR_LOAD_VAL);
   }

   /* 
    * + and - have the lowest precedence. all else are equal,
    * thus formula is delimited by + or - signs
    * if the load formula begins with a "-" we need to multiply the
    * first load value with -1
    */
   if (tf[0] == '-') {
      next_op = LOAD_OP_MINUS;
   }

   for (cp=strtok_r(tf, "+-", &lasts); cp; cp = strtok_r(nullptr, "+-", &lasts)) {

      /* ---------------------------------------- */
      /* get scaled load value                    */
      /* determine 1st components value           */
      if (!ocs_load_formula_operand(cp, &ptr, &val, global, host, centry_list)) {
         sge_free(&tf);
         DRETURN(ERROR_LOAD_VAL);
      }

      /* ---------------------------------------- */
      /* for the load value                       */
      /* *ptr now contains the delimiting character for val */
      if (*ptr) {
         /* if the delimiter is not \0 it's got to be a operator -> find it */
         if (!(op_ptr = strchr(load_ops, *ptr))) {
            sge_free(&tf);
            DRETURN(ERROR_LOAD_VAL);
         }
         op_pos = (int) (op_ptr - load_ops);

         /* ------------------------------- */
         /* look for a weightening factors  */
         /* determine 2nd component's value */
         ptr++;
         // strict (CS-3472): text after the second operand was ignored ("num_proc*2abc" gave 8, "a*2*3" dropped
         // "*3") -> it is an error, as the validator refuses such a term anyway
         if (!ocs_load_formula_operand(ptr, &ptr2, &val2, global, host, centry_list) || *ptr2 != '\0') {
            sge_free(&tf);
            DRETURN(ERROR_LOAD_VAL);
         }

         /* ------------------------------- */
         /*  apply according load operator  */
         switch (op_pos) {
            case LOAD_OP_TIMES:
               val *= val2;
               break;
            case LOAD_OP_DIV:
               // CS-3479: a divisor of 0 made the load inf or nan and the order of the hosts undefined -> it is an
               // unusable load value
               if (val2 == 0.0) {
                  sge_free(&tf);
                  DRETURN(ERROR_LOAD_VAL);
               }
               val /= val2;
               break;
            case LOAD_OP_AND:
            case LOAD_OP_OR:
            case LOAD_OP_XOR:
               if (!ocs_load_formula_bit_op(op_pos, val, val2, val)) {
                  sge_free(&tf);
                  DRETURN(ERROR_LOAD_VAL);
               }
               break;
         }     /* switch (op_pos) */
      }     /* if (*ptr) */

      /* now we have the intermediate result from the subexpression in
       * between a + or - operator in val. next we've to add or
       * subtract from the current result value.
       */

      /* next_op is the next operation from the last run of the while loop.
       * thus next_op now is the operation to applied
       */
      switch (next_op) {
         case LOAD_OP_NONE:
            /* this is the first run -> just set load */
            load = val;
            break;
         case LOAD_OP_PLUS:
            load += val;
            break;
         case LOAD_OP_MINUS:
            load -= val;
            break;
      }

      /* determine next_op from the safety copy of the stripped formula */
      if (load_formula[cp-tf+strlen(cp)] == '+') {
         next_op = LOAD_OP_PLUS;
      }   
      else {
         next_op = LOAD_OP_MINUS;
      }   
   }

   sge_free(&tf);

   // CS-3479: a product or a quotient beyond the range of a double is infinite, which sorts like no other value
   if (!std::isfinite(load)) {
      DRETURN(ERROR_LOAD_VAL);
   }
   DRETURN(load);
}



/***********************************************************************

   get_load_value

 ***********************************************************************/
static int get_load_value(double *dvalp, lListElem *global, lListElem *host, const lList *centry_list, const char *attrname) 
{
   lListElem *cep;

   DENTER(TOP_LAYER);
   
   /* search complex */
   if (strchr(attrname, '$')) {
      attrname++;
   }

   if(!(cep = get_attribute_by_name(global, host, nullptr, attrname, centry_list, nullptr, DISPATCH_TIME_NOW, 0))){
      /* neither load nor consumable available for that host */
      DRETURN(1);
   }

   if (lGetUlong(cep, CE_pj_dominant) & DOMINANT_TYPE_VALUE) {
      *dvalp = lGetDouble(cep, CE_doubleval);
   } else {
      *dvalp = lGetDouble(cep, CE_pj_doubleval);
   }

   lFreeElem(&cep);

   /*
    * No value available.
    */

   DRETURN(0);
}
