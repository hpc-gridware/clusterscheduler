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
 * @brief spoolinit - create, check or upgrade a spool directory or database
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "uti/ocs_TerminationManager.h"
#include "uti/sge_log.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"

#include "sgeobj/tom/ocs_tom_SPC.h"
#include "tom/ocs_Element.h"

#include "spool/sge_spooling.h"
#include "spool/loader/sge_spooling_loader.h"

#include "msg_utilbin.h"

static void usage(const char *argv0) {
   fprintf(stderr, "%s\n %s %s\n\n", MSG_UTILBIN_USAGE, argv0, 
                                     MSG_SPOOLINIT_COMMANDINTRO0);
   fprintf(stderr, "%s\n", MSG_SPOOLINIT_COMMANDINTRO1);
   fprintf(stderr, "%s\n", MSG_SPOOLINIT_COMMANDINTRO2);
   fprintf(stderr, "%s\n", MSG_SPOOLINIT_COMMANDINTRO3);
   fprintf(stderr, "%s\n", MSG_SPOOLINIT_COMMANDINTRO4);
   fprintf(stderr, "%s\n", MSG_SPOOLINIT_COMMANDINTRO5);
   fprintf(stderr, "%s\n", MSG_SPOOLINIT_COMMANDINTRO6);
   fprintf(stderr, "%s\n", MSG_SPOOLINIT_COMMANDINTRO7);
   fprintf(stderr, "%s\n", MSG_SPOOLINIT_COMMANDINTRO8);
   fprintf(stderr, "%s\n", MSG_SPOOLINIT_COMMANDINTRO9);
}

/**
 * @brief Create and start a spooling context and make it the default
 *
 * @param method the spooling method
 * @param shlib the shared library implementing the method
 * @param libargs the arguments of the spooling library
 * @param check_context whether the startup checks the spooled data (the check flag of spool_startup_context())
 * @return EXIT_SUCCESS when the context is ready, else EXIT_FAILURE
 */
static int init_framework(const char *method, const char *shlib,
                          const char *libargs, const bool check_context) {
   DENTER(TOP_LAYER);

   int ret = EXIT_FAILURE;

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   // main() has installed the object model
   /* create spooling context; the spooling loader creates it as SPC, the default context takes it over */
   const auto spooling_context = ocs::tom::Element<ocs::tom::SPC>::from_typed(
      spool_create_dynamic_context(&answer_list, method, shlib, libargs));
   answer_list_output(&answer_list);
   if (spooling_context == nullptr) {
      CRITICAL(SFNMAX, MSG_SPOOLDEFAULTS_CANNOTCREATECONTEXT);
   } else {
      spool_set_default_context(spooling_context);

      /* initialize spooling context */
      if (!spool_startup_context(&answer_list, spooling_context, 
                                 check_context)) {
         CRITICAL(SFNMAX, MSG_SPOOLDEFAULTS_CANNOTSTARTUPCONTEXT);
      } else {
         ret = EXIT_SUCCESS;
      }
      answer_list_output(&answer_list);
   }

   DRETURN(ret);
}

/**
 * @brief spoolinit - print the spooling method, or initialize and maintain the spooled data of a method
 *
 * @param argc the number of command line arguments
 * @param argv the command line arguments: "method", or method, shared library, library arguments, command
 *        (init, history, backup, purge, vacuum, info) and the argument of the command
 * @return EXIT_SUCCESS, or EXIT_FAILURE on a usage error, a rejected object model or a failed spooling operation
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "spoolinit");
   int ret = EXIT_SUCCESS;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   ocs::TerminationManager::install_signal_handler();
   ocs::TerminationManager::install_terminate_handler();

   log_state_set_log_level(LOG_WARNING);
   // install_model() has printed why the model was rejected
   if (!ocs::tom::install_model(ocs::tom::gcs_model())) {
      DRETURN(EXIT_FAILURE);
   }

   if (argc < 2) {
      usage(argv[0]);
   } else if (argc == 2 && strcmp(argv[1], "method") == 0) {
      printf("%s\n", get_spooling_method());
   } else {
      spooling_maintenance_command cmd = SPM_info;
      /* parse commandline */
     if (argc < 5) {
         usage(argv[0]);
         ret = EXIT_FAILURE;
      } else {
         bool check_framework = true;
         const char *method  = argv[1];
         const char *shlib   = argv[2];
         const char *libargs = argv[3];
         const char *command = argv[4];
         const char *args    = nullptr;

         if (strcmp(command, "init") == 0) {
            cmd = SPM_init;
            /* check would fail, as database not yet exists */
            check_framework = false;
         }  else if (strcmp(command, "history") == 0) {
            cmd = SPM_history;
         }  else if (strcmp(command, "backup") == 0) {
            cmd = SPM_backup;
         }  else if (strcmp(command, "purge") == 0) {
            cmd = SPM_purge;
         }  else if (strcmp(command, "vacuum") == 0) {
            cmd = SPM_vacuum;
         }  else if (strcmp(command, "info") == 0) {
            cmd = SPM_info;
         } else {
            usage(argv[0]);
            ret = EXIT_FAILURE;
         }
       
         /* parse arguments to command */
         if (ret == EXIT_SUCCESS) {
            if (cmd == SPM_init) {
               if (argc == 6) {
                  args = argv[5];
               }
            } else if (cmd == SPM_history || cmd == SPM_backup || 
                       cmd == SPM_purge) {
               if (argc == 6) {
                  args = argv[5];
               } else {
                  usage(argv[0]);
                  ret = EXIT_FAILURE;
               }
            }
         }
      
         /* initialize spooling */
         if (ret == EXIT_SUCCESS) {
            ret = init_framework(method, shlib, libargs, check_framework);
         }

         /* call maintenance command */
         if (ret == EXIT_SUCCESS) {
            if (!spool_maintain_context(&answer_list, 
                                        spool_get_default_context(),
                                        cmd, args)) {
               answer_list_output(&answer_list);
               ret = EXIT_FAILURE;
            }
         }
      }
   }

   if (spool_get_default_context() != nullptr) {
      uint64_t next_trigger = 0;

      if (!spool_trigger_context(&answer_list, spool_get_default_context(), 
                                 0, &next_trigger)) {
         ret = EXIT_FAILURE;
      }
      if (!spool_shutdown_context(&answer_list, spool_get_default_context())) {
         ret = EXIT_FAILURE;
      }
   }

   answer_list_output(&answer_list);

   DRETURN(ret);
}
