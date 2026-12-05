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
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The commlib log message queue
 */

#include <cstdio>
#include <cerrno>
#include <cstring>
#include <sys/time.h>
#include <cstdlib>
#include <unistd.h>
#include <libgen.h>

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_stdlib.h"

#include "comm/lists/cl_lists.h"
#include "comm/lists/cl_raw_list_lock.h"
#include "comm/lists/cl_util.h"

static pthread_mutex_t global_cl_log_list_mutex = PTHREAD_MUTEX_INITIALIZER;
static cl_raw_list_t *global_cl_log_list = nullptr;


/* this functions must lock / unlock the raw list manually */
static int cl_log_list_add_log(cl_raw_list_t *list_p, const char *thread_name, int line, const char *function_name,
                               const char *module_name, int thread_id, int thread_state, cl_log_t log_type,
                               const char *message, const char *parameter); /* CR check */

/** @brief Whether a message of a level passes the level of a log list
 * @param ldata the list data of the log list, nullptr while the list is being set up
 * @param log_type the level of the message
 * @return true if the message is to be queued
 */
static bool ocs_cl_log_list_level_passes(const cl_log_list_data_t *ldata, const cl_log_t log_type) {
   return ldata != nullptr && ldata->current_log_level >= log_type && ldata->current_log_level != CL_LOG_OFF;
}

/** @brief Find out whether the calling thread's log list takes a message of a level
 *
 * A commlib thread uses its own log list, any other thread the global one. The list data of the global list is
 * only read while #global_cl_log_list_mutex is held: cl_log_list_cleanup() frees it right after it has reset
 * #global_cl_log_list under that mutex.
 *
 * @param log_type the level of the message
 * @param do_log set to true if the message is to be queued
 * @return #CL_RETVAL_OK, or #CL_RETVAL_LOG_NO_LOGLIST for a commlib thread without a log list
 */
static int ocs_cl_log_list_check_level(const cl_log_t log_type, bool &do_log) {
   do_log = false;
   if (const cl_thread_settings_t *thread_config = cl_thread_get_thread_config(); thread_config != nullptr) {
      if (thread_config->thread_log_list == nullptr) {
         return CL_RETVAL_LOG_NO_LOGLIST;
      }
      const auto *ldata = static_cast<cl_log_list_data_t *>(thread_config->thread_log_list->list_data);
      do_log = ocs_cl_log_list_level_passes(ldata, log_type);
   } else {
      /* TODO: This happens to threads of application which have not started commlib setup function. A thread
       *       config should be provided for these threads, or the application should use commlib threads
       *       ( lists/thread module ) */
      ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
      if (global_cl_log_list != nullptr) {
         const auto *ldata = static_cast<cl_log_list_data_t *>(global_cl_log_list->list_data);
         do_log = ocs_cl_log_list_level_passes(ldata, log_type);
      }
   }
   return CL_RETVAL_OK;
}

/** @brief Write out a log list through its flush function
 *
 * For the global log list the caller holds #global_cl_log_list_mutex, so that cl_log_list_cleanup() cannot free
 * the list while it is flushed.
 *
 * @param list_p the log list
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
static int ocs_cl_log_list_flush_with_function(cl_raw_list_t *list_p) {
   if (list_p == nullptr) {
      return CL_RETVAL_LOG_NO_LOGLIST;
   }
   if (const auto *ldata = static_cast<cl_log_list_data_t *>(list_p->list_data);
       ldata != nullptr && ldata->flush_function != nullptr) {
      return ldata->flush_function(list_p);
   }
   return cl_log_list_flush_list(list_p);
}

#if 0
/* this functions are not needed */
static cl_log_list_elem_t* cl_log_list_get_next_elem(cl_raw_list_t* list_p, cl_log_list_elem_t* elem);
static cl_log_list_elem_t* cl_log_list_get_last_elem(cl_raw_list_t* list_p, cl_log_list_elem_t* elem);
#endif

