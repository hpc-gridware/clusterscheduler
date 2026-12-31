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
 *  Portions of this software are Copyright (c) 2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Bringing qmaster up: spool, master lists, built-in complexes and threads
 */

#include <cstdint>

#include "sgeobj/sge_daemonize.h"

void
sge_process_qmaster_cmdline(char **anArgv);

int
sge_setup_qmaster(char *anArgv[]);

void
ocs_qmaster_commit_startup();

/**
 * @brief The phases of the sge_qmaster startup, in the order they run (CS-3623)
 *
 * The status of a starting qmaster reports the current phase with its number, the number of phases and its
 * name; the names are in ocs_qmaster_startup_phase(). Which phases may be taken over by sge_shadowd for a standing
 * counter is in startup_phase_takeable in setup_qmaster.cc; from COMMIT on qmaster writes to its spool.
 */
enum class OcsQmasterStartupPhase : uint32_t {
   OPEN_SPOOL,         ///< open the spooling method; berkeleydb recovers its environment
   READ_HOSTS,         ///< read the configuration, the complexes and the exec hosts
   ENSURE_SLOTS,       ///< exec hosts: ensure the slots are defined; ticks per host
   READ_QUEUES,        ///< read host groups, user sets, calendars, quotas and queues, seed the reserved objects
   QUEUES,             ///< queues: subordinates, queue instance state and values; ticks per queue instance
   READ_JOBS,          ///< read parallel environments, roles, checkpoints, reservations and jobs
   JOBS,               ///< jobs: priority, dependencies, requests, suspension; ticks per job
   DEBIT,              ///< debit the jobs in queues and parallel environments; ticks per job
   QINSTANCE_ACTIONS,  ///< queue instances: calendar and subordinate actions; ticks per queue instance
   READ_USERS,         ///< read users, projects and the scheduler configuration
   STRIP_USAGE,        ///< strip irrelevant usage; ticks per user and project
   SHARETREE,          ///< read and check the share tree; no units, a possible stall with a huge share tree
   CATEGORIES,         ///< create the categories; ticks per job
   UNIQUE_KEYS,        ///< check the unique keys; ticks per object
   VERIFY,             ///< read act_qmaster again: has another qmaster taken over?
   COMMIT,             ///< write the startup repairs; ticks per object; from here on qmaster writes to its spool
   START_THREADS,      ///< start the threads, wait for the mirrors
   COUNT               ///< the number of phases, not a phase
};

void
ocs_qmaster_startup_phase(OcsQmasterStartupPhase phase);

void
ocs_qmaster_log_startup_phases();

int
sge_qmaster_thread_init(ProgName prog_id, ThreadName thread_id, bool switch_to_admin_user);

void
sge_setup_job_resend();
