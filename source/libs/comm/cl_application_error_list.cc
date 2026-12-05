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
 * @brief Errors the commlib wants the application to see
 */

#include <cstdio>
#include <cstring>
#include <cstdlib>

#include "uti/sge_stdlib.h"

#include "comm/cl_application_error_list.h"
#include "comm/cl_commlib.h"
#include "comm/lists/cl_raw_list_lock.h"

/** @brief Create the error queue
 *
 * Creates the list and the "already logged data" list it carries in `list_data`. Both are built in local
 * pointers and `*list_p` is set only when both exist, so no other thread can see a half built list and no list
 * lock is needed here. When the second list cannot be created, the first one is freed again and `*list_p` stays
 * nullptr.
 *
 * @param list_p receives the new list; must point at a nullptr
 * @param list_name name for log messages
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_application_error_list_setup(cl_raw_list_t **list_p, const char *list_name) {
   if (list_p == nullptr || *list_p != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl_raw_list_t *new_list = nullptr;
   int ret_val = cl_raw_list_setup(&new_list, list_name, 1);
   if (ret_val != CL_RETVAL_OK) {
      return ret_val;
   }

   cl_raw_list_t *logged_error_list = nullptr;
   ret_val = cl_raw_list_setup(&logged_error_list, "already logged data", 1);
   if (ret_val != CL_RETVAL_OK) {
      CL_LOG_STR(CL_LOG_ERROR, "error creating already logged data list:", cl_get_error_text(ret_val));
      // the new list is still empty and has no list_data, cl_raw_list_cleanup() frees it completely
      cl_raw_list_cleanup(&new_list);
      return ret_val;
   }
   new_list->list_data = logged_error_list;
   CL_LOG(CL_LOG_INFO, "created already logged data list");

   *list_p = new_list;
   CL_LOG_STR(CL_LOG_INFO, "application error list setup ok for list:", list_name);
   return CL_RETVAL_OK;
}

/** @brief Free the error queue and everything in it
 *
 * When the list cannot be locked, nothing is freed and the lock error is returned (CS-3357): freeing entries
 * another thread may use would be worse than leaving the list behind.
 *
 * @param list_p the list, set to nullptr on success
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_application_error_list_cleanup(cl_raw_list_t **list_p) {
   cl_application_error_list_elem_t *elem = nullptr;
   int ret_val = CL_RETVAL_OK;
   if (list_p == nullptr) {
      /* we expect an address of an pointer */
      return CL_RETVAL_PARAMS;
   }
   if (*list_p == nullptr) {
      /* we expect an initalized pointer */
      return CL_RETVAL_PARAMS;
   }

   /* delete all entries in list */
   cl::RawListLock list_lock(*list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   /* first delete list_data list */
   if ((*list_p)->list_data != nullptr) {
      cl_raw_list_t *logged_error_list = nullptr;
      logged_error_list = (cl_raw_list_t *) (*list_p)->list_data;
      CL_LOG(CL_LOG_INFO, "cleanup of already logged data list");
      if (const int logged_result = cl_application_error_list_cleanup(&logged_error_list);
          logged_result != CL_RETVAL_OK) {
         // the inner list is still there and stays attached, nothing else was freed (CS-3357)
         return logged_result;
      }
      (*list_p)->list_data = nullptr;
   }

   while ((elem = cl_application_error_list_get_first_elem(*list_p)) != nullptr) {
      cl_raw_list_remove_elem(*list_p, elem->raw_elem);
      sge_free(&(elem->cl_info));
      sge_free(&elem);
   }
   list_lock.unlock();
   ret_val = cl_raw_list_cleanup(list_p);
   CL_LOG(CL_LOG_INFO, "application error list cleanup done");
   return ret_val;
}

