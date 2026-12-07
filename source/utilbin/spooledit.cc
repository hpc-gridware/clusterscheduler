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
 * @brief spooledit - read, write and delete single objects in the spool
 *
 * The repair tool for a spool the daemons can no longer start from.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "uti/ocs_Tokenizer.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_SPC.h"
#include "sgeobj/tom/ocs_tom_STU.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_DumpCore.h"
#include "tom/ocs_ListCore.h"
#include "tom/ocs_Raw.h"

#include "spool/sge_spooling.h"
#include "spool/loader/sge_spooling_loader.h"

#include "gdi/ocs_gdi_ClientBase.h"

#include "msg_common.h"
#include "msg_utilbin.h"
#include "ocs_Bootstrap.h"


static void
usage(const char *argv0) {
   fprintf(stderr, "%s\n %s command\n\n", MSG_UTILBIN_USAGE, argv0);
   fprintf(stderr, "%s\n", MSG_DBSTAT_COMMANDINTRO1);
   fprintf(stderr, "%s\n", MSG_DBSTAT_COMMANDINTRO2);
   fprintf(stderr, "%s\n", MSG_DBSTAT_LIST);
   fprintf(stderr, "%s\n", MSG_DBSTAT_DUMP);
   fprintf(stderr, "%s\n", MSG_DBSTAT_LOAD);
   fprintf(stderr, "%s\n", MSG_DBSTAT_DELETE);
}

/**
 * @brief Create and start the spooling context of the configured spooling method and make it the default
 *
 * Classic spooling is refused, spooledit works on a Berkeley DB only.
 *
 * @return EXIT_SUCCESS when the context is ready, else EXIT_FAILURE
 */
static int
init_framework() {
   DENTER(TOP_LAYER);

   int ret = EXIT_FAILURE;

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   const char *spooling_method = ocs::Bootstrap::get_spooling_method();
   const char *spooling_lib = ocs::Bootstrap::get_spooling_lib();
   const char *spooling_params = ocs::Bootstrap::get_spooling_params();

   /* create spooling context; the spooling loader creates it as SPC, the default context takes it over */
   const auto spooling_context = ocs::tom::Element<ocs::tom::SPC>::from_typed(
      spool_create_dynamic_context(&answer_list, spooling_method, spooling_lib, spooling_params));
   answer_list_output(&answer_list);
   if (!strcmp(ocs::Bootstrap::get_spooling_method(),"classic")) {
      CRITICAL(SFNMAX, MSG_SPOOLDEFAULTS_CANTHANDLECLASSICSPOOLING);
   } else if (spooling_context == nullptr) {
      CRITICAL(SFNMAX, MSG_SPOOLDEFAULTS_CANNOTCREATECONTEXT);
   } else {
      spool_set_default_context(spooling_context);
      spool_set_option(&answer_list, spooling_context, "recover=false");
      answer_list_output(&answer_list);

      /* initialize spooling context */
      if (!spool_startup_context(&answer_list, spooling_context, true)) {
         CRITICAL(SFNMAX, MSG_SPOOLDEFAULTS_CANNOTSTARTUPCONTEXT);
      } else {
         ret = EXIT_SUCCESS;
      }
      answer_list_output(&answer_list);
   }  

   DRETURN(ret);
}

#if 0
static bdb_database
get_database_from_key(const char *key)
{
   bdb_database database = BDB_CONFIG_DB;

   if (key != nullptr) {
      if (strncmp(key, "J", 1) == 0 ||
          strncmp(key, "PET", 3) == 0) {
         database = BDB_JOB_DB;
      }
   }
   
   return database;
}
#endif

/**
 * @brief The field descriptor of the object type a database key names
 *
 * @param key the database key, `<type name>:<object key>`, may be nullptr
 * @return the descriptor, nullptr if the key names no known object type
 */
static const ocs::tom::FieldDescr *
get_descr_from_key(const char *key) {
   DENTER(TOP_LAYER);

   const ocs::tom::FieldDescr *descr = nullptr;

   if (key != nullptr) {
      ocs::uti::Tokenizer tok{key, ":"};
      if (const std::optional<std::string> type_name = tok.next_string()) {
         sge_object_type type = object_name_get_type(type_name->c_str());
         if (type != SGE_TYPE_ALL) {
            descr = object_type_get_descr(type);
         }
      }

      if (descr == nullptr) {
         ERROR(MSG_DBSTAT_INVALIDKEY_S, key);
      }
   }

   DRETURN(descr);
}

/**
 * @brief Print the keys of the spooled objects
 *
 * @param key the key pattern to list
 * @return EXIT_SUCCESS or EXIT_FAILURE
 */
