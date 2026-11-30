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
 * @brief Keeps a job's AFS token alive for as long as the job runs
 *
 * An AFS token expires. A job that outlives its token loses access to the
 * filesystem it was submitted from, part of the way through. The shepherd
 * therefore starts one `sge_coshepherd` per job, which does nothing but wait
 * and renew.
 *
 * Two details decide its whole shape:
 *
 * - **It is told to stop by a file, not by a signal.** The token file is the
 *   liveness marker: while it exists the job is running, and when the shepherd
 *   removes it at job end this process sees it gone and exits. That is why the
 *   loop stats the file every #SLEEP seconds rather than waiting for anything.
 * - **It renews early, not on expiry.** `renew_before` is a tenth of the token
 *   lifetime, capped at 30 minutes, so a renewal that fails still leaves time
 *   for the next attempt before the token actually runs out.
 *
 * Usage: `sge_coshepherd <command> <user> <token_extend_time>`, where
 * `command` is the site's token renewal program.
 */
#include <cstdio>
#include <cstring>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <cstdlib>
#include <fcntl.h>

#include "uti/sge_afsutil.h"
#include "uti/sge_language.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"
#include "uti/sge_unistd.h"

#include "sgeobj/ocs_Version.h"

#include "msg_common.h"

static void show_coshepherd_version() {

   printf("%s %s\n", ocs::Version::get_short_product_name().c_str(), ocs::Version::get_version_string().c_str());
   printf("%s %s [options]\n", MSG_GDI_USAGE_USAGESTRING , "sge_coshepherd");
   printf("   %-40.40s %s\n", MSG_GDI_USAGE_help_OPT , MSG_GDI_UTEXT_help_OPT);

}

/** @def SLEEP
 * @brief How often the token file is checked, in seconds
 *
 * Defined inside `main()` and used only there. It bounds how long the process
 * lingers after the job has ended, so it trades that delay against how often a
 * mostly idle process wakes up.
 */

/**
 * @brief Entry point of the coshepherd
 *
 * Reads the AFS token once and renews it every time it comes close to its expiry, until the token file is
 * removed at the end of the job.
 *
 * @param argc number of command line arguments, 4 for a regular start
 * @param argv `sge_coshepherd <command> <user> <token_extend_time>`, or `-help`
 * @return 0 when the token file is gone, 1 for a usage error, for `-help` and when the token cannot be read
 */
int main(int argc, char *argv[])
{
   SGE_STRUCT_STAT sb;
   time_t now;
   static time_t last = 0;
   time_t last_token_set, token_extend_time, renew_before;
   char *command, *user;
   int i;
   char err_str[1024+128];
   bool done;

   DENTER_MAIN(TOP_LAYER, "coshepherd");


#ifdef __SGE_COMPILE_WITH_GETTEXT__  
   /* init language output for gettext() , it will use the right language */
   sge_init_language_func((gettext_func_type)        gettext,
                         (setlocale_func_type)      setlocale,
                         (bindtextdomain_func_type) bindtextdomain,
                         (textdomain_func_type)     textdomain);
   sge_init_language(nullptr,nullptr);
#endif /* __SGE_COMPILE_WITH_GETTEXT__  */

   for (i=0;i< argc;i++) {
      if ( strcmp(argv[i],"-help") == 0) {
         show_coshepherd_version();
         return 1;
      }
   }

   if (argc != 4) {
      show_coshepherd_version();
      DRETURN(1);
   }

   // wiped when main() returns
   const auto token = ocs_read_token(TOKEN_FILE);
   if (!token) {
      DRETURN(1);
   }
   
   command = argv[1];
   user = argv[2];
   token_extend_time = atoi(argv[3]);
   
   /* assume that toke was just set before - otherwise set to 0 */
   last_token_set = time(nullptr);
   renew_before = std::min(token_extend_time/10, 1800l);

#define SLEEP 30

   done = false;
   while (!done) {
      now = time(nullptr);

      if (now < last)
         last = now;

      if (now - last < SLEEP) {
         DPRINTF("sleep(%d)\n", SLEEP - (now - last));
         sleep(SLEEP - (now - last));
         continue;
      }

      last = now;

      /* stop renewing tokens in case of job finish */
      if (SGE_STAT(TOKEN_FILE, &sb)) {
         done = true;
         break;
      }

      if (last_token_set + token_extend_time - renew_before < now) {
         DPRINTF("renewing AFS token : %s %s %d\n", command, user, token_extend_time);
         if (sge_afs_extend_token(command, token->c_str(), user, token_extend_time, err_str, sizeof(err_str))) {
            DPRINTF("AFS token renewal failed\n");
         } else {
            last_token_set = time(nullptr);
         }   
      }
   }
   
   DPRINTF("token file was deleted\n");
   DRETURN(0);
}
