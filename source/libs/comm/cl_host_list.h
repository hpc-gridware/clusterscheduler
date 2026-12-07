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
 * @brief The host name cache
 */

#include "comm/lists/cl_lists.h"
#include "comm/cl_data_types.h"
#include "uti/sge_htable.h"

#include "comm/ocs_HostAliasList.h"

/** @name How long a cached resolution is kept
 *
 * Three different ages because the three cases differ: a name that failed to
 * resolve is retried soonest, a successful entry is refreshed less often, and
 * an untouched entry is dropped last. The `MAX_` values bound what an
 * administrator may configure.
 * @{
 */
#define CL_HOST_LIST_DEFAULT_RERESOLVE_TIME  1  * 60        ///< Retry a name that did not resolve, after a minute
#define CL_HOST_LIST_DEFAULT_UPDATE_TIME     2  * 60        ///< Re-resolve a good entry after two minutes
#define CL_HOST_LIST_DEFAULT_LIFE_TIME      10  * 60        ///< Drop an entry nobody asked for after ten minutes

#define CL_HOST_LIST_MAX_RERESOLVE_TIME  10 * 60            ///< Upper bound for the retry interval
#define CL_HOST_LIST_MAX_UPDATE_TIME     30 * 60            ///< Upper bound for the refresh interval
#define CL_HOST_LIST_MAX_LIFE_TIME       24 * 60 * 60       ///< Upper bound for the entry lifetime
/** @} */

/** @brief One cached host */
typedef struct cl_host_list_elem_t {
   cl_com_host_spec_t *host_spec;   ///< The cached resolution, successful or not
   cl_raw_list_elem_t *raw_elem;    ///< Back pointer into the raw list
} cl_host_list_elem_t;


/** @brief The host cache's own state */
typedef struct cl_host_list_data_type {
   cl_host_resolve_method_t resolve_method;   ///< Whether names are compared short or fully qualified
   char *host_alias_file;                     ///< Path to the alias file
   int alias_file_changed;                    ///< Set when the file has to be read again
   char *local_domain_name;                   ///< The domain stripped for short comparison
   ocs::comm::HostAliasList *host_alias_list; ///< The aliases read from the file
   unsigned long entry_life_time;             ///< How long an entry survives untouched
   unsigned long entry_update_time;           ///< How long a resolution stays valid
   unsigned long entry_reresolve_time;        ///< How soon an unresolvable name is retried
   long last_refresh_time;                    ///< When the last sweep ran
   htable ht;                                 ///< Lookup by name
} cl_host_list_data_t;


/* basic functions */
int cl_host_list_setup(cl_raw_list_t **list_p,
                       const char *list_name,
                       cl_host_resolve_method_t method,
                       char *host_alias_file,
                       char *local_domain_name,
                       unsigned long entry_life_time,         /* max life time of an resolved host */
                       unsigned long entry_update_time,       /* max valid time of entry before reresolving */
                       unsigned long entry_reresolve_time,    /* time for reresolving if host is not resolvable */
                       bool create_hash);                /* flag if list should create hash table */
int cl_host_list_cleanup(cl_raw_list_t **list_p);

int cl_host_list_copy(cl_raw_list_t **destination, cl_raw_list_t *source,
                      bool create_hash);  /* make a copy of this list (will lock source) */

/* thread list functions that will lock the list */
int cl_host_list_append_host(cl_raw_list_t *list_p, cl_com_host_spec_t *newhost, int lock_list);

int cl_host_list_remove_host(cl_raw_list_t *list_p, cl_com_host_spec_t *delhost, int lock_list);

int cl_host_list_set_alias_file(cl_raw_list_t *list_p, const char *host_alias_file);

int cl_host_list_set_times(cl_raw_list_t *list_p, unsigned long entry_life_time,
                           unsigned long entry_update_time, unsigned long entry_reresolve_time);

int cl_host_list_set_alias_file_dirty(cl_raw_list_t *list_p);


/* thread functions that will not lock the list */
cl_host_list_elem_t *cl_host_list_get_elem_host(cl_raw_list_t *list_p, const char *unresolved_hostname);

cl_host_list_data_t *cl_host_list_get_data(cl_raw_list_t *list_p);

cl_host_list_elem_t *cl_host_list_get_first_elem(cl_raw_list_t *list_p);

cl_host_list_elem_t *cl_host_list_get_least_elem(cl_raw_list_t *list_p);

cl_host_list_elem_t *cl_host_list_get_next_elem(cl_host_list_elem_t *elem);

cl_host_list_elem_t *cl_host_list_get_last_elem(cl_host_list_elem_t *elem);
