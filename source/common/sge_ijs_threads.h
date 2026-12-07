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
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *   Copyright: 2001 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Interface of the thread helpers used by interactive job support
 */

#include "comm/cl_data_types.h"
#include "comm/lists/cl_thread.h"
#include "comm/lists/ocs_ThreadList.h"

/** @brief The commlib thread list, under the name this module uses for it */
#define THREAD_LIB_HANDLE ocs::comm::ThreadList
/** @brief One commlib thread, under the name this module uses for it */
#define THREAD_HANDLE     cl_thread_settings_t


int thread_init_lib(THREAD_LIB_HANDLE **thread_lib_handle);
int thread_cleanup_lib(THREAD_LIB_HANDLE **thread_lib_handle);

int create_thread(THREAD_LIB_HANDLE *thread_lib_handle,
                  THREAD_HANDLE **thread,
                  ocs::comm::LogList *log_list,
                  const char *thread_name,
                  int thread_id,
                  void* thread_func(void*));

int register_thread(ocs::comm::LogList *log_list,
                    THREAD_HANDLE     *thread,
                    const char *thread_name);

int thread_func_startup(void *t_conf);
int thread_func_cleanup(void *t_conf);

int thread_shutdown(THREAD_HANDLE *thread);

int thread_trigger_event(THREAD_HANDLE *thread);
int thread_wait_for_event(THREAD_HANDLE *thread, int sec, int msec);
int thread_join(THREAD_HANDLE *thread);
int thread_delete_joined(THREAD_LIB_HANDLE *thread_lib_handle, THREAD_HANDLE **thread);

/** @brief Enable or disable cancellation for the calling thread
 *
 * @param enabled true to allow the thread to be cancelled
 * @return `CL_RETVAL_OK` on success, a `CL_RETVAL_*` error otherwise
 *
 * @warning Declared here but defined nowhere in the tree, and called from
 *          nowhere either. Kept because removing a declaration is a code
 *          change; see the dead-declaration list.
 */
int thread_setcancelstate(int enabled);
int thread_testcancel(void *t_conf);
