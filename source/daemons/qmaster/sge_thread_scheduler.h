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
 *  Copyright: 2003 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Starting and stopping the scheduler thread while qmaster runs
 */

#include <pthread.h>
#include "sgeobj/sge_answer.h"

/** @brief Whether the scheduler thread is running, and how to restart it
 *
 * The scheduler can be stopped and started while qmaster runs, so its state
 * lives here rather than being implied by the thread's existence.
 */
struct master_scheduler_class_t {
   pthread_mutex_t mutex;  ///< mutex to gard all members of this structure
   bool is_running;        ///< is the scheduler thread running
   int thread_id;          ///< next thread id to be used when scheduler is restarted
   bool use_bootstrap;     ///< use bootstrap info to identify if scheduler should be started (true) or ignore that information (false)
   bool has_ended_thread = false; ///< a scheduler thread ended itself and still has to be joined (CS-3380)
   pthread_t ended_thread{};      ///< the thread that ended itself, valid if has_ended_thread
};

void
sge_scheduler_initialize(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);

void
sge_scheduler_terminate(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);

[[noreturn]] void *
sge_scheduler_main(void *arg);

bool
sge_scheduler_is_running();
