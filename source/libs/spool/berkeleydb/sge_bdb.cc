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
 * @brief The Berkeley DB operations behind the berkeleydb spooling backend
 */

/** @def NO_SGE_COMPILE_DEBUG
 * @brief Compiles the rmon tracing out of this whole file
 *
 * Defined before `uti/sge_rmon_macros.h` is included, so every #DENTER,
 * #DRETURN and `DPRINTF` below turns into nothing.
 */
#ifndef NO_SGE_COMPILE_DEBUG
#define NO_SGE_COMPILE_DEBUG
#endif

/** @def BDB_LAYER
 * @brief The rmon layer this module would trace on
 *
 * Only ever passed to #DENTER, which #NO_SGE_COMPILE_DEBUG above has already
 * made empty.
 */
#define BDB_LAYER BASIS_LAYER

#include <cerrno>
#include <cstring>
#include <string>
#include <utility>

#include "uti/sge_rmon_macros.h"
#include "uti/sge_log.h"
#include "uti/sge_profiling.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"

#include "tom/ocs_Types.h"
#include "tom/ocs_PackCore.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_str.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_PET.h"
#include "sgeobj/tom/ocs_tom_STU.h"

#include "spool/ocs_spool_duplicates.h"
#include "spool/berkeleydb/msg_spoollib_berkeleydb.h"
#include "spool/berkeleydb/sge_bdb.h"

#include "msg_common.h"

#if 1
static const int pack_part = MT_SPOOL | MT_SPOOL_SUBLIST | MT_SPOOL_PROJECT;
#else
static const int pack_part = 0;
#endif

static void 
spool_berkeleydb_error_close(bdb_info info);

static void
spool_berkeleydb_handle_bdb_error(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                  int bdb_errno);

static bool
spool_berkeleydb_clear_log(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info);

static bool
spool_berkeleydb_checkpoint(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info);

/**
 * @brief Check version of shared libs
 *
 * Checks if major and minor version number returned by the db_version()
 * library call of Berkeley DB matches the version numbers set at compile
 * time.
 * The major and minor number must be equal, the patch level may differ.
 *
 * @param answer_list used to return info and error messages
 *
 * @return true, on success, else false
 *
 * @note MT-NOTE: spool_berkeleydb_check_version() is MT safe
 */
bool spool_berkeleydb_check_version(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(BDB_LAYER);

   bool ret = true;
   const char *version;
   int major, minor;

   version = db_version(&major, &minor, nullptr);

   answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                           ANSWER_QUALITY_INFO, 
                           MSG_BERKELEY_USINGBDBVERSION_S,
                           version);

   if (major != DB_VERSION_MAJOR || minor != DB_VERSION_MINOR) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_WRONGBDBVERSIONEXPECTING_SDD,
                              version, DB_VERSION_MAJOR, DB_VERSION_MINOR);
      ret = false;
   }
  
   DRETURN(ret);
}

/**
 * @brief Create and open the Berkeley DB environment
 *
 * Checks that the database directory exists, then opens the environment
 * there, running recovery first when #bdb_get_recover asks for it.
 *
 * @param answer_list to return error messages
 * @param info the handle, which supplies the path and receives the
 *             environment
 *
 * @return true if the environment is open afterwards, else false
 *
 * @note The path comes from the handle; the `url` this block used to
 *       document has not been a parameter for a long time.
 * @note MT-NOTE: spool_berkeleydb_create_environment() is not MT safe
 */
bool spool_berkeleydb_create_environment(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                         bdb_info info) {
   DENTER(BDB_LAYER);

   bool ret = true;
   int dbret;
   const char *path;

   DB_ENV *env = nullptr;

   path   = bdb_get_path(info);

   /* check database directory (only in case of local spooling) */
   if (!sge_is_directory(path)) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_DATABASEDIRDOESNTEXIST_S,
                              path);
      ret = false;
   }

   // set when the info structure is locked below, which happens only if ret is still true here
   bool info_locked = false;
   if (ret) {
      /* we have to lock the info structure, as multiple threads might try
       * to open the env in parallel.
       */
      bdb_lock_info(info); // OCS_RAW_LOCK: bdb_info has no guard, released below if info_locked
      info_locked = true;

      /* check, if env has been initialized in the meantime */
      env = bdb_get_env(info);
   }

   /* continue only, if env isn't initialized yet */
   if (ret && env == nullptr) {
      PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      dbret = db_env_create(&env, 0);
      PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO)
      if (dbret != 0) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_COULDNTCREATEENVIRONMENT_IS,
                                 dbret, db_strerror(dbret));
         ret = false;
      }

      /* do deadlock detection internally (only in case of local spooling) */
      if (ret) {
         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbret = env->set_lk_detect(env, DB_LOCK_DEFAULT);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         if (dbret != 0) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_BERKELEY_COULDNTESETUPLOCKDETECTION_IS,
                                    dbret, db_strerror(dbret));
            ret = false;
         } 

         /* 
          * performance tuning 
          * Switch off flushing of transaction log for every single transaction.
          * This tuning option has huge impact on performance, but only a slight impact 
          * on database durability: In case of a filesystem crash, we might loose
          * the last transactions committed before the crash. Still all transactions will
          * be atomic, isolated and the database will be consistent at any time.
          */
         if (ret) {
            // @todo reason why shadowd_migrate fails for me on nfsv4?
            dbret = env->set_flags(env, DB_TXN_WRITE_NOSYNC, 1);
            if (dbret != 0) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                       ANSWER_QUALITY_ERROR, 
                                       MSG_BERKELEY_CANTSETENVFLAGS_IS,
                                       dbret, db_strerror(dbret));
               ret = false;
            } 
         }

         /* 
          * performance tuning 
          * increase the cache size
          */
         if (ret) {
            dbret = env->set_cachesize(env, 0, 4 * 1024 * 1024, 1);
            if (dbret != 0) {
               spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                       ANSWER_QUALITY_ERROR,
                                       MSG_BERKELEY_CANTSETENVCACHE_IS,
                                       dbret, db_strerror(dbret));
               ret = false;
            }
         }
      }

#if 0
      /* the lock parameters only can be set, if we have local spooling. */
      {
         /* worst case scenario: n lockers, all changing m objects in 
          * parallel 
          */
         int lockers = 5;
         int objects = 5000;
         int locks = lockers * 2 * objects;

         /* set locking params: max lockers */
         if (ret) {
            prof_start_measurement(sge_prof_spoolingio);
            dbret = env->set_lk_max_lockers(env, lockers);
            prof_stop_measurement(sge_prof_spoolingio);
            if (dbret != 0) {
               answer_list_add_sprintf(answer_list, status_eunknown,
                                       answer_quality_error,
                                       msg_berkeley_couldntsetlockers_is,
                                       dbret, db_strerror(dbret));
               ret = false;
            }
         }
         /* set locking params: max objects */
         if (ret) {
            prof_start_measurement(sge_prof_spoolingio);
            dbret = env->set_lk_max_objects(env, objects);
            prof_stop_measurement(sge_prof_spoolingio);
            if (dbret != 0) {
               answer_list_add_sprintf(answer_list, status_eunknown,
                                       answer_quality_error,
                                       msg_berkeley_couldntsetobjects_is,
                                       dbret, db_strerror(dbret));
               ret = false;
            }
         }
         /* set locking params: max locks */
         if (ret) {
            prof_start_measurement(sge_prof_spoolingio);
            dbret = env->set_lk_max_locks(env, locks);
            prof_stop_measurement(sge_prof_spoolingio);
            if (dbret != 0) {
               answer_list_add_sprintf(answer_list, status_eunknown,
                                       answer_quality_error,
                                       msg_berkeley_couldntsetlocks_is,
                                       dbret, db_strerror(dbret));
               ret = false;
            } 
         }
      }