static int
list_objects(const char *key) {
   DENTER(TOP_LAYER);

   int   ret = EXIT_SUCCESS;
   bool  dbret = false;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   // out-parameter of spool_read_keys(), which hands the keys over raw
   ocs::tom::ListData *stu_list_raw = nullptr;

   /* 
    * Start transaction to sync with other transaction-protected
    * cursor operations possibly launched from qmaster and friends. 
    */ 
   dbret = spool_transaction(&answer_list, spool_get_default_context(), STC_begin);
   if (dbret) {
      /*
       * Transaction started; read the list
       */
      dbret = spool_read_keys(&answer_list, spool_get_default_context(), &stu_list_raw, key);
   } else {
      answer_list_output(&answer_list);
      ret = EXIT_FAILURE;
   }

   // the keys (STU), freed when leaving the function
   const auto stu_list = ocs::tom::ListPtr<ocs::tom::STU>::from_typed(stu_list_raw);

   if (dbret) {
      /*
       * Sucess: print out data.
       */
      for (const auto stu_elem : *stu_list) {
         fprintf(stdout, "%s\n", stu_elem.get<STU_name>());
      }
   } else {
      answer_list_output(&answer_list);
      ret = EXIT_FAILURE;
   }

   /*
    * Done. Close transaction.
    */
   dbret = spool_transaction(&answer_list, spool_get_default_context(),
                             ret == EXIT_SUCCESS ? STC_commit : STC_rollback);
   if (!dbret) {
      answer_list_output(&answer_list);
      ret = EXIT_FAILURE;
   }

   answer_list.reset();

   DRETURN(ret);
}

/**
 * @brief Print an object of the spool as text, as the list library dumps an element
 *
 * A job script is printed as it is, with a trailing linefeed.
 *
 * @param key the object's key, with its type prefix, e.g. `USERSET:arusers`
 * @return EXIT_SUCCESS or EXIT_FAILURE
 */
static int
dump_object(const char *key) {
   DENTER(TOP_LAYER);

   int ret = EXIT_SUCCESS;
   bool dbret;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   /* start a transaction */
   dbret = spool_transaction(&answer_list, spool_get_default_context(), STC_begin);
   if (!dbret) {
      answer_list_output(&answer_list);
      ret = EXIT_FAILURE;
   } else {
      /* job script is spooled as string, not as object */
      if (strncmp(key, "JOBSCRIPT:", 10) == 0) {
         // job script is written as a pseudo STU object in field STU_name; the element owns the
         // string and is freed with it - the string alone was freed before and the element leaked (CS-3127)
         const auto job_script_ep = ocs::tom::ElementPtr<ocs::tom::STU>::from_typed(
               spool_read_object(&answer_list, spool_get_default_context(), SGE_TYPE_JOBSCRIPT, key));
         const char *job_script = job_script_ep ? job_script_ep->get<STU_name>() : nullptr;

         if (job_script == nullptr) {
            answer_list_output(&answer_list);
            ret = EXIT_FAILURE;
         } else {
            /* dump job script with a trailing linefeed, it might be missing in the script */
            printf("%s\n", job_script);
         }
      } else {
         /* read object, of the type the key names */
         const ocs::tom::RawElementPtr object(spool_read_object(&answer_list, spool_get_default_context(),
                                                                object_name_get_type(key), key));
         if (!object) {
            answer_list_output(&answer_list);
            ret = EXIT_FAILURE;
         } else {
            try {
               ocs::tom::dump_elem(stdout, object.get().raw(), 0);
            } catch (const ocs::tom::ListCoreError &) {
               // a failed write is ignored, as the result of lDumpElemFp() was
            }
         }
      }
   }

   /* close the transaction */
   dbret = spool_transaction(&answer_list, spool_get_default_context(),
                             ret == EXIT_SUCCESS ? STC_commit : STC_rollback);
   answer_list_output(&answer_list);
   if (!dbret) {
      ret = EXIT_FAILURE;
   }

   DRETURN(ret);
}

/**
 * @brief The key of an object without its type prefix, as the spooling write and delete functions take it
 *
 * The keys that `list` prints and `dump` reads carry the object type, e.g. `USERSET:arusers`; the write and
 * delete functions of the Berkeley DB spooling add that prefix themselves. A job script key is passed on
 * unchanged, its functions parse the whole key.
 *
 * @param key the key as given on the command line
 * @return the key without the prefix up to and including the first ':'
 */
static const char *
ocs_spooledit_object_key(const char *key) {
   if (strncmp(key, "JOBSCRIPT:", 10) == 0) {
      return key;
   }
   const char *colon = strchr(key, ':');
   return colon != nullptr ? colon + 1 : key;
}

/**
 * @brief Write an object from a dump file into the spool
 * @param key the key the object is spooled under, with its type prefix, e.g. `USERSET:arusers`
 * @param fname the file holding the object as `dump` prints it
 * @return EXIT_SUCCESS or EXIT_FAILURE
 */
