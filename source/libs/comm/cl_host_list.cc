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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The host name cache
 */

#include <cstdio>
#include <cerrno>
#include <cstring>
#include <sys/time.h>
#include <cstdlib>

#include "uti/sge_hostname.h"
#include "uti/sge_stdlib.h"

#include "comm/lists/cl_raw_list_lock.h"
#include "comm/lists/cl_util.h"
#include "comm/cl_host_list.h"
#include "comm/cl_host_alias_list.h"
#include "comm/cl_commlib.h"

static struct in_addr *cl_com_copy_in_addr(struct in_addr *in_addr);

static cl_com_hostent_t *cl_com_copy_hostent(cl_com_hostent_t *hostent);

/** @brief Create the host cache
 * @param list_p receives the new list
 * @param list_name name for log messages
 * @param method whether names are compared short or fully qualified
 * @param host_alias_file path to the alias file, may be nullptr
 * @param local_domain_name the domain stripped for short comparison
 * @param entry_life_time how long an entry survives untouched
 * @param entry_update_time how long a resolution stays valid
 * @param entry_reresolve_time how soon an unresolvable name is retried
 * @param create_hash build the lookup table
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_host_list_setup(cl_raw_list_t **list_p,
                       const char *list_name,
                       cl_host_resolve_method_t method,
                       char *host_alias_file,
                       char *local_domain_name,
                       unsigned long entry_life_time,
                       unsigned long entry_update_time,
                       unsigned long entry_reresolve_time,
                       bool create_hash) {
   int ret_val = CL_RETVAL_OK;
   cl_host_list_data_t *ldata = nullptr;

   ldata = (cl_host_list_data_t *) sge_malloc(sizeof(cl_host_list_data_t));
   if (ldata == nullptr) {
      return CL_RETVAL_MALLOC;
   }
   ldata->host_alias_file = nullptr;
   ldata->alias_file_changed = 0;
   ldata->host_alias_list = nullptr;
   ldata->resolve_method = method;
   ldata->entry_life_time = entry_life_time;
   ldata->entry_update_time = entry_update_time;
   ldata->entry_reresolve_time = entry_reresolve_time;
   ldata->last_refresh_time = 0;

   if (local_domain_name == nullptr && method == CL_LONG) {
      CL_LOG(CL_LOG_WARNING, "can't compare short host names without default domain when method is CL_LONG");
   }


   if (entry_life_time == 0) {
      unsigned long help_value = 0;

      help_value = cl_util_get_ulong_value(getenv("SGE_COMMLIB_HOST_LIST_LIFE_TIME"));
      if (help_value > 0) {
         CL_LOG(CL_LOG_INFO, "environment variable SGE_COMMLIB_HOST_LIST_LIFE_TIME is set");
         ldata->entry_life_time = help_value;
      } else {
         CL_LOG(CL_LOG_INFO, "using default value for entry_life_time");
         ldata->entry_life_time = CL_HOST_LIST_DEFAULT_LIFE_TIME;
      }
   }

   if (entry_update_time == 0) {
      unsigned long help_value = 0;

      help_value = cl_util_get_ulong_value(getenv("SGE_COMMLIB_HOST_LIST_UPDATE_TIME"));
      if (help_value > 0) {
         CL_LOG(CL_LOG_INFO, "environment variable SGE_COMMLIB_HOST_LIST_UPDATE_TIME is set");
         ldata->entry_update_time = help_value;
      } else {
         CL_LOG(CL_LOG_INFO, "using default value for entry_update_time");
         ldata->entry_update_time = CL_HOST_LIST_DEFAULT_UPDATE_TIME;
      }
   }

   if (entry_reresolve_time == 0) {
      unsigned long help_value = 0;

      help_value = cl_util_get_ulong_value(getenv("SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME"));
      if (help_value > 0) {
         CL_LOG(CL_LOG_INFO, "environment variable SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME is set");
         ldata->entry_reresolve_time = help_value;
      } else {
         CL_LOG(CL_LOG_INFO, "using default value for entry_reresolve_time");
         ldata->entry_reresolve_time = CL_HOST_LIST_DEFAULT_RERESOLVE_TIME;
      }
   }

   if (ldata->entry_life_time > CL_HOST_LIST_MAX_LIFE_TIME) {
      CL_LOG_INT(CL_LOG_WARNING, "entry_life_time exceeds maximum of", CL_HOST_LIST_MAX_LIFE_TIME);
      CL_LOG(CL_LOG_WARNING, "using default value for entry_life_time");
      ldata->entry_life_time = CL_HOST_LIST_DEFAULT_LIFE_TIME;
   }

   if (ldata->entry_update_time > CL_HOST_LIST_MAX_UPDATE_TIME) {
      CL_LOG_INT(CL_LOG_WARNING, "entry_update_time exceeds maximum of", CL_HOST_LIST_MAX_UPDATE_TIME);
      CL_LOG(CL_LOG_WARNING, "using default value for entry_update_time");
      ldata->entry_update_time = CL_HOST_LIST_DEFAULT_UPDATE_TIME;
   }

   if (ldata->entry_reresolve_time > CL_HOST_LIST_MAX_RERESOLVE_TIME) {
      CL_LOG_INT(CL_LOG_WARNING, "entry_reresolve_time exceeds maximum of", CL_HOST_LIST_MAX_RERESOLVE_TIME);
      CL_LOG(CL_LOG_WARNING, "using default value for entry_reresolve_time");
      ldata->entry_reresolve_time = CL_HOST_LIST_DEFAULT_RERESOLVE_TIME;
   }

   if (ldata->entry_life_time <= ldata->entry_update_time || ldata->entry_life_time <= ldata->entry_reresolve_time) {
      sge_free(&ldata);
      CL_LOG(CL_LOG_ERROR, "entry_life_time must be >= entry_update_time and >= entry_reresolve_time");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS,
                                        "SGE_COMMLIB_HOST_LIST_LIFE_TIME must be >= SGE_COMMLIB_HOST_LIST_UPDATE_TIME and >= SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME");
      return CL_RETVAL_PARAMS;
   }
   if (ldata->entry_update_time <= ldata->entry_reresolve_time) {
      sge_free(&ldata);
      CL_LOG(CL_LOG_ERROR, "entry_update_time must be >= entry_reresolve_time");
      cl_commlib_push_application_error(CL_LOG_ERROR, CL_RETVAL_PARAMS,
                                        "SGE_COMMLIB_HOST_LIST_UPDATE_TIME must be >= SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME");
      return CL_RETVAL_PARAMS;
   }

   ret_val = cl_host_alias_list_setup(&(ldata->host_alias_list), "host alias list");
   if (ret_val != CL_RETVAL_OK) {
      sge_free(&ldata);
      CL_LOG(CL_LOG_ERROR, "error setting up host alias list");
      return ret_val;
   }

   if (host_alias_file != nullptr) {
      ldata->host_alias_file = strdup(host_alias_file);
      ldata->alias_file_changed = 1;
      if (ldata->host_alias_file == nullptr) {
         sge_free(&ldata);
         return CL_RETVAL_MALLOC;
      }
   } else {
      ldata->host_alias_file = nullptr;
   }

   if (local_domain_name != nullptr) {
      ldata->local_domain_name = strdup(local_domain_name);
      if (ldata->local_domain_name == nullptr) {
         if (ldata->host_alias_file != nullptr) {
            sge_free(&(ldata->host_alias_file));
         }
         sge_free(&ldata);
         return CL_RETVAL_MALLOC;
      }
   } else {
      ldata->local_domain_name = nullptr;
   }


   ret_val = cl_raw_list_setup(list_p, list_name, 1);
   if (ret_val != CL_RETVAL_OK) {
      if (ldata->host_alias_file != nullptr) {
         sge_free(&(ldata->host_alias_file));
      }
      if (ldata->local_domain_name != nullptr) {
         sge_free(&(ldata->local_domain_name));
      }
      sge_free(&ldata);
      return ret_val;
   }

   switch (ldata->resolve_method) {
      case CL_SHORT:
         CL_LOG(CL_LOG_INFO, "using short hostname for host compare operations");
         break;

      case CL_LONG:
         CL_LOG(CL_LOG_INFO, "using long hostname for host compare operations");
         break;

      default:
         CL_LOG(CL_LOG_WARNING, "undefined resolving method");
         break;
   }

   if (ldata->host_alias_file != nullptr) {
      CL_LOG_STR(CL_LOG_INFO, "using host alias file:", ldata->host_alias_file);
   } else {
      CL_LOG(CL_LOG_INFO, "no host alias file specified");
   }
   if (ldata->local_domain_name != nullptr) {
      CL_LOG_STR(CL_LOG_INFO, "using local domain name:", ldata->local_domain_name);
   } else {
      CL_LOG(CL_LOG_INFO, "no local domain specified");
   }

   /* create hashtable */
   if (create_hash) {
      ldata->ht = sge_htable_create(4, dup_func_string, ocs_htable_release_string,
                                    hash_func_string, hash_compare_string);
      if (ldata->ht == nullptr) {
         cl_raw_list_cleanup(list_p);
         if (ldata->host_alias_file != nullptr) {
            sge_free(&(ldata->host_alias_file));
         }
         if (ldata->local_domain_name != nullptr) {
            sge_free(&(ldata->local_domain_name));
         }
         sge_free(&ldata);
         return CL_RETVAL_MALLOC;
      }
      CL_LOG_INT(CL_LOG_INFO, "created hash table with size =", 4);
   } else {
      CL_LOG(CL_LOG_INFO, "created NO hash table!");
      ldata->ht = nullptr;
   }

   /* set private list data */
   (*list_p)->list_data = ldata;

   CL_LOG_INT(CL_LOG_INFO, "entry_life_time is", (int) ldata->entry_life_time);
   CL_LOG_INT(CL_LOG_INFO, "entry_update_time is", (int) ldata->entry_update_time);
   CL_LOG_INT(CL_LOG_INFO, "entry_reresolve_time is", (int) ldata->entry_reresolve_time);

   return ret_val;
}