#endif

      /* open the environment */
      if (ret) {
         int flags = DB_CREATE | DB_INIT_LOCK | DB_INIT_LOG | DB_INIT_MPOOL | 
                     DB_INIT_TXN;

         flags |= DB_THREAD;

         if (bdb_get_recover(info)) {
            flags |= DB_RECOVER;
         }

         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbret = env->open(env, path, flags, S_IRUSR | S_IWUSR);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         if (dbret != 0){
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_BERKELEY_COULDNTOPENENVIRONMENT_SIS,
                                    path, dbret, db_strerror(dbret));
            ret = false;
            env = nullptr;
         }
         
         bdb_set_env(info, env);
      }
   }

   /* now unlock the info structure, if it was locked above */
   if (info_locked) {
      bdb_unlock_info(info);
   }

   DRETURN(ret);
}

/** @brief Open the environment and both databases
 * @param answer_list to return error messages
 * @param info the handle
 * @param create create the databases if they do not exist yet - only
 *               `spoolinit init` passes true
 * @return true on success, else false
 */
bool spool_berkeleydb_open_database(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                    bool create) {
   DENTER(BDB_LAYER);

   bool ret = true;
   int i;

   for (i = (int)BDB_CONFIG_DB; i < (int)BDB_ALL_DBS && ret; i++) {
      DB_ENV *env;
      DB *db;

      int dbret = 0;

      /* we have to lock info, as multiple threads might try to (re)open
       * the database connection in parallel 
       */
      bdb_lock_info(info); // OCS_RAW_LOCK: the bdb_info mutex is opaque and has no guard yet
       
      env = bdb_get_env(info);

      if (env == nullptr) {
         dstring dbname_dstring = DSTRING_INIT;
         const char *dbname;
         
         dbname = bdb_get_dbname(info, &dbname_dstring);
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_NOCONNECTIONOPEN_S,
                                 dbname);
         sge_dstring_free(&dbname_dstring);
         ret = false;
      }

      /* check db - another thread could have opened it in the meantime */
      if (ret) {
         db = bdb_get_db(info, (bdb_database)i);
      }

      if (ret && db == nullptr) {
         /* create a database handle */
         if (ret) {
            PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            dbret = db_create(&db, env, 0);
            PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            if (dbret != 0) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                       ANSWER_QUALITY_ERROR, 
                                       MSG_BERKELEY_COULDNTCREATEDBHANDLE_IS,
                                       dbret, db_strerror(dbret));
               ret = false;
               db = nullptr;
            }
         }

         /* open database handle */
         if (ret) {
            int flags = 0;
            int mode  = 0;

            flags |= DB_THREAD;

            /* the config db will only be created, if explicitly requested
             * (in spoolinit). DB already existing will be handled as error.
             * Other databases will be created as needed.
             */
            if (i == BDB_CONFIG_DB) {
               if (create) {
                  flags |= DB_CREATE | DB_EXCL;
                  mode =  S_IRUSR | S_IWUSR;
               }
            } else {
                  flags |= DB_CREATE;
                  mode =  S_IRUSR | S_IWUSR;
            }

            ret = spool_berkeleydb_start_transaction(answer_list, info);
            if (ret) {
               const char *db_name = bdb_get_database_name((bdb_database)i); 
               DB_TXN *txn = bdb_get_txn(info);
               PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
               dbret = db->open(db, txn, db_name, nullptr,
                                DB_BTREE, flags, mode);
               PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
               ret = spool_berkeleydb_end_transaction(answer_list, info, true);
            }
            if (dbret != 0) {
               spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                       ANSWER_QUALITY_ERROR,
                                       create ? MSG_BERKELEY_COULDNTCREATEDB_SIS
                                              : MSG_BERKELEY_COULDNTOPENDB_SIS,
                                       bdb_get_database_name((bdb_database)i), 
                                       dbret, db_strerror(dbret));
               ret = false;
            }
         }

         /* if everything is ok - set the database handle */
         if (ret) {
            bdb_set_db(info, db, (bdb_database)i);
            DPRINTF("opened database connection, env = %p, db = %p\n", env, db);
         }
      }

      bdb_unlock_info(info);
   }

   DRETURN(ret);
}

/** @brief Close both databases and the environment
 * @param answer_list to return error messages
 * @param info the handle
 * @return true on success, else false
 */
bool spool_berkeleydb_close_database(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info) {
   DENTER(BDB_LAYER);

   bool ret = true;

   DB_ENV *env;

   /* database name for info or error output */
   char dbname_buffer[MAX_STRING_SIZE];
   dstring dbname_dstring = DSTRING_INIT;
   const char *dbname;

   sge_dstring_init(&dbname_dstring, dbname_buffer, sizeof(dbname_buffer));
   dbname = bdb_get_dbname(info, &dbname_dstring);

   /* lock the database info, multiple threads might try to close it */
   bdb_lock_info(info); // OCS_RAW_LOCK: the bdb_info mutex is opaque and has no guard yet
   env = bdb_get_env(info);
   if (env == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_NOCONNECTIONOPEN_S,
                              dbname);
      ret = false;
   } else {
      int i;
      int dbret;
      for (i = (int)BDB_CONFIG_DB; i < (int)BDB_ALL_DBS; i++) {
         DB *db;

         /* close open database */
         db = bdb_get_db(info, (bdb_database)i);
         if (db != nullptr) {
            PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            dbret = db->close(db, 0);
            PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            if (dbret != 0) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                       ANSWER_QUALITY_ERROR, 
                                       MSG_BERKELEY_COULDNTCLOSEDB_SIS,
                                       bdb_get_database_name((bdb_database)i), 
                                       dbret, db_strerror(dbret));
               ret = false;
            }

            db = nullptr;
            bdb_set_db(info, db, (bdb_database)i);
         }
      }

      /* close env in any case, even if db->close failed */
      PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      dbret = env->close(env, 0);
      PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      if (dbret != 0) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_COULDNTCLOSEENVIRONMENT_SIS,
                                 dbname, dbret, db_strerror(dbret));
         ret = false;
      } else {
        answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                ANSWER_QUALITY_INFO, 
                                MSG_BERKELEY_CLOSEDDB_S,
                                dbname);
      }

      env = nullptr;
      bdb_set_env(info, env);
   }

   bdb_unlock_info(info);

   DRETURN(ret);
}

/**
 * @brief Start a transaction
 *
 * Starts a transaction.
 * Transactions are bound to a certain thread, multiple threads can start
 * transactions in parallel.
 *
 * @param answer_list used to return error messages
 * @param info database handle
 *
 * @return true on success, else false
 *
 * @note MT-NOTE: spool_berkeleydb_start_transaction() is MT safe
 *
 * @see #spool_berkeleydb_end_transaction
 */