/** @brief Queue an error for the application
 *
 * A repeat of an error already queued within
 * `CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT` seconds is marked as a duplicate rather
 * than added again - which is what keeps a connection failing once a second
 * from filling the log.
 *
 * @param list_p the queue
 * @param cl_err_type the level
 * @param cl_error the `CL_RETVAL_*` code
 * @param cl_info additional text; nullptr is rejected with #CL_RETVAL_PARAMS
 * @param lock_list take the list lock; pass 0 when the caller already holds it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_application_error_list_push_error(cl_raw_list_t *list_p, cl_log_t cl_err_type, int cl_error, const char *cl_info,
                                         int lock_list) {

   cl_application_error_list_elem_t *new_elem = nullptr;
   cl_application_error_list_elem_t *al_list_elem = nullptr;
   bool do_log = true;

   if (list_p == nullptr || cl_info == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* lock the list */
   cl::RawListLock list_lock(list_p, lock_list == 1);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   /* check if we should log this error */
   if (list_p->list_data != nullptr) {
      cl_raw_list_t *logged_error_list = nullptr;
      cl_application_error_list_elem_t *next_elem = nullptr;
      struct timeval now;

      logged_error_list = (cl_raw_list_t *) list_p->list_data;

      /* held until the end of this block */
      const cl::RawListLock logged_error_list_lock(logged_error_list, lock_list == 1);
      if (!logged_error_list_lock.ok()) {
         // nothing was changed yet (CS-3357)
         return logged_error_list_lock.error();
      }
      gettimeofday(&now, nullptr);

      al_list_elem = cl_application_error_list_get_first_elem(logged_error_list);
      while (al_list_elem != nullptr) {
         next_elem = cl_application_error_list_get_next_elem(al_list_elem);

         if (al_list_elem->cl_log_time.tv_sec + CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT <= now.tv_sec) {
            CL_LOG_INT(CL_LOG_INFO, "removing error log from already logged list. linger time =",
                       (int) (now.tv_sec - al_list_elem->cl_log_time.tv_sec));
            cl_raw_list_remove_elem(logged_error_list, al_list_elem->raw_elem);
            sge_free(&(al_list_elem->cl_info));
            sge_free(&al_list_elem);
            al_list_elem = nullptr;
         }

         al_list_elem = next_elem;
      }


      al_list_elem = cl_application_error_list_get_first_elem(logged_error_list);
      while (al_list_elem != nullptr) {
         if (al_list_elem->cl_error == cl_error) {
            if (strcmp(al_list_elem->cl_info, cl_info) == 0) {
               do_log = false;
               break;
            }
         }
         al_list_elem = cl_application_error_list_get_next_elem(al_list_elem);
      }
   }

   /* add new element into application error push list */
   new_elem = (cl_application_error_list_elem_t *) sge_malloc(sizeof(cl_application_error_list_elem_t));
   if (new_elem == nullptr) {
      list_lock.unlock();
      return CL_RETVAL_MALLOC;
   }

   new_elem->cl_info = strdup(cl_info);
   if (new_elem->cl_info == nullptr) {
      // checked before the already-logged list below is changed (CS-3365)
      sge_free(&new_elem);
      list_lock.unlock();
      return CL_RETVAL_MALLOC;
   }
   new_elem->cl_error = cl_error;
   gettimeofday(&(new_elem->cl_log_time), nullptr);
   new_elem->cl_already_logged = false;
   new_elem->cl_err_type = cl_err_type;

   if (!do_log) {
      /* This error was logged the least CL_DEFINE_MESSAGE_DUP_LOG_TIMEOUT seconds (= he is in
       * already logged list, so we set the cl_already_logged flag */

      new_elem->cl_already_logged = true;
      CL_LOG_STR(CL_LOG_WARNING, "ignore application error - found entry in already logged list:",
                 cl_get_error_text(cl_error));
      CL_LOG_STR(CL_LOG_WARNING, "ignore application error - found entry in already logged list:", cl_info);
   } else {
      /* store this error into already logged error list */
      if (list_p->list_data != nullptr) {
         cl_raw_list_t *logged_error_list = nullptr;
         logged_error_list = (cl_raw_list_t *) list_p->list_data;
         cl_application_error_list_push_error(logged_error_list, cl_err_type, cl_error, cl_info, lock_list);
      }
   }

   new_elem->raw_elem = cl_raw_list_append_elem(list_p, (void *) new_elem);
   if (new_elem->raw_elem == nullptr) {
      sge_free(&(new_elem->cl_info));
      sge_free(&new_elem);
      list_lock.unlock();
      return CL_RETVAL_MALLOC;
   }

   return list_lock.unlock_with_result(CL_RETVAL_OK);
}

/** @brief The first error
 * @param list_p the list
 * @return the element, or nullptr when the list is empty
 */
cl_application_error_list_elem_t *cl_application_error_list_get_first_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_first_elem(list_p);
   if (raw_elem) {
      return (cl_application_error_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The last error
 * @param list_p the list
 * @return the element, or nullptr when the list is empty
 */
cl_application_error_list_elem_t *cl_application_error_list_get_least_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_least_elem(list_p);
   if (raw_elem) {
      return (cl_application_error_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The element after this one
 * @param elem the current element
 * @return the next element, or nullptr at the end
 */
cl_application_error_list_elem_t *cl_application_error_list_get_next_elem(cl_application_error_list_elem_t *elem) {
   cl_raw_list_elem_t *next_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      next_raw_elem = cl_raw_list_get_next_elem(raw_elem);
      if (next_raw_elem) {
         return (cl_application_error_list_elem_t *) next_raw_elem->data;
      }
   }
   return nullptr;
}

/** @brief The element before this one
 * @param elem the current element
 * @return the previous element, or nullptr at the start
 */
cl_application_error_list_elem_t *cl_application_error_list_get_last_elem(cl_application_error_list_elem_t *elem) {
   cl_raw_list_elem_t *last_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      last_raw_elem = cl_raw_list_get_last_elem(raw_elem);
      if (last_raw_elem) {
         return (cl_application_error_list_elem_t *) last_raw_elem->data;
      }
   }
   return nullptr;
}


