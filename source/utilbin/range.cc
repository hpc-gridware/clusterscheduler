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
 * @brief range - expand a lower/upper pair into the numbers between them
 */
#include <cstdio>
#include <cstdlib>
#include "msg_utilbin.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_language.h"

void usage() {
   fprintf(stderr, "%s range lower upper\n",MSG_UTILBIN_USAGE);
}

/**
 * @brief Print the numbers from lower to upper, one per line
 *
 * @param argc argument count
 * @param argv `range lower upper`; both must be numbers (strict since CS-3438)
 * @return 0 on success, -1 on a usage error
 */
int main(int argc, char *argv[]) {
   int i, min, max;


#ifdef __SGE_COMPILE_WITH_GETTEXT__ 
    /* init language output for gettext() , it will use the right language */
   sge_init_language_func((gettext_func_type)        gettext,
                         (setlocale_func_type)      setlocale,
                         (bindtextdomain_func_type) bindtextdomain,
                         (textdomain_func_type)     textdomain);
   sge_init_language(nullptr,nullptr);
#endif /* __SGE_COMPILE_WITH_GETTEXT__  */


   if (argc!=3) {
      usage();
      return -1;
   }

   // strict (CS-3438): both bounds must be numbers, atoi() made "x" 0
   if (!ocs::uti::parse_number(argv[1], min) || !ocs::uti::parse_number(argv[2], max)) {
      usage();
      return -1;
   }

   for (i=min; i<=max; i++) 
      printf("%d\n", i);

   return 0;
}