bool spool_berkeleydb_start_transaction(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info) {
   DENTER(BDB_LAYER);

   bool ret = true;

   DB_ENV *env;
   DB_TXN *txn;

   env = bdb_get_env(info);
   txn = bdb_get_txn(info);

   if (env == nullptr) {
      dstring dbname_dstring = DSTRING_INIT;
      const char *dbname;
      
      dbname = bdb_get_dbname(info, &dbname_dstring);
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_NOCONNECTIONOPEN_S,
                              dbname);
      sge_dstring_free(&dbname_dstring);
      ret = false;
   } else {
      if (txn != nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_TXNALREADYOPEN);
         ret = false;
      } else {
         int dbret;
         int flags = 0;

         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbret = env->txn_begin(env, nullptr, &txn, flags);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         if (dbret != 0) {
            spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_BERKELEY_ERRORSTARTINGTRANSACTION_IS,
                                    dbret, db_strerror(dbret));
            ret = false;
            txn = nullptr;
         }
      }

      bdb_set_txn(info, txn);
      DEBUG("BEGIN transaction");
   }

   DRETURN(ret);
}

/** @brief Commit or roll back the transaction of the calling thread
 * @param answer_list to return error messages
 * @param info the handle
 * @param commit true to commit, false to roll back
 * @return true on success, else false
 */
bool spool_berkeleydb_end_transaction(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                      bool commit) {
   DENTER(BDB_LAYER);

   bool ret = true;
   int dbret;

   DB_ENV *env;
   DB_TXN *txn;

   env = bdb_get_env(info);
   txn = bdb_get_txn(info);

   if (env == nullptr) {
      dstring dbname_dstring = DSTRING_INIT;
      const char *dbname;
      
      dbname = bdb_get_dbname(info, &dbname_dstring);
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_NOCONNECTIONOPEN_S,
                              dbname);
      sge_dstring_free(&dbname_dstring);
      ret = false;
   } else {
      if (txn == nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_TXNNOTOPEN);
         ret = false;
      } else {
         if (commit) {
            DEBUG("COMMIT transaction");
            PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            dbret = txn->commit(txn, 0);
            PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         } else {
            DEBUG("ABORT transaction");
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_WARNING, 
                                    MSG_BERKELEY_ABORTINGTRANSACTION);
            PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            dbret = txn->abort(txn);
            PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         }

         if (dbret != 0) {
            spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_BERKELEY_ERRORENDINGTRANSACTION_IS,
                                    dbret, db_strerror(dbret));
            ret = false;
         }

         txn = nullptr;
         bdb_set_txn(info, txn);
      }
   }

   DRETURN(ret);
}

/** @brief Do the recurring database housekeeping
 *
 * Checkpoints the database and trims the transaction log when either is due,
 * and reports when it next needs to be called.
 *
 * @param answer_list  to return error messages
 * @param info         the handle
 * @param trigger      the time this call was due
 * @param next_trigger receives the time of the next call, at most
 *                     #BERKELEYDB_MIN_INTERVAL away
 * @return true on success, else false
 */
bool spool_berkeleydb_trigger(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                              uint64_t trigger, uint64_t *next_trigger) {
   DENTER(BDB_LAYER);

   bool ret = true;

   if (bdb_get_next_clear(info) <= trigger) {
      /*
       * in the clear interval, we clear unused transaction logs
       */
      ret = spool_berkeleydb_clear_log(answer_list, info);
      bdb_set_next_clear(info, trigger + sge_gmt32_to_gmt64(BERKELEYDB_CLEAR_INTERVAL));
   }

   if (bdb_get_next_checkpoint(info) <= trigger) {
      ret = spool_berkeleydb_checkpoint(answer_list, info);
      bdb_set_next_checkpoint(info, trigger + sge_gmt32_to_gmt64(BERKELEYDB_CHECKPOINT_INTERVAL));
   }

   /* set time of next trigger */
   *next_trigger = std::min(bdb_get_next_clear(info), bdb_get_next_checkpoint(info));

   DRETURN(ret);
}

/** @brief Read every record whose key starts with a prefix
 *
 * A record whose object holds a key of a unique attribute that an object read before holds is not appended;
 * it is recorded as a duplicate with both database keys (N-H-18).
 *
 * @param answer_list to return error messages
 * @param info the handle
 * @param database which database to read from
 * @param list receives the objects: appended to the list it owns, or to a list created with the first record
 *        read (named @p key); stays empty if no record matches
 * @param descr the type to read them as
 * @param key the key prefix, e.g. the object type name
 * @return true on success, else false; @p list keeps what was read before a failure
 */
bool spool_berkeleydb_read_list(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                const bdb_database database, ocs::tom::RawListPtr &list,
                                const ocs::tom::FieldDescr *descr, const char *key) {
   DENTER(BDB_LAYER);

   bool ret = true;
   int dbret;

   DB *db;
   DB_TXN *txn;

   DBT key_dbt, data_dbt;
   DBC *dbc;

   db  = bdb_get_db(info, database);
   txn = bdb_get_txn(info);

   if (db == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_NOCONNECTIONOPEN_S,
                              bdb_get_database_name(database));
      spool_berkeleydb_error_close(info);
      ret = false;
   } else {
      DEBUG("querying objects with keys %s*", key);
      // the type is the key prefix up to its ':', e.g. USERSET of "USERSET:"
      ocs::spool::DuplicateFilter filter(descr, std::string(key, strcspn(key, ":")));

      PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      dbret = db->cursor(db, txn, &dbc, 0);
      PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      if (dbret != 0) {
         spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_CANNOTCREATECURSOR_IS,
                                 dbret, db_strerror(dbret));
         ret = false;
      } else {
         bool done;
         /* initialize query to first record for this object type */
         memset(&key_dbt, 0, sizeof(key_dbt));
         memset(&data_dbt, 0, sizeof(data_dbt));
         key_dbt.data = (void *)key;
         key_dbt.size = strlen(key) + 1;
         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbret = dbc->c_get(dbc, &key_dbt, &data_dbt, DB_SET_RANGE);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         done = false;
         while (!done) {
            if (dbret != 0 && dbret != DB_NOTFOUND) {
               spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                       ANSWER_QUALITY_ERROR, 
                                       MSG_BERKELEY_QUERYERROR_SIS,
                                       key, dbret, db_strerror(dbret));
               ret = false;
               done = true;
               break;
            } else if (dbret == DB_NOTFOUND) {
               DPRINTF("last record reached\n");
               done = true;
               break;
            } else if (key_dbt.data != nullptr &&
                       strncmp((const char *)key_dbt.data, key, strlen(key)) 
                       != 0) {
               DPRINTF("current key is %s\n", key_dbt.data);
               DPRINTF("last record of this object type reached\n");
               done = true;
               break;
            } else {
               sge_pack_buffer pb;
               int pack_ret;

               DPRINTF(("read object with key " SFQ ", size %d\n",
                        key_dbt.data, data_dbt.size));
               // the record belongs to the cursor: the pack buffer reads a copy, which it frees
               auto copy = ocs::ByteBuffer::copy_of(data_dbt.data, data_dbt.size);
               pack_ret = ocs::tom::try_init_buffer_from(&pb, std::move(copy), false);
               if (pack_ret != PACK_SUCCESS) {
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                          ANSWER_QUALITY_ERROR, 
                                          MSG_BERKELEY_UNPACKINITERROR_SS,
                                          key_dbt.data,
                                          ocs::tom::pack_error_text(pack_ret));
                  ocs::tom::clear_buffer(&pb);
                  ret = false;
                  done = true;
                  break;
               }

               ocs::tom::RawElementPtr object;
               try {
                  object = ocs::tom::unpack_raw_elem(&pb, descr, pack_part);
               } catch (const ocs::tom::PackException &e) {
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                          ANSWER_QUALITY_ERROR, 
                                          MSG_BERKELEY_UNPACKERROR_SS,
                                          key_dbt.data,
                                          ocs::tom::pack_error_text(e.code()));
                  ocs::tom::clear_buffer(&pb);
                  ret = false;
                  done = true;
                  break;
               }
               ocs::tom::clear_buffer(&pb);
               if (object) {
                  if (!list) {
                     list = ocs::tom::create_raw_list(descr, ocs::tom::Hashing::On, key);
                  }
                  // a refused object is freed with its owner
                  if (filter.admit(*object, static_cast<const char *>(key_dbt.data))) {
                     list->push_back(std::move(object));
                  }
               }

               /* get next record */
               PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
               dbret = dbc->c_get(dbc, &key_dbt, &data_dbt, DB_NEXT);
               PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            }
         }
         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbc->c_close(dbc);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      }
   }

   DRETURN(ret);
}

