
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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Manual test: reproducers for individual reported issues
 *
 * Takes an issue number on the command line and runs the reproducer for it.
 *
 * Usage: `test_commlib_issue <issue number>`
 *
 * @note Not registered with ctest; run it by hand.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <csignal>
#include <sys/time.h>
#include <sys/resource.h>

#include "comm/cl_commlib.h"
#include "uti/sge_profiling.h"
#include "test_cl_number.h"

/** @brief Note the signal so the reproducer can leave
 * @param sig the signal that arrived
 */
void sighandler_issue_tests(int sig);

static int do_shutdown = 0;
static long issue_list[] = {2728, 0};
static const char *issue_desc[] = {"Commlib does not compare hosts with strcasecmp", nullptr};

void sighandler_issue_tests(int sig) {
   if (sig == SIGPIPE) {
      return;
   }

   if (sig == SIGHUP) {
      return;
   }
   do_shutdown = 1;
}

/** @brief Print how to call the program and exit */
void usage() {
   long i = 0;
   printf("usage: test_commlib_issue [ISSUE_NR]\n");
   printf("supported issues are:\n");
   while (issue_list[i] != 0) {
      printf("issue %ld - %s\n", issue_list[i], issue_desc[i]);
      i++;
   }
}

/** @brief Reproducer for issue 2728
 * @return 0 on success
 */
int issue_2728_test() {
   const char *host1 = "Foo.domain.Net";
   const char *host2 = "foo.domain.net";
   const char *host3 = "notFoo";
   int retval = CL_RETVAL_UNKNOWN;

   printf("issue 2728 test ...\n");

   printf("Comparing host \"%s\" with host \"%s\": ", host1, host2);
   retval = ocs::comm::HostResolve::compare(host1, host2);
   if (retval != CL_RETVAL_OK) {
      printf("hosts are not equal - this is issue 2728!\n");
      return 1;
   }
   printf("host are equal as expected!\n");


   printf("Comparing host \"%s\" with host \"%s\": ", host1, host3);
   retval = ocs::comm::HostResolve::compare(host1, host3);
   if (retval == CL_RETVAL_OK) {
      printf("hosts are equal - this is error!\n");
      return 1;
   }
   printf("host are not equal as expected!\n");

   return 0;
}

/** @brief Run the reproducer for one issue
 * @param nr which issue
 * @return 0 when the reproducer ran
 */
int run_test(long nr) {
   int test_result = 0;
   printf("running test for issue %ld - %s\n", issue_list[nr], issue_desc[nr]);
   switch (issue_list[nr]) {
      case 2728: {
         test_result = issue_2728_test();
         break;
      }
      default: {
         printf("Unknown issue %ld\n", issue_list[nr]);
         test_result = 1;
         break;
      }
   }

   if (test_result == 0) {
      printf("ok!\n");
   } else {
      printf("failed!\n");
   }
   return test_result;
}

/** @brief Run the test
 * @param argc argument count
 * @param argv arguments
 * @return 0 on success, 1 on a usage error or failure
 */
extern int main(int argc, char **argv) {
   struct sigaction sa;
   int test_result = 0;
   bool issue_found = false;
   long i = 0;
   long issue = -1;
   bool do_all = false;

   if (argc == 1) {
      do_all = true;
   } else if (argc != 2) {
      usage();
      exit(1);
   }

   if (!do_all) {
      issue = ocs_test_cl_number<long>(argv[1], "argument 1");
      i = 0;
      while (issue_list[i] != 0) {
         if (issue_list[i] == issue) {
            issue_found = true;
            break;
         }
         i++;
      }

      if (!issue_found) {
         printf("Issue test %ld not found!\n\n", issue);
         usage();
         exit(1);
      }
   }

   /* setup signalhandling */

   memset(&sa, 0, sizeof(sa));
   sa.sa_handler = sighandler_issue_tests;  /* one handler for all signals */
   sigemptyset(&sa.sa_mask);
   sigaction(SIGINT, &sa, nullptr);
   sigaction(SIGTERM, &sa, nullptr);
   sigaction(SIGHUP, &sa, nullptr);
   sigaction(SIGPIPE, &sa, nullptr);
   printf("commlib setup ...\n");
   cl_com_setup_commlib(CL_RW_THREAD);

   if (!do_all) {
      test_result = run_test(i);
   } else {
      i = 0;
      while (issue_list[i] != 0 && test_result == 0 && do_shutdown == 0) {
         test_result = run_test(i);
         i++;
      }
      if (do_shutdown != 0) {
         test_result = 100;
      }
   }

   printf("commlib cleanup ...\n");
   cl_com_cleanup_commlib();

   printf("main done\n");
   return test_result;
}