static int cl_log_list_add_log(cl_raw_list_t *list_p, const char *thread_name, int line, const char *function_name,
                               const char *module_name, int thread_id, int thread_state, cl_log_t log_type,
                               const char *message, const char *parameter) { /* CR check */
   cl_log_list_elem_t *new_elem = nullptr;
   int module_length = 0;
   char *mod_name_start1 = nullptr;
   char *mod_name_start = nullptr;


   if (list_p == nullptr || thread_name == nullptr || function_name == nullptr || module_name == nullptr || message == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* create new cl_log_list_elem_t element */
   new_elem = (cl_log_list_elem_t *) sge_malloc(sizeof(cl_log_list_elem_t));
   if (new_elem == nullptr) {
      return CL_RETVAL_MALLOC;
   }

   new_elem->log_parameter = nullptr;

   if (parameter != nullptr) {
      new_elem->log_parameter = strdup(parameter);
      if (new_elem->log_parameter == nullptr) {
         free(new_elem);
         return CL_RETVAL_MALLOC;
      }
   }

   new_elem->log_message = strdup(message);    /* malloc */
   if (new_elem->log_message == nullptr) {
      if (new_elem->log_parameter != nullptr) {
         free(new_elem->log_parameter);
      }
      free(new_elem);
      return CL_RETVAL_MALLOC;
   }

   new_elem->log_thread_name = strdup(thread_name); /* malloc */
   if (new_elem->log_thread_name == nullptr) {
      free(new_elem->log_message);
      if (new_elem->log_parameter != nullptr) {
         free(new_elem->log_parameter);
      }
      free(new_elem);
      return CL_RETVAL_MALLOC;
   }

   /* this is   b a s e n a m e ( )  */
   mod_name_start1 = strrchr((char *)module_name, '/');
   if (mod_name_start1 != nullptr) {
      mod_name_start = mod_name_start1;
      mod_name_start++;
   }
   if (mod_name_start == nullptr) {
      mod_name_start = (char *) module_name;
   }

   module_length = strlen(function_name) + strlen(mod_name_start) + cl_util_get_int_number_length(line) + 1 + 4;
   new_elem->log_module_name = sge_malloc(sizeof(char) * module_length);
   if (new_elem->log_module_name == nullptr) {
      free(new_elem->log_message);
      free(new_elem->log_thread_name);
      if (new_elem->log_parameter != nullptr) {
         free(new_elem->log_parameter);
      }
      free(new_elem);
      return CL_RETVAL_MALLOC;
   }
   snprintf(new_elem->log_module_name, module_length, "%s [%s/%d]", function_name, mod_name_start, line);

   new_elem->log_thread_id = thread_id;
   new_elem->log_thread_state = thread_state;
   new_elem->log_type = log_type;

   /* append elem and set elem pointer in new element */
   new_elem->raw_elem = cl_raw_list_append_elem(list_p, (void *) new_elem);

   if (new_elem->raw_elem == nullptr) {
      free(new_elem->log_message);
      free(new_elem->log_thread_name);
      if (new_elem->log_parameter != nullptr) {
         free(new_elem->log_parameter);
      }
      free(new_elem->log_module_name);
      free(new_elem);
      return CL_RETVAL_MALLOC;
   }
   return CL_RETVAL_OK;
}

/** @brief The name of a log level
 * @param id the level
 * @return its name, e.g. `"WARNING"`
 */
const char *cl_log_list_convert_type_id(cl_log_t id) {  /* CR check */

   switch (id) {
      case CL_LOG_OFF:
         return "-";
      case CL_LOG_ERROR:
         return "E";
      case CL_LOG_WARNING:
         return "W";
      case CL_LOG_INFO:
         return "I";
      case CL_LOG_DEBUG:
         return "D";
      default:
         return "?";
   }
}

/** @brief Set the level below which messages are dropped
 * @param list_p the log list
 * @param new_log_level the new level
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_log_list_set_log_level(cl_raw_list_t *list_p, cl_log_t new_log_level) {  /* CR check */
   cl_log_list_data_t *ldata = nullptr;
   cl_log_t log_level = CL_LOG_OFF;
   char *env_sge_commlib_debug = nullptr;
   if (list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* check for environment variable SGE_COMMLIB_DEBUG */
   log_level = new_log_level;
   env_sge_commlib_debug = getenv("SGE_COMMLIB_DEBUG");
   if (env_sge_commlib_debug != nullptr) {
      log_level = (cl_log_t) cl_util_get_ulong_value(env_sge_commlib_debug);
   }

   if (log_level < CL_LOG_OFF || log_level > CL_LOG_DEBUG) {
      CL_LOG(CL_LOG_ERROR, "undefined log level");
      return CL_RETVAL_PARAMS;
   }

   ldata = (cl_log_list_data_t *)list_p->list_data;
   if (ldata != nullptr) {
      CL_LOG_STR(CL_LOG_INFO, "setting loglevel to", cl_log_list_convert_type_id(log_level));
      ldata->current_log_level = log_level;
      return CL_RETVAL_OK;
   }

   return CL_RETVAL_LIST_DATA_IS_NULL;
}

/** @brief Remove and free the oldest queued message
 * @param list_p the log list
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_log_list_del_log(cl_raw_list_t *list_p) {  /* CR check */
   cl_log_list_elem_t *elem = nullptr;

   /* search for element */
   elem = cl_log_list_get_first_elem(list_p);

   /* remove elem from list and delete elem */
   if (elem) {
      cl_raw_list_remove_elem(list_p, elem->raw_elem);
      free(elem->log_parameter);
      free(elem->log_message);
      free(elem->log_thread_name);
      free(elem->log_module_name);
      free(elem);
      return CL_RETVAL_OK;
   }
   return CL_RETVAL_THREAD_NOT_FOUND;
}