/** @brief Write one object as a record
 * @param answer_list to return error messages
 * @param info the handle
 * @param database which database to write to
 * @param object the object to write; a free one is written in the format of a bound one and is free again on
 *        return
 * @param key the full key to write it under
 * @return true on success, else false
 */
bool spool_berkeleydb_write_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                   const bdb_database database, const ocs::tom::ElementData *object, const char *key) {
   DENTER(BDB_LAYER);

   bool ret = true;

   /**
    * @brief Gives a borrowed element back to the caller when the temporary list goes, on every path and also on
    *        a throw, so that the list's owner never frees the caller's element
    */
   struct BorrowGuard {
      ocs::tom::RawListPtr list;   ///< the temporary list, empty if nothing was borrowed
      ocs::tom::ElementData *object;           ///< the borrowed element

      /** @brief Take the element out of the temporary list, free again; the emptied list goes with its owner */
      ~BorrowGuard() {
         if (list) {
            static_cast<void>(list.get().take(object).release());
         }
      }
   } borrow{{}, const_cast<ocs::tom::ElementData *>(object)};

   /* do not spool free elems: a free element is packed with its descriptor, a bound one without. If a free
    * elem is passed, it is put into a temporary list for the write and taken out again afterwards, so that
    * the record has the format of a bound element, which the readers unpack with the descriptor.
    */
   if (ocs::tom::is_free(object)) {
      borrow.list = ocs::tom::create_raw_list(object->descr, ocs::tom::Hashing::On, "tmp");
      // borrowed: the caller keeps the element, the guard takes it out of the list again and never frees it
      ocs::tom::RawElementPtr borrowed(borrow.object);
      try {
         borrow.list->push_back(std::move(borrowed));
      } catch (const ocs::tom::FieldException &) {
         // cannot happen for a free element in a new list of its own descriptor (the old lAppendElem() aborted
         // there); the element stays with the owner on the throw, goes back to the caller and is written free
         static_cast<void>(borrowed.release());
         borrow.list.reset();
      }
   }

   {
      sge_pack_buffer pb;
      int pack_ret;

      pack_ret = ocs::tom::try_init_buffer(&pb, 8192, false, false);
      if (pack_ret != PACK_SUCCESS) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_PACKINITERROR_SS,
                                 key,
                                 ocs::tom::pack_error_text(pack_ret));
         ret = false;
      } else {
         try {
            ocs::tom::pack_elem(&pb, object, nullptr, pack_part);
         } catch (const ocs::tom::PackException &e) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_BERKELEY_PACKERROR_SS,
                                    key,
                                    ocs::tom::pack_error_text(e.code()));
            ret = false;
         }
         if (ret) {
            int dbret;
            DBT key_dbt, data_dbt;

            DB *db = bdb_get_db(info, database);
            DB_TXN *txn = bdb_get_txn(info);

            if (db == nullptr) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                       ANSWER_QUALITY_ERROR, 
                                       MSG_BERKELEY_NOCONNECTIONOPEN_S,
                                       bdb_get_database_name(database));
               spool_berkeleydb_error_close(info);
               ret = false;
            }

            if (ret) {
               memset(&key_dbt, 0, sizeof(key_dbt));
               memset(&data_dbt, 0, sizeof(data_dbt));
               key_dbt.data = (void *)key;
               key_dbt.size = strlen(key) + 1;
               data_dbt.data = pb.bytes.data();
               data_dbt.size = pb.bytes_used;

               DPRINTF(("storing object with key " SFQ ", size = %d "
                        "to env = %p, db = %p, txn = %p, txn_id = %d\n",
                        key, data_dbt.size, bdb_get_env(info), db,
                        txn, (txn->id == nullptr) ? 0 : txn->id(txn)));

               /* Store a key/data pair. */
               PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
               dbret = db->put(db, txn, &key_dbt, &data_dbt, 0);
               PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);

               if (dbret != 0) {
                  spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                          ANSWER_QUALITY_ERROR, 
                                          MSG_BERKELEY_PUTERROR_SIS,
                                          key, dbret, db_strerror(dbret));
                  ret = false;
               } else {
                  DEBUG("stored object with key " SFQ ", size %d", key, data_dbt.size);
               }
            }
         }

         ocs::tom::clear_buffer(&pb);
      }
   }

   // the guard gives the element back to the caller as a free one
   DRETURN(ret);
}

/** @brief Write a plain string as a record
 * @param answer_list to return error messages
 * @param info the handle
 * @param database which database to write to
 * @param key the full key to write it under
 * @param str the string
 * @return true on success, else false
 */
bool spool_berkeleydb_write_string(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                   const bdb_database database,
                                   const char *key, const char *str) {
   DENTER(BDB_LAYER);

   bool ret = true;

   {
      int dbret;
      DBT key_dbt, data_dbt;

      DB *db = bdb_get_db(info, database);
      DB_TXN *txn = bdb_get_txn(info);

      if (db == nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_NOCONNECTIONOPEN_S,
                                 bdb_get_database_name(database));
         spool_berkeleydb_error_close(info);
         ret = false;
      } else {
         memset(&key_dbt, 0, sizeof(key_dbt));
         memset(&data_dbt, 0, sizeof(data_dbt));
         key_dbt.data = (void *)key;
         key_dbt.size = strlen(key) + 1;
         data_dbt.data = (void *) str;
         data_dbt.size = strlen(str) + 1;

         DPRINTF(("storing string with key " SFQ ", size = %d "
                  "to env = %p, db = %p, txn = %p, txn_id = %d\n", 
                  key, data_dbt.size, bdb_get_env(info), db, 
                  txn, (txn->id == nullptr) ? 0 : txn->id(txn)));

         /* Store a key/data pair. */
         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbret = db->put(db, txn, &key_dbt, &data_dbt, 0);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);

         if (dbret != 0) {
            spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_BERKELEY_PUTERROR_SIS,
                                    key, dbret, db_strerror(dbret));
            ret = false;
         } else {
            DEBUG("stored object with key " SFQ ", size %d", key, data_dbt.size);
         }
      }
   }

   DRETURN(ret);
}