/** @brief Pick the value of one cache time for cl_host_list_set_times()
 *
 * The environment variable of the daemon takes precedence: it is the way to change the time for
 * one daemon only. Without it, the requested value is used, or the current one if none was
 * requested.
 *
 * @param env_name  name of the environment variable for this time
 * @param requested the requested time in seconds, 0 for none
 * @param current   the time the list uses now
 * @return the time the list is to use
 */
static unsigned long cl_host_list_pick_time(const char *env_name, unsigned long requested,
                                            unsigned long current) {
   if (cl_util_get_ulong_value(getenv(env_name)) > 0) {
      return current;
   }
   if (requested > 0) {
      return requested;
   }
   return current;
}

/** @brief Change the times of a host list after its setup
 *
 * The times are taken over together, and only if they fit together: each one is at most its
 * maximum (CL_HOST_LIST_MAX_*), and the life time is longer than the update time, which is longer
 * than the reresolve time. Otherwise the list keeps the times it has. A time whose environment
 * variable (SGE_COMMLIB_HOST_LIST_*) is set for the daemon keeps the value of the variable.
 *
 * @param list_p              the host list
 * @param entry_life_time     life time of an entry in seconds, 0 keeps the current one
 * @param entry_update_time   time after which an entry is resolved again, 0 keeps the current one
 * @param entry_reresolve_time time after which an entry that could not be resolved is resolved
 *                            again, 0 keeps the current one
 * @return CL_RETVAL_OK, CL_RETVAL_PARAMS if the times do not fit, or a locking error
 */
