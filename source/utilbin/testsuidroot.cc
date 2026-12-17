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

/** @file
 * @brief testsuidroot - verify that a setuid-root binary really gains root
 *
 * An installation check: some file systems are mounted `nosuid`, and then the
 * daemons fail later in ways that do not point at the mount option.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/types.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netdb.h>
#include <cstring>

#include "msg_utilbin.h"
#include "uti/sge_uidgid.h"

/**
 * @brief Test whether the set-user-id flag works for root on the file system of testsuidroot
 *
 * It might be disabled on NFS mounted file systems. testsuidroot must be owned by root and
 * have the suid flag set, e.g.
 * `-rwsr-xr-x   1 root     root        7632 Mar 21 09:23 testsuidroot`.
 *
 * Checks that the program was started under a uid != 0, that the effective uid is 0 and that
 * it can bind a privileged socket. A failing test is reported with an error message unless `-q`
 * is given.
 *
 * @param argc number of arguments
 * @param argv arguments; `-q` sets the quiet mode, no output is generated
 * @return 0 if all tests are OK, 1 if testsuidroot was started with uid 0, 2 if the effective
 *         uid is not 0, 3 if binding a privileged port fails
 */

int main(int argc, char *argv[]) {
   int sock;
   int res_port = 1023;
   int quiet = 0;

   if(argc == 2 && strcmp(argv[1], "-q") == 0) {
      quiet = 1;
   }
   if(getuid() == SGE_SUPERUSER_UID) {
      if(!quiet) {
         fprintf(stderr, MSG_SUIDROOT_START_BY_NONROOT, argv[0]);
         fprintf(stderr, "\n");
      }
      return 1;
   }
   if(geteuid() != SGE_SUPERUSER_UID) {
      if(!quiet) {
         fprintf(stderr, MSG_SUIDROOT_EFFECTIVE_USER_ROOT, argv[0]);
         fprintf(stderr, "\n");
      }
      return 2;
   }

   sock = rresvport(&res_port);
   if(sock == -1) {
      if(!quiet) {
         fprintf(stderr, MSG_SUIDROOT_BIND_PRIV_SOCK_FAILED, argv[0]);
         fprintf(stderr, "\n");
      }
      return 3;
   }

   shutdown(sock, 0);
   close(sock);

   return 0;
}