/**
 * @brief Write one parallel task of an array task
 *
 * Without DENTER: called for every parallel task written.
 *
 * @param answer_list to return error messages
 * @param info the handle
 * @param object the task to write
 * @param job_id the job it belongs to
 * @param ja_task_id the array task it belongs to
 * @param pe_task_id the task's own id
 * @return true on success, else false
 */
bool spool_berkeleydb_write_pe_task(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                    const ocs::tom::ConstElement<ocs::tom::PET> object,
                                    const uint32_t job_id, const uint32_t ja_task_id,
                                    const char *pe_task_id) {
   bool ret = true;
   dstring dbkey_dstring;
   char dbkey_buffer[MAX_STRING_SIZE];
   const char *dbkey;

   sge_dstring_init(&dbkey_dstring, 
                    dbkey_buffer, sizeof(dbkey_buffer));

   dbkey = sge_dstring_sprintf(&dbkey_dstring, "%s:%10" sge_fuu32 ".%10" sge_fuu32 " %s",
                               object_type_get_name(SGE_TYPE_PETASK),
                               job_id, ja_task_id, pe_task_id);

   ret = spool_berkeleydb_write_object(answer_list, info, BDB_JOB_DB,
                                       object, dbkey);

   return ret;
}

/**
 * @brief Write one array task, without its parallel tasks
 *
 * The parallel task list is taken out of the array task for the write and
 * put back afterwards, so the object is unchanged when the function returns.
 *
 * Without DENTER: called for every array task written.
 *
 * @param answer_list to return error messages
 * @param info the handle
 * @param object the array task to write
 * @param job_id the job it belongs to
 * @param ja_task_id the task's own number
 * @return true on success, else false
 */
bool spool_berkeleydb_write_ja_task(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                    const ocs::tom::ConstElement<ocs::tom::JAT> object,
                                    const uint32_t job_id, const uint32_t ja_task_id) {
   bool ret = true;
   dstring dbkey_dstring;
   char dbkey_buffer[MAX_STRING_SIZE];
   const char *dbkey;
   const auto ja_task = ocs::tom::Element<ocs::tom::JAT>::from_typed(const_cast<ocs::tom::ElementData *>(object.raw()));

   sge_dstring_init(&dbkey_dstring,
                    dbkey_buffer, sizeof(dbkey_buffer));

   dbkey = sge_dstring_sprintf(&dbkey_dstring, "%s:%10" sge_fuu32 ".%10" sge_fuu32,
                               object_type_get_name(SGE_TYPE_JATASK),
                               job_id, ja_task_id);

   // the slot holds no list while it is out; the object is never an empty handle here
   auto tmp_list = ja_task.exchange<JAT_task_list>({});
   ret = spool_berkeleydb_write_object(answer_list, info, BDB_JOB_DB,
                                       object, dbkey);
   ja_task.exchange<JAT_task_list>(std::move(tmp_list));

   return ret;
}

/** @brief Write a job, without its array tasks
 *
 * A job is not stored as one record. The array task list is swapped out of
 * the element before it is written and swapped back afterwards, so that the
 * job record holds only the job itself and each array task is a record of its
 * own - which is what makes updating one running task cheap instead of
 * rewriting a job with thousands of them.
 *
 * Without DENTER: called for every job written.
 *
 * @param answer_list to return error messages
 * @param info the handle
 * @param object the job to write
 * @param job_id the job's id
 * @param ja_task_id the array task to write along with the job
 * @param only_job write the job alone and leave `ja_task_id` alone
 * @return true on success, else false
 */
bool spool_berkeleydb_write_job(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                const ocs::tom::ConstElement<ocs::tom::JB> object,
                                const uint32_t job_id, const uint32_t ja_task_id, const bool only_job) {
   bool ret = true;
   dstring dbkey_dstring;
   char dbkey_buffer[MAX_STRING_SIZE];
   const char *dbkey;
   const auto job = ocs::tom::Element<ocs::tom::JB>::from_typed(const_cast<ocs::tom::ElementData *>(object.raw()));

   sge_dstring_init(&dbkey_dstring,
                    dbkey_buffer, sizeof(dbkey_buffer));

   dbkey = sge_dstring_sprintf(&dbkey_dstring, "%s:%10" sge_fuu32,
                               object_type_get_name(SGE_TYPE_JOB), 
                               job_id);

   // the slot holds no list while it is out; the object is never an empty handle here
   auto tmp_list = job.exchange<JB_ja_tasks>({});

   ret = spool_berkeleydb_write_object(answer_list, info, BDB_JOB_DB,
                                       object, dbkey);

   job.exchange<JB_ja_tasks>(std::move(tmp_list));

   if (ret && !only_job) {
      const auto ja_task = object.get<JB_ja_tasks>().find_first<JAT_task_number>(ja_task_id);
      if (ja_task) {
         ret = spool_berkeleydb_write_ja_task(answer_list, info, ja_task, job_id, ja_task_id);
      }
   }

   return ret;
}

/** @brief Write a cluster queue, without its queue instances
 *
 * The same decomposition as for a job: the instance list is swapped out
 * before the write and back afterwards, so that each queue instance is its
 * own record.
 *
 * @param answer_list to return error messages
 * @param info the handle
 * @param object the cluster queue to write
 * @param key the queue name
 * @return true on success, else false
 */
bool spool_berkeleydb_write_cqueue(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                   const ocs::tom::ConstElement<ocs::tom::CQ> object, const char *key) {
   bool ret = true;
   dstring dbkey_dstring;
   char dbkey_buffer[MAX_STRING_SIZE];
   const char *dbkey;
   const auto cqueue = ocs::tom::Element<ocs::tom::CQ>::from_typed(const_cast<ocs::tom::ElementData *>(object.raw()));

   sge_dstring_init(&dbkey_dstring,
                    dbkey_buffer, sizeof(dbkey_buffer));

   dbkey = sge_dstring_sprintf(&dbkey_dstring, "%s:%s", 
                               object_type_get_name(SGE_TYPE_CQUEUE), 
                               key);

   // the slot holds no list while it is out; the object is never an empty handle here
   auto tmp_list = cqueue.exchange<CQ_qinstances>({});

   ret = spool_berkeleydb_write_object(answer_list, info, BDB_CONFIG_DB,
                                       object, dbkey);

   cqueue.exchange<CQ_qinstances>(std::move(tmp_list));

   return ret;
}

/**
 * @brief Delete one or multiple objects
 *
 * If sub_objects = false, deletes the object specified by key.
 * If sub_objects = true, key will be used as pattern to delete multiple
 * objects.
 *
 * @param answer_list used to return error messages
 * @param info database handle
 * @param database which of the two databases to delete from
 * @param key key
 * @param sub_objects use key as pattern?
 *
 * @return true on success, else false
 *
 * @note MT-NOTE: spool_berkeleydb_delete_object() is MT safe
 */