int cl_host_list_set_times(cl_raw_list_t *list_p, unsigned long entry_life_time,
                           unsigned long entry_update_time, unsigned long entry_reresolve_time) {
   if (list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock list_lock(list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   auto *ldata = (cl_host_list_data_t *) list_p->list_data;
   if (ldata == nullptr) {
      list_lock.unlock();
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   unsigned long life_time = cl_host_list_pick_time("SGE_COMMLIB_HOST_LIST_LIFE_TIME",
                                                    entry_life_time, ldata->entry_life_time);
   unsigned long update_time = cl_host_list_pick_time("SGE_COMMLIB_HOST_LIST_UPDATE_TIME",
                                                      entry_update_time, ldata->entry_update_time);
   unsigned long reresolve_time = cl_host_list_pick_time("SGE_COMMLIB_HOST_LIST_RERESOLVE_TIME",
                                                         entry_reresolve_time,
                                                         ldata->entry_reresolve_time);

   if (life_time > CL_HOST_LIST_MAX_LIFE_TIME || update_time > CL_HOST_LIST_MAX_UPDATE_TIME ||
       reresolve_time > CL_HOST_LIST_MAX_RERESOLVE_TIME ||
       life_time <= update_time || update_time <= reresolve_time) {
      list_lock.unlock();
      CL_LOG(CL_LOG_ERROR, "host list times do not fit together, keeping the current ones");
      return CL_RETVAL_PARAMS;
   }

   ldata->entry_life_time = life_time;
   ldata->entry_update_time = update_time;
   ldata->entry_reresolve_time = reresolve_time;
   CL_LOG_INT(CL_LOG_INFO, "entry_life_time is", (int) ldata->entry_life_time);
   CL_LOG_INT(CL_LOG_INFO, "entry_update_time is", (int) ldata->entry_update_time);
   CL_LOG_INT(CL_LOG_INFO, "entry_reresolve_time is", (int) ldata->entry_reresolve_time);

   return list_lock.unlock_with_result(CL_RETVAL_OK);
}

/** @brief Copy a host cache, locking the source
 * @param destination receives the copy
 * @param source the list to copy
 * @param create_hash build a lookup table for the copy
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_host_list_copy(cl_raw_list_t **destination, cl_raw_list_t *source, bool create_hash) {
   int ret_val = CL_RETVAL_OK;
   cl_host_list_data_t *ldata_source = nullptr;
   cl_host_list_data_t *ldata_dest = nullptr;
   cl_host_alias_list_elem_t *alias_elem = nullptr;
   cl_host_list_elem_t *host_elem = nullptr;

   if (source == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock source_lock(source);
   if (!source_lock.ok()) {
      return source_lock.error();
   }

   /* create a new host list */
   ldata_source = (cl_host_list_data_t *) source->list_data;
   if (ldata_source != nullptr) {
      ret_val = cl_host_list_setup(destination,
                                   source->list_name,
                                   ldata_source->resolve_method,
                                   ldata_source->host_alias_file,
                                   ldata_source->local_domain_name,
                                   ldata_source->entry_life_time,
                                   ldata_source->entry_update_time,
                                   ldata_source->entry_reresolve_time,
                                   create_hash);
   } else {
      CL_LOG(CL_LOG_ERROR, "not list data specified");
      ret_val = CL_RETVAL_UNKNOWN;
   }

   if (ret_val != CL_RETVAL_OK) {
      source_lock.unlock();
      cl_host_list_cleanup(destination);
      return ret_val;
   }

   /* list created, now get private data structures */
   ldata_dest = (cl_host_list_data_t *) (*destination)->list_data;

   ldata_dest->alias_file_changed = ldata_source->alias_file_changed;
   ldata_dest->last_refresh_time = ldata_source->last_refresh_time;

   /* now copy alias list, its lock nested inside the one of the source list */
   {
      cl::RawListLock alias_lock(ldata_source->host_alias_list);
      if (!alias_lock.ok()) {
         source_lock.unlock();
         cl_host_list_cleanup(destination);
         return alias_lock.error();
      }

      alias_elem = cl_host_alias_list_get_first_elem(ldata_source->host_alias_list);
      while (alias_elem) {
         ret_val = cl_host_alias_list_append_host(ldata_dest->host_alias_list,
                                                  alias_elem->local_resolved_hostname,
                                                  alias_elem->alias_name, 0);
         if (ret_val != CL_RETVAL_OK) {
            alias_lock.unlock();
            source_lock.unlock();
            cl_host_list_cleanup(destination);
            return ret_val;
         }
         alias_elem = cl_host_alias_list_get_next_elem(alias_elem);
      }
   }

   /* ok, now copy the entries */
   host_elem = cl_host_list_get_first_elem(source);
   while (host_elem) {
      cl_com_host_spec_t *new_host_spec = nullptr;

      new_host_spec = (cl_com_host_spec_t *) sge_malloc(sizeof(cl_com_host_spec_t));
      if (new_host_spec == nullptr) {
         source_lock.unlock();
         cl_host_list_cleanup(destination);
         return CL_RETVAL_MALLOC;
      }

      /* copy host_spec_ type */
      new_host_spec->resolve_error = host_elem->host_spec->resolve_error;
      new_host_spec->last_resolve_time = host_elem->host_spec->last_resolve_time;
      new_host_spec->creation_time = host_elem->host_spec->creation_time;

      if (host_elem->host_spec->resolved_name) {
         new_host_spec->resolved_name = strdup(host_elem->host_spec->resolved_name);
         if (new_host_spec->resolved_name == nullptr) {
            cl_com_free_hostspec(&new_host_spec);
            source_lock.unlock();
            cl_host_list_cleanup(destination);
            return CL_RETVAL_MALLOC;
         }
      } else {
         new_host_spec->resolved_name = nullptr;
      }

      if (host_elem->host_spec->unresolved_name) {
         new_host_spec->unresolved_name = strdup(host_elem->host_spec->unresolved_name);
         if (new_host_spec->unresolved_name == nullptr) {
            cl_com_free_hostspec(&new_host_spec);
            source_lock.unlock();
            cl_host_list_cleanup(destination);
            return CL_RETVAL_MALLOC;
         }
      } else {
         new_host_spec->unresolved_name = nullptr;
      }

      if (host_elem->host_spec->in_addr) {
         new_host_spec->in_addr = cl_com_copy_in_addr(host_elem->host_spec->in_addr);
         if (new_host_spec->in_addr == nullptr) {
            cl_com_free_hostspec(&new_host_spec);
            source_lock.unlock();
            cl_host_list_cleanup(destination);
            return CL_RETVAL_MALLOC;
         }
      } else {
         new_host_spec->in_addr = nullptr;
      }

      if (host_elem->host_spec->hostent) {
         new_host_spec->hostent = cl_com_copy_hostent(host_elem->host_spec->hostent);
         if (new_host_spec->hostent == nullptr) {
            cl_com_free_hostspec(&new_host_spec);
            source_lock.unlock();
            cl_host_list_cleanup(destination);
            return CL_RETVAL_MALLOC;
         }
      } else {
         new_host_spec->hostent = nullptr;
      }

      if (const int append_result = cl_host_list_append_host((*destination), new_host_spec, 0);
          append_result != CL_RETVAL_OK) {
         cl_com_free_hostspec(&new_host_spec);
         source_lock.unlock();
         cl_host_list_cleanup(destination);
         return append_result;
      }
      host_elem = cl_host_list_get_next_elem(host_elem);
   }

   // the copy is complete and the caller's now, also when unlocking the source fails
   return source_lock.unlock_with_result(CL_RETVAL_OK);
}

/** @brief The cache's own state
 * @param list_p the cache
 * @return its #cl_host_list_data_t
 */
cl_host_list_data_t *cl_host_list_get_data(cl_raw_list_t *list_p) {

   cl_host_list_data_t *ldata = nullptr;
   cl_raw_list_t *hostlist = nullptr;

   if (list_p == nullptr) {
      hostlist = cl_com_get_host_list();
   } else {
      hostlist = list_p;
   }
   if (hostlist == nullptr) {
      CL_LOG(CL_LOG_WARNING, "no global hostlist");
      return nullptr;
   }

   ldata = (cl_host_list_data_t *) hostlist->list_data;
   return ldata;
}

/** @brief Mark the alias file as needing to be read again
 * @param list_p the cache
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_host_list_set_alias_file_dirty(cl_raw_list_t *list_p) {
   cl_host_list_data_t *ldata = nullptr;

   if (list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* lock host list */
   cl::RawListLock list_lock(list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   /* list_p should be a hostlist */
   ldata = (cl_host_list_data_t *) list_p->list_data;
   if (ldata != nullptr) {
      ldata->alias_file_changed = 1;
   } else {
      list_lock.unlock();
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   /* unlock host list */
   return list_lock.unlock_with_result(CL_RETVAL_OK);
}

/** @brief Point the cache at an alias file
 * @param list_p the cache
 * @param host_alias_file the path
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_host_list_set_alias_file(cl_raw_list_t *list_p, const char *host_alias_file) {
   cl_host_list_data_t *ldata = nullptr;

   if (list_p == nullptr || host_alias_file == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* lock host list */
   cl::RawListLock list_lock(list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   /* list_p should be a hostlist */
   ldata = (cl_host_list_data_t *) list_p->list_data;
   if (ldata != nullptr) {
      if (ldata->host_alias_file != nullptr) {
         sge_free(&(ldata->host_alias_file));
         ldata->host_alias_file = nullptr;
      }
      ldata->host_alias_file = strdup(host_alias_file);
      CL_LOG_STR(CL_LOG_INFO, "using host alias file:", ldata->host_alias_file);
      ldata->alias_file_changed = 1;
      if (ldata->host_alias_file == nullptr) {
         list_lock.unlock();
         return CL_RETVAL_MALLOC;
      }
   } else {
      list_lock.unlock();
      return CL_RETVAL_NO_FRAMEWORK_INIT;
   }

   /* unlock host list */
   return list_lock.unlock_with_result(CL_RETVAL_OK);
}

/** @brief Free the host cache and everything in it
 *
 * The alias list is freed first; when that fails, its error is returned and the host list is left complete
 * (CS-3357).
 * When the list cannot be locked, nothing more is freed and the lock error is returned (CS-3347): freeing entries
 * another thread may use would be worse than leaving the list behind.
 *
 * @param list_p the list, set to nullptr on success
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_host_list_cleanup(cl_raw_list_t **list_p) {
   cl_host_list_data_t *ldata = nullptr;
   cl_host_list_elem_t *elem = nullptr;

   if (list_p == nullptr) {
      /* we expect an address of an pointer */
      return CL_RETVAL_PARAMS;
   }
   if (*list_p == nullptr) {
      /* we expect an initalized pointer */
      return CL_RETVAL_PARAMS;
   }

   // the alias list goes first: when it cannot be freed, the host list is left complete, the entries and the
   // hash table pointing at them included (CS-3357)
   ldata = (cl_host_list_data_t *)(*list_p)->list_data;
   if (ldata != nullptr && ldata->host_alias_list != nullptr) {
      if (const int alias_result = cl_host_alias_list_cleanup(&(ldata->host_alias_list));
          alias_result != CL_RETVAL_OK) {
         return alias_result;
      }
   }

   /* delete all entries in list */
   cl::RawListLock list_lock(*list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }
   while ((elem = cl_host_list_get_first_elem(*list_p)) != nullptr) {
      cl_raw_list_remove_elem(*list_p, elem->raw_elem);
      cl_com_free_hostspec(&(elem->host_spec));
      sge_free(&elem);
   }
   list_lock.unlock();

   /* clean list private data */
   ldata = (cl_host_list_data_t *)(*list_p)->list_data;
   if (ldata != nullptr) {
      if (ldata->ht != nullptr) {
         sge_htable_destroy(ldata->ht);
      }
      if (ldata->local_domain_name != nullptr) {
         sge_free(&(ldata->local_domain_name));
      }
      if (ldata->host_alias_file != nullptr) {
         sge_free(&(ldata->host_alias_file));
      }
      sge_free(&ldata);
   }
   (*list_p)->list_data = nullptr;

   return cl_raw_list_cleanup(list_p);
}

/** @brief Add a resolved host to the cache
 * @param list_p the cache
 * @param host the entry, taken over by the list
 * @param lock_list take the list lock; pass 0 when the caller already holds it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_host_list_append_host(cl_raw_list_t *list_p, cl_com_host_spec_t *host, int lock_list) {

   cl_host_list_elem_t *new_elem = nullptr;

   if (host == nullptr || list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* lock the list */
   cl::RawListLock list_lock(list_p, lock_list == 1);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   /* add new element list */
   new_elem = (cl_host_list_elem_t *) sge_malloc(sizeof(cl_host_list_elem_t));
   if (new_elem == nullptr) {
      list_lock.unlock();
      return CL_RETVAL_MALLOC;
   }

   new_elem->host_spec = host;
   new_elem->raw_elem = cl_raw_list_append_elem(list_p, (void *) new_elem);
   if (new_elem->raw_elem == nullptr) {
      sge_free(&new_elem);
      list_lock.unlock();
      return CL_RETVAL_MALLOC;
   }

   /* add element to hash table */
   if (host->unresolved_name != nullptr) {
      cl_host_list_data_t *ldata = (cl_host_list_data_t *)list_p->list_data;
      if (ldata->ht != nullptr) {
         sge_htable_store(ldata->ht, host->unresolved_name, new_elem);
      }
   }

   return list_lock.unlock_with_result(CL_RETVAL_OK);
}

