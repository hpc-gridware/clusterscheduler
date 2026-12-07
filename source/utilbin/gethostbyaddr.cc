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
 * @brief gethostbyaddr - resolve an address through the commlib, as the daemons do
 *
 * A diagnostic: it uses the same resolution path and host aliasing as the
 * cluster itself, so its answer is the one the daemons will get.
 */
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "comm/cl_commlib.h"

#include "uti/sge_language.h"
#include "uti/sge_hostname.h"
#include "uti/sge_arch.h"
#include "uti/sge_stdlib.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/ocs_Version.h"

#include "msg_utilbin.h"

void usage() {
   fprintf(stderr, "Version: %s\n", ocs::Version::get_version_string().c_str());
   fprintf(stderr, "%s gethostbyaddr [-help|-name|-aname|-all]x.x.x.x\n", MSG_UTILBIN_USAGE);
   exit(1);
}

static int error_reported = 0;

/** @brief Print a commlib error of level ERROR to stderr and remember that one was reported
 * @param commlib_error the queued commlib error, may be nullptr
 * @return nothing
 */
static void gethostbyaddr_communication_error(const cl_application_error_list_elem_t *commlib_error) {
   if (commlib_error != nullptr) {
      switch (commlib_error->cl_err_type) {
         case CL_LOG_ERROR: {
            if (!commlib_error->cl_info.empty()) {
               fprintf(stderr, "%s: %s\n", cl_get_error_text(commlib_error->cl_error), commlib_error->cl_info.c_str());
            } else {
               fprintf(stderr, "%s\n", cl_get_error_text(commlib_error->cl_error));
            }
            error_reported = 1;
            break;
         }
         default: {
            break;
         }
      }
   }
}


/**
 * @brief gethostbyaddr - resolve an IPv4 address and print the host name, aliases and addresses
 *
 * Without an option the host name, the aliases and the addresses are printed.
 * `-name` prints only the host name, `-aname` only the name after host aliasing,
 * `-all` everything including the name after host aliasing.
 *
 * @param argc number of command line arguments
 * @param argv the command line arguments: an optional option and the address in dotted notation
 * @return 0 on success; on an error the process exits with 1
 */
int main(int argc, char *argv[]) {
   struct hostent *he = nullptr;
   int retval = CL_RETVAL_OK;
   char *ip_string = nullptr;
   char **tp = nullptr;
   char **tp2 = nullptr;
   int name_only = 0;
   int sge_aliasing = 0;
   int all_option = 0;
   int system_error = 0;

   struct in_addr addr;

   if (argc < 2) {
      usage();
   }

   ip_string = argv[1];
   if (!strcmp(argv[1], "-help")) {
      usage();
   }
   if (!strcmp(argv[1], "-name")) {
      if (argc != 3) {
         usage();
      }
      name_only = 1;
      ip_string = argv[2];
   }
   if (!strcmp(argv[1], "-aname")) {
      if (argc != 3) {
         usage();
      }
      name_only = 1;
      sge_aliasing = 1;
      ip_string = argv[2];
   }
   if (!strcmp(argv[1], "-all")) {
      if (argc != 3) {
         usage();
      }
      name_only = 0;
      sge_aliasing = 1;
      all_option = 1;
      ip_string = argv[2];
   }


   retval = cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr);
   if (retval != CL_RETVAL_OK) {
      fprintf(stderr, "%s\n", cl_get_error_text(retval));
      exit(1);
   }

   if (sge_aliasing) {
      // commlib keeps a copy of its own
      const std::string alias_path = sge_get_alias_path();
      cl_com_set_alias_file(alias_path.c_str());
   }

   retval = cl_com_set_error_func(gethostbyaddr_communication_error);
   if (retval != CL_RETVAL_OK) {
      fprintf(stderr, "%s\n", cl_get_error_text(retval));
      exit(1);
   }

   addr.s_addr = inet_addr(ip_string);

   char *resolved_name_raw = nullptr;
   retval = cl_com_cached_gethostbyaddr(&addr, &resolved_name_raw, &he, &system_error);
   // the resolved name is strdup'd by commlib
   ocs::uti::c_ptr<char> resolved_name{resolved_name_raw};
   if (retval != CL_RETVAL_OK) {
      cl_com_cleanup_commlib();
      if (error_reported == 0) {
         // cl_com_get_h_error_string() returns strdup'd memory or nullptr
         const ocs::uti::c_ptr<char> h_err_text{cl_com_get_h_error_string(system_error)};
         const char *err_text = h_err_text != nullptr ? h_err_text.get() : ocs_strerror(system_error);
         fprintf(stderr, "error resolving ip " SFQ ": %s (%s)\n",
                 ip_string != nullptr ? ip_string : "nullptr",
                 cl_get_error_text(retval), err_text);
      }
      exit(1);
   }

   if (he == nullptr) {
      fprintf(stderr, "%s\n", "could not get hostent struct");
   }

   if (name_only) {
      if (sge_aliasing) {
         if (resolved_name != nullptr) {
            printf("%s\n", resolved_name.get());
         } else {
            fprintf(stderr, "%s\n", "unexpected error");
            exit(1);
         }
      } else {
         if (he != nullptr) {
            printf("%s\n", he->h_name);
         } else {
            fprintf(stderr, "%s\n", "could not get hostent struct");
            exit(1);
         }
      }
   } else {
      if (he != nullptr) {
         printf(MSG_SYSTEM_HOSTNAMEIS_S, he->h_name);
         printf("\n");
      }

      if (resolved_name != nullptr && all_option) {
         printf("SGE name: %s\n", resolved_name.get());
         resolved_name.reset();
      }

      if (he != nullptr) {
         printf("%s", MSG_SYSTEM_ALIASES);

         for (tp = he->h_aliases; *tp; tp++)
            printf("%s ", *tp);
         printf("\n");

         printf("%s", MSG_SYSTEM_ADDRESSES);

         for (tp2 = he->h_addr_list; *tp2; tp2++)
            printf("%s ", inet_ntoa(*(struct in_addr *) *tp2)); /* inet_ntoa() is not MT save */
         printf("\n");
      }
   }
   sge_free_hostent(&he);
   resolved_name.reset();
   retval = cl_com_cleanup_commlib();
   if (retval != CL_RETVAL_OK) {
      fprintf(stderr, "%s\n", cl_get_error_text(retval));
      exit(1);
   }
   return 0;
}