bool spool_berkeleydb_delete_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                    const bdb_database database,
                                    const char *key, bool sub_objects) {
   DENTER(BDB_LAYER);

   bool ret = true;

   int dbret;

   DB *db;
   DB_TXN *txn;

   db = bdb_get_db(info, database);
   txn = bdb_get_txn(info);

   if (db == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_NOCONNECTIONOPEN_S,
                              bdb_get_database_name(database));
      spool_berkeleydb_error_close(info);
      ret = false;
   } else {
      if (sub_objects) {
         DBC *dbc;

         DPRINTF("querying objects with keys %s*\n", key);

         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbret = db->cursor(db, txn, &dbc, 0);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         if (dbret != 0) {
            spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_BERKELEY_CANNOTCREATECURSOR_IS,
                                    dbret, db_strerror(dbret));
            ret = false;
         } else {
            bool done;
            DBT cursor_dbt, data_dbt;
            /* initialize query to first record for this object type */
            memset(&cursor_dbt, 0, sizeof(cursor_dbt));
            memset(&data_dbt, 0, sizeof(data_dbt));
            cursor_dbt.data = (void *)key;
            cursor_dbt.size = strlen(key) + 1;
            PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            dbret = dbc->c_get(dbc, &cursor_dbt, &data_dbt, DB_SET_RANGE);
            PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            done = false;
            while (!done) {
               if (dbret != 0 && dbret != DB_NOTFOUND) {
                  spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
                  answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                          ANSWER_QUALITY_ERROR, 
                                          MSG_BERKELEY_QUERYERROR_SIS,
                                          key, dbret, db_strerror(dbret));
                  ret = false;
                  done = true;
                  break;
               } else if (dbret == DB_NOTFOUND) {
                  DPRINTF("last record reached\n");
                  done = true;
                  break;
               } else if (cursor_dbt.data != nullptr &&
                          strncmp((char *)cursor_dbt.data, key, strlen(key)) 
                          != 0) {
                  DPRINTF("current key is %s\n", cursor_dbt.data);
                  DPRINTF("last record of this object type reached\n");
                  done = true;
                  break;
               } else {
                  int delete_ret;
                  DBT delete_dbt;

                  /* remember key of record to delete */
                  std::string delete_key{static_cast<const char *>(cursor_dbt.data)};
                  memset(&delete_dbt, 0, sizeof(delete_dbt));
                  delete_dbt.data = delete_key.data();
                  delete_dbt.size = cursor_dbt.size;

                  /* switch cursor to next position */
                  memset(&cursor_dbt, 0, sizeof(cursor_dbt));
                  memset(&data_dbt, 0, sizeof(data_dbt));
                  PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
                  dbret = dbc->c_get(dbc, &cursor_dbt, &data_dbt, DB_NEXT);
                  PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);

                  /* delete record with stored key */
                  PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
                  delete_ret = db->del(db, txn, &delete_dbt, 0);
                  PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
                  if (delete_ret != 0) {
                     answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                             ANSWER_QUALITY_ERROR, 
                                             MSG_BERKELEY_DELETEERROR_SIS,
                                             delete_dbt.data,
                                             delete_ret, db_strerror(delete_ret));
                     ret = false;
                     done = true;
                     break;
                  } else {
                     DEBUG("deleted record with key " SFQ, delete_key.c_str());
                  }
               }
            }
            PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            dbc->c_close(dbc);
            PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         }
      } else {
         DBT delete_dbt;
         memset(&delete_dbt, 0, sizeof(delete_dbt));
         delete_dbt.data = (void *)key;
         delete_dbt.size = strlen(key) + 1;
         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbret = db->del(db, txn, &delete_dbt, 0);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         if (dbret != 0 /* && dbret != DB_NOTFOUND */) {
            spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_BERKELEY_DELETEERROR_SIS,
                                    key, dbret, db_strerror(dbret));
            ret = false;
         } else {
            DEBUG("deleted record with key " SFQ, key);
         }
      }
   }

   DRETURN(ret);
}

/**
 * @brief Delete one or multiple pe task(s)
 *
 * Deletes one or multiple pe_tasks specified by key.
 * The key has the form "`job_id`.`ja_task_id` `pe_task_id`" formatted as
 * "%10d.%10d %s".
 * If sub_objects = true, it can be used as pattern, typically used to
 * delete all pe_tasks of a certain ja_task by setting key to
 * "`job_id`.`ja_task_id`" or just "`job_id`" to delete all pe_tasks
 * dependent on a certain job.
 *
 * @param answer_list used to return error messages
 * @param info database handle
 * @param key key
 * @param sub_objects interpret key as pattern?
 *
 * @return true on success, else false
 *
 * @note MT-NOTE: spool_berkeleydb_delete_pe_task() is MT safe
 *
 * @see #spool_berkeleydb_delete_object
 */
bool spool_berkeleydb_delete_pe_task(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                     const char *key, bool sub_objects) {
   bool ret = true;

   dstring dbkey_dstring;
   char dbkey_buffer[MAX_STRING_SIZE];
   const char *dbkey;
   const char *table_name;

   sge_dstring_init(&dbkey_dstring, dbkey_buffer, sizeof(dbkey_buffer));
   table_name = object_type_get_name(SGE_TYPE_PETASK);
   dbkey = sge_dstring_sprintf(&dbkey_dstring, "%s:%s", table_name, key);
   ret = spool_berkeleydb_delete_object(answer_list, info, BDB_JOB_DB, 
                                        dbkey, sub_objects);

   return ret;
}

/**
 * @brief Delete ja_task(s)
 *
 * Deletes one or multiple ja_tasks specified by key.
 * The ja_task(s) and all dependent pe_tasks are deleted.
 * The key has the form "`job_id`.`ja_task_id`" formatted as "%10d.%10d".
 * If sub_objects = true, it can be used as pattern, typically used to
 * delete all ja_tasks of a certain job by setting key to "`job_id`.".
 *
 * @param answer_list used to return error messages
 * @param info database handle
 * @param key key
 * @param sub_objects use key as pattern?
 *
 * @return true on success, else false
 *
 * @note MT-NOTE: spool_berkeleydb_delete_ja_task() is MT safe
 *
 * @see #spool_berkeleydb_delete_object, #spool_berkeleydb_delete_pe_task
 */
bool spool_berkeleydb_delete_ja_task(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                     const char *key, bool sub_objects) {
   bool ret = true;

   dstring dbkey_dstring;
   char dbkey_buffer[MAX_STRING_SIZE];
   const char *dbkey;
   const char *table_name;

   sge_dstring_init(&dbkey_dstring, dbkey_buffer, sizeof(dbkey_buffer));
   table_name = object_type_get_name(SGE_TYPE_JATASK);
   dbkey = sge_dstring_sprintf(&dbkey_dstring, "%s:%s", table_name, key);
   ret = spool_berkeleydb_delete_object(answer_list, info, BDB_JOB_DB, 
                                        dbkey, sub_objects);

   if (ret) {
      ret = spool_berkeleydb_delete_pe_task(answer_list, info, key, true);
   }

   return ret;
}

/**
 * @brief Delete a job
 *
 * Deletes the given job and all its ja_tasks.
 * Key usually will be the unique job id formatted with %10d, but the function
 * allows for some sort of pattern matching by specifying only parts of the
 * jobid, e.g. the key "00001" will delete all jobs from 1000 to 1999,
 * an empty string will mean "delete all jobs", if sub_objects = true.
 *
 * @param answer_list used to return error messages
 * @param info database handle
 * @param key key (job_number)
 * @param sub_objects is the given key a pattern?
 *
 * @return true on success, else false
 *
 * @note MT-NOTE: spool_berkeleydb_delete_job() is MT safe
 *
 * @see #spool_berkeleydb_delete_object, #spool_berkeleydb_delete_ja_task
 */
