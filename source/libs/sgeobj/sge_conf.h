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
 *  Portions of this software are Copyright (c) 2011-2012 Univa Corporation
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Declarations of the cluster configuration accessors
 *
 * @see sge_conf.cc
 */

#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <limits>
#include <vector>

#include "sgeobj/tom/ocs_tom_CONF.h"
#include "sgeobj/tom/ocs_tom_CF.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "sgeobj/ocs_BindingUnit.h"
#include "sgeobj/ocs_CEntry.h"   /* ocs::CEntry::Type for config_param_value_type */
#include "sgeobj/sge_answer.h"

/// Lowest group id the `gid_range` may hand out; ids below it belong to the system
#define GID_RANGE_NOT_ALLOWED_ID 100
/// Sentinel for a resource limit that the configuration does not set
#define RLIMIT_UNDEFINED -9999

/// `PDC_INTERVAL` value that switches the usage collector off entirely
#define PDC_DISABLED std::numeric_limits<uint64_t>::max()

/// How long one systemd call made by the execution daemon may take, in seconds
///
/// It bounds the time the execd main loop can be held up by a systemd which does not answer.
/// The value must match ocs::uti::Systemd::DEFAULT_METHOD_CALL_TIMEOUT, the same figure in
/// microseconds, which applies where there is no configuration to read, e.g. in the shepherd.
#define SYSTEMD_TIMEOUT_DEFAULT 2
/// `MEMORY_MAX_FACTOR` of the `execd_params` as it reads before an administrator changes it
#define MEMORY_MAX_FACTOR_DEFAULT 1.0
/// `binding_params` as it reads before an administrator changes it
#define BINDING_PARAMS_DEFAULT    "enabled=true,implicit=false,mode=default,default_unit=C,on_any_host=true,filter=NONE"
/// `timeout` of the `jsv_params`: seconds a JSV script may take to answer
#define JSV_TIMEOUT_DEFAULT       10
/// `threshold` of the `jsv_params`: JSV runtime in milliseconds above which a job is logged
#define JSV_THRESHOLD_DEFAULT     5000
/// Upper bound of `MAX_RSMAP_IDS` in the `qmaster_params`, and the most ids an RSMAP value may list explicitly
#define LIMIT_MAX_RSMAP_IDS       (1048576)
/// Turn the value of a macro into a string literal
#define OCS_CONF_STRINGIFY(x)     OCS_CONF_STRINGIFY_(x)
/// Helper of #OCS_CONF_STRINGIFY, which needs a second level to expand its argument first
#define OCS_CONF_STRINGIFY_(x)    #x
/// `url` of the `jsv_params`: the server JSV, none by default
#define JSV_URL_DEFAULT           NONE_STR
/// `allowed_mod` of the `jsv_params`: the qalter switches allowed while a server JSV is configured,
/// separated by `;` because `jsv_params` itself is separated by commas
#define JSV_ALLOWED_MOD_DEFAULT   "ac;h;i;e;o;j;M;N;p;w"
/// `jsv_params` as it reads before an administrator changes it: the defaults of all its keys, which
/// also apply when a key or the whole attribute is missing
#define JSV_PARAMS_DEFAULT        "url=" JSV_URL_DEFAULT ",allowed_mod=" JSV_ALLOWED_MOD_DEFAULT \
                                  ",timeout=" OCS_CONF_STRINGIFY(JSV_TIMEOUT_DEFAULT) \
                                  ",threshold=" OCS_CONF_STRINGIFY(JSV_THRESHOLD_DEFAULT)

/// Which implementation applies a core binding request
typedef enum {
   BINDING_MODE_DEFAULT = 0, ///< let the product decide
   BINDING_MODE_OCS,         ///< the Open Cluster Scheduler implementation
   BINDING_MODE_GCS          ///< the Gridware Cluster Scheduler implementation
} binding_mode_t;

/// What to do with a job's active directory after the job finished
typedef enum {
   KEEP_ACTIVE_TRUE = 0, ///< always keep it
   KEEP_ACTIVE_FALSE,    ///< always remove it
   KEEP_ACTIVE_ERROR     ///< keep it only when the job failed
} keep_active_t;

/// Where the execution daemon takes a job's resource usage from
typedef enum {
   USAGE_COLLECTION_NONE = 0,   ///< no usage collection
   USAGE_COLLECTION_PDC,        ///< usage collection via PDC
   USAGE_COLLECTION_HYBRID,     ///< usage collection via PDC and systemd
   USAGE_COLLECTION_DEFAULT     ///< default: systemd if available, otherwise PDC
} usage_collection_t;

/// Callback that puts the calling process into the background; returns 0 on success
typedef int (*tDaemonizeFunc)(void *ctx);

/**
 * @brief The local configuration of this execution host
 *
 * @todo Used *only* by the execution daemon and should move there.
 */
extern ocs::tom::ListData *Execd_Config_List;

std::pair<int, ocs::tom::ListPtr<ocs::tom::CF>>
merge_configuration(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, uint32_t progid, const char *cell_root,
                    ocs::tom::ConstElement<ocs::tom::CONF> global, ocs::tom::ConstElement<ocs::tom::CONF> local);