/** @brief The oldest queued message
 * @param list_p the log list
 * @return the element, or nullptr when the queue is empty
 */
cl_log_list_elem_t *cl_log_list_get_first_elem(cl_raw_list_t *list_p) {   /* CR check */
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_first_elem(list_p);
   if (raw_elem) {
      return (cl_log_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

#if 0
static cl_log_list_elem_t* cl_log_list_get_next_elem(cl_raw_list_t* list_p, cl_log_list_elem_t* elem) {
   cl_raw_list_elem_t* next_raw_elem = nullptr;
 
   if (elem != nullptr) {
      cl_raw_list_elem_t* raw_elem = elem->raw_elem;
      next_raw_elem = cl_raw_list_get_next_elem(raw_elem);
      if (next_raw_elem) {
         return (cl_log_list_elem_t*) next_raw_elem->data;
      }
   }
   return nullptr;
}

static cl_log_list_elem_t* cl_log_list_get_last_elem(cl_raw_list_t* list_p, cl_log_list_elem_t* elem) {
   cl_raw_list_elem_t* last_raw_elem = nullptr;
   
   if (elem != nullptr) {
      cl_raw_list_elem_t* raw_elem = elem->raw_elem;
      last_raw_elem = cl_raw_list_get_last_elem(raw_elem);
      if (last_raw_elem) {
         return (cl_log_list_elem_t*) last_raw_elem->data;
      }
   }
   return nullptr;
}
#endif


/* functions from header file */



/* setup log list 

   cl_raw_list_t** list_p       -> address to raw list pointer to setup 
   const char*     creator_name -> name of the creator thread (e.g. "application")
   int id                       -> creator id

   return values

      CL_RETVAL_OK   - list initalized, to cleanup call cl_log_list_cleanup()
      CL_RETVAL_XXX  - error code   

   CL_RETVAL_XXX integer
*/
/** @brief Create the log list
 * @param list_p receives the new list
 * @param creator_name name of the creating thread
 * @param creator_id id of the creating thread
 * @param flush_type when queued messages are written out
 * @param flush_func the application's writer, may be nullptr for the default; it is called with the global
 *                   log list mutex held for application threads, so it must not log through `CL_LOG*` or
 *                   call cl_log_list_flush()
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_log_list_setup(cl_raw_list_t **list_p, const char *creator_name, int creator_id,
                      cl_log_list_flush_method_t flush_type, cl_log_func_t flush_func) {
   int ret_val;
   char *env_sge_commlib_debug = nullptr;

   cl_log_list_data_t *ldata = nullptr;
   cl_thread_settings_t *creator_settings = nullptr;

   if (list_p == nullptr || creator_name == nullptr) {
      /* parameter error */
      return CL_RETVAL_PARAMS;
   }

   if (*list_p != nullptr) {
      /* the list is already initialized */
      return CL_RETVAL_PARAMS;
   }

   /* malloc creator and list data structures */
   creator_settings = (cl_thread_settings_t *) sge_malloc(sizeof(cl_thread_settings_t));
   if (creator_settings == nullptr) {
      return CL_RETVAL_MALLOC;
   }

   ldata = (cl_log_list_data_t *) sge_malloc(sizeof(cl_log_list_data_t));
   if (ldata == nullptr) {
      free(creator_settings);
      return CL_RETVAL_MALLOC;
   }
   ldata->list_creator_settings = nullptr;  /* init the list data to nullptr */

   /* all CL_LOG() macro function calls in startup phase of the log list
      are lost, because the list is not completey set up !!! */

   /* create a raw list */
   ret_val = cl_raw_list_setup(list_p, "log list", 1);/* enable list locking */
   if (ret_val != CL_RETVAL_OK) {
      free(creator_settings);
      free(ldata);
      return ret_val;
   }

   /* set list_data pointer to nullptr to disable logging */
   (*list_p)->list_data = nullptr;        /* do not log in setup phase */
   (*list_p)->list_type = CL_LOG_LIST;


   /* setup creator thread information */
   if ((ret_val = cl_thread_setup(creator_settings, *list_p, creator_name, creator_id, nullptr, nullptr, nullptr,
                                  CL_TT_CREATOR)) != CL_RETVAL_OK) {
      cl_thread_cleanup(creator_settings);
      free(creator_settings);
      free(ldata);
      cl_log_list_cleanup(list_p);
      return ret_val;
   }

   /* initialization done, now set list_data to enable logging */
   (*list_p)->list_data = ldata;
   ldata->list_creator_settings = creator_settings;
   ldata->current_log_level = CL_LOG_WARNING;  /* initial loglevel is CL_LOG_WARNING */
   ldata->flush_type = flush_type;
   if (flush_func != nullptr) {
      ldata->flush_function = *flush_func;
   } else {
      ldata->flush_function = cl_log_list_flush_list;
   }

   /* check for environment variable SGE_COMMLIB_DEBUG */
   env_sge_commlib_debug = getenv("SGE_COMMLIB_DEBUG");
   if (env_sge_commlib_debug != nullptr) {
      ldata->current_log_level = (cl_log_t) cl_util_get_ulong_value(env_sge_commlib_debug);
   }

   CL_LOG(CL_LOG_INFO, "cl_log_list_setup() complete");

   switch (ldata->flush_type) {
      case CL_LOG_FLUSHED:
         CL_LOG(CL_LOG_INFO, "log entries are flushed by application");
         break;
      case CL_LOG_IMMEDIATE:
         CL_LOG(CL_LOG_INFO, "log entires are flushed immediate");
         break;
   }

   {
      ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
      global_cl_log_list = *list_p;
   }

   return CL_RETVAL_OK;
}

/** @brief Flush what is queued and free the log list
 *
 * cl_log_list_setup() made the creator settings the calling thread's own thread config. When that entry still
 * points to the settings freed here, it is cleared, so that a later `CL_LOG*` or cl_log_list_setup() of the
 * thread does not use freed memory. Only the entry of the calling thread can be cleared, so the list has to be
 * cleaned up by the thread that set it up; cl_com_cleanup_commlib() deletes the thread config key beforehand
 * anyway.
 *
 * When the list cannot be locked, nothing is detached or freed and the lock error is returned (CS-3357); the
 * flush below locks it again.
 *
 * @param list_p the list, set to nullptr on success
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_log_list_cleanup(cl_raw_list_t **list_p) {          /* CR check */
   int ret_val;
   int ret_val2;
   cl_log_list_data_t *ldata = nullptr;
   cl_thread_settings_t *creator_settings = nullptr;

   if (list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   if (*list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   {
      // a list that cannot be locked cannot be flushed: it is left alone before anything is detached or freed
      // (CS-3357)
      const cl::RawListLock probe_lock(*list_p);
      if (!probe_lock.ok()) {
         return probe_lock.error();
      }
   }

   {
      ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
      global_cl_log_list = nullptr;
   }

   /* set ldata and creator_settings */
   ldata = (cl_log_list_data_t *) (*list_p)->list_data;
   if (ldata != nullptr) {
      creator_settings = ldata->list_creator_settings;
   }

   /* cleanup creator thread */
   ret_val = cl_thread_cleanup(creator_settings);

   // the creator settings are freed below, the calling thread must not keep them as its thread config
   if (creator_settings != nullptr && cl_thread_get_thread_config() == creator_settings) {
      cl_thread_unset_thread_config();
   }

   /* flush all list content to get list empty*/
   cl_log_list_flush_list(*list_p);

   /* free list data */
   free(ldata);
   (*list_p)->list_data = nullptr;

   /* free creator_settings */
   free(creator_settings);

   ret_val2 = cl_raw_list_cleanup(list_p);

   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }
   return ret_val2;
}

#if 0

cl_thread_settings_t* cl_log_list_get_creator_thread(cl_thread_settings_t* thread_config) {  /* CR check */
   cl_raw_list_t*         log_list = nullptr;
   cl_thread_settings_t*  creator_thread = nullptr;
   cl_log_list_data_t*    ldata = nullptr;

   if (thread_config == nullptr) {
      return nullptr;
   }

   log_list = thread_config->thread_log_list;   
   if (log_list != nullptr) {
      ldata = log_list->list_data;
      if (ldata != nullptr) {
         creator_thread = ldata->list_creator_settings;
      }
   }
   return creator_thread;
}
#endif

/** @brief Queue one log message
 *
 * Behind #CL_LOG. Appends and returns; nothing is written here, so a thread
 * holding a connection lock never blocks on the log file.
 *
 * @param log_type the level
 * @param line the source line the message came from
 * @param function_name the function it came from
 * @param module_name the module it came from
 * @param log_text the message
 * @param log_param additional text, may be nullptr
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_log_list_log(cl_log_t log_type, int line, const char *function_name, const char *module_name, const char *log_text,
                const char *log_param) {

   int ret_val2;
   cl_thread_settings_t *thread_config = nullptr;
   cl_log_list_data_t *ldata = nullptr;
   char help[64];

   if (log_text == nullptr || module_name == nullptr || function_name == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* get the thread configuration for the calling thread */
   thread_config = cl_thread_get_thread_config();

#if 0
   /* This is to get all debug messages at startup of log list, only enable this
      for debugging the log list code */
   if (thread_config == nullptr) {
      printf("cl_log_list_log(): cl_thread_get_thread_config() returns nullptr\n");
      if (log_text && module_name && log_param) { printf("%s:%s %s\n",function_name , log_text, log_param);}
   }
#endif


   if (thread_config != nullptr) {
      if (thread_config->thread_log_list == nullptr) {
         return CL_RETVAL_LOG_NO_LOGLIST;
      }


      /* check current log level */
      ldata = (cl_log_list_data_t *)thread_config->thread_log_list->list_data;
      if (ldata != nullptr) {
         if (ldata->current_log_level < log_type || ldata->current_log_level == CL_LOG_OFF) {
            return CL_RETVAL_OK;  /* message log doesn't match current log level or is switched off */
         }
      } else {
         return CL_RETVAL_OK;  /* never try logging without list data ( this happens on setting up the log list ) */
      }

      cl::RawListLock log_list_lock(thread_config->thread_log_list);
      if (!log_list_lock.ok()) {
         return log_list_lock.error();
      }

      snprintf(help, 64, "%s (t@%ld/pid=%ld)", thread_config->thread_name, (unsigned long) pthread_self(),
               (unsigned long) getpid());
      ret_val2 = cl_log_list_add_log(thread_config->thread_log_list,
                                     help,
                                     line,
                                     function_name,
                                     module_name,
                                     thread_config->thread_id,
                                     thread_config->thread_state,
                                     log_type,
                                     log_text,
                                     log_param);

      // a queued message stays queued and is flushed also when unlocking fails (CS-3357)
      const int add_result = log_list_lock.unlock_with_result(ret_val2);
      if (ldata != nullptr) {
         if (ldata->flush_type == CL_LOG_IMMEDIATE) {
            cl_log_list_flush();
         }
      }
      return add_result;
   } else {
      /* TODO 2 of 2 :
       *  This happens to threads of application which have not started 
       *  commlib setup function. A thread config should be provided for these
       *  threads, or the application should use commlib threads ( lists/thread module ) 
       */
      // held until the message is queued and, with CL_LOG_IMMEDIATE, flushed
      ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
      /* This must be an application thread */
      if (global_cl_log_list != nullptr) {
         ldata = (cl_log_list_data_t *)global_cl_log_list->list_data;
         if (ldata != nullptr) {
            if (ldata->current_log_level < log_type || ldata->current_log_level == CL_LOG_OFF) {
               return CL_RETVAL_OK;  /* message log doesn't match current log level or is switched off */
            }
         } else {
            return CL_RETVAL_OK;  /* never try logging without list data ( this happens on setting up the log list ) */
         }
         cl::RawListLock log_list_lock(global_cl_log_list);
         if (!log_list_lock.ok()) {
            return log_list_lock.error();
         }

         snprintf(help, 64, "unknown (t@%ld/pid=%ld)", (unsigned long) pthread_self(), (unsigned long) getpid());
         ret_val2 = cl_log_list_add_log(global_cl_log_list,
                                        help,
                                        line,
                                        function_name,
                                        module_name,
                                        -1,
                                        -1,
                                        log_type,
                                        log_text,
                                        log_param);

         // a queued message stays queued and is flushed also when unlocking fails (CS-3357)
         const int add_result = log_list_lock.unlock_with_result(ret_val2);
         if (ldata->flush_type == CL_LOG_IMMEDIATE) {
            // global_cl_log_list_mutex is still held, cl_log_list_flush() would take it again
            ocs_cl_log_list_flush_with_function(global_cl_log_list);
         }
         return add_result;
      }
      return CL_RETVAL_LOG_NO_LOGLIST;
   }
}

