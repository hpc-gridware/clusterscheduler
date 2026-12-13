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
 *  Portions of this software are Copyright (c) 2023-2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Declarations for path aliases: rewriting paths that differ between hosts
 *
 * @see sge_path_alias.cc
 */

#include <string>

#include "uti/sge_dstring.h"

#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_PA.h"
#include "sgeobj/tom/ocs_tom_PN.h"

#include "sgeobj/sge_answer.h"

/// The cluster wide path alias file, below the cell directory
#define PATH_ALIAS_COMMON_FILE    "common/sge_aliases"
/// The per user path alias file, in the submitting user's home directory
#define PATH_ALIAS_HOME_FILE      ".sge_aliases"

int path_alias_list_initialize(ocs::tom::ListPtr<ocs::tom::PA> &path_alias_list, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                               const char *cell_root, const char *user, const char *host);

std::string &
ocs_path_alias_append(std::string &out, ocs::tom::ConstList<ocs::tom::PA> path_aliases, const char *inpath,
                      const char *myhost);
std::string
ocs_path_alias(ocs::tom::ConstList<ocs::tom::PA> path_aliases, const char *inpath, const char *myhost);

// bridge for sge_exec_job() in execd, which still writes into a dstring (CS-3463, step 2.10)
int path_alias_list_get_path(ocs::tom::ConstList<ocs::tom::PA> path_aliases, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                             const char *inpath, const char *myhost,
                             dstring *outpath);

bool path_verify(const char *path, ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *name, bool absolute);
bool path_list_verify(ocs::tom::ConstList<ocs::tom::PN> path_list, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                      const char *name);
bool path_alias_verify(ocs::tom::ConstList<ocs::tom::PA> path_aliases, ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