void conf_sort_entries(ocs::tom::Element<ocs::tom::CONF> conf);
void sge_show_conf();
void conf_update_thread_profiling(const char *thread_name);

/**
 * @brief The C string of a string setting returned by a mconf_get_*() getter
 *
 * For the C interfaces the settings are handed to: a setting that is not set becomes nullptr, as the
 * getters returned it before they returned std::optional.
 *
 * @param value the setting; it must outlive the use of the returned pointer
 * @return the setting's C string, or nullptr when it is not set
 */
inline const char *ocs_conf_c_str(const std::optional<std::string> &value) {
   return value ? value->c_str() : nullptr;
}

/**
 * @brief Not for a temporary: the pointer would dangle as soon as the getter's result is gone
 *
 * @param value a temporary setting
 * @return nothing, the overload is deleted
 */
const char *ocs_conf_c_str(const std::optional<std::string> &&value) = delete;

std::optional<std::string> mconf_get_execd_spool_dir();
std::optional<std::string> mconf_get_mailer();
std::optional<std::string> mconf_get_xterm();
std::optional<std::string> mconf_get_load_sensor();
std::optional<std::string> mconf_get_prolog();
std::optional<std::string> mconf_get_epilog();
std::optional<std::string> mconf_get_shell_start_mode();
std::optional<std::string> mconf_get_login_shells();
uint32_t mconf_get_min_uid();
uint32_t mconf_get_min_gid();
uint32_t mconf_get_load_report_time();
uint32_t mconf_get_max_unheard();
uint32_t mconf_get_loglevel();
std::optional<std::string> mconf_get_enforce_project();
std::optional<std::string> mconf_get_enforce_user();
std::optional<std::string> mconf_get_administrator_mail();
std::optional<std::string> mconf_get_mail_tag();
ocs::tom::ListPtr<ocs::tom::US> mconf_get_user_lists();
ocs::tom::ListPtr<ocs::tom::US> mconf_get_xuser_lists();
ocs::tom::ListPtr<ocs::tom::PR> mconf_get_projects();
ocs::tom::ListPtr<ocs::tom::PR> mconf_get_xprojects();
std::optional<std::string> mconf_get_shepherd_cmd();
std::optional<std::string> mconf_get_qmaster_params();
std::optional<std::string> mconf_get_execd_params();
std::optional<std::string> mconf_get_reporting_params();
std::optional<std::string> mconf_get_binding_params();
std::optional<std::string> mconf_get_jsv_params();
std::optional<std::string> mconf_get_gid_range();
std::optional<std::string> mconf_get_port_range();
char mconf_get_ijs_escape_char();
int  mconf_get_ijs_keepalive_interval();
int  mconf_get_ijs_keepalive_count();
int  mconf_get_ijs_reconnect_timeout();
std::optional<std::string> mconf_get_qlogin_daemon();
std::optional<std::string> mconf_get_qlogin_command();
std::optional<std::string> mconf_get_rsh_daemon();
std::optional<std::string> mconf_get_rsh_command();
std::optional<std::string> mconf_get_jsv_url();
std::optional<std::string> mconf_get_jsv_allowed_mod();
std::optional<std::string> mconf_get_gdi_request_limits();
std::optional<std::string> mconf_get_rlogin_daemon();
std::optional<std::string> mconf_get_rlogin_command();
uint32_t mconf_get_reschedule_unknown();
uint32_t mconf_get_max_aj_instances();
uint32_t mconf_get_max_aj_tasks();
uint32_t mconf_get_max_u_jobs();
uint32_t mconf_get_max_jobs();
uint32_t mconf_get_max_advance_reservations();
uint32_t mconf_get_auto_user_fshare();
uint32_t mconf_get_auto_user_oticket();
std::optional<std::string> mconf_get_auto_user_default_project();
uint32_t mconf_get_auto_user_delete_time();
std::optional<std::string> mconf_get_delegated_file_staging();
void mconf_set_new_config(bool new_config);
bool mconf_is_new_config();
bool mconf_get_old_reschedule_behavior();
bool mconf_get_old_reschedule_behavior_array_job();
std::string mconf_get_gperf_name();
std::string mconf_get_gperf_threads();

/* params */
bool mconf_is_monitor_message();
bool mconf_get_use_qidle();
bool mconf_get_forbid_reschedule();
bool mconf_get_forbid_apperror();
bool mconf_get_acct_reserved_usage();
bool mconf_get_sharetree_reserved_usage();
keep_active_t mconf_get_keep_active();
usage_collection_t mconf_get_usage_collection();
bool mconf_get_enable_mem_details();
bool mconf_get_simulate_execds();
bool mconf_get_simulate_jobs();
long mconf_get_ptf_max_priority();
long mconf_get_ptf_min_priority();
bool mconf_get_use_qsub_gid();
int mconf_get_notify_susp_type();
std::optional<std::string> mconf_get_notify_susp();
int mconf_get_notify_kill_type();
std::optional<std::string> mconf_get_notify_kill();
bool mconf_get_disable_reschedule();
bool mconf_get_disable_secondary_ds();
bool mconf_get_disable_secondary_ds_reader();
bool mconf_get_disable_secondary_ds_execd();
bool mconf_get_disable_automatic_session();
int mconf_get_scheduler_timeout();
int mconf_get_max_rsmap_ids();