/** @brief Queue one log message with two strings and a number appended
 *
 * Behind #CL_LOG_STR_STR_INT.
 *
 * @param log_type the level
 * @param line the source line the message came from
 * @param function_name the function it came from
 * @param module_name the module it came from
 * @param log_text the message
 * @param log_1 first string
 * @param log_2 second string
 * @param log_3 the number
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_log_list_log_ssi(cl_log_t log_type, int line, const char *function_name, const char *module_name,
                        const char *log_text,
                        const char *log_1, const char *log_2, int log_3) {
   bool do_log = false;
   if (const int ret_val = ocs_cl_log_list_check_level(log_type, do_log); ret_val != CL_RETVAL_OK || !do_log) {
      return ret_val;
   }

   char my_buffer[512];
   snprintf(my_buffer, sizeof(my_buffer), "\"%s/%s/%d\"", log_1 != nullptr ? log_1 : "nullptr",
            log_2 != nullptr ? log_2 : "nullptr", log_3);
   return cl_log_list_log(log_type, line, function_name, module_name, log_text, my_buffer);
}

/** @brief Queue one log message with a number appended
 *
 * Behind #CL_LOG_INT.
 *
 * @param log_type the level
 * @param line the source line the message came from
 * @param function_name the function it came from
 * @param module_name the module it came from
 * @param log_text the message
 * @param param the number
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_log_list_log_int(cl_log_t log_type, int line, const char *function_name, const char *module_name,
                        const char *log_text, int param) {
   bool do_log = false;
   if (const int ret_val = ocs_cl_log_list_check_level(log_type, do_log); ret_val != CL_RETVAL_OK || !do_log) {
      return ret_val;
   }

   char my_int_buffer[512];
   snprintf(my_int_buffer, sizeof(my_int_buffer), "%d", param);
   return cl_log_list_log(log_type, line, function_name, module_name, log_text, my_int_buffer);
}

/** @brief Write out what is queued in the calling thread's log list
 *
 * A commlib thread flushes its own log list. Any other thread flushes the global one, and holds
 * #global_cl_log_list_mutex for the whole flush, so that cl_log_list_cleanup() cannot free the list under it.
 *
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_log_list_flush() {        /* CR check */
   if (const cl_thread_settings_t *thread_config = cl_thread_get_thread_config(); thread_config != nullptr) {
      /* This is a commlib internal thread use thread config */
      return ocs_cl_log_list_flush_with_function(thread_config->thread_log_list);
   }

   /* This thread has had no setup by commlib, it must be an application thread */
   ocs::uti::ScopedMutex log_list_mutex_lock("global_cl_log_list_mutex", &global_cl_log_list_mutex);
   return ocs_cl_log_list_flush_with_function(global_cl_log_list);
}

