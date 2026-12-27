#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024-2025 HPC-Gridware GmbH
 *  
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *  
 *      http://www.apache.org/licenses/LICENSE-2.0
 *  
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *  
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

#include "uti/sge_uidgid.h"

// TODO: move the defines to a different location where other program names are defines
#define SGE_PREFIX      "sge_"
#define SGE_SHEPHERD    "sge_shepherd"
#define SGE_COSHEPHERD  "sge_coshepherd"
#define SGE_SHADOWD     "sge_shadowd"
#define PE_HOSTFILE     "pe_hostfile"

enum {
   UNKNOWN_APP = 0, // 0
   QALTER = 1,    // 1
   QCONF,         // 2
   QDEL,          // 3
   QHOLD,         // 4
   QMASTER,       // 5
   QMOD,          // 6
   QRESUB,        // 7
   QRLS,          // 8
   QSELECT,       // 9
   QSH,           // 10
   QRSH,          // 11
   QLOGIN,        // 12
   QSTAT,         // 13
   QSUB,          // 14
   EXECD,         // 15
   QEVENT,        // 16
   QRSUB,         // 17
   QRDEL,         // 18
   QRSTAT,        // 19
   QUSERDEFINED,  // 20
   ALL_OPT,       // 21

   /* programs with numbers > ALL_OPT do not use the old parsing */

   UNUSED,        // 22
   SCHEDD,        // 23
   QACCT,         // 24
   SHADOWD,       // 25
   QHOST,         // 26
   SPOOLDEFAULTS, // 27
   JAPI,          // 28
   DRMAA,         // 29
   QPING,         // 30
   QQUOTA,        // 31
   SGE_SHARE_MON, // 32
   PYTHON_CLIENT  // 33
};

enum thread_type_t {
   MAIN_THREAD, // 1
   LISTENER_THREAD, // 2
   EVENT_MASTER_THREAD, // 3
   TIMER_THREAD, // 4
   WORKER_THREAD, // 5
   SIGNAL_THREAD, // 6
   SCHEDD_THREAD, // 7
   EVENT_MIRROR_THREAD, // 8
   READER_THREAD, // 9
};

enum component_user_type_t {
   COMPONENT_FIRST_USER = 0,
   COMPONENT_START_USER = COMPONENT_FIRST_USER,
   COMPONENT_ADMIN_USER,

   COMPONENT_NUM_USERS
};

extern const char *prognames[];
extern const char *threadnames[];

typedef void (*sge_exit_func_t)(int);

void component_ts0_init();
void component_ts0_destroy();

void
component_do_log();

bool
component_is_qmaster_internal();

void
component_set_qmaster_internal(bool qmaster_internal);

int
component_get_component_id();

void
component_set_component_id(int component_id);

bool
component_is_daemonized();

void
component_set_daemonized(bool daemonized);

const char *
component_get_component_name();

char *
component_get_log_buffer();

size_t
component_get_log_buffer_size();

void
component_set_thread_id(int thread_id);

int
component_get_thread_id();

const char *
component_get_thread_name();

void
component_set_thread_name(const char *thread_name);

void
ocs_set_os_thread_name(const char *thread_name);

uid_t
component_get_uid();

gid_t
component_get_gid();

const char *
component_get_username();

const char *
component_get_groupname();

const char *
component_get_qualified_hostname();

void
component_set_qualified_hostname(const char *qualified_hostname);

void
component_get_supplementray_groups(int *amount, ocs_grp_elem_t **grp_array);

/// The signature of ocs_get_groups(), for ocs_component_set_get_groups_func()
using ocs_component_get_groups_func_t = bool (*)(int *amount, ocs_grp_elem_t **grp_array, char *err_str,
                                                 int err_str_len);

/// for module tests only, before any other thread runs: replace ocs_get_groups() (CS-3498)
void
ocs_component_set_get_groups_func(ocs_component_get_groups_func_t func);

/// The signature of ocs_getpwuid_r(), for ocs_component_set_user_lookup_funcs()
using ocs_component_getpwuid_func_t = struct passwd *(*)(uid_t uid, struct passwd *pw, char **buffer,
                                                         size_t *buffer_size, int retries, int *lookup_error);

/// The signature of ocs_getgrgid_r(), for ocs_component_set_user_lookup_funcs()
using ocs_component_getgrgid_func_t = struct group *(*)(gid_t gid, struct group *gr, char **buffer,
                                                        size_t *buffer_size, int retries, int *lookup_error);

/// for module tests only, before any other thread runs: replace the user and group name lookups (CS-3499)
void
ocs_component_set_user_lookup_funcs(ocs_component_getpwuid_func_t getpwuid_func,
                                    ocs_component_getgrgid_func_t getgrgid_func);

/// The signature of sge_gethostbyname(), for ocs_component_set_gethostbyname_func()
using ocs_component_gethostbyname_func_t = struct hostent *(*)(const char *name, int *system_error_retval);

/// for module tests only, before any other thread runs: replace the resolution of the own host name (CS-3499)
void
ocs_component_set_gethostbyname_func(ocs_component_gethostbyname_func_t func);

const char *
component_get_unqualified_hostname();

sge_exit_func_t
component_get_exit_func();

void
component_set_exit_func(sge_exit_func_t exit_func);

void
component_set_current_user_type(component_user_type_t type);

char *
component_get_auth_info();

bool
component_parse_auth_info(dstring *error_dstr, char *auth_info, uid_t *uid, char *user, size_t user_len, gid_t *gid, char *group, size_t group_len, int *amount, ocs_grp_elem_t **grp_array, char *sender_name = nullptr, size_t sender_name_len = 0, char *sender_host = nullptr, size_t sender_host_len = 0);