int mconf_get_max_dynamic_event_clients();
void mconf_set_max_dynamic_event_clients(int value);
bool mconf_get_set_lib_path();
bool mconf_get_inherit_env();
bool mconf_get_enable_hwloc();
int mconf_get_spool_time();
int mconf_get_sharetree_tick_interval();
int mconf_get_matcher_cache_time();
uint32_t mconf_get_finished_jobs_keep_time();
uint32_t mconf_get_finished_jobs_max();
int mconf_get_finished_jobs_sweep_interval();
int mconf_get_finished_jobs_sweep_batch();
int mconf_get_max_ds_deviation();
uint32_t mconf_get_monitor_time();
bool mconf_get_do_accounting();
bool mconf_get_do_reporting();
bool mconf_get_do_monitoring();
bool mconf_get_do_joblog();
int mconf_get_reporting_flush_time();
int mconf_get_accounting_flush_time();
bool mconf_get_reporting_sync_write();
bool mconf_get_old_accounting();
bool mconf_get_old_reporting();
int mconf_get_sharelog_time();
int mconf_get_log_consumables();
std::vector<std::pair<std::string, std::string>> mconf_get_usage_patterns();
bool parse_usage_patterns_value(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *value,
                                std::vector<std::pair<std::string, std::string>> &out_patterns);
std::vector<std::string> mconf_get_online_usage_vars();
bool parse_online_usage_value(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *value,
                              std::vector<std::string> &out_vars);
bool mconf_get_enable_forced_qdel();
bool mconf_get_enable_sup_grp_eval();
void mconf_set_enable_sup_grp_eval(bool value);
bool mconf_get_enable_forced_qdel_if_unknown();
bool mconf_get_notify_execds_on_conf_change();
bool mconf_get_allow_any_submithosts();
std::string mconf_get_auto_add_hosts();
uint32_t mconf_get_auto_remove_hosts_after();
bool mconf_get_enable_enforce_master_limit();
bool mconf_get_enable_test_sleep_after_request();
int mconf_get_test_mirror_callback_error();
int mconf_get_max_job_deletion_time();
bool mconf_get_enable_addgrp_kill();
uint64_t mconf_get_pdc_interval();
bool mconf_get_enable_reschedule_kill();
bool mconf_get_enable_reschedule_slave();
std::string mconf_get_h_descriptors();
std::string mconf_get_s_descriptors();
std::string mconf_get_h_maxproc();
std::string mconf_get_s_maxproc();
std::string mconf_get_h_memorylocked();
std::string mconf_get_s_memorylocked();
std::string mconf_get_h_locks();
std::string mconf_get_s_locks();
int mconf_get_jsv_timeout();
int mconf_get_jsv_threshold();
bool mconf_get_ignore_ngroups_max_limit();
bool mconf_get_enable_systemd();
bool mconf_get_enable_submit_lib_path();
bool mconf_get_enable_submit_ld_preload();
uint32_t mconf_get_script_timeout();
uint32_t mconf_get_systemd_timeout();
double mconf_get_memory_max_factor();

// one function for all monitoring options
std::tuple<uint32_t, bool, bool> mconf_get_monitoring_options();

// getter for binding specific configuration parameters
bool mconf_is_binding_enabled();
bool mconf_do_implicit_binding();
bool mconf_schedule_on_any_host();
std::string mconf_get_binding_filter();
binding_mode_t mconf_get_binding_mode();
ocs::BindingUnit::Unit mconf_get_default_binding_unit();
std::string mconf_get_topology_file();

/**
 * @brief Whether a configuration parameter holds one value or a list
 *
 * Used to render the parameter's JSON value as an array rather than a string
 * (CS-2313a). The classification follows how the configuration loader in
 * `sge_conf.cc` actually parses each parameter.
 */
typedef enum {
   CONF_PARAM_SCALAR = 0,      ///< plain string value
   CONF_PARAM_VALUE_LIST,      ///< `" \t,"` separated values, rendered as a JSON array of strings
   CONF_PARAM_NAMEVALUE_LIST   ///< `", "` separated `KEY=VALUE`, rendered as a JSON array of `{name,value}`
} conf_param_list_type_t;

conf_param_list_type_t config_param_list_type(const char *name);
bool ocs_conf_is_rest_of_line(const char *name);
std::string ocs_conf_normalize_rest_of_line(std::string_view value);

/* CS-2313a: numeric value type of a config scalar parameter (INT or TIME, else NONE),
 * grounded in the chg_conf_val(..., type) calls in the config loader. Used to render
 * typed config scalars (e.g. max_jobs -> number, load_report_time -> time) in JSON. */
ocs::CEntry::Type config_param_value_type(const char *name);
