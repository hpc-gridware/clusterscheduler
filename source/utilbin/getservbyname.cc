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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief getservbyname - look up a TCP service port, or check that a port is free
 */
#include <cstdio>
#include <sys/types.h>
#include <netdb.h>
#include <cstring>
#include <netinet/in.h>
#include <cstdlib>

#include "msg_utilbin.h"
#include <cinttypes>

#include "uti/ocs_parse_number.h"

#include "sgeobj/ocs_Version.h"

void usage() {
   fprintf(stderr, "Version: %s\n", ocs::Version::get_version_string().c_str());
   fprintf(stderr, "%s\n getservbyname [-help|-number] service | -check port_number\n\n%s\n",MSG_UTILBIN_USAGE, MSG_COMMAND_USAGE_GETSERVBYNAME );
   /*fprintf(stderr, "       get number of a tcp service\n"); */
   exit(1);
}

/**
 * @brief Print the port of a tcp service, or the service of a port with `-check`
 *
 * The port of `-check` is parsed strictly since CS-3438: a value that is no port number is reported as a port
 * that is not in use.
 *
 * @param argc argument count
 * @param argv `[-help|-number] service` or `-check port_number`
 * @return does not return, exits with 0 on success and 1 on an error
 */
int main(int argc, char *argv[]) {
   int retry = 5;
   int number_only = 0;
   int check_port = 0;
   struct servent *se = nullptr;


   if (argc < 2 || argc > 3)
      usage();

   if (!strcmp(argv[1], "-number"))
      number_only = 1;

   if (!strcmp(argv[1], "-check"))
      check_port = 1;

   if (!strcmp(argv[1], "-help"))
      usage();

   if (check_port) {
      // strict (CS-3438): a port that is no number from 0 to 65535 is not in use, atoi() took "6444x" as 6444
      int port = -1;
      if (!ocs::uti::parse_number(argv[1 + check_port], port) || port < 0 || port > 65535) {
         fprintf(stderr, MSG_SYSTEM_PORTNOTINUSE_S, argv[1 + check_port]);
         fprintf(stderr, "\n");
         exit(1);
      }
      while (retry-- && !((se = getservbyport(htons(port), "tcp"))));
      if (!se) {
         fprintf(stderr, MSG_SYSTEM_PORTNOTINUSE_S, argv[1 + check_port]);
         fprintf(stderr, "\n");
         exit(1);
      } else {
         printf("%s\n", se->s_name);
         exit(0);
      }
   } else {
      while (retry-- && !((se = getservbyname(argv[1 + number_only], "tcp"))));
      if (!se) {
         fprintf(stderr, MSG_SYSTEM_SERVICENOTFOUND_S, argv[1 + number_only]);
         fprintf(stderr, "\n");
         exit(1);
      }

      if (number_only) {
         printf("%d\n", ntohs(se->s_port));
         exit(0);
      }

      printf("%s %d\n", argv[1], ntohs(se->s_port));
      exit(0);
   }
   return 0;
}
