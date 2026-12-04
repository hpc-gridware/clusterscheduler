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
 * @brief What the commlib knows about other components
 */

#include <sys/time.h>

#include "uti/sge_stdlib.h"

#include "comm/cl_endpoint_list.h"
#include "comm/cl_commlib.h"
#include "comm/lists/cl_raw_list_lock.h"

/** @brief Create the endpoint list
 * @param list_p receives the new list
 * @param list_name name for log messages
 * @param entry_life_time how long an entry survives untouched
 * @param refresh_interval seconds between two sweeps for expired entries
 * @param create_hash build the lookup table
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_endpoint_list_setup(cl_raw_list_t **list_p,
                           const char *list_name,
                           long entry_life_time,
                           long refresh_interval,
                           bool create_hash) {

   int ret_val = CL_RETVAL_OK;
   struct timeval now;
   cl_endpoint_list_data_t *ldata = nullptr;

   ldata = (cl_endpoint_list_data_t *) sge_malloc(sizeof(cl_endpoint_list_data_t));
   if (ldata == nullptr) {
      return CL_RETVAL_MALLOC;
   }

   gettimeofday(&now, nullptr);

   ldata->entry_life_time = entry_life_time;
   ldata->refresh_interval = refresh_interval;
   ldata->last_refresh_time = now.tv_sec;


   if (ldata->entry_life_time == 0) {
      CL_LOG(CL_LOG_INFO, "using default value for entry_life_time");
      ldata->entry_life_time = CL_ENDPOINT_LIST_DEFAULT_LIFE_TIME;
   }

   if (ldata->refresh_interval == 0) {
      CL_LOG(CL_LOG_INFO, "using default value for refresh_interval");
      ldata->refresh_interval = CL_ENDPOINT_LIST_DEFAULT_REFRESH_TIME;
   }


   ret_val = cl_raw_list_setup(list_p, list_name, 1);
   if (ret_val != CL_RETVAL_OK) {
      sge_free(&ldata);
      return ret_val;
   }

   /* create hashtable */
   if (create_hash) {
      ldata->ht = sge_htable_create(4, dup_func_string, ocs_htable_release_string,
                                    hash_func_string, hash_compare_string);
      if (ldata->ht == nullptr) {
         cl_raw_list_cleanup(list_p);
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

   CL_LOG_INT(CL_LOG_INFO, "entry_life_time is: ", ldata->entry_life_time);
   CL_LOG_INT(CL_LOG_INFO, "refresh_interval is:", ldata->refresh_interval);

   return ret_val;
}

/** @brief How long an entry survives untouched
 * @param list_p the list
 * @param entry_life_time the lifetime in seconds
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_endpoint_list_set_entry_life_time(cl_raw_list_t *list_p, long entry_life_time) {
   cl_endpoint_list_data_t *ldata = nullptr;

   ldata = cl_endpoint_list_get_data(list_p);
   if (ldata != nullptr) {
      ldata->entry_life_time = entry_life_time;
      CL_LOG_INT(CL_LOG_INFO, "setting entry life time to", entry_life_time);
      return CL_RETVAL_OK;
   } else {
      CL_LOG(CL_LOG_ERROR, "can't set new entry_life_time");
   }
   return CL_RETVAL_PARAMS;
}

/** @brief The list's own state
 * @param list_p the list
 * @return its #cl_endpoint_list_data_t
 */
cl_endpoint_list_data_t *cl_endpoint_list_get_data(cl_raw_list_t *list_p) {

   cl_endpoint_list_data_t *ldata = nullptr;
   cl_raw_list_t *endpoint_list = nullptr;

   if (list_p == nullptr) {
      endpoint_list = cl_com_get_endpoint_list();
   } else {
      endpoint_list = list_p;
   }
   if (endpoint_list == nullptr) {
      CL_LOG(CL_LOG_WARNING, "no global endpoint_list");
      return nullptr;
   }

   ldata = (cl_endpoint_list_data_t *) endpoint_list->list_data;
   return ldata;
}

/** @brief Free the endpoint list and everything in it
 *
 * When the list cannot be locked, nothing is freed and the lock error is returned (CS-3347): freeing entries
 * another thread may use would be worse than leaving the list behind.
 *
 * @param list_p the list, set to nullptr on success
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_endpoint_list_cleanup(cl_raw_list_t **list_p) {
   cl_endpoint_list_data_t *ldata = nullptr;
   cl_endpoint_list_elem_t *elem = nullptr;

   if (list_p == nullptr) {
      // we expect an address of a pointer
      return CL_RETVAL_PARAMS;
   }

   if (*list_p == nullptr) {
      // we expect an initialized pointer
      return CL_RETVAL_PARAMS;
   }

   // delete all entries in the list
   cl::RawListLock list_lock(*list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }
   while ((elem = cl_endpoint_list_get_first_elem(*list_p)) != nullptr) {
      cl_raw_list_remove_elem(*list_p, elem->raw_elem);
      cl_com_free_endpoint(&(elem->endpoint));
      sge_free(&elem);
   }
   list_lock.unlock();

   // clean list private data
   ldata = (cl_endpoint_list_data_t *)(*list_p)->list_data;
   if (ldata != nullptr) {
      if (ldata->ht != nullptr) {
         sge_htable_destroy(ldata->ht);
      }
      sge_free(&ldata);
   }
   (*list_p)->list_data = nullptr;

   return cl_raw_list_cleanup(list_p);
}

/** @brief Record what is known about a component
 *
 * Updates the entry when it is already there, which is also what refreshes its last-used time, and appends a new
 * entry otherwise. The lookup and the append run under one list lock, so that two threads defining the same
 * endpoint at once do not both append it (CS-3347). The function either defines the endpoint or changes nothing:
 * - #CL_RETVAL_OK: the list holds the endpoint with the given data, in its hash table as well if it has one. This
 *   holds also when unlocking the list fails afterwards: that failure is logged, not returned, because the
 *   endpoint is defined.
 * - any other code: the list is unchanged, and what the function allocated is freed again.
 *
 * The list keeps its own copy of the endpoint; the caller's endpoint stays the caller's.
 *
 * @param list_p the list
 * @param endpoint who it is
 * @param service_port the port it listens on
 * @param autoclose whether its connections may be closed to make room
 * @param is_static true for an entry that must never expire
 * @return #CL_RETVAL_OK if the endpoint is defined, else a `CL_RETVAL_*` code
 */
int cl_endpoint_list_define_endpoint(cl_raw_list_t *list_p, cl_com_endpoint_t *endpoint, int service_port,
                                     cl_xml_connection_autoclose_t autoclose, bool is_static) {
   if (endpoint == nullptr || list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   struct timeval now;
   gettimeofday(&now, nullptr);

   cl::RawListLock list_lock(list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   if (cl_endpoint_list_elem_t *elem = cl_endpoint_list_get_elem_endpoint(list_p, endpoint); elem != nullptr) {
      elem->last_used = now.tv_sec;
      elem->service_port = service_port;
      elem->autoclose = autoclose;
      if (elem->is_static && !is_static) {
         CL_LOG(CL_LOG_DEBUG, "can't set static element to non static");
      } else {
         elem->is_static = is_static;
      }
   } else {
      // not in the list: append it before the list is unlocked, so that no other thread can append it, too
      cl_com_endpoint_t *dup_endpoint = cl_com_dup_endpoint(endpoint);
      if (dup_endpoint == nullptr) {
         return CL_RETVAL_MALLOC;
      }
      auto *new_elem = reinterpret_cast<cl_endpoint_list_elem_t *>(sge_malloc(sizeof(cl_endpoint_list_elem_t)));
      if (new_elem == nullptr) {
         cl_com_free_endpoint(&dup_endpoint);
         return CL_RETVAL_MALLOC;
      }
      new_elem->endpoint = dup_endpoint;
      new_elem->service_port = service_port;
      new_elem->autoclose = autoclose;
      new_elem->is_static = is_static;
      new_elem->last_used = now.tv_sec;
      new_elem->raw_elem = cl_raw_list_append_elem(list_p, new_elem);
      if (new_elem->raw_elem == nullptr) {
         cl_com_free_endpoint(&dup_endpoint);
         sge_free(&new_elem);
         return CL_RETVAL_MALLOC;
      }
      // the lookup above missed the key under the same lock, so the store adds an entry and replaces none
      if (const auto *ldata = static_cast<cl_endpoint_list_data_t *>(list_p->list_data); ldata->ht != nullptr) {
         sge_htable_store(ldata->ht, dup_endpoint->hash_id, new_elem);
      }
   }

   // the endpoint is defined now: an unlock failure must not make the caller believe it is not
   if (list_lock.unlock() != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "defined endpoint, but could not unlock the endpoint list");
   }
   return CL_RETVAL_OK;
}

/** @brief The recorded autoclose mode of a component
 * @param list_p the list
 * @param endpoint who it is
 * @param autoclose receives the mode
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_endpoint_list_get_autoclose_mode(cl_raw_list_t *list_p, cl_com_endpoint_t *endpoint,
                                        cl_xml_connection_autoclose_t *autoclose) {
   int back = CL_RETVAL_UNKNOWN_ENDPOINT;
   cl_endpoint_list_elem_t *elem = nullptr;

   if (list_p == nullptr || endpoint == nullptr || autoclose == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   *autoclose = CL_CM_AC_UNDEFINED;

   /* lock list */
   cl::RawListLock list_lock(list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   elem = cl_endpoint_list_get_elem_endpoint(list_p, endpoint);
   if (elem != nullptr) {
      /* found matching endpoint */
      back = CL_RETVAL_OK;
      CL_LOG_INT(CL_LOG_INFO, "setting autoclose to:", elem->autoclose);
      *autoclose = elem->autoclose;
   }

   /* unlock list */
   if (const int unlock_result = list_lock.unlock(); unlock_result != CL_RETVAL_OK) {
      return unlock_result;
   }
   return back;
}

/** @brief The recorded port of a component
 * @param list_p the list
 * @param endpoint who it is
 * @param service_port receives the port
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_endpoint_list_get_service_port(cl_raw_list_t *list_p, cl_com_endpoint_t *endpoint, int *service_port) {
   int back = CL_RETVAL_UNKNOWN_ENDPOINT;
   cl_endpoint_list_elem_t *elem = nullptr;

   if (list_p == nullptr || endpoint == nullptr || service_port == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   *service_port = 0;

   /* lock list */
   cl::RawListLock list_lock(list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   elem = cl_endpoint_list_get_elem_endpoint(list_p, endpoint);
   if (elem != nullptr) {
      /* found matching endpoint */
      back = CL_RETVAL_OK;
      *service_port = elem->service_port;
   }

   /* unlock list */
   if (const int unlock_result = list_lock.unlock(); unlock_result != CL_RETVAL_OK) {
      return unlock_result;
   }
   return back;
}

/** @brief When a component was last heard from
 * @param list_p the list
 * @param endpoint who it is
 * @param touch_time receives the time
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int
cl_endpoint_list_get_last_touch_time(cl_raw_list_t *list_p, cl_com_endpoint_t *endpoint, unsigned long *touch_time) {

   int back = CL_RETVAL_UNKNOWN_ENDPOINT;
   cl_endpoint_list_elem_t *elem = nullptr;


   if (list_p == nullptr || endpoint == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* set time to 0 if endpoint not found, otherwise return last communication time */
   /* otherwise return error */
   if (touch_time) {
      *touch_time = 0;
   }

   /* lock list */
   cl::RawListLock list_lock(list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   elem = cl_endpoint_list_get_elem_endpoint(list_p, endpoint);
   if (elem != nullptr) {
      /* found matching endpoint */
      back = CL_RETVAL_OK;
      CL_LOG_STR(CL_LOG_INFO, "found endpoint comp_host:", elem->endpoint->comp_host);
      if (touch_time) {
         *touch_time = elem->last_used;
      }
   }

   /* unlock list */
   if (const int unlock_result = list_lock.unlock(); unlock_result != CL_RETVAL_OK) {
      return unlock_result;
   }
   return back;

}

/** @brief Forget a component
 *
 * A static entry is not removed. The function either removes the endpoint or changes nothing (CS-3347):
 * - #CL_RETVAL_OK: neither the list nor its hash table holds the endpoint any longer, and its entry is freed. This
 *   holds also when unlocking the list fails afterwards: that failure is logged, not returned, because the
 *   endpoint is removed.
 * - any other code: the list is unchanged.
 *
 * @param list_p the list
 * @param endpoint who it is
 * @return #CL_RETVAL_OK if the endpoint was removed, #CL_RETVAL_UNKNOWN_ENDPOINT if the list holds no entry for it
 *         or a static one, else a `CL_RETVAL_*` code
 */
int cl_endpoint_list_undefine_endpoint(cl_raw_list_t *list_p, cl_com_endpoint_t *endpoint) {
   if (list_p == nullptr || endpoint == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock list_lock(list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   cl_endpoint_list_elem_t *elem = cl_endpoint_list_get_elem_endpoint(list_p, endpoint);
   if (elem == nullptr || elem->is_static) {
      // nothing changed, so an unlock failure is the result
      const int unlock_result = list_lock.unlock();
      return unlock_result != CL_RETVAL_OK ? unlock_result : CL_RETVAL_UNKNOWN_ENDPOINT;
   }

   if (const auto *ldata = static_cast<cl_endpoint_list_data_t *>(list_p->list_data); ldata->ht != nullptr) {
      sge_htable_delete(ldata->ht, elem->endpoint->hash_id);
   }
   cl_raw_list_remove_elem(list_p, elem->raw_elem);

   // the endpoint is out of the list now: an unlock failure must not make the caller believe it is still in it
   if (list_lock.unlock() != CL_RETVAL_OK) {
      CL_LOG(CL_LOG_ERROR, "undefined endpoint, but could not unlock the endpoint list");
   }
   cl_com_free_endpoint(&(elem->endpoint));
   sge_free(&elem);
   return CL_RETVAL_OK;
}

/** @brief The first endpoint
 * @param list_p the list
 * @return the element, or nullptr when the list is empty
 */
cl_endpoint_list_elem_t *cl_endpoint_list_get_first_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_first_elem(list_p);
   if (raw_elem) {
      return (cl_endpoint_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The last endpoint
 * @param list_p the list
 * @return the element, or nullptr when the list is empty
 */
cl_endpoint_list_elem_t *cl_endpoint_list_get_least_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_least_elem(list_p);
   if (raw_elem) {
      return (cl_endpoint_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The element after this one
 * @param elem the current element
 * @return the next element, or nullptr at the end
 */
cl_endpoint_list_elem_t *cl_endpoint_list_get_next_elem(cl_endpoint_list_elem_t *elem) {
   cl_raw_list_elem_t *next_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      next_raw_elem = cl_raw_list_get_next_elem(raw_elem);
      if (next_raw_elem) {
         return (cl_endpoint_list_elem_t *) next_raw_elem->data;
      }
   }
   return nullptr;
}

/** @brief The element before this one
 * @param elem the current element
 * @return the previous element, or nullptr at the start
 */
cl_endpoint_list_elem_t *cl_endpoint_list_get_last_elem(cl_endpoint_list_elem_t *elem) {
   cl_raw_list_elem_t *last_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      last_raw_elem = cl_raw_list_get_last_elem(raw_elem);
      if (last_raw_elem) {
         return (cl_endpoint_list_elem_t *) last_raw_elem->data;
      }
   }
   return nullptr;
}

/** @brief Find the entry for a component
 *
 * Uses the hash table of the list, or searches the list when it has none or the endpoint has no hash key.
 *
 * @param list_p the list
 * @param endpoint who it is
 * @return the element, or nullptr
 */
cl_endpoint_list_elem_t *cl_endpoint_list_get_elem_endpoint(cl_raw_list_t *list_p, cl_com_endpoint_t *endpoint) {
   cl_endpoint_list_elem_t *elem = nullptr;

   if (endpoint != nullptr && list_p != nullptr) {
      cl_endpoint_list_data_t *ldata = nullptr;
      ldata = (cl_endpoint_list_data_t *)list_p->list_data;
      if (ldata->ht != nullptr && endpoint->hash_id != nullptr) {
         if (sge_htable_lookup(ldata->ht, endpoint->hash_id, (const void **) &elem) == True) {
            return elem;
         }
      } else {
         /* Search without having hash table */
         CL_LOG(CL_LOG_INFO, "no hash table available, searching sequential");
         elem = cl_endpoint_list_get_first_elem(list_p);
         while (elem != nullptr) {
            if (cl_com_compare_endpoints(elem->endpoint, endpoint) == 1) {
               /* found matching element */
               return elem;
            }
            elem = cl_endpoint_list_get_next_elem(elem);
         }
      }
   }
   return nullptr;
}
