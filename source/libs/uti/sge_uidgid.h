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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Switching user and group identity, and resolving user and group names
 */

#include <cstdio>
#include <optional>
#include <string>
#include <vector>
#include <sys/types.h>
#include <grp.h>
#include <pwd.h>

#include "sge_dstring.h"
#include "basis_types.h"

/// user id of the superuser
#define SGE_SUPERUSER_UID 0
/// group id of the superuser
#define SGE_SUPERUSER_GID 0

#ifndef MAX_NIS_RETRIES
/// how often a NIS lookup is retried before giving up
#  define MAX_NIS_RETRIES 10
#endif

/** @brief One supplementary group: its id together with its resolved name */
typedef struct {
    gid_t id;                      ///< the group id
    char name[MAX_STRING_SIZE];    ///< the group name belonging to #id
} ocs_grp_elem_t;

bool
sge_is_start_user_superuser();

int
sge_set_admin_username(const char *username, char *err_str, size_t err_str_size);

const char *
get_admin_user_name();

int
sge_switch2admin_user();

int
sge_switch2start_user();

bool
ocs_uidgid_set_thread_scope(bool enable);

int
ocs_seteuid(uid_t uid);

int
ocs_setegid(gid_t gid);

bool
sge_has_admin_user();

int
sge_user2uid(const char *user, uid_t *puid, gid_t *pgid, int retries);

int
sge_group2gid(const char *gname, gid_t *gidp, int retries);

int
sge_uid2user(uid_t uid, char *dst, size_t sz, int retries);

int
sge_gid2group(gid_t gid, char *dst, size_t sz, int retries);

int
sge_gid2group(gid_t gid, gid_t *last_gid, std::optional<std::string> &group_name, int retries);

int
sge_add_group(gid_t newgid, char *err_str, size_t err_str_size, bool skip_silently);

int
sge_set_uid_gid_addgrp(const char *user, const char *intermediate_user, int min_gid, int min_uid, int add_grp,
                       char *err_str, size_t err_str_size, int use_qsub_gid, gid_t qsub_gid, bool skip_silently);

struct passwd *
sge_getpwnam_r(const char *name, struct passwd *pw, char *buffer, size_t bufsize,
               int *lookup_error = nullptr);

struct group *
sge_getgrgid_r(gid_t gid, struct group *pg, std::vector<char> &buffer, int retries,
               int *lookup_error = nullptr);

struct passwd *
ocs_getpwuid_r(uid_t uid, struct passwd *pw, std::vector<char> &buffer, int retries,
               int *lookup_error = nullptr);

struct group *
ocs_getgrgid_r(gid_t gid, struct group *gr, std::vector<char> &buffer, int retries,
               int *lookup_error = nullptr);

bool
sge_is_user_superuser(const char *name);

/* directory to read the user's .sge_* files from, if SGE_TEST_USER_HOME_DIR is set */
const char *
sge_get_user_home_override();

/* getting buffer sizes for getpwnam_r etc. */
int
get_group_buffer_size();

int
get_pw_buffer_size();

bool
ocs_get_groups(int *amount, ocs_grp_elem_t **grp_array, char *err_str, int err_str_len);
bool
ocs_get_groups(const char *user, gid_t gid, int *amount, ocs_grp_elem_t **grp_array, dstring *error_dstr);

void
ocs_id2dstring(dstring *dstr, uid_t uid, const char *username,
               gid_t gid, const char *groupname, int amount, ocs_grp_elem_t *grp_array);


