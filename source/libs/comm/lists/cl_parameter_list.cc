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
 * @brief A commlib list of name/value parameters
 */

#include <cstring>
#include <string>

#include "comm/lists/cl_parameter_list.h"
#include "comm/lists/cl_raw_list_lock.h"

#include "uti/sge_stdlib.h"

/** @brief Create a parameter list
 * @param list_p receives the new list
 * @param list_name name for log messages
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_parameter_list_setup(cl_raw_list_t **list_p, const char *list_name) {
   int ret_val = CL_RETVAL_OK;
   ret_val = cl_raw_list_setup(list_p, list_name, 1);
   return ret_val;
}

/** @brief Free a parameter list and everything in it
 *
 * When the list cannot be locked, nothing is freed and the lock error is returned (CS-3357): freeing entries
 * another thread may use would be worse than leaving the list behind.
 *
 * @param list_p the list, set to nullptr on success
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_parameter_list_cleanup(cl_raw_list_t **list_p) {
   cl_parameter_list_elem_t *elem = nullptr;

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
   while ((elem = cl_parameter_list_get_first_elem(*list_p)) != nullptr) {
      cl_raw_list_remove_elem(*list_p, elem->raw_elem);
      ocs::uti::destroy(elem);
   }
   list_lock.unlock();
   return cl_raw_list_cleanup(list_p);
}

/** @brief Append a name/value pair; an existing pair of that name is not checked for or replaced
 * @param list_p the list
 * @param parameter the name
 * @param value the value
 * @param lock_list take the list lock; pass 0 when the caller already
 *                  holds it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_parameter_list_append_parameter(cl_raw_list_t *list_p, const char *parameter, const char *value, int lock_list) {

   if (parameter == nullptr || value == nullptr || list_p == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   /* lock the list */
   cl::RawListLock list_lock(list_p, lock_list == 1);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   auto *new_elem = ocs::uti::create<cl_parameter_list_elem_t>();
   new_elem->parameter = parameter;
   new_elem->value = value;

   new_elem->raw_elem = cl_raw_list_append_elem(list_p, (void *) new_elem);
   if (new_elem->raw_elem == nullptr) {
      ocs::uti::destroy(new_elem);
      list_lock.unlock();
      return CL_RETVAL_MALLOC;
   }
   CL_LOG_STR(CL_LOG_INFO, "adding new parameter:", new_elem->parameter.c_str());
   CL_LOG_STR(CL_LOG_INFO, "value is            :", new_elem->value.c_str());

   return list_lock.unlock_with_result(CL_RETVAL_OK);
}

/** @brief Remove the pair with this name
 * @param list_p the list
 * @param parameter the name to remove
 * @param lock_list take the list lock; pass 0 when the caller already
 *                  holds it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_parameter_list_remove_parameter(cl_raw_list_t *list_p, const char *parameter, int lock_list) {
   int function_return = CL_RETVAL_UNKNOWN_PARAMETER;
   cl_parameter_list_elem_t *elem = nullptr;

   if (list_p == nullptr || parameter == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock list_lock(list_p, lock_list != 0);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   elem = cl_parameter_list_get_first_elem(list_p);
   while (elem != nullptr) {
      if (elem->parameter == parameter) {
         /* found matching element */
         cl_raw_list_remove_elem(list_p, elem->raw_elem);
         function_return = CL_RETVAL_OK;
         ocs::uti::destroy(elem);
         break;
      }
      elem = cl_parameter_list_get_next_elem(elem);
   }

   return list_lock.unlock_with_result(function_return);
}

/** @brief The first element
 * @param list_p the list
 * @return the element, or nullptr
 */
cl_parameter_list_elem_t *cl_parameter_list_get_first_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_first_elem(list_p);

   if (raw_elem) {
      return (cl_parameter_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The last element
 * @param list_p the list
 * @return the element, or nullptr
 */
cl_parameter_list_elem_t *cl_parameter_list_get_least_elem(cl_raw_list_t *list_p) {
   cl_raw_list_elem_t *raw_elem = cl_raw_list_get_least_elem(list_p);

   if (raw_elem) {
      return (cl_parameter_list_elem_t *) raw_elem->data;
   }
   return nullptr;
}

/** @brief The element after this one
 * @param elem the current element
 * @return the next element, or nullptr at the end
 */
cl_parameter_list_elem_t *cl_parameter_list_get_next_elem(cl_parameter_list_elem_t *elem) {
   cl_raw_list_elem_t *next_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      next_raw_elem = cl_raw_list_get_next_elem(raw_elem);
      if (next_raw_elem) {
         return (cl_parameter_list_elem_t *) next_raw_elem->data;
      }
   }
   return nullptr;
}

/** @brief The element before this one
 * @param elem the current element
 * @return the previous element, or nullptr at the start
 */
cl_parameter_list_elem_t *cl_parameter_list_get_last_elem(cl_parameter_list_elem_t *elem) {
   cl_raw_list_elem_t *last_raw_elem = nullptr;

   if (elem != nullptr) {
      cl_raw_list_elem_t *raw_elem = elem->raw_elem;
      last_raw_elem = cl_raw_list_get_last_elem(raw_elem);
      if (last_raw_elem) {
         return (cl_parameter_list_elem_t *) last_raw_elem->data;
      }
   }
   return nullptr;
}

/** @brief Render the whole list as one `name=value:name=value` string
 *
 * The pairs are joined in list order with `:`; an empty list gives an empty string.
 *
 * @param list_p the list
 * @param param_string receives the string, a C heap block the caller frees with sge_free(); must point at a
 *                     nullptr
 * @param lock_list take the list lock; pass 0 when the caller already
 *                  holds it
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code
 */
int cl_parameter_list_get_param_string(cl_raw_list_t *list_p, char **param_string, int lock_list) {
   if (list_p == nullptr || param_string == nullptr) {
      return CL_RETVAL_PARAMS;
   }

   if (*param_string != nullptr) {
      return CL_RETVAL_PARAMS;
   }

   cl::RawListLock list_lock(list_p, lock_list == 1);
   if (!list_lock.ok()) {
      return list_lock.error();
   }

   std::string result;
   for (auto *elem = cl_parameter_list_get_first_elem(list_p); elem != nullptr;
        elem = cl_parameter_list_get_next_elem(elem)) {
      if (!result.empty()) {
         result += ':';
      }
      result += elem->parameter;
      result += '=';
      result += elem->value;
   }

   // the caller frees the string with sge_free(), so it is handed out as a C heap copy
   *param_string = strdup(result.c_str());
   // a string handed out is the caller's, also when unlocking fails
   return list_lock.unlock_with_result(*param_string == nullptr ? CL_RETVAL_MALLOC : CL_RETVAL_OK);
}
