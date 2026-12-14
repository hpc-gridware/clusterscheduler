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
 * @brief Sorting the execution hosts by the load formula
 *
 * The load formula of the scheduler configuration is an expression over load
 * values and complex attributes, e.g. `np_load_avg` or
 * `np_load_avg+0.5*mem_used`. scaled_mixed_load() evaluates it for one host
 * and sort_host_list() sorts the host list by the result, which is the order
 * in which hosts are then offered to a job.
 */
#include <cctype>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <optional>
#include <string>

#if !defined(DARWIN) && !defined(FREEBSD)
#   include <malloc.h>
#endif

#include "uti/ocs_Tokenizer.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_stdlib.h"

#include "sgeobj/sge_host.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_schedd_conf.h"
#include "tom/ocs_Element.h"

#include "sched/sge_select_queue.h"
#include "sched/sge_complex_schedd.h"

#include "sort_hosts.h"
#include "uti/ocs_Bits.h"
#include "uti/sge.h"

/** The operators the load formula parser knows, in the order of the LOAD_OP_* values */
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


/**
 * @brief The operators of the load formula
 *
 * The values other than #LOAD_OP_NONE are indices into `load_ops`, which holds
 * the character of each operator.
 */
enum {
        LOAD_OP_NONE=-1,   ///< No operator seen yet
        LOAD_OP_PLUS,      ///< Addition, `+`
        LOAD_OP_MINUS,     ///< Subtraction, `-`
        LOAD_OP_TIMES,     ///< Multiplication, `*`
        LOAD_OP_DIV,       ///< Division, `/`
        LOAD_OP_AND,       ///< Bitwise and, `&`
        LOAD_OP_OR,        ///< Bitwise or, `|`
        LOAD_OP_XOR        ///< Bitwise exclusive or, `^`
};

/* prototypes */
static int get_load_value(double *dvalp, ocs::tom::ConstElement<ocs::tom::EH> global,
                          ocs::tom::ConstElement<ocs::tom::EH> host, ocs::tom::ConstList<ocs::tom::CE> centry_list,
                          ocs::tom::ConstList<ocs::tom::CE> load_adjustments, const char *attrname);

/**
 * @brief Reads one operand of a load formula term, either a number or the name of a complex
 *
 * An operand is a number only when it starts with a digit or a point; the number is read as a prefix,
 * the operator after it ends it. Everything else is the name of a complex, which ends at the next
 * operator or at the end of the term.
 *
 * @param[in]  text             the operand, followed by an operator or the end of the term
 * @param[out] end              receives the first character after the operand
 * @param[out] val              receives the value of the operand
 * @param[in]  global           the global host
 * @param[in]  host             the host (`EH`)
 * @param[in]  centry_list      the complex entry list (`CE`)
 * @param[in]  load_adjustments the job load adjustments of the scheduler configuration (`CE`)
 *
 * @return true if the operand has a value, false if a number is malformed or not finite, or the host
 *         has no value for the complex
 */
static bool
ocs_load_formula_operand(const char *const text, const char **const end, double *const val,
                         const ocs::tom::ConstElement<ocs::tom::EH> global,
                         const ocs::tom::ConstElement<ocs::tom::EH> host,
                         const ocs::tom::ConstList<ocs::tom::CE> centry_list,
                         const ocs::tom::ConstList<ocs::tom::CE> load_adjustments) {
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
   if (get_load_value(val, global, host, centry_list, load_adjustments, name.c_str()) != 0) {
      return false;
   }
   *end = text + length;
   return true;
}

/**
 * @brief Sorts the host list by the load evaluation formula
 *
 * The formula is taken from the scheduler configuration. The global host is
 * left where it is - it is not a candidate for a job.
 *
 * @param[in,out] hl          the host list to be sorted (`EH`), sorted
 *                            in place
 * @param[in]     centry_list the complex entry list (`CE`)
 *
 * @return 0 on success, -1 otherwise
 */
int sort_host_list(const ocs::tom::List<ocs::tom::EH> hl, const ocs::tom::ConstList<ocs::tom::CE> centry_list) {
   DENTER(TOP_LAYER);
   const auto global = ocs::tom::ConstElement<ocs::tom::EH>::from_typed(host_list_locate(hl, SGE_GLOBAL_NAME));
   const std::optional<std::string> load_formula = sconf_get_load_formula();

   for (const auto hlp : hl) {
      if (hlp == global) {
         continue;
      }

      /* build complexes for that host */
      double load = scaled_mixed_load(load_formula ? load_formula->c_str() : nullptr, global, hlp, centry_list,
                                      ocs::tom::ConstList<ocs::tom::CE>());
      hlp.set<EH_sort_value>(load);
      DPRINTF("%s: %f\n", hlp.get<EH_name>().c_str(), load);
   }

   // as lPSortList() did, an absent list is an error
   if (hl == nullptr) {
      DRETURN(-1);
   }
   hl.sort<ocs::tom::asc<EH_sort_value>>();
   DRETURN(0);
}