/** @brief Write out what is queued in a given log list
 * @param list_p the log list
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_log_list_flush_list(cl_raw_list_t *list_p) {        /* CR check */
   cl_log_list_elem_t *elem = nullptr;
   struct timeval now;


   if (list_p == nullptr) {
      return CL_RETVAL_LOG_NO_LOGLIST;
   }

   cl::RawListLock list_lock(list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   while ((elem = cl_log_list_get_first_elem(list_p)) != nullptr) {
      /* TODO: rework logging output (log to file? call foreign log function, got by function pointer ?) */

      gettimeofday(&now, nullptr);

      printf("%-76s|", elem->log_module_name);
      if (elem->log_parameter == nullptr) {
         printf("%10ld.%-6ld|%35s|%s|%s| %s\n",
                (long) now.tv_sec,
                (long) now.tv_usec,
                elem->log_thread_name,
                cl_thread_convert_state_id(elem->log_thread_state),
                cl_log_list_convert_type_id(elem->log_type),
                elem->log_message);
      } else {
         printf("%10ld.%-6ld|%35s|%s|%s| %s %s\n",
                (long) now.tv_sec,
                (long) now.tv_usec,
                elem->log_thread_name,
                cl_thread_convert_state_id(elem->log_thread_state),
                cl_log_list_convert_type_id(elem->log_type),
                elem->log_message,
                elem->log_parameter);
      }
      cl_log_list_del_log(list_p);
      fflush(stdout);
   }

   return list_lock.unlock_with_result(CL_RETVAL_OK);
}






