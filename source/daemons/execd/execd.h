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
 *  Portions of this software are Copyright (c) 2024-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief sge_execd - runs the jobs qmaster assigns to this host
 */

#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "tom/ocs_Element.h"

/* from execd.cc import the working dir of the execd */
extern char execd_spool_dir[SGE_PATH_MAX];

/// sge_execd_register_at_qmaster() returns it when qmaster is still starting up: register again in a few seconds
constexpr int EXECD_REGISTER_QMASTER_STARTING = 2;

/// The longest pause between two registrations while qmaster is still starting up, in seconds (CS-3522)
constexpr int EXECD_REGISTER_STARTING_MAX_PAUSE = 4;

int sge_execd_register_at_qmaster(bool is_restart);
uint64_t get_last_qmaster_register_time();
bool execd_get_job_ja_task(uint32_t job_id, uint32_t ja_task_id, ocs::tom::Element<ocs::tom::JB> *job,
                           ocs::tom::Element<ocs::tom::JAT> *ja_task, bool ignore_missing_job_task);