/**
 * @brief Applies a bit operator of the load formula to two operands
 *
 * Both operands are taken as unsigned 64 bit integers, their fraction cut off (CS-3479): the cast to uint32_t cut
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
 * The load formula is evaluated against the host's load values and its load
 * scaling list, so the result is comparable between hosts of different size.
 * The load correction of correct_load() is already contained in the values
 * this reads.
 *
 * @param[in] load_formula the load evaluation formula, without blanks
 * @param[in] global       the global host, for the globally reported values
 * @param[in] host         the host to compute the load for (`EH`)
 * @param[in] centry_list  the complex entry list (`CE`)
 * @param[in] load_adjustments the job load adjustments of the scheduler
 *                         configuration (`CE`); nullptr fetches them
 *                         from the data store of the calling thread
 *
 * @return the load value the host list is sorted by, or #ERROR_LOAD_VAL on
 *         error - which sorts a host with incorrect load reporting to the end
 *         instead of to the front; also for a division by 0, a bit operator
 *         on an operand outside [0, 2^64) and a result that is not finite
 *         (CS-3479)
 */
double scaled_mixed_load(const char *load_formula, const ocs::tom::ConstElement<ocs::tom::EH> global,
                         const ocs::tom::ConstElement<ocs::tom::EH> host,
                         const ocs::tom::ConstList<ocs::tom::CE> centry_list,
                         const ocs::tom::ConstList<ocs::tom::CE> load_adjustments) {
   DENTER(TOP_LAYER);

   const char *ptr = nullptr;
   const char *ptr2 = nullptr;
   const char *op_ptr = nullptr;

   double val=0, val2=0;
   double load=0;
   int op_pos, next_op=LOAD_OP_NONE;

   /* 
    * + and - have the lowest precedence. all else are equal,
    * thus formula is delimited by + or - signs
    * if the load formula begins with a "-" we need to multiply the
    * first load value with -1
    */
   if (load_formula[0] == '-') {
      next_op = LOAD_OP_MINUS;
   }

   // the current subexpression as a C string: strtod() and strcspn() stop at its end
   std::string term;
   for (const std::string_view term_view : ocs::uti::Tokens(load_formula, "+-")) {
      term.assign(term_view);

      /* ---------------------------------------- */
      /* get scaled load value                    */
      /* determine 1st components value           */
      if (!ocs_load_formula_operand(term.c_str(), &ptr, &val, global, host, centry_list, load_adjustments)) {
         DRETURN(ERROR_LOAD_VAL);
      }

      /* ---------------------------------------- */
      /* for the load value                       */
      /* *ptr now contains the delimiting character for val */
      if (*ptr) {
         /* if the delimiter is not \0 it's got to be a operator -> find it */
         if (!(op_ptr = strchr(load_ops, *ptr))) {
            DRETURN(ERROR_LOAD_VAL);
         }
         op_pos = (int) (op_ptr - load_ops);

         /* ------------------------------- */
         /* look for a weightening factors  */
         /* determine 2nd component's value */
         ptr++;
         // strict (CS-3472): text after the second operand was ignored ("num_proc*2abc" gave 8, "a*2*3" dropped
         // "*3") -> it is an error, as the validator refuses such a term anyway
         if (!ocs_load_formula_operand(ptr, &ptr2, &val2, global, host, centry_list, load_adjustments) ||
             *ptr2 != '\0') {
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
                  DRETURN(ERROR_LOAD_VAL);
               }
               val /= val2;
               break;
            case LOAD_OP_AND:
            case LOAD_OP_OR:
            case LOAD_OP_XOR:
               if (!ocs_load_formula_bit_op(op_pos, val, val2, val)) {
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

      /* determine next_op from the character of the formula that ended the subexpression */
      if (term_view.data()[term_view.size()] == '+') {
         next_op = LOAD_OP_PLUS;
      }   
      else {
         next_op = LOAD_OP_MINUS;
      }   
   }

   // CS-3479: a product or a quotient beyond the range of a double is infinite, which sorts like no other value
   if (!std::isfinite(load)) {
      DRETURN(ERROR_LOAD_VAL);
   }
   DRETURN(load);
}


/**
 * @brief Reads the load value of one attribute of a host, resolved over the host and the global host
 *
 * @param[out] dvalp            receives the value
 * @param[in]  global           the global host
 * @param[in]  host             the host (`EH`)
 * @param[in]  centry_list      the complex entry list (`CE`)
 * @param[in]  load_adjustments the job load adjustments of the scheduler configuration (`CE`); nullptr
 *                              fetches them from the data store of the calling thread
 * @param[in]  attrname         the attribute, optionally with a leading `$`
 *
 * @return 0 if a value was found, 1 if the host has neither a load value nor a consumable of that name
 */
static int get_load_value(double *dvalp, const ocs::tom::ConstElement<ocs::tom::EH> global,
                          const ocs::tom::ConstElement<ocs::tom::EH> host,
                          const ocs::tom::ConstList<ocs::tom::CE> centry_list,
                          const ocs::tom::ConstList<ocs::tom::CE> load_adjustments, const char *attrname) {
   DENTER(TOP_LAYER);

   /* search complex */
   if (strchr(attrname, '$')) {
      attrname++;
   }

   const auto cep = get_attribute_by_name(global, host, ocs::tom::ConstElement<ocs::tom::QU>(), attrname, centry_list,
                                          load_adjustments, DISPATCH_TIME_NOW, 0);
   if (cep == nullptr) {
      /* neither load nor consumable available for that host */
      DRETURN(1);
   }

   if (ocs::uti::has_all(cep->get<CE_pj_dominant>(), DOMINANT_TYPE_VALUE)) {
      *dvalp = cep->get<CE_doubleval>();
   } else {
      *dvalp = cep->get<CE_pj_doubleval>();
   }

   DRETURN(0);
}
