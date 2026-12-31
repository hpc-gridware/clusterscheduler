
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
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Manual test: host name resolution and its cache
 *
 * Takes a debug level and a list of host names on the command line and
 * resolves each, so the cache and the alias handling can be watched.
 *
 * Usage: `test_cl_hostname_list <DEBUGLEVEL> <hostnames...>`
 *
 * @note Not registered with ctest; run it by hand.
 */


#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <csignal>
#include <climits>

#include <arpa/inet.h>  /* for inet_makeaddr() */
#include <netinet/in.h>

#include "comm/cl_commlib.h"
#include "comm/ocs_HostList.h"

#include "uti/sge_stdlib.h"
#include "test_cl_number.h"

/** @brief Run the test
 *
 * Resolves the given host names and two fixed addresses through the commlib host cache, once a
 * second. Without -loops it runs until it is killed, to watch the cache over time; with -loops it
 * ends after that many rounds, as the testsuite runs it.
 *
 * @param argc argument count
 * @param argv arguments: [-loops <n>] <DEBUGLEVEL> hostnames
 * @return 0 on success, 1 on a usage error or failure
 */
extern int
main(int argc, char **argv) {
   int retval = 0;
   int arg = 0;
   struct in_addr addr;
   struct in_addr addr2;
   std::string rhost;
   int loops = INT_MAX;
   int first = 1; // index of DEBUGLEVEL

   if (argc > 2 && strcmp(argv[1], "-loops") == 0) {
      loops = ocs_test_cl_number<int>(argv[2], "argument 2");
      first = 3;
   }
   if (argc < first + 2 || loops <= 0) {
      printf("usage: test_cl_hostname_list [-loops <n>] <DEBUGLEVEL> hostnames\n");
      exit(1);
   }

   printf("commlib setup ...\n");
   if (ocs_test_cl_number<int>(argv[first], "debug level") > CL_LOG_OFF) {
      ocs_comm_enable_debug_messages();
   }
   retval = cl_com_setup_commlib(CL_NO_THREAD);
   printf("%s\n\n", ocs::comm::error_text(retval));

   printf("reslovling host addr 129.157.141.10 ...\n");
   addr = inet_makeaddr(129 * 256 + 157, 141 * 256 + 10);
   printf("ip addr: %s\n", inet_ntoa(addr));  /* inet_ntoa() is not MT save */
   addr2 = inet_makeaddr(192 * 256 + 168, 11 * 256 + 1);
   printf("ip addr2: %s\n", inet_ntoa(addr2));  /* inet_ntoa() is not MT save */



   while ((loops--) != 0) {
      arg = first + 1;
      printf("loop\n\n\n");
      while (argv[arg] != nullptr) {
         printf("resolving host \"%s\" ...\n", argv[arg]);
         retval = ocs::comm::HostResolve::cached_by_name(argv[arg], &rhost, nullptr, nullptr, nullptr);
         printf("%s\n", ocs::comm::error_text(retval));

         if (!rhost.empty()) {
            printf(" -> host resolved as \"%s\"\n", rhost.c_str());
         }

         printf("cl_com_gethostbyaddr ... %s\n", inet_ntoa(addr)); /* inet_ntoa() is not MT save */

         retval = ocs::comm::HostResolve::cached_by_addr(&addr, &rhost, nullptr, nullptr);
         printf("%s\n", ocs::comm::error_text(retval));

         if (retval == CL_RETVAL_OK) {
            printf(" -> host name is \"%s\"\n", rhost.c_str());
         }

         printf("cl_com_gethostbyaddr ... %s\n", inet_ntoa(addr2)); /* inet_ntoa() is not MT save */


         retval = ocs::comm::HostResolve::cached_by_addr(&addr2, &rhost, nullptr, nullptr);
         printf("%s\n", ocs::comm::error_text(retval));

         if (retval == CL_RETVAL_OK) {
            printf(" -> host name is \"%s\"\n", rhost.c_str());
         }

         printf("***********************************************************\n");
         arg++;
      }
      if (loops > 0) {
         sleep(1);
      }
   }


   printf("commlib cleanup ...\n");
   retval = cl_com_cleanup_commlib();
   printf("%s\n\n", ocs::comm::error_text(retval));


   printf("main done\n");
   return 0;
}
 