bool spool_berkeleydb_delete_job(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                 const char *key, bool sub_objects) {
   bool ret = true;

   dstring dbkey_dstring;
   char dbkey_buffer[MAX_STRING_SIZE];
   const char *dbkey;
   const char *table_name;

   sge_dstring_init(&dbkey_dstring, dbkey_buffer, sizeof(dbkey_buffer));
   table_name = object_type_get_name(SGE_TYPE_JOB);
   dbkey = sge_dstring_sprintf(&dbkey_dstring, "%s:%s", table_name, key);
   ret = spool_berkeleydb_delete_object(answer_list, info, BDB_JOB_DB, 
                                        dbkey, sub_objects);

   if (ret) {
      ret = spool_berkeleydb_delete_ja_task(answer_list, info, key, true);
   }

   return ret;
}

/**
 * @brief Delete a cluster queue
 *
 * Deletes a cluster queue and all its queue instances.
 *
 * @param answer_list used to return error messages
 * @param info database handle
 * @param key key (name) of cluster queue to delete
 *
 * @return true on success, else false
 *
 * @note MT-NOTE: spool_berkeleydb_delete_cqueue() is MT safe
 *
 * @see #spool_berkeleydb_delete_object
 */
bool spool_berkeleydb_delete_cqueue(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                    const char *key) {
   bool ret = true;

   dstring dbkey_dstring;
   char dbkey_buffer[MAX_STRING_SIZE];
   const char *dbkey;
   const char *table_name;

   sge_dstring_init(&dbkey_dstring, dbkey_buffer, sizeof(dbkey_buffer));
   table_name = object_type_get_name(SGE_TYPE_CQUEUE);
   dbkey = sge_dstring_sprintf(&dbkey_dstring, "%s:%s", table_name, key);
   ret = spool_berkeleydb_delete_object(answer_list, info, BDB_CONFIG_DB,
                                        dbkey, false);

   if (ret) {
      table_name = object_type_get_name(SGE_TYPE_QINSTANCE);
      dbkey = sge_dstring_sprintf(&dbkey_dstring, "%s:%s/", table_name, key);
      ret = spool_berkeleydb_delete_object(answer_list, info, BDB_CONFIG_DB,
                                           dbkey, true);
   }

   return ret;
}


/* ---- static functions ---- */

static void
spool_berkeleydb_error_close(bdb_info info) {
   DB_ENV *env;
   DB     *db;
   DB_TXN *txn;
   int i;

   /* try to shutdown all open resources */
   txn = bdb_get_txn(info);
   if (txn != nullptr) {
      txn->abort(txn);
      bdb_set_txn(info, nullptr);
   }

   for (i = (int)BDB_CONFIG_DB; i < (int)BDB_ALL_DBS; i++) {
      db = bdb_get_db(info, (bdb_database)i);
      if (db != nullptr) {
         db->close(db, 0);
         bdb_set_db(info, nullptr, (bdb_database)i);
      }
   }

   env = bdb_get_env(info);
   if (env != nullptr) {
      env->close(env, 0);
      bdb_set_env(info, nullptr);
   }
}

static void
spool_berkeleydb_handle_bdb_error(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                  int bdb_errno) {
   if (bdb_errno == DB_RUNRECOVERY) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_RUNRECOVERY);

      spool_berkeleydb_error_close(info);
      bdb_set_recover(info, true);
   }
}

/** @brief Reopen the databases if another process closed them underneath us
 * @param answer_list to return error messages
 * @param info the handle
 * @return true if the databases are usable afterwards, else false
 */
bool spool_berkeleydb_check_reopen_database(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                            bdb_info info) {
   DENTER(BDB_LAYER);

   bool ret = true;
   DB_ENV *env;

   env = bdb_get_env(info);

   /*
    * if environment is not set, it was either
    * - closed due to an error condition
    * - never open for this thread
    * try to open it.
    */
   if (env == nullptr) {
      ret = spool_berkeleydb_create_environment(answer_list, info);

      if (ret) {
         ret = spool_berkeleydb_open_database(answer_list, info, false);
      }
   }

   DRETURN(ret);
}

/** @brief List the keys that start with a prefix, without reading the records
 * @param answer_list to return error messages
 * @param info the handle
 * @param database which database to look in
 * @param list receives the keys (`STU`)
 * @param key the key prefix
 * @return true on success, else false
 */
bool spool_berkeleydb_read_keys(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                                const bdb_database database,
                                ocs::tom::ListPtr<ocs::tom::STU> *list, const char *key) {
   DENTER(BDB_LAYER);

   bool ret = true;
   int dbret;

   DB *db;
   DB_TXN *txn;

   DBT key_dbt, data_dbt;
   DBC *dbc;

   db  = bdb_get_db(info, database);
   txn = bdb_get_txn(info);

   if (db == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_NOCONNECTIONOPEN_S,
                              bdb_get_database_name(database));
      ret = false;
   } else {
      DPRINTF("querying objects with keys %s*\n", key);

      PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      dbret = db->cursor(db, txn, &dbc, 0);
      PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      if (dbret != 0) {
         spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_CANNOTCREATECURSOR_IS,
                                 dbret, db_strerror(dbret));
         ret = false;
      } else {
         bool done;
         /* initialize query to first record for this object type */
         memset(&key_dbt, 0, sizeof(key_dbt));
         memset(&data_dbt, 0, sizeof(data_dbt));
         key_dbt.data = (void *)key;
         key_dbt.size = strlen(key) + 1;
         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbret = dbc->c_get(dbc, &key_dbt, &data_dbt, DB_SET_RANGE);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         done = false;
         while (!done) {
            if (dbret != 0 && dbret != DB_NOTFOUND) {
               spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                       ANSWER_QUALITY_ERROR, 
                                       MSG_BERKELEY_QUERYERROR_SIS,
                                       key, dbret, db_strerror(dbret));
               ret = false;
               done = true;
               break;
            } else if (dbret == DB_NOTFOUND) {
               DPRINTF("last record reached\n");
               done = true;
               break;
            } else if (key_dbt.data != nullptr &&
                       strncmp((const char *)key_dbt.data, key, strlen(key)) 
                       != 0) {
               DPRINTF("current key is %s\n", key_dbt.data);
               DPRINTF("last record of this object type reached\n");
               done = true;
               break;
            } else {
               DPRINTF(("read object with key " SFQ ", size %d\n",
                        key_dbt.data, data_dbt.size));
               // the list is created with the first key, as the old free emplace_back did it
               if (!*list) {
                  *list = ocs::tom::ListPtr<ocs::tom::STU>::create("");
               }
               (*list)->emplace_back<STU_name>(static_cast<const char *>(key_dbt.data));

               PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
               dbret = dbc->c_get(dbc, &key_dbt, &data_dbt, DB_NEXT);
               PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
            }
         }
         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbc->c_close(dbc);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      }
   }

   DRETURN(ret);
}

/** @brief Read one record and parse it back into an object
 * @param answer_list to return error messages
 * @param info the handle
 * @param database which database to read from
 * @param key the full key of the record
 * @return the owner of the object, empty if it is not there or cannot be parsed
 */
