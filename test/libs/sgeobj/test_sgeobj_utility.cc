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

#include <cstdio>
#include <cstring>

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_mailrec.h"
#include "sgeobj/sge_utility.h"

#include "basis_types.h"

/**
 * @brief The mail list of a job is written for the shepherd within the given buffer (CS-3560) [T49-T50]
 *
 * The size check of mailrec_unparse() never counted what was already written, so a list longer than the buffer
 * overflowed it. Every address fits on its own, the list as a whole does not; nothing may be written behind the
 * given size, and the addresses that fit are kept, as the size check intends.
 *
 * @return the number of failed checks
 */
static int
test_mailrec_unparse() {
   int failed = 0;
   lList *many = nullptr;
   const int rc_many = mailrec_parse(&many, "aaaa@h,bbbb@h,cccc@h");
   char guarded[64];
   memset(guarded, 'X', sizeof(guarded));
   const int rc_short = mailrec_unparse(many, guarded, 12);
   bool guard_intact = true;
   for (size_t i = 12; i < sizeof(guarded); i++) {
      guard_intact = guard_intact && guarded[i] == 'X';
   }
   if (!(rc_many == 0 && rc_short == 1 && guard_intact)) {
      printf("[T49] a list longer than the buffer is not reported or written behind it (CS-3560)\n");
      failed++;
   }
   if (strncmp(guarded, "aaaa@h", sizeof("aaaa@h")) != 0) {
      printf("[T50] the addresses that fit are not kept (CS-3560)\n");
      failed++;
   }
   lFreeList(&many);
   return failed;
}

int main(int argc, char *argv[])
{
   lList *answer_list = nullptr;

   int i=0, ret=0;

   static const char* denied[] = {
      "forbiddencharacterwithing@thestring",
      ".forbiddencharacteratthebeginning",
      "TEMPLATE",
      "ALL",
      "NONE",
      "thisisawordwithmorethanfivehundredandtwelvecharactersitishardtowritesomethinglongbecauseidontknwowhatishouldwritesoidecidedtowritedownashortstoryaboutanythingwhichisnotrealonceuponatimetherewasalittlesoftwareprogrammerhewasinsanebecausehehastofindwordswhicharelongerthanfivehunderdandtwelvecharactersandhefoundithardtowritesuchlongwordsbuthediditandhedecidedtowritedownashortstoryaboutalittleprogrammerasoftwareprogrammerwhohastowritetestsfortestingfunctionwhichteststehlengthofstringsandaftmanymanymanycharactershesolvedtheproblem",
      "bla%sfoo",
      nullptr
   };

   static const char* allowed[] = {
      "forbiddencharacterwithingthestring",
      "forbiddencharacteratthebeginning",
      "EMPLATE",
      "boutanythingwhichisnotrealonceuponatimetherewasalittlesoftwareprogrammerhewasinsanebecausehehastofindwordswhicharelongerthanfivehunderdandtwelvecharactersandhefoundithardtowritesuchlongwordsbuthediditandhedecidedtowritedownashortstoryaboutalittleprogrammerasoftwareprogrammerwhohastowritetestsfortestingfunctionwhichteststehlengthofstringsandaftmanymanymanycharactershesolvedtheproblem",
      nullptr
   };

   for (i=0; denied[i] != nullptr; i++) {
      if (verify_str_key(
            &answer_list, denied[i], MAX_VERIFY_STRING, "test", KEY_TABLE) == STATUS_OK) {
         printf("%s should be forbidden\n",  denied[i]);
         ret++;
      }
   }

   for (i=0; allowed[i] != nullptr; i++) {
      if (verify_str_key(
            &answer_list, allowed[i], MAX_VERIFY_STRING, "test", KEY_TABLE) != STATUS_OK) {
         printf("%s should be allowed\n",  allowed[i]);
         ret++;
      }
   }

   ret += test_mailrec_unparse();

   if (ret == 0) {
      printf("PASS: test solved!\n");
   } else {
      printf("FAILED: test NOT solved!\n");
   }

   lFreeList(&answer_list);

   return ret;

}

