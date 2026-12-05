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
 * @brief Application file descriptors registered with a handle
 */

#include "uti/sge_stdlib.h"

#include "comm/cl_fd_list.h"
#include "comm/cl_commlib.h"
#include "comm/lists/cl_raw_list_lock.h"

/** @brief Create the descriptor list
 * @param list_p receives the new list
 * @param list_name name for log messages
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_fd_list_setup(cl_raw_list_t **list_p, const char *list_name) {
   return cl_raw_list_setup(list_p, list_name, 1);
}

/** @brief Free the descriptor list and everything in it
 *
 * The descriptors still registered are taken out under one lock of the list. When the list cannot be locked,
 * nothing is freed and the lock error is returned (CS-3357): before, the list was walked without its lock and
 * the result of every removal was dropped.
 *
 * @param list_p the list, set to nullptr on success
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_fd_list_cleanup(cl_raw_list_t **list_p) {
   if (list_p == nullptr || *list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock list_lock(*list_p);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   auto *elem = cl_fd_list_get_first_elem(*list_p);
   if (elem != nullptr) {
      CL_LOG(CL_LOG_WARNING,
             "The list was NOT empty. Unregister all external file descriptors before cleanup next time, please");
   }

   while (elem != nullptr) {
      // unregistering frees elem, so the next element has to be fetched before; under the lock taken above it
      // can fail only on a nullptr argument
      auto *next_elem = cl_fd_list_get_next_elem(elem);
      cl_fd_list_unregister_fd(*list_p, elem, 0);
      elem = next_elem;
   }
   list_lock.unlock();

   return cl_raw_list_cleanup(list_p);
}

/** @brief Add an application descriptor
 * @param list_p the list
 * @param fd the descriptor and its callback, taken over by the list
 * @param lock_list take the list lock; pass 0 when the caller already holds it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_fd_list_register_fd(cl_raw_list_t *list_p, cl_com_fd_data_t *fd, int lock_list) {

   cl_fd_list_elem_t *new_elem = nullptr;

   if (fd == nullptr || list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* lock the list */
   cl::RawListLock list_lock(list_p, lock_list == 1);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   /* add a new elemt to the list */
   new_elem = (cl_fd_list_elem_t *) sge_malloc(sizeof(cl_fd_list_elem_t));
   if (new_elem == nullptr) {
      list_lock.unlock();
      return CL_RETVAL_MALLOC;
   }

   new_elem->data = fd;
   new_elem->raw_elem = cl_raw_list_append_elem(list_p, (void *) new_elem);
   if (new_elem->raw_elem == nullptr) {
      sge_free(&new_elem);
      list_lock.unlock();
      return CL_RETVAL_MALLOC;
   }

   return list_lock.unlock_with_result(CL_RETVAL_OK);
}

/** @brief Take an application descriptor out
 * @param list_p the list
 * @param elem the entry to remove
 * @param lock_list take the list lock; pass 0 when the caller already holds it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_fd_list_unregister_fd(cl_raw_list_t *list_p, cl_fd_list_elem_t *elem, int lock_list) {
   if (list_p == nullptr || elem == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock list_lock(list_p, lock_list != 0);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   cl_raw_list_remove_elem(list_p, elem->raw_elem);
   sge_free(&(elem->data));
   sge_free(&elem);

   return list_lock.unlock_with_result(CL_RETVAL_OK);
}

/** @brief The first descriptor
 * @param list_p the list
 * @return the element, or nullptr when the list is empty
 */
cl_fd_list_elem_t *cl_fd_list_get_first_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_first_elem(list_p);
   if (raw_elem) {
      return (cl_fd_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The last descriptor
 * @param list_p the list
 * @return the element, or nullptr when the list is empty
 */
cl_fd_list_elem_t *cl_fd_list_get_least_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_least_elem(list_p);
   if (raw_elem) {
      return (cl_fd_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The element after this one
 * @param elem the current element
 * @return the next element, or nullptr at the end
 */
cl_fd_list_elem_t *cl_fd_list_get_next_elem(cl_fd_list_elem_t *elem) {
   cl_raw_list_elem_t *next_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      next_raw_elem = cl_raw_list_get_next_elem(raw_elem);
      if (next_raw_elem) {
         return (cl_fd_list_elem_t *) next_raw_elem->data;
      }
   }
   return nullptr;
}

/** @brief The element before this one
 * @param elem the current element
 * @return the previous element, or nullptr at the start
 */
cl_fd_list_elem_t *cl_fd_list_get_last_elem(cl_fd_list_elem_t *elem) {
   cl_raw_list_elem_t *last_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      last_raw_elem = cl_raw_list_get_last_elem(raw_elem);
      if (last_raw_elem) {
         return (cl_fd_list_elem_t *) last_raw_elem->data;
      }
   }
   return nullptr;
}
