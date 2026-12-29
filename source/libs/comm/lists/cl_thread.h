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

#include "comm/lists/cl_list_types.h"
#include "comm/lists/ocs_Thread.h"

/** @file
 * @brief The commlib's thread wrapper
 *
 * A thin layer over pthreads that gives every thread a name, an id, a state
 * and an event condition it can sleep on, so that the commlib and the
 * qmaster can list their threads and wake one of them without knowing what
 * it does.
 *
 * ## Writing a thread function
 *
 * A thread implementation receives an ocs::comm::Thread pointer and must
 * bracket itself:
 *
 * @code
 * void *timeout_thread_main(void *t_conf) {
 *    auto *thread_config = (ocs::comm::Thread *)t_conf;
 *    pthread_cleanup_push((void *)cl_thread_default_cleanup_function, (void *)thread_config);
 *
 *    // ... initialisation
 *
 *    cl_thread_func_startup(thread_config);
 *
 *    // ... thread main
 *
 *    cl_thread_func_cleanup(thread_config);
 *    pthread_cleanup_pop(0);
 *    return nullptr;
 * }
 * @endcode
 *
 * #cl_thread_func_startup releases the creator, which is waiting on the
 * startup condition; without it #cl_thread_setup times out. The
 * `pthread_cleanup_push` is what keeps the state correct when the thread is
 * cancelled rather than returning.
 */

int cl_thread_setup(ocs::comm::Thread *thread_config,
                    const char *name,
                    int id,
                    void *(*start_routine)(void *),
                    ocs::comm::ThreadCleanupFunc cleanup_func,
                    void *user_data,
                    ocs::comm::ThreadType thread_type);

int cl_thread_cleanup(ocs::comm::Thread *thread_config);

ocs::comm::Thread *cl_thread_get_thread_config();

int cl_thread_set_thread_config(ocs::comm::Thread *thread_config);

int cl_thread_unset_thread_config();

int cl_thread_shutdown(ocs::comm::Thread *thread_config);

const char *cl_thread_get_state(ocs::comm::Thread *thread_config);

const char *cl_thread_convert_state_id(ocs::comm::ThreadState thread_state);

int cl_thread_join(ocs::comm::Thread *thread_config);

void cl_thread_cleanup_global_thread_config_key();

int cl_thread_wait_for_event(ocs::comm::Thread *thread_config, long sec, long micro_sec);

int cl_thread_trigger_event(ocs::comm::Thread *thread_config);

int cl_thread_clear_events(ocs::comm::Thread *thread_config);


int cl_thread_func_startup(ocs::comm::Thread *thread_config);

int cl_thread_func_testcancel(ocs::comm::Thread *thread_config);

int cl_thread_func_cleanup(ocs::comm::Thread *thread_config);

void cl_thread_default_cleanup_function(ocs::comm::Thread *thread_config);

#if defined(ENABLE_DEBUG_CHECKS)
/** @brief Test hook of cl_thread_setup() (debug builds only, CS-3467)
 * @param thread_name the name of the thread about to be started
 * @return true if the start shall fail as if pthread_create() had failed
 */
using ocs_thread_start_hook_t = bool (*)(const char *thread_name);

/** @brief Install the test hook of cl_thread_setup() (debug builds only, CS-3467)
 * @param hook the hook, nullptr removes it
 * @return nothing
 */
void ocs_thread_set_start_hook(ocs_thread_start_hook_t hook);
#endif