/** @brief Take a host out of the cache
 * @param list_p the cache
 * @param host the entry to remove
 * @param lock_list take the list lock; pass 0 when the caller already holds it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_host_list_remove_host(cl_raw_list_t *list_p, cl_com_host_spec_t *host, int lock_list) {
   int function_return = CL_RETVAL_UNKNOWN_HOST_ERROR;
   cl_host_list_elem_t *elem = nullptr;

   if (list_p == nullptr || host == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock list_lock(list_p, lock_list != 0);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   elem = cl_host_list_get_elem_host(list_p, host->unresolved_name);
   if (elem != nullptr) {

      /* remove element from hash table */
      if (host->unresolved_name != nullptr) {
         cl_host_list_data_t *ldata = (cl_host_list_data_t *)list_p->list_data;
         if (ldata->ht != nullptr) {
            sge_htable_delete(ldata->ht, host->unresolved_name);
         }
      }

      cl_raw_list_remove_elem(list_p, elem->raw_elem);
      function_return = CL_RETVAL_OK;
      cl_com_free_hostspec(&(elem->host_spec));
      sge_free(&elem);
   }

   return list_lock.unlock_with_result(function_return);
}

/** @brief Find a cache entry by name
 * @param list_p the cache
 * @param unresolved_hostname the name to look for, as written by the caller
 * @return the element, or nullptr
 */
