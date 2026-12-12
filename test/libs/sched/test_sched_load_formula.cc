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
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/cull/sge_all_listsL.h"

#include "sort_hosts.h"

typedef struct {
   const char *formula;
   double value;
} filter_test_t;

int main(int argc, char *argv[])
{
   int pos_tests_failed = 0;
   int neg_tests_failed = 0;
   int i = 0;
   lList *answer_list = nullptr;


   filter_test_t positiv_test[] = {
      {"num_proc", 4}, 
      {"$num_proc", 4},
      {"$num_proc*2", 8},
      {"$num_proc*0.5", 2.0},
      {"num_proc*2", 8},
      {"num_proc+1", 5}, 
      {"$num_proc-2", 2}, 
      {"$num_proc+0.1", 4.1}, 
      {"1+$num_proc+0.1", 5.1}, 
      // CS-3472: complexes whose names strtod() reads as inf or nan, numbers starting with a point or with an
      // exponent
      {"infiniband", 2},
      {"num_proc+infiniband", 6},
      {"nanoseconds", 3},
      {"num_proc*.5", 2},
      {"num_proc*1e1", 40},
      {nullptr, 0}
   };

   // CS-3472: formulas the scheduler evaluates to the error load value instead of nan, inf or a value that
   // ignores part of the formula
   const char *error_value_test[] = {
      "num_proc*nan",
      "num_proc*inf",
      "num_proc+nan",
      "num_proc*1e999",
      "4x+num_proc",
      "num_proc*.",
      "num_proc*2abc",
      "num_proc*2*3",
      // CS-3479: a division by 0, a bit operator on a negative operand or one beyond 64 bit, an infinite result
      "num_proc/0",
      "num_proc/zero",
      "num_proc+zero/0",
      "neg&1",
      "num_proc|1e30",
      "num_proc*1e308",
      nullptr
   };

   // CS-3479: the division and the bit operators, these on 64 bit (big = 2^33 was cut to 32 bit before)
   const double big = 8589934592.0;
   const filter_test_t value_test[] = {
      {"num_proc/2", 2},
      {"num_proc&6", 4},
      {"num_proc^5", 1},
      {"big|1", big + 1},
      {"big&big", big},
      {"big^1", big + 1},
      {nullptr, 0}
   };

   filter_test_t negativ_test[] = {
      {"2*num_proc", 0}, 
      {"2,0+num_proc", 0}, 
      {"none", 0}, 
      // CS-3472: weights and terms the scheduler cannot evaluate
      {"num_proc*nan", 0},
      {"num_proc*inf", 0},
      {"num_proc+nan", 0},
      {nullptr, 0}
   };

   lList *centry_list;
   lList *host_centry_list;
   lListElem *centry;
   lListElem *host;

   DENTER_MAIN(TOP_LAYER, "test_sge_load_formula");

   lInit(nmv);

   /* set up centry */
   centry_list = lCreateList("", CE_Type);
   centry = lCreateElem(CE_Type);
   lSetString(centry, CE_name, "num_proc");
   lSetString(centry, CE_stringval, "4");
   lSetDouble(centry, CE_doubleval, 4);
   lAppendElem(centry_list, centry);

   // complexes whose names strtod() reads as "inf" and "nan" (CS-3472)
   lListElem *ib_centry = lCreateElem(CE_Type);
   lSetString(ib_centry, CE_name, "infiniband");
   lSetString(ib_centry, CE_stringval, "2");
   lSetDouble(ib_centry, CE_doubleval, 2);
   lAppendElem(centry_list, ib_centry);
   lListElem *ns_centry = lCreateElem(CE_Type);
   lSetString(ns_centry, CE_name, "nanoseconds");
   lSetString(ns_centry, CE_stringval, "3");
   lSetDouble(ns_centry, CE_doubleval, 3);
   lAppendElem(centry_list, ns_centry);

   // complexes for the division and the bit operators (CS-3479): zero = 0, big = 2^33, neg = -1
   const struct {
      const char *name;
      const char *text;
      double value;
   } more_centries[] = {{"zero", "0", 0.0}, {"big", "8589934592", big}, {"neg", "-1", -1.0}};
   for (const auto &more : more_centries) {
      lListElem *more_centry = lCreateElem(CE_Type);
      lSetString(more_centry, CE_name, more.name);
      lSetString(more_centry, CE_stringval, more.text);
      lSetDouble(more_centry, CE_doubleval, more.value);
      lAppendElem(centry_list, more_centry);
   }

   /* set up host */
   host_centry_list = lCreateList("", CE_Type);
   lAppendElem(host_centry_list, lCopyElem(centry));
   lAppendElem(host_centry_list, lCopyElem(ib_centry));
   lAppendElem(host_centry_list, lCopyElem(ns_centry));
   for (const auto &more : more_centries) {
      lAppendElem(host_centry_list, lCopyElem(lGetElemStr(centry_list, CE_name, more.name)));
   }
   host = lCreateElem(EH_Type);
   lSetList(host, EH_consumable_config_list, host_centry_list);

   for (i=0; ; i++){
      double val;
      if (positiv_test[i].formula == nullptr) {
         break;
      }
      if (!validate_load_formula(positiv_test[i].formula, &answer_list, centry_list, "load_formula")) {
         answer_list_output(&answer_list);
         pos_tests_failed++;
      }

      val = scaled_mixed_load(positiv_test[i].formula, nullptr, host, centry_list);
      if (val != positiv_test[i].value) {
         printf("got %f, but expected %f(%g,%g)\n", val, positiv_test[i].value, val, positiv_test[i].value);
         pos_tests_failed++;
      }
   }
   
   for (i=0; ; i++){
     if (negativ_test[i].formula == nullptr) {
         break;
      }
      if (validate_load_formula(negativ_test[i].formula, &answer_list, centry_list, "load_formula")) {
         printf("load_formula \"%s\" returned no error\n", negativ_test[i].formula);
         neg_tests_failed++;
      }
      lFreeList(&answer_list);
   }

   for (i = 0; error_value_test[i] != nullptr; i++) {
      const double val = scaled_mixed_load(error_value_test[i], nullptr, host, centry_list);
      if (val != ERROR_LOAD_VAL) {
         printf("load_formula \"%s\" evaluated to %f instead of the error load value\n", error_value_test[i], val);
         neg_tests_failed++;
      }
   }

   for (i = 0; value_test[i].formula != nullptr; i++) {
      const double val = scaled_mixed_load(value_test[i].formula, nullptr, host, centry_list);
      if (val != value_test[i].value) {
         printf("load_formula \"%s\" evaluated to %f instead of %f\n", value_test[i].formula, val,
                value_test[i].value);
         pos_tests_failed++;
      }
   }

   // CS-3472: a complex named like a number word is read as that complex also as a weight, which the scheduler
   // evaluates although the validator takes only numbers as weights
   {
      const double val = scaled_mixed_load("num_proc*infiniband", nullptr, host, centry_list);
      if (val != 8) {
         printf("load_formula \"num_proc*infiniband\" evaluated to %f instead of 8\n", val);
         pos_tests_failed++;
      }
   }

   // CS-3472: without a complex list, as for a configuration read from the spool, a weight "nan" stored by an
   // earlier version is still read rather than refused
   if (!validate_load_formula("num_proc*nan", &answer_list, nullptr, "load_formula")) {
      printf("load_formula \"num_proc*nan\" was refused without a complex list\n");
      answer_list_output(&answer_list);
      pos_tests_failed++;
   }
   lFreeList(&answer_list);

   lFreeList(&centry_list);
   lFreeElem(&host);

   printf("\n");
   printf("%d positiv test(s) failed\n", pos_tests_failed);
   printf("%d negativ test(s) failed\n", neg_tests_failed);

   DRETURN(pos_tests_failed + neg_tests_failed);
}
