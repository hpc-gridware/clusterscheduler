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
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Declarations for mail recipients and the occasions mail is sent on
 *
 * @see sge_mailrec.cc
 */

#include <string>
#include <utility>


#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_MR.h"

#include "sgeobj/sge_answer.h"

[[nodiscard]] std::pair<int, ocs::tom::ListPtr<ocs::tom::MR>> mailrec_parse(const char *mail_str);

bool
ocs_mailrec_verify_recipient(const char *user, const char *host,
                             ocs::tom::ListPtr<ocs::tom::AN> *answer_list);

bool
ocs_mailrec_verify_list(ocs::tom::ConstList<ocs::tom::MR> mail_list,
                        ocs::tom::ListPtr<ocs::tom::AN> *answer_list);

void ocs_mailrec_merge(ocs::tom::ListPtr<ocs::tom::MR> &list, ocs::tom::ListPtr<ocs::tom::MR> add);

std::string &ocs_mailrec_append(std::string &out, ocs::tom::ConstList<ocs::tom::MR> head);

std::string &
ocs_mailopt_append(std::string &out, uint32_t opt);

int 
sge_parse_mail_options(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *mail_str, uint32_t prog_number);
