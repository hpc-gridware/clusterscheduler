#pragma once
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
 * @brief A handle's connections
 */

#include "uti/sge_htable.h"

#include "comm/lists/cl_lists.h"
#include "comm/cl_data_types.h"

/** @brief One connection of a handle */
typedef struct cl_connection_list_elem_t {
   cl_com_connection_t *connection;   ///< The connection
   cl_raw_list_elem_t *raw_elem;      ///< Back pointer into the raw list
} cl_connection_list_elem_t;

/** @brief The connection list's own state */
typedef struct cl_connection_list_data_type {
   int last_nr_of_descriptors;    ///< How many descriptors the last `poll()` was sized for
   int select_not_called_count;   ///< How often the list changed without a `poll()` in between
   htable r_ht;                   ///< Lookup by remote endpoint, so a send finds its connection without walking the list
} cl_connection_list_data_t;


/* basic functions */
int cl_connection_list_setup(cl_raw_list_t **list_p, const char *list_name, int enable_locking, bool create_hash);

int cl_connection_list_cleanup(cl_raw_list_t **list_p);


/* thread list functions that will lock the list */
int cl_connection_list_append_connection(cl_raw_list_t *list_p, cl_com_connection_t *connection, int do_lock);

int cl_connection_list_remove_connection(cl_raw_list_t *list_p, cl_com_connection_t *connection, int do_lock);

int cl_connection_list_destroy_connections_to_close(cl_com_handle_t *handle);


/* thread functions that will not lock the list */
cl_connection_list_elem_t *cl_connection_list_get_elem_endpoint(cl_raw_list_t *, cl_com_endpoint_t *endpoint);

cl_connection_list_elem_t *cl_connection_list_get_first_elem(cl_raw_list_t *list_p);

cl_connection_list_elem_t *cl_connection_list_get_least_elem(cl_raw_list_t *list_p);

cl_connection_list_elem_t *cl_connection_list_get_next_elem(cl_connection_list_elem_t *elem);

cl_connection_list_elem_t *cl_connection_list_get_last_elem(cl_connection_list_elem_t *elem);

char *cl_create_endpoint_string(cl_com_endpoint_t *endpoint);

bool ocs_connection_list_hash_store(cl_raw_list_t *list_p, const cl_connection_list_elem_t *elem);

void ocs_connection_list_hash_delete(cl_raw_list_t *list_p, const cl_connection_list_elem_t *elem);
