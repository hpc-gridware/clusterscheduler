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
 * @brief Sending a message to a list of recipients through the configured mailer
 */

#include <cstdint>
#include <string>
#include <vector>

#include <sys/types.h>

#include "sgeobj/tom/ocs_tom_MR.h"
#include "tom/ocs_List.h"

/** @brief A mailer prepared for being started, see ocs_mailer_prepare() */
struct ocs_mailer {
   std::string path;              ///< path of the mail program
   std::string user;              ///< the user to start it as, empty if the daemon's ids are kept
   uid_t uid = 0;                 ///< uid of the user, only valid if user is not empty
   gid_t gid = 0;                 ///< primary group of the user, only valid if user is not empty
   std::vector<gid_t> groups;     ///< supplementary groups of the user
   std::vector<std::string> env;  ///< environment ("NAME=value") for the user, empty if inherited
};

bool ocs_mailer_split(const char *value, std::string &user, std::string &path);

bool ocs_mailer_prepare(const char *value, ocs_mailer &mailer);

void sge_send_mail(const ocs_mailer &mailer, int mailer_has_subj_line, const char *user,
                   const char *host, const char *subj, const char *buf);

void ocs_mail_set_timeout(int seconds);

void mail_to_users(uint32_t progid, ocs::tom::ConstList<ocs::tom::MR> user_list, const char *subj, const char *buf,
               const char *mail_type);
