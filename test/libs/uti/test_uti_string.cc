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
 *  Portions of this software are Copyright (c) 2024-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "sge_string.h"

bool test_sge_str_move_left() {
   bool ret = true;

   //const char *sge_str_move_left(char *start, char *substr);
   char buffer[] = "123 456 789";
   if (sge_str_move_left(nullptr, nullptr) != nullptr ||
       sge_str_move_left(buffer, nullptr) != nullptr ||
       sge_str_move_left(nullptr, buffer) != nullptr) {
      fprintf(stderr, "sge_str_move_left: should return nullptr on nullptr argument\n");
      ret = false;
   }

   if (sge_str_move_left(buffer, buffer -5) != nullptr) {
      fprintf(stderr, "sge_str_move_left: should return nullptr on substr < start\n");
      ret = false;
   }

   const char *result = sge_str_move_left(buffer, buffer);
   if (result != buffer) {
      fprintf(stderr, "sge_str_move_left: should return buffer on substr == start == buffer\n");
      ret = false;
   }
   if (strcmp(result, "123 456 789") != 0) {
      fprintf(stderr, "sge_str_move_left: substr == start == buffer didn't return unmodified buffer but \"%s\"\n", result);
      ret = false;
   }

   result = sge_str_move_left(buffer, buffer + 4);
   if (result != buffer ||
       strcmp(buffer, "456 789") != 0) {
      fprintf(stderr, "sge_str_move_left: expected \"456 789\" but got \"%s\"\n", result);
      ret = false;
   }

   result = sge_str_move_left(buffer + 2, buffer + 4);
   if (result != buffer + 2) {
      fprintf(stderr, "sge_str_move_left: result should be buffer + 2: %p, but is %p\n",
              (void *)(buffer + 2), (void *)result);
      ret = false;
   }
   if (strcmp(buffer, "45789") != 0) {
      fprintf(stderr, "sge_str_move_left: expected \"45789\" but got \"%s\"\n", result);
      ret = false;
   }

   if (ret) {
      printf("sge_str_move_left: succeeded");
   } else {
      fprintf(stderr, "sge_str_move_left: failed");
   }

   return ret;
}

/**
 * @brief Tests sge_strtok() including the continuation form (str == nullptr).
 *
 * @return true if all checks passed, false otherwise
 */
static bool test_sge_strtok() {
   bool ret = true;

   const char *expected[] = {"a", "b", "c"};
   const char *t = sge_strtok("a:b:c", ":");
   for (const char *e : expected) {
      if (t == nullptr || strcmp(t, e) != 0) {
         fprintf(stderr, "sge_strtok: expected \"%s\" but got \"%s\"\n", e, t != nullptr ? t : "(null)");
         ret = false;
      }
      t = sge_strtok(nullptr, ":");
   }
   if (t != nullptr) {
      fprintf(stderr, "sge_strtok: expected nullptr after the last token but got \"%s\"\n", t);
      ret = false;
   }

   printf("sge_strtok: %s\n", ret ? "succeeded" : "failed");
   return ret;
}

/**
 * @brief Tests sge_jobname().
 *
 * sge_jobname() re-tokenizes a pointer into sge_strtok()'s own static buffer
 * (first on ';', then on ' '), which is the overlapping copy fixed by CS-2362.
 * Under ASAN/UBSan these cases detect a regression of that overlap.
 *
 * @return true if all checks passed, false otherwise
 */
static bool test_sge_jobname() {
   bool ret = true;

   struct {
      const char *input;
      const char *expected;
   } cases[] = {
      {"cd /home/me/5five; hostname", "cd"},
      {"cat /tmp/5five", "cat"},
      {"bla;blub", "bla"},
      {"a b", "a"},
      {"/home/me/4Ujob", "4Ujob"},
   };
   for (const auto &c : cases) {
      const char *result = sge_jobname(c.input);
      if (result == nullptr || strcmp(result, c.expected) != 0) {
         fprintf(stderr, "sge_jobname(\"%s\"): expected \"%s\" but got \"%s\"\n",
                 c.input, c.expected, result != nullptr ? result : "(null)");
         ret = false;
      }
   }
   if (sge_jobname(nullptr) != nullptr) {
      fprintf(stderr, "sge_jobname(nullptr): expected nullptr\n");
      ret = false;
   }
   if (sge_jobname("") != nullptr) {
      fprintf(stderr, "sge_jobname(\"\"): expected nullptr\n");
      ret = false;
   }

   printf("sge_jobname: %s\n", ret ? "succeeded" : "failed");
   return ret;
}

int main(int argc, char *argv[]) {
   bool ret = true;

   char buffer[10];

   sge_strlcpy(buffer, "12345678901234567890", sizeof(buffer));
   printf("%2d %s\n", (int) strlen(buffer), buffer);
   if (strlen(buffer) != 9) {
      fprintf(stderr, "strlen after sge_strlcpy should be 9\n");
      ret = false;
   }

   sge_strlcpy(buffer, "1234", sizeof(buffer));
   sge_strlcat(buffer, "1234", sizeof(buffer));
   printf("%s\n", buffer);
   if (strcmp(buffer, "12341234") != 0) {
      fprintf(stderr, "sge_strlcat(1) failed\n");
      ret = false;
   }

   sge_strlcat(buffer, "1234", sizeof(buffer));
   printf("%s\n", buffer);
   if (strcmp(buffer, "123412341") != 0) {
      fprintf(stderr, "sge_strlcat(1) failed\n");
      ret = false;
   }

   sge_strlcat(buffer, "1234", sizeof(buffer));
   printf("%s\n", buffer);
   if (strcmp(buffer, "123412341") != 0) {
      fprintf(stderr, "sge_strlcat(1) failed\n");
      ret = false;
   }

   if (!test_sge_str_move_left()) {
      ret = false;
   }
   if (!test_sge_strtok()) {
      ret = false;
   }
   if (!test_sge_jobname()) {
      ret = false;
   }

   return ret ? EXIT_SUCCESS : EXIT_FAILURE;
}