cl_host_list_elem_t *cl_host_list_get_elem_host(cl_raw_list_t *list_p, const char *unresolved_hostname) {
   cl_host_list_elem_t *elem = nullptr;

   if (list_p != nullptr && unresolved_hostname != nullptr) {
      cl_host_list_data_t *ldata = (cl_host_list_data_t *)list_p->list_data;
      if (ldata->ht != nullptr) {
         if (sge_htable_lookup(ldata->ht, unresolved_hostname, (const void **) &elem) == True) {
            return elem;
         }
      } else {
         /* Search without having hash table */
         CL_LOG(CL_LOG_INFO, "no hash table available, searching sequential");
         elem = cl_host_list_get_first_elem(list_p);
         while (elem != nullptr) {
            if (elem->host_spec != nullptr && elem->host_spec->unresolved_name != nullptr) {
               if (strcmp(elem->host_spec->unresolved_name, unresolved_hostname) == 0) {
                  /* found matching element */
                  return elem;
               }
            }
            elem = cl_host_list_get_next_elem(elem);
         }
      }
   }
   return nullptr;
}

/** @brief The first cached host
 * @param list_p the list
 * @return the element, or nullptr when the list is empty
 */
cl_host_list_elem_t *cl_host_list_get_first_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_first_elem(list_p);
   if (raw_elem) {
      return (cl_host_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The last cached host
 * @param list_p the list
 * @return the element, or nullptr when the list is empty
 */
cl_host_list_elem_t *cl_host_list_get_least_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_least_elem(list_p);
   if (raw_elem) {
      return (cl_host_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The element after this one
 * @param elem the current element
 * @return the next element, or nullptr at the end
 */
cl_host_list_elem_t *cl_host_list_get_next_elem(cl_host_list_elem_t *elem) {
   cl_raw_list_elem_t *next_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      next_raw_elem = cl_raw_list_get_next_elem(raw_elem);
      if (next_raw_elem) {
         return (cl_host_list_elem_t *) next_raw_elem->data;
      }
   }
   return nullptr;
}

/** @brief The element before this one
 * @param elem the current element
 * @return the previous element, or nullptr at the start
 */
cl_host_list_elem_t *cl_host_list_get_last_elem(cl_host_list_elem_t *elem) {
   cl_raw_list_elem_t *last_raw_elem = nullptr;


   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      last_raw_elem = cl_raw_list_get_last_elem(raw_elem);
      if (last_raw_elem) {
         return (cl_host_list_elem_t *) last_raw_elem->data;
      }
   }
   return nullptr;
}

static struct in_addr *cl_com_copy_in_addr(struct in_addr *addr) {
   struct in_addr *copy = nullptr;

   if (addr == nullptr) {
      return nullptr;
   }

   copy = (struct in_addr *) sge_malloc(sizeof(struct in_addr));
   if (copy != nullptr) {
      memcpy((char *) copy, addr, sizeof(struct in_addr));
   }
   return copy;
}

static cl_com_hostent_t *cl_com_copy_hostent(cl_com_hostent_t *hostent) {
   cl_com_hostent_t *copy = nullptr;

   if (hostent == nullptr) {
      return nullptr;
   }

   copy = (cl_com_hostent_t *) sge_malloc(sizeof(cl_com_hostent_t));
   if (copy != nullptr) {
      copy->he = nullptr;

      if (hostent->he != nullptr) {
         copy->he = sge_copy_hostent(hostent->he);
         if (copy->he == nullptr) {
            CL_LOG(CL_LOG_ERROR, "could not copy hostent structure");
            sge_free(&copy);
            return nullptr;
         }
      }
   }
   return copy;
}

