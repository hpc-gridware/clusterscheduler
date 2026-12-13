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
 *   Copyright: 2008 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/       

/** @file
 * @brief Declarations for job submission verifiers: the instances and their life cycle
 *
 * @see sge_jsv.cc
 */


#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JSV.h"

#include "sgeobj/sge_answer.h"

/// The JSV runs in a submit client rather than in qmaster
#define JSV_CONTEXT_CLIENT "client"

bool
ocs_jsv_url_parse(const char *jsv_url, ocs::tom::ListPtr<ocs::tom::AN> *answer_list, std::optional<std::string> &type,
                  std::optional<std::string> &user, std::string &path, bool in_client);

bool
jsv_send_command(ocs::tom::Element<ocs::tom::JSV> jsv, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                 const char *message);

bool
jsv_do_verify(const char *context, ocs::tom::ElementPtr<ocs::tom::JB> &job,
              ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bool holding_lock);

uint64_t
jsv_last_relock_ns();

uint64_t
jsv_last_update_ns();

bool
jsv_stop(ocs::tom::Element<ocs::tom::JSV> jsv, ocs::tom::ListPtr<ocs::tom::AN> *answer_list, bool try_soft_quit);

bool
jsv_start(ocs::tom::Element<ocs::tom::JSV> jsv, ocs::tom::ListPtr<ocs::tom::AN> *answer_list);

bool
jsv_list_add(const char *name, const char *context, 
             ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *jsv_url);

bool
jsv_list_remove(const char *name, const char *context);

bool 
jsv_list_remove_all();

bool
jsv_is_enabled(const char *context);

bool
jsv_list_update(const char *name, const char *context,
                ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *jsv_url);

/// for module tests only: type, user and command of each JSV of a context (CS-3535)
std::vector<std::string>
ocs_jsv_list_describe(const char *context);