ocs::tom::RawElementPtr
spool_berkeleydb_read_object(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                             const bdb_database database,
                             const char *key) {
   DENTER(BDB_LAYER);

   ocs::tom::RawElementPtr ret;
   int dbret;

   DB *db;
   DB_TXN *txn;

   DBT key_dbt, data_dbt;

   db  = bdb_get_db(info, database);
   txn = bdb_get_txn(info);

   if (db == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_NOCONNECTIONOPEN_S,
                              bdb_get_database_name(database));
   } else {
      DPRINTF("querying object with key %s\n", key);

      /* initialize query to first record for this object type */
      memset(&key_dbt, 0, sizeof(key_dbt));
      key_dbt.data = (void *)key;
      key_dbt.size = strlen(key) + 1;
      memset(&data_dbt, 0, sizeof(data_dbt));
      data_dbt.flags = DB_DBT_MALLOC;
      PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      dbret = db->get(db, txn, &key_dbt, &data_dbt, 0);
      PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      if (dbret != 0) {
         spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_QUERYERROR_SIS,
                                 key, dbret, db_strerror(dbret));
      } else {
         // We specified DB_DBT_MALLOC - BDB mallocs the memory for the object found, the pack buffer takes it over
         // and frees it, also when its header cannot be read
         sge_pack_buffer pb;
         int pack_ret;
         const ocs::tom::FieldDescr *descr;

         DPRINTF(("read object with key " SFQ ", size %d\n",
                  key_dbt.data, data_dbt.size));
         pack_ret = ocs::tom::try_init_buffer_from(&pb, (char *)data_dbt.data, data_dbt.size, false);
         if (pack_ret != PACK_SUCCESS) {
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_BERKELEY_UNPACKINITERROR_SS,
                                    key_dbt.data,
                                    ocs::tom::pack_error_text(pack_ret));
            ret.reset();
         } else {
            // CS-3173: unpack only from a pack buffer that could be initialised
            DPRINTF("init_packbuffer succeeded\n");

            descr = object_type_get_descr(object_name_get_type((const char *)key_dbt.data));
            try {
               ret = ocs::tom::unpack_raw_elem(&pb, descr, pack_part);
            } catch (const ocs::tom::PackException &e) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN,
                                       ANSWER_QUALITY_ERROR,
                                       MSG_BERKELEY_UNPACKERROR_SS,
                                       key_dbt.data,
                                       ocs::tom::pack_error_text(e.code()));
               ret.reset();
            }
         }
         ocs::tom::clear_buffer(&pb);
      }
   }

   DRETURN(ret);
}

/** @brief Read one record as a plain string
 * @param answer_list to return error messages
 * @param info the handle
 * @param database which database to read from
 * @param key the full key of the record
 * @return the string, which the caller frees, or nullptr
 */
char *
spool_berkeleydb_read_string(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info,
                             const bdb_database database,
                             const char *key) {
   DENTER(BDB_LAYER);

   char *ret = nullptr;
   int dbret;

   DB *db;
   DB_TXN *txn;

   DBT key_dbt, data_dbt;

   db  = bdb_get_db(info, database);
   txn = bdb_get_txn(info);

   if (db == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_NOCONNECTIONOPEN_S,
                              bdb_get_database_name(database));
   } else {
      DPRINTF("querying string with key %s\n", key);

      /* initialize query to first record for this object type */
      memset(&key_dbt, 0, sizeof(key_dbt));
      key_dbt.data = (void *)key;
      key_dbt.size = strlen(key) + 1;
      memset(&data_dbt, 0, sizeof(data_dbt));
      data_dbt.flags = DB_DBT_MALLOC;
      PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      dbret = db->get(db, txn, &key_dbt, &data_dbt, 0);
      PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      if (dbret != 0) {
         spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_QUERYERROR_SIS,
                                 key, dbret, db_strerror(dbret));
      } else {
         ret = (char *) data_dbt.data;
      }
   }

   DRETURN(ret);
}

/**
 * @brief Remove the transaction log files that are no longer needed
 *
 * Asks BerkeleyDB for the log files that are not involved in active transactions any more
 * (`DB_ARCH_ABS`) and deletes them.
 *
 * @param answer_list used to return error messages
 * @param info database handle
 * @return true on success, false if there is no connection, the archive list cannot be
 *         retrieved or a file cannot be deleted
 */
static bool
spool_berkeleydb_clear_log(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info) {
   DENTER(BDB_LAYER);

   bool ret = true;
   DB_ENV *env;

   /* check connection */
   env = bdb_get_env(info);
   if (env == nullptr) {
      dstring dbname_dstring = DSTRING_INIT;
      const char *dbname;
   
      dbname = bdb_get_dbname(info, &dbname_dstring);
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                              ANSWER_QUALITY_ERROR, 
                              MSG_BERKELEY_NOCONNECTIONOPEN_S,
                              dbname);
      sge_dstring_free(&dbname_dstring);
      ret = false;
   }

   if (ret) {
      int dbret;
      char **list = nullptr;

      PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      dbret = env->log_archive(env, &list, DB_ARCH_ABS);
      PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
      // BDB allocates the list in one block with malloc(), it is released with one free()
      const ocs::uti::c_ptr<char *> list_owner{list};
      if (dbret != 0) {
         spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_CANNOTRETRIEVELOGARCHIVE_IS,
                                 dbret, db_strerror(dbret));
         ret = false;
      }

      if (ret && list != nullptr) {
         char **file;

         for (file = list; *file != nullptr; file++) {
            if (remove(*file) != 0) {
               dstring error_dstring = DSTRING_INIT;

               answer_list_add_sprintf(answer_list, STATUS_EDISK, 
                                       ANSWER_QUALITY_ERROR, 
                                       MSG_ERRORDELETINGFILE_SS,
                                       *file,
                                       sge_strerror(errno, &error_dstring));
               sge_dstring_free(&error_dstring);
               ret = false;
               break;
            }
         }

      }
   }

   DRETURN(ret);
}

static bool
spool_berkeleydb_checkpoint(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bdb_info info) {
   DENTER(BDB_LAYER);

   bool ret = true;

   /* only necessary for local spooling */
   {
      DB_ENV *env;

      env = bdb_get_env(info);
      if (env == nullptr) {
      dstring dbname_dstring = DSTRING_INIT;
      const char *dbname;
      
         dbname = bdb_get_dbname(info, &dbname_dstring);
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                 ANSWER_QUALITY_ERROR, 
                                 MSG_BERKELEY_NOCONNECTIONOPEN_S,
                                 dbname);
         sge_dstring_free(&dbname_dstring);
         ret = false;
      }

      if (ret) {
         int dbret;

         PROF_START_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         dbret = env->txn_checkpoint(env, 0, 0, 0);
         PROF_STOP_MEASUREMENT(SGE_PROF_SPOOLINGIO);
         if (dbret != 0) {
            spool_berkeleydb_handle_bdb_error(answer_list, info, dbret);
            answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, 
                                    ANSWER_QUALITY_ERROR, 
                                    MSG_BERKELEY_CANNOTCHECKPOINT_IS,
                                    dbret, db_strerror(dbret));
            ret = false;
         } 
      }
   }

   DRETURN(ret);
}