static int
load_object(const char *key, const char *fname) {
   DENTER(TOP_LAYER);

   int ret = EXIT_SUCCESS;
   bool dbret;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   const ocs::tom::FieldDescr *descr;
   // the object read from the dump, of the type the key names
   ocs::tom::RawElementPtr object;

   descr    = get_descr_from_key(key);

   if (descr == nullptr) {
      ret = EXIT_FAILURE;
   }

   if (ret == EXIT_SUCCESS) {
      FILE *fd;

      if((fd = fopen(fname, "r")) == nullptr) {
         ERROR(MSG_ERROROPENINGFILEFORREADING_SS, fname, ocs_strerror(errno));
         ret = EXIT_FAILURE;
      } else {
         try {
            object = ocs::tom::RawElementPtr(ocs::tom::undump_elem(fd, descr));
         } catch (const ocs::tom::ListCoreError &) {
            // the text cannot be read: no object, as lUndumpElemFp() gave none
         }
         FCLOSE(fd);
         if (!object) {
            ERROR(MSG_DBSTAT_ERRORUNDUMPING_S, fname);
            ret = EXIT_FAILURE;
         }
      }
   }

   if (object) {
      /* start a transaction */
      dbret = spool_transaction(&answer_list, spool_get_default_context(), STC_begin);
      if (!dbret) {
         answer_list_output(&answer_list);
         ret = EXIT_FAILURE;
      } else {
         /* write the object; the type comes from the prefix, the spooling adds it to the key again */
         dbret = spool_write_object(&answer_list, spool_get_default_context(), object.get().raw(),
                                    ocs_spooledit_object_key(key), object_name_get_type(key));
         if (!dbret) {
            answer_list_output(&answer_list);
            ret = EXIT_FAILURE;
         }

         /* close the transaction */
         dbret = spool_transaction(&answer_list, spool_get_default_context(),
                                   ret == EXIT_SUCCESS ? STC_commit : STC_rollback);
         if (!dbret) {
            answer_list_output(&answer_list);
            ret = EXIT_FAILURE;
         }
      }
   }

   DRETURN(ret);

FCLOSE_ERROR:
   ERROR(MSG_FILE_ERRORCLOSEINGXY_SS, fname, ocs_strerror(errno));
   DRETURN(EXIT_FAILURE);
}

/**
 * @brief Delete an object from the spool
 * @param key the object's key, with its type prefix, e.g. `USERSET:arusers`
 * @return EXIT_SUCCESS or EXIT_FAILURE
 */
static int
delete_object(const char *key) {
   DENTER(TOP_LAYER);

   int ret = EXIT_SUCCESS;
   bool dbret;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   /* start a transaction */
   dbret = spool_transaction(&answer_list, spool_get_default_context(), STC_begin);
   if (!dbret) {
      answer_list_output(&answer_list);
      ret = EXIT_FAILURE;
   } else {
      /* delete object with given key */
      dbret = spool_delete_object(&answer_list, spool_get_default_context(),
                                     object_name_get_type(key), ocs_spooledit_object_key(key));
      if (!dbret) {
         answer_list_output(&answer_list);
         ret = EXIT_FAILURE;
      } else {
         fprintf(stdout, "deleted object with key " SFQ "\n", key);
      }
   }

   /* close the transaction */
   dbret = spool_transaction(&answer_list, spool_get_default_context(),
                             ret == EXIT_SUCCESS ? STC_commit : STC_rollback);
   if (!dbret) {
      answer_list_output(&answer_list);
      ret = EXIT_FAILURE;
   }

   DRETURN(ret);
}


int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "spooledit");

   int ret = EXIT_SUCCESS;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   if (ocs::gdi::ClientBase::setup(SPOOLDEFAULTS, MAIN_THREAD, &answer_list, false) != ocs::gdi::ErrorValue::AE_OK) {
      answer_list_output(&answer_list);
      sge_exit(1);
   }

   if (ret == EXIT_SUCCESS) {
      /* parse commandline */
      if (argc < 2) {
         usage(argv[0]);
         ret = EXIT_FAILURE;
      } else {
         ret = init_framework();

         if (ret == EXIT_SUCCESS) {
            if (strcmp(argv[1], "list") == 0) {
               ret = list_objects(argc > 2 ? argv[2] : "");
            } else if (strcmp(argv[1], "dump") == 0) {
               if (argc < 3) {
                  usage(argv[0]);
                  ret = EXIT_FAILURE;
               } else {
                  ret = dump_object(argv[2]);
               }
            } else if (strcmp(argv[1], "load") == 0) {
               if (argc < 4) {
                  usage(argv[0]);
                  ret = EXIT_FAILURE;
               } else {
                  ret = load_object(argv[2], argv[3]);
               }
            } else if (strcmp(argv[1], "delete") == 0) {
               if (argc < 3) {
                  usage(argv[0]);
                  ret = EXIT_FAILURE;
               } else {
                  ret = delete_object(argv[2]);
               }
            } else {
               usage(argv[0]);
               ret = EXIT_FAILURE;
            }
         }
      }
   }

   if (spool_get_default_context() != nullptr) {
#if 0
      uint64_t next_trigger = 0;
      if (!spool_trigger_context(&answer_list, spool_get_default_context(), 
                                 0, &next_trigger)) {
         ret = EXIT_FAILURE;
      }
#endif
      if (!spool_shutdown_context(&answer_list, spool_get_default_context())) {
         ret = EXIT_FAILURE;
      }
   }

   answer_list_output(&answer_list);

   sge_exit(ret);

   DRETURN(ret);
}
