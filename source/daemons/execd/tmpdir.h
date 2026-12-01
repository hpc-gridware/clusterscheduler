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
 *  Portions of this software are Copyright (c) 2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The temporary directory a job runs with as $TMPDIR
 */

#include <cinttypes>
#include "tom/ocs_Types.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "tom/ocs_Element.h"

char *sge_make_tmpdir(ocs::tom::ConstElement<ocs::tom::QU> qep, uint32_t jobid, uint32_t jataskid,
                      uid_t uid, gid_t gid, char *tmpdir, size_t tmpdir_size, bool &planted);

char *sge_get_tmpdir(ocs::tom::ConstElement<ocs::tom::QU> qep, uint32_t jobid, uint32_t jataskid, char *tmpdir,
                     size_t tmpdir_size);

bool sge_tmpdir_is_present(const char *dir, uint32_t jobid, uint32_t jataskid, const char *queue_name);

int sge_remove_tmpdir(const char *dir, const char *job_owner, uint32_t jobid,
                      uint32_t jataskid, const char *queue_name);
