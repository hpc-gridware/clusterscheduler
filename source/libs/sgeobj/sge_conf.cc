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
#include <cstdio>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#ifdef LINUX
#include <mcheck.h>
#endif

#include "cull/cull.h"

#include "uti/sge.h"
#include "uti/config_file.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"

#include "comm/commlib.h"

#include "sgeobj/ocs_TopologyString.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_userprj.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_utility.h"

#include "basis_types.h"

#define SGE_BIN "bin"
#define STREESPOOLTIMEDEF 240

/* This list is *ONLY* used by the execd and should be moved eventually */
lList *Execd_Config_List = nullptr;

struct confel {                       /* cluster configuration parameters */
   char        *execd_spool_dir;     /* sge_spool directory base path */
   char        *mailer;              /* path to e-mail delivery agent */
   char        *xterm;               /* xterm path for interactive jobs */
   char        *load_sensor;         /* path to a load sensor executable */
   char        *prolog;              /* start before jobscript may be none */
   char        *epilog;              /* start after jobscript may be none */
   char        *shell_start_mode;    /* script_from_stdin/posix_compliant/unix_behavior */
   char        *login_shells;        /* list of shells to call as login shell */
   u_long32    min_uid;              /* lower bound on UIDs that can qsub */
   u_long32    min_gid;              /* lower bound on GIDs that can qsub */
   u_long32    load_report_time;     /* how often to send in load */
   u_long32    max_unheard;          /* how long before sge_execd considered dead */
   u_long32    loglevel;             /* qmaster event logging level */
   char        *enforce_project;     /* SGEEE attribute: "true" or "false" */
   char        *enforce_user;        /* SGEEE attribute: "true" or "false" */
   char        *administrator_mail;  /* list of mail addresses */
   char        *mail_tag;            /* mail tag */
   lList       *user_lists;          /* allowed user lists */
   lList       *xuser_lists;         /* forbidden users lists */
   lList       *projects;            /* allowed project list */
   lList       *xprojects;           /* forbiddent project list */
   char        *set_token_cmd;
   char        *pag_cmd;
   u_long32    token_extend_time;
   char        *shepherd_cmd;
   char        *qmaster_params;
   char        *execd_params;
   char        *reporting_params;
   char        *gid_range;           ///< Range of additional group ids
   u_long32    zombie_jobs;          ///< jobs to save after execution 
   char        *port_range;          ///< Range of ports for qrsh client to bind to
   char        *qlogin_daemon;       /* eg /usr/sbin/in.telnetd */
   char        *qlogin_command;      /* eg telnet $HOST $PORT */
   char        *rsh_daemon;          /* eg /usr/sbin/in.rshd */
   char        *rsh_command;         /* eg rsh -p $PORT $HOST command */
   char        *jsv_url;             /* jsv url */
   char        *jsv_allowed_mod;     /* allowed modifications for end users if JSV is enabled */
   char        *gdi_request_limits;  /* request limits for GDI commands */
   char        *rlogin_daemon;       /* eg /usr/sbin/in.rlogind */
   char        *rlogin_command;      /* eg rlogin -p $PORT $HOST */
   u_long32    reschedule_unknown;   /* timout value used for auto. resch. */
   u_long32    max_aj_instances;     /* max. number of ja instances of a job */
   u_long32    max_aj_tasks;         /* max. size of an array job */
   u_long32    max_u_jobs;           /* max. number of jobs per user */
   u_long32    max_jobs;             /* max. number of jobs in the system */
   u_long32    max_advance_reservations; /* max. number of advance reservations in the system */
   u_long32    auto_user_fshare;     /* SGEEE automatic user fshare */
   u_long32    auto_user_oticket;    /* SGEEE automatic user oticket */
   char        *auto_user_default_project; /* SGEEE automatic user default project */
   u_long32    auto_user_delete_time; /* SGEEE automatic user delete time */
   char        *delegated_file_staging; /*drmaa attribute: "true" or "false" */
   char        *libjvm_path;         /* libjvm_path for jvm_thread */
   char        *additional_jvm_args; /* additional_jvm_args for jvm_thread */
   char        *binding_params;      //< string containing al binding specific parameters
   char        *jsv_params;          //< string containing jsv specific parameters
   char        *topology_file;       //< None or path to a hwloc topology file
};

typedef struct confel sge_conf_type;

static sge_conf_type Master_Config = {
   nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0, 0, 0, 0, 0,
   nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0, nullptr,
   nullptr, nullptr, nullptr, nullptr, 0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
   nullptr, nullptr, nullptr, nullptr, 0, 0, 0, 0, 0, 0,
   0, 0, nullptr, 0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr
};
static bool is_new_config = false;
static bool forbid_reschedule = false;
static bool forbid_apperror = false;
static bool enable_forced_qdel = false;
static bool enable_sup_grp_eval = false;
static bool enable_enforce_master_limit = false;
static bool enable_test_sleep_after_request = false;
static int test_mirror_callback_error = 0;
static bool enable_forced_qdel_if_unknown = false;
static bool notify_execds_on_conf_change = true;
static bool allow_any_submithosts = false;
static std::string auto_add_hosts;
static u_long32 auto_remove_hosts_after = 0;
static bool ignore_ngroups_max_limit = false;
static bool enable_systemd = true;
static bool do_credentials = true;
static bool do_authentication = true;
static bool is_monitor_message = true;
static bool use_qidle = false;
static bool disable_reschedule = false;
static bool disable_secondary_ds = false;

#define DEFAULT_DISABLE_SECONDARY_DS_READER (false)
static bool disable_secondary_ds_reader = DEFAULT_DISABLE_SECONDARY_DS_READER;

#define DEFAULT_DISABLE_SECONDARY_DS_EXECD (false)
static bool disable_secondary_ds_execd = DEFAULT_DISABLE_SECONDARY_DS_EXECD;

#define DEFAULT_DISABLE_AUTOMATIC_SESSIONS (false)
static bool disable_automatic_sessions = DEFAULT_DISABLE_AUTOMATIC_SESSIONS;

static bool prof_listener_thrd = false;
static bool prof_worker_thrd = false;
static bool prof_signal_thrd = false;
static bool prof_scheduler_thrd = false;
static bool prof_deliver_thrd = false;
static bool prof_tevent_thrd = false;
static bool prof_execd_thrd = false;
static u_long32 monitor_time = 0;
static bool enable_reschedule_kill = false;
static bool enable_reschedule_slave = false;
static bool old_reschedule_behavior = false;
static bool old_reschedule_behavior_array_job = false;

#ifdef LINUX
static bool enable_mtrace = false;
#endif

static long ptf_max_priority = -999;
static long ptf_min_priority = -999;
static int max_dynamic_event_clients = 1000;

static keep_active_t keep_active = KEEP_ACTIVE_FALSE;
static usage_collection_t usage_collection = USAGE_COLLECTION_DEFAULT;
static bool enable_mem_details = false;

static u_long32 script_timeout = 120;
static u_long32 systemd_timeout = SYSTEMD_TIMEOUT_DEFAULT;
static double memory_max_factor = MEMORY_MAX_FACTOR_DEFAULT;
static bool enable_addgrp_kill = false;
static u_long64 pdc_interval = sge_gmt32_to_gmt64(1);
static char s_descriptors[100];
static char h_descriptors[100];
static char s_maxproc[100];
static char h_maxproc[100];
static char s_memorylocked[100];
static char h_memorylocked[100];
static char s_locks[100];
static char h_locks[100];

/*
 * reporting params
 * when you add new params, make sure to set them to default values in
 * parsing code (merge_configuration)
 */
static bool do_accounting         = true;
static bool do_reporting          = false;
static bool do_monitoring         = false;
static bool do_joblog             = false;
static int reporting_flush_time   = 15;
static int accounting_flush_time  = -1;
static bool reporting_sync_write  = false;
static bool old_accounting = false;
static bool old_reporting = false;
static int sharelog_time          = 0;
static bool log_consumables       = false;
static std::vector<std::pair<std::string, std::string>> usage_patterns;
static std::vector<std::string> online_usage_vars;

// Binding specific parameters
static bool is_binding_enabled = true;
static bool do_implicit_binding = true;
static bool schedule_on_any_host = true;
static binding_mode_t binding_mode = BINDING_MODE_DEFAULT;
static ocs::BindingUnit::Unit default_binding_unit = ocs::BindingUnit::CCORE;
static std::string binding_filter = NONE_STR;

/* generally simulate all execd's */
static bool simulate_execds = false;

/* allow the simulation of jobs (job spooling and execution on execd side is disabled) */
static bool simulate_jobs = false;

/*
 * This value overrides the default scheduler timeout (10 minutes)
 * to allow graceful degradation on extremely busy systems with
 * tens of thousands or hundreds of thousands of pending jobs.
 */

static int scheduler_timeout = 0;

/**
 * This value specifies the minimum time for spooling the sharetree usage.
 * It is used and evaluated in the sge_follow module. The users and
 * projects are spooled, when the qmaster goes down.
 */
static int spool_time = STREESPOOLTIMEDEF;

// Maximum time in milliseconds to wait before update of secondary DS is enforced
#define DEFAULT_DS_DEVIATION (1000)
static int max_ds_deviation = DEFAULT_DS_DEVIATION;

/* upper bound for the ids an RSMAP may create implicitly from a bare amount,
   see MAX_RSMAP_IDS in qmaster_params. 0 switches the implicit ids off, which
   makes a bare amount an error again. */
#define DEFAULT_MAX_RSMAP_IDS (512)
#define LIMIT_MAX_RSMAP_IDS (1048576)
static int max_rsmap_ids = DEFAULT_MAX_RSMAP_IDS;

/*
 * Reserved usage flags
 *
 * In SGE, hosts which support DR (dynamic repriorization) default to using
 * actual usage so we initialize the reserved usage flags to false. In
 * SGE, hosts which do not support DR default to using reserved usage for
 * sharetree purposes and actual usage for accounting purposes. For Sge,
 * hosts will default to using actual usage for accounting purposes. Sge
 * does not support the sharetree flag so it doesn't matter.
 */

static bool acct_reserved_usage = false;
static bool sharetree_reserved_usage = false;

/*
 * Use primary group of qsub-host also for the job execution
 */
static bool use_qsub_gid = false;

/*
 * Job environment inheritance
 */
static bool set_lib_path = false;
/* This should match the default set in
 * shepherd/builtin_starter.c:inherit_env(). */
static bool inherit_env = true;
static bool enable_hwloc = true;
static bool enable_submit_lib_path = false;
static bool enable_submit_ld_preload = false;

#define GPERF_NAME_DEFAULT "gperf"
#define GPERF_THREADS_DEFAULT "none"
// static: libsgeobj is linked statically into the executables and into the shared libraries
// they load, an object with external linkage and a destructor would be destroyed once per module
static std::string gperf_name = GPERF_NAME_DEFAULT;
static std::string gperf_threads = GPERF_THREADS_DEFAULT;

/*
 * notify_kill_default and notify_susp_default
 *       0  -> use the signal type stored in notify_kill and notify_susp
 *       1  -> user default signale (USR1 for susp and usr2 for kill)
 *       2  -> do not send a signal
 *
 * notify_kill and notify_susp:
 *       !nullptr -> Name of the signale (later used in sys_string2signal)
 */
static int   notify_susp_type = 1;
static char* notify_susp = nullptr;
static int   notify_kill_type = 1;
static char* notify_kill = nullptr;

typedef struct {
  const char *name;              /* name of parameter */
  int local;               /* 0 | 1 -> local -> may be overidden by local conf */
  const char *value;             /* value of parameter */
  int isSet;               /* 0 | 1 -> is already set */
  char *envp;              /* pointer to environment variable */
} tConfEntry;

static void sge_set_defined_defaults(const char *cell_root, lList **lpCfg);
static void setConfFromCull(lList *lpCfg);
static tConfEntry *getConfEntry(const char *name, tConfEntry conf_entries[]);
static void clean_conf();

/*
 * This value is used to override the default value for time
 * in which the qmaster tries deleting jobs, after which it
 * stops deleting and deletes remaining jobs at a later time.
 */

static int max_job_deletion_time = 3;
static int jsv_timeout = 10;
static int jsv_threshold = 5000;

#define MAILER                    "/bin/mail"
#define PROLOG                    "none"
#define EPILOG                    "none"
#define SHELL_START_MODE          "posix_compliant"
#define LOGIN_SHELLS              "none"
#define MIN_UID                   "0"
#define MIN_GID                   "0"
#define MAX_UNHEARD               "0:2:30"
#define LOAD_LOG_TIME             "0:0:40"
#define STAT_LOG_TIME             "0:15:0"
#define LOGLEVEL                  "log_info"
#define ADMIN_USER                "none"
#define FINISHED_JOBS             "0"
#define RESCHEDULE_UNKNOWN        "0:0:0"
#define IGNORE_FQDN               "true"
#define MAX_AJ_INSTANCES          "2000"
#define MAX_AJ_TASKS              "75000"
#define MAX_U_JOBS                "0"
#define MAX_JOBS                  "0"
#define MAX_ADVANCE_RESERVATIONS  "0"
#define REPORTING_PARAMS          "accounting=true reporting=false flush_time=00:00:15 joblog=false sharelog=00:00:00"

/*
 * The order of this array defines the order in which the entries of a global or local
 * configuration are shown by qconf -sconf / qconf -mconf and written to the spool file.
 * Configurations entering the qmaster via qconf -aconf/-Aconf/-mconf/-Mconf are sorted
 * into this order by conf_sort_entries(), and the installer (PrintConf/PrintLocalConf
 * in the install modules) writes the initial configurations in the same order.
 * When a new configuration parameter is added, insert it into the group it belongs to
 * and add it to the installer at the same position.
 */
static tConfEntry conf_entries[] = {
 { "execd_spool_dir",            1, nullptr,                   1, nullptr},
 { "mailer",                     1, MAILER,                    1, nullptr},
 { "xterm",                      1, "/usr/bin/X11/xterm",      1, nullptr},
 { "load_sensor",                1, NONE_STR,                  1, nullptr},
 { "prolog",                     1, PROLOG,                    1, nullptr},
 { "epilog",                     1, EPILOG,                    1, nullptr},
 { "shell_start_mode",           1, SHELL_START_MODE,          1, nullptr},
 { "login_shells",               1, LOGIN_SHELLS,              1, nullptr},
 { "min_uid",                    0, MIN_UID,                   1, nullptr},
 { "min_gid",                    0, MIN_GID,                   1, nullptr},
 { "user_lists",                 0, NONE_STR,                  1, nullptr},
 { "xuser_lists",                0, NONE_STR,                  1, nullptr},
 { "projects",                   0, NONE_STR,                  1, nullptr},
 { "xprojects",                  0, NONE_STR,                  1, nullptr},
 { "enforce_project",            0, "false",                   1, nullptr},
 { "enforce_user",               0, "false",                   1, nullptr},
 { "load_report_time",           1, LOAD_LOG_TIME,             1, nullptr},
 { "max_unheard",                0, MAX_UNHEARD,               1, nullptr},
 { "reschedule_unknown",         1, RESCHEDULE_UNKNOWN,        1, nullptr},
 { "loglevel",                   0, LOGLEVEL,                  1, nullptr},
 { "administrator_mail",         0, NONE_STR,                  1, nullptr},
 { "mail_tag",                   0, NONE_STR,                  1, nullptr},
 { "set_token_cmd",              1, NONE_STR,                  1, nullptr},
 { "pag_cmd",                    1, NONE_STR,                  1, nullptr},
 { "token_extend_time",          1, "24:0:0",                  1, nullptr},
 { "shepherd_cmd",               1, NONE_STR,                  1, nullptr},
 { "qmaster_params",             0, NONE_STR,                  1, nullptr},
 { "execd_params",               1, NONE_STR,                  1, nullptr},
 { "reporting_params",           1, REPORTING_PARAMS,          1, nullptr},
 { "binding_params",             0, BINDING_PARAMS_DEFAULT,    1, nullptr},
 { "gdi_request_limits",         0, NONE_STR,                  1, nullptr},
 { "jsv_url",                    0, NONE_STR,                  1, nullptr},
 { "jsv_allowed_mod",            0, NONE_STR,                  1, nullptr},
 { "jsv_params",                 0, NONE_STR,                  1, nullptr},
 { "gid_range",                  1, NONE_STR,                  1, nullptr},
 { "finished_jobs",              0, FINISHED_JOBS,             1, nullptr},
 { "qlogin_daemon",              1, NONE_STR,                  1, nullptr},
 { "qlogin_command",             1, NONE_STR,                  1, nullptr},
 { "rlogin_daemon",              1, NONE_STR,                  1, nullptr},
 { "rlogin_command",             1, NONE_STR,                  1, nullptr},
 { "rsh_daemon",                 1, NONE_STR,                  1, nullptr},
 { "rsh_command",                1, NONE_STR,                  1, nullptr},
 { "port_range",                 0, NONE_STR,                  1, nullptr},
 { "max_aj_instances",           0, MAX_AJ_INSTANCES,          1, nullptr},
 { "max_aj_tasks",               0, MAX_AJ_TASKS,              1, nullptr},
 { "max_u_jobs",                 0, MAX_U_JOBS,                1, nullptr},
 { "max_jobs",                   0, MAX_JOBS,                  1, nullptr},
 { "max_advance_reservations",   0, MAX_ADVANCE_RESERVATIONS,  1, nullptr},
 { "auto_user_oticket",          0, "0",                       1, nullptr},
 { "auto_user_fshare",           0, "0",                       1, nullptr},
 { "auto_user_default_project",  0, NONE_STR,                  1, nullptr},
 { "auto_user_delete_time",      0, "0",                       1, nullptr},
 { "delegated_file_staging",     0, "false",                   1, nullptr},
 { "libjvm_path",                1, "",                        1, nullptr},
 { "additional_jvm_args",        1, "",                        1, nullptr},
 { "topology_file",              1, NONE_STR,                  1, nullptr},
 { nullptr,                      0, nullptr,                   0, nullptr}
};

/**
 * \brief Initialize config list with compiled in values.
 *
 * \details
 * This function sets the spool directories from the cell and initializes
 * the configuration list with compiled in values.
 *
 * \param cell_root The root directory of the cell.
 * \param lpCfg Pointer to the configuration list.
 */
static void sge_set_defined_defaults(const char *cell_root, lList **lpCfg)
{
   int i = 0;
   lListElem *ep = nullptr;
   tConfEntry *pConf = nullptr;

   DENTER(BASIS_LAYER);

   pConf = getConfEntry("execd_spool_dir", conf_entries);
   if ( pConf->value == nullptr ) {
      size_t size = strlen(cell_root) + strlen(SPOOL_DIR) + 2;
      auto new_value = (char *)sge_malloc(size * sizeof(char));
      snprintf(new_value, size, "%s/%s", cell_root, SPOOL_DIR);
      pConf->value = new_value;
   }

   lFreeList(lpCfg);

   while (conf_entries[i].name) {

      ep = lAddElemStr(lpCfg, CF_name, conf_entries[i].name, CF_Type);
      lSetString(ep, CF_value, conf_entries[i].value);
      lSetUlong(ep, CF_local, conf_entries[i].local);

      i++;
   }

   DRETURN_VOID;
}

/**
 * Sorts the entries of a global or local configuration into the order of the conf_entries
 * array. This is the order in which a configuration is shown by qconf -sconf and written
 * to the spool file. Configurations entering the qmaster via qconf -aconf/-Aconf/-mconf/
 * -Mconf carry their entries in whatever order the client sent them, so they are sorted
 * here before they are stored.
 *
 * Entries which are not known in the conf_entries array are kept and appended at the end,
 * in the order in which they came in. They have no effect (merge_configuration() ignores
 * them), but dropping them here would hide a typo from the administrator.
 */
void
conf_sort_entries(lListElem *conf) {
   DENTER(BASIS_LAYER);

   lList *entries = lGetListRW(conf, CONF_entries);
   if (entries == nullptr) {
      DRETURN_VOID;
   }

   lList *sorted = lCreateList(lGetListName(entries), CF_Type);
   for (int i = 0; conf_entries[i].name != nullptr; i++) {
      lListElem *ep;

      // a well formed configuration holds every name at most once, but a hand written
      // one might repeat a name - keep all occurrences, next to each other
      while ((ep = lGetElemCaseStrRW(entries, CF_name, conf_entries[i].name)) != nullptr) {
         lAppendElem(sorted, lDechainElem(entries, ep));
      }
   }

   lListElem *ep;
   while ((ep = lFirstRW(entries)) != nullptr) {
      lAppendElem(sorted, lDechainElem(entries, ep));
   }

   lSetList(conf, CONF_entries, sorted);

   DRETURN_VOID;
}

/**
 * \brief Seeks for a config attribute "name", frees old value (if string) from *cpp and writes new value into *cpp.
 *
 * \details
 * This function searches for a configuration attribute by its name, frees the old value if it is a string,
 * and writes the new value into the provided pointer. Logging is done to a file.
 *
 * \param lp_cfg The configuration list.
 * \param name The name of the configuration attribute.
 * \param cpp Pointer to the old value to be replaced.
 * \param val Pointer to the new value to be set.
 * \param type The type of the value.
 */
static void
chg_conf_val(lList *lp_cfg, const char *name, char **cpp, u_long32 *val, int type) {
   const lListElem *ep;
   const char *s;

   if ((ep = lGetElemStr(lp_cfg, CF_name, name))) {
      s = lGetString(ep, CF_value);
#if 0
      if (s) {
         int old_verbose = log_state_get_log_verbose();

         /* prevent logging function from writing to stderr
          * but log into log file
          */
         log_state_set_log_verbose(0);
         INFO(MSG_CONF_USING_SS, s, name);
         log_state_set_log_verbose(old_verbose);
      }
#endif
      if (cpp)
         *cpp = sge_strdup(*cpp, s);
      else
         parse_ulong_val(nullptr, val, type, s, nullptr, 0);
   }
}

/**
 * \brief set the master configuration from cull
 *
 * \details
 * This function sets the master configuration from cull.
 *
 * \param lpCfg The configuration list.
 *
 * \note
 * MT-NOTE: setConfFromCull() is not MT safe, caller needs LOCK_MASTER_CONF as write lock.
 */
static void
setConfFromCull(lList *lpCfg) {
   const lListElem *ep;

   DENTER(BASIS_LAYER);

   /* get following logging entries logged if log_info is selected */
   chg_conf_val(lpCfg, "loglevel", nullptr, &Master_Config.loglevel, TYPE_LOG);
   log_state_set_log_level(Master_Config.loglevel);

   chg_conf_val(lpCfg, "execd_spool_dir", &Master_Config.execd_spool_dir, nullptr, 0);
   chg_conf_val(lpCfg, "mailer", &Master_Config.mailer, nullptr, 0);
   chg_conf_val(lpCfg, "xterm", &Master_Config.xterm, nullptr, 0);
   chg_conf_val(lpCfg, "load_sensor", &Master_Config.load_sensor, nullptr, 0);
   chg_conf_val(lpCfg, "prolog", &Master_Config.prolog, nullptr, 0);
   chg_conf_val(lpCfg, "epilog", &Master_Config.epilog, nullptr, 0);
   chg_conf_val(lpCfg, "shell_start_mode", &Master_Config.shell_start_mode, nullptr, 0);
   chg_conf_val(lpCfg, "login_shells", &Master_Config.login_shells, nullptr, 0);
   chg_conf_val(lpCfg, "min_uid", nullptr, &Master_Config.min_uid, TYPE_INT);
   chg_conf_val(lpCfg, "min_gid", nullptr, &Master_Config.min_gid, TYPE_INT);
   chg_conf_val(lpCfg, "gid_range", &Master_Config.gid_range, nullptr, 0);
   chg_conf_val(lpCfg, "port_range", &Master_Config.port_range, nullptr, 0);

   if ((ep = lGetElemStr(lpCfg, CF_name, "user_lists"))) {
      lList *lp = nullptr;
      if (!lString2ListNone(lGetString(ep, CF_value), &lp, US_Type, US_name, " \t,")) {
         lFreeList(&(Master_Config.user_lists));
         Master_Config.user_lists = lp;
      }
   }

   if ((ep = lGetElemStr(lpCfg, CF_name, "xuser_lists"))) {
      lList *lp = nullptr;
      if (!lString2ListNone(lGetString(ep, CF_value), &lp, US_Type, US_name, " \t,")) {
         lFreeList(&(Master_Config.xuser_lists));
         Master_Config.xuser_lists = lp;
      }
   }

   if ((ep = lGetElemStr(lpCfg, CF_name, "projects"))) {
      lList *lp = nullptr;
      if (!lString2ListNone(lGetString(ep, CF_value), &lp, PR_Type, PR_name, " \t,")) {
         lFreeList(&(Master_Config.projects));
         Master_Config.projects = lp;
      }
   }

   if ((ep = lGetElemStr(lpCfg, CF_name, "xprojects"))) {
      lList *lp = nullptr;
      if (!lString2ListNone(lGetString(ep, CF_value), &lp, PR_Type, PR_name, " \t,")) {
         lFreeList(&(Master_Config.xprojects));
         Master_Config.xprojects = lp;
      }
   }

   chg_conf_val(lpCfg, "load_report_time", nullptr, &Master_Config.load_report_time, TYPE_TIM);
   chg_conf_val(lpCfg, "enforce_project", &Master_Config.enforce_project, nullptr, 0);
   chg_conf_val(lpCfg, "enforce_user", &Master_Config.enforce_user, nullptr, 0);
   chg_conf_val(lpCfg, "max_unheard", nullptr, &Master_Config.max_unheard, TYPE_TIM);
   chg_conf_val(lpCfg, "administrator_mail", &Master_Config.administrator_mail, nullptr, 0);
   chg_conf_val(lpCfg, "mail_tag", &Master_Config.mail_tag, nullptr, 0);
   chg_conf_val(lpCfg, "set_token_cmd", &Master_Config.set_token_cmd, nullptr, 0);
   chg_conf_val(lpCfg, "pag_cmd", &Master_Config.pag_cmd, nullptr, 0);
   chg_conf_val(lpCfg, "token_extend_time", nullptr, &Master_Config.token_extend_time, TYPE_TIM);
   chg_conf_val(lpCfg, "shepherd_cmd", &Master_Config.shepherd_cmd, nullptr, 0);
   chg_conf_val(lpCfg, "qmaster_params", &Master_Config.qmaster_params, nullptr, 0);
   chg_conf_val(lpCfg, "execd_params",  &Master_Config.execd_params, nullptr, 0);
   chg_conf_val(lpCfg, "reporting_params",  &Master_Config.reporting_params, nullptr, 0);
   chg_conf_val(lpCfg, "binding_params",  &Master_Config.binding_params, nullptr, 0);
   chg_conf_val(lpCfg, "jsv_params",  &Master_Config.jsv_params, nullptr, 0);
   chg_conf_val(lpCfg, "finished_jobs", nullptr, &Master_Config.zombie_jobs, TYPE_INT);
   chg_conf_val(lpCfg, "qlogin_daemon", &Master_Config.qlogin_daemon, nullptr, 0);
   chg_conf_val(lpCfg, "qlogin_command", &Master_Config.qlogin_command, nullptr, 0);
   chg_conf_val(lpCfg, "rsh_daemon", &Master_Config.rsh_daemon, nullptr, 0);
   chg_conf_val(lpCfg, "rsh_command", &Master_Config.rsh_command, nullptr, 0);
   chg_conf_val(lpCfg, "jsv_url", &Master_Config.jsv_url, nullptr, 0);
   chg_conf_val(lpCfg, "jsv_allowed_mod", &Master_Config.jsv_allowed_mod, nullptr, 0);
   chg_conf_val(lpCfg, "gdi_request_limits", &Master_Config.gdi_request_limits, nullptr, 0);
   chg_conf_val(lpCfg, "rlogin_daemon", &Master_Config.rlogin_daemon, nullptr, 0);
   chg_conf_val(lpCfg, "rlogin_command", &Master_Config.rlogin_command, nullptr, 0);

   chg_conf_val(lpCfg, "reschedule_unknown", nullptr, &Master_Config.reschedule_unknown, TYPE_TIM);

   chg_conf_val(lpCfg, "max_aj_instances", nullptr, &Master_Config.max_aj_instances, TYPE_INT);
   chg_conf_val(lpCfg, "max_aj_tasks", nullptr, &Master_Config.max_aj_tasks, TYPE_INT);
   chg_conf_val(lpCfg, "max_u_jobs", nullptr, &Master_Config.max_u_jobs, TYPE_INT);
   chg_conf_val(lpCfg, "max_jobs", nullptr, &Master_Config.max_jobs, TYPE_INT);
   chg_conf_val(lpCfg, "max_advance_reservations", nullptr, &Master_Config.max_advance_reservations, TYPE_INT);
   chg_conf_val(lpCfg, "auto_user_oticket", nullptr, &Master_Config.auto_user_oticket, TYPE_INT);
   chg_conf_val(lpCfg, "auto_user_fshare", nullptr, &Master_Config.auto_user_fshare, TYPE_INT);
   chg_conf_val(lpCfg, "auto_user_default_project", &Master_Config.auto_user_default_project, nullptr, 0);
   chg_conf_val(lpCfg, "auto_user_delete_time", nullptr, &Master_Config.auto_user_delete_time, TYPE_TIM);
   chg_conf_val(lpCfg, "delegated_file_staging", &Master_Config.delegated_file_staging, nullptr, 0);
   chg_conf_val(lpCfg, "libjvm_path", &Master_Config.libjvm_path, nullptr, 0);
   chg_conf_val(lpCfg, "additional_jvm_args", &Master_Config.additional_jvm_args, nullptr, 0);
   chg_conf_val(lpCfg, "topology_file", &Master_Config.topology_file, nullptr, 0);
   DRETURN_VOID;
}

/**
 * \brief getConfEntry
 *
 * \details
 * Return a pointer to the config element "name".
 *
 * \param name The name of the configuration element.
 * \param conf The array of configuration entries.
 *
 * \return A pointer to the configuration entry.
 */
static tConfEntry *
getConfEntry(const char *name, tConfEntry conf[]) {
   DENTER(BASIS_LAYER);
   for (int i = 0; conf[i].name; i++) {
      if (!strcasecmp(conf[i].name, name)) {
         DRETURN(&conf[i]);
      }
   }
   DRETURN(nullptr);
}

/**
 * @brief Match a `KEY=value` token of qmaster_params or execd_params against one key
 *
 * The key matches case-insensitively and only as a whole word: it must be followed by `=` or by the end of the
 * token, so a longer key with the same prefix does not match (CS-3408). The key on its own counts as the key with
 * an empty value.
 *
 * @param token the parameter token, NUL-terminated
 * @param key the key to look for
 * @return the value after the `=`, an empty string for the bare key, nullptr if the token sets another parameter
 */
static const char *
match_param_key(const char *const token, const std::string_view key) {
   if (strncasecmp(token, key.data(), key.size()) != 0) {
      return nullptr;
   }
   const char *const end = token + key.size();
   if (*end == '=') {
      return end + 1;
   }
   return *end == '\0' ? end : nullptr;
}

/**
 * \brief merge global and local configuration
 *
 * \details
 * Merge global and local configuration and set lpp list and
 * set conf struct from lpp.
 *
 * \param global Global configuration.
 * \param local Local configuration.
 * \param lpp Target configuration.
 *
 * \return 0 on success, -2 if no global configuration.
 *
 * \note
 * MT-NOTE: merge_configuration() is MT safe.
 */
int merge_configuration(lList **answer_list, u_long32 progid, const char *cell_root, const lListElem *global, const lListElem *local, lList **lpp) {
   const lList *cl;
   const lListElem *elem;
   lListElem *ep2;
   lList *mlist = nullptr;

   DENTER(BASIS_LAYER);
   if (lpp == nullptr) {
      lpp = &mlist;
   }
   sge_set_defined_defaults(cell_root, lpp);

   /* Merge global configuration */
   /*
   ** the error global == nullptr is not ignored
   ** handled later
   */
   if (global) {
      cl = lGetList(global, CONF_entries);
      for_each_ep(elem, cl) {
         ep2 = lGetElemCaseStrRW(*lpp, CF_name, lGetString(elem, CF_name));
         if (ep2) {
            lSetString(ep2, CF_value, lGetString(elem, CF_value));
         }
      }
   }


   /* Merge in local configuration */
   if (local) {
      cl = lGetList(local, CONF_entries);
      for_each_ep(elem, cl) {
         ep2 = lGetElemCaseStrRW(*lpp, CF_name, lGetString(elem, CF_name));
         if (ep2 && lGetUlong(ep2, CF_local)) {
            lSetString(ep2, CF_value, lGetString(elem, CF_value));
         }
      }
   }

   SGE_LOCK(LOCK_MASTER_CONF, LOCK_WRITE);
   clean_conf();
   setConfFromCull(*lpp);
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_WRITE);

   /* put contents of qmaster_params and execd_params
      into some convenient global variables */
   {
      struct saved_vars_s *conf_context = nullptr;
      const char *s;
      char* qmaster_params = mconf_get_qmaster_params();
      char* execd_params = mconf_get_execd_params();
      char* reporting_params = mconf_get_reporting_params();
      char* binding_params = mconf_get_binding_params();
      char* jsv_params = mconf_get_jsv_params();
      u_long32 load_report_time = mconf_get_load_report_time();
#ifdef LINUX
      bool mtrace_before = enable_mtrace;
#endif

      SGE_LOCK(LOCK_MASTER_CONF, LOCK_WRITE);
      forbid_reschedule = false;
      forbid_apperror = false;
      enable_forced_qdel = false;
      enable_sup_grp_eval = false;
      enable_enforce_master_limit = false;
      enable_test_sleep_after_request = false;
      test_mirror_callback_error = 0;
      enable_forced_qdel_if_unknown = false;
      notify_execds_on_conf_change = true;
      allow_any_submithosts = false;
      auto_add_hosts.clear();
      auto_remove_hosts_after = 0;
      ignore_ngroups_max_limit = false;
      enable_systemd = true;
      do_credentials = true;
      do_authentication = true;
      is_monitor_message = true;
      spool_time = STREESPOOLTIMEDEF;
      max_ds_deviation = DEFAULT_DS_DEVIATION;
      use_qidle = false;
      disable_reschedule = false;
      disable_secondary_ds = false;
      disable_secondary_ds_reader = DEFAULT_DISABLE_SECONDARY_DS_READER;
      disable_secondary_ds_execd = DEFAULT_DISABLE_SECONDARY_DS_EXECD;
      disable_automatic_sessions = DEFAULT_DISABLE_AUTOMATIC_SESSIONS;
      simulate_execds = false;
      simulate_jobs = false;
      prof_listener_thrd = false;
      prof_worker_thrd = false;
      prof_signal_thrd = false;
      prof_scheduler_thrd = false;
      prof_deliver_thrd = false;
      prof_tevent_thrd = false;
      monitor_time = 0;
      scheduler_timeout = 0;
      max_dynamic_event_clients = 1000;
      max_rsmap_ids = DEFAULT_MAX_RSMAP_IDS;
      max_job_deletion_time = 3;
      enable_reschedule_kill = false;
      enable_reschedule_slave = false;
      old_reschedule_behavior = false;
      old_reschedule_behavior_array_job = false;
      jsv_threshold = 5000;
      jsv_timeout= 10;
      enable_submit_lib_path = false;
      enable_submit_ld_preload = false;
      gperf_name = GPERF_NAME_DEFAULT;
      gperf_threads = GPERF_THREADS_DEFAULT;

      for (s=sge_strtok_r(qmaster_params, PARAMS_DELIMITER, &conf_context); s; s=sge_strtok_r(nullptr, PARAMS_DELIMITER, &conf_context)) {
         if (parse_bool_param(s, "FORBID_RESCHEDULE", &forbid_reschedule)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_SIGNAL", &prof_signal_thrd)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_SCHEDULER", &prof_scheduler_thrd)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_LISTENER", &prof_listener_thrd)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_WORKER", &prof_worker_thrd)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_DELIVER", &prof_deliver_thrd)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_TEVENT", &prof_tevent_thrd)) {
            continue;
         }
         if (parse_int_param(s, "STREE_SPOOL_INTERVAL", &spool_time, TYPE_TIM)) {
            if (spool_time <= 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "STREE_SPOOL_INTERVAL",
                                       STREESPOOLTIMEDEF);
               spool_time = STREESPOOLTIMEDEF;
            }
            continue;
         }
         if (parse_bool_param(s, "FORBID_APPERROR", &forbid_apperror)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_FORCED_QDEL", &enable_forced_qdel)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_SUP_GRP_EVAL", &enable_sup_grp_eval)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_ENFORCE_MASTER_LIMIT", &enable_enforce_master_limit)) {
            continue;
         }
         if (parse_bool_param(s, "__TEST_SLEEP_AFTER_REQUEST", &enable_test_sleep_after_request)) {
            continue;
         }
         if (parse_int_param(s, "__TEST_MIRROR_CALLBACK_ERROR", &test_mirror_callback_error,
                             TYPE_INT)) {
            if (test_mirror_callback_error < 0) {
               test_mirror_callback_error = 0;
            }
            continue;
         }
         if (parse_bool_param(s, "ENABLE_FORCED_QDEL_IF_UNKNOWN", &enable_forced_qdel_if_unknown)) {
            continue;
         }
         if (parse_bool_param(s, "NOTIFY_EXECDS_ON_CONF_CHANGE", &notify_execds_on_conf_change)) {
            continue;
         }
         if (parse_bool_param(s, "ALLOW_ANY_SUBMITHOSTS", &allow_any_submithosts)) {
            continue;
         }
         if (parse_string_param(s, "AUTO_ADD_HOSTS", auto_add_hosts)) {
            // the rules are verified when the configuration is modified, see check_config()
            continue;
         }
         if (parse_time_param(s, "AUTO_REMOVE_HOSTS_AFTER", &auto_remove_hosts_after)) {
            // the time is verified when the configuration is modified, see check_config()
            continue;
         }
#ifdef LINUX
         if (parse_bool_param(s, "ENABLE_MTRACE", &enable_mtrace)) {
            continue;
         }
#endif
         if (parse_time_param(s, "MONITOR_TIME", &monitor_time)) {
            continue;
         }
         if (const char *const value = match_param_key(s, "MAX_DYN_EC"); value != nullptr) {
            max_dynamic_event_clients = atoi(value);
            continue;
         }
         if (parse_bool_param(s, "NO_SECURITY", &do_credentials)) {
            /* reversed logic */
            do_credentials = do_credentials ? false : true;
            continue;
         }
         if (parse_bool_param(s, "NO_AUTHENTICATION", &do_authentication)) {
            /* reversed logic */
            do_authentication = do_authentication ? false : true;
            continue;
         }
         if (parse_bool_param(s, "DISABLE_AUTO_RESCHEDULING", &disable_reschedule)) {
            continue;
         }
         if (parse_bool_param(s, "DISABLE_SECONDARY_DS", &disable_secondary_ds)) {
            continue;
         }
         if (parse_bool_param(s, "DISABLE_SECONDARY_DS_READER", &disable_secondary_ds_reader)) {
            continue;
         }
         if (parse_bool_param(s, "DISABLE_SECONDARY_DS_EXECD", &disable_secondary_ds_execd)) {
            continue;
         }
         if (parse_bool_param(s, "DISABLE_AUTOMATIC_SESSIONS", &disable_automatic_sessions)) {
            continue;
         }
         if (parse_int_param(s, "MAX_DS_DEVIATION", &max_ds_deviation, TYPE_TIM)) {
            if (max_ds_deviation < 0 || max_ds_deviation > 5000) {
               max_ds_deviation = DEFAULT_DS_DEVIATION;
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "MAX_DS_DEVIATION", DEFAULT_DS_DEVIATION);
            }
            continue;
         }
         if (parse_int_param(s, "MAX_RSMAP_IDS", &max_rsmap_ids, TYPE_INT)) {
            if (max_rsmap_ids < 0 || max_rsmap_ids > LIMIT_MAX_RSMAP_IDS) {
               max_rsmap_ids = DEFAULT_MAX_RSMAP_IDS;
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "MAX_RSMAP_IDS",
                                       DEFAULT_MAX_RSMAP_IDS);
            }
            continue;
         }
         if (parse_bool_param(s, "LOG_MONITOR_MESSAGE", &is_monitor_message)) {
            continue;
         }
         if (parse_bool_param(s, "SIMULATE_EXECDS", &simulate_execds)) {
            continue;
         }
         if (const char *const value = match_param_key(s, "SCHEDULER_TIMEOUT"); value != nullptr) {
            scheduler_timeout = atoi(value);
            continue;
         }
         if (parse_int_param(s, "max_job_deletion_time", &max_job_deletion_time, TYPE_TIM)) {
            if (max_job_deletion_time <= 0 || max_job_deletion_time > 5) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "max_job_deletion_time",
                                       3);
               max_job_deletion_time = 3;
            }
            continue;
         }
         if (parse_bool_param(s, "ENABLE_RESCHEDULE_KILL", &enable_reschedule_kill)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_RESCHEDULE_SLAVE", &enable_reschedule_slave)) {
            continue;
         }

         // if enabled does not change submit time when a job is rescheduled
         if (parse_bool_param(s, "OLD_RESCHEDULE_BEHAVIOR", &old_reschedule_behavior)) {
            continue;
         }

         // if enabled does not change submit time when a job array task is rescheduled
         if (parse_bool_param(s, "OLD_RESCHEDULE_BEHAVIOR_ARRAY_JOB", &old_reschedule_behavior_array_job)) {
            continue;
         }

         if (parse_int_param(s, "jsv_threshold", &jsv_threshold, TYPE_TIM)) {
            if (jsv_threshold < 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "jsv_threshold",
                                       5000);
               jsv_threshold = 5000;
            }
            continue;
         }
         if (parse_int_param(s, "jsv_timeout", &jsv_timeout, TYPE_TIM)) {
            if (jsv_timeout <= 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "jsv_timeout",
                                       10);
               jsv_timeout = 10;
            }
            continue;
         }
         // CS-2764: ENABLE_SUBMIT_LIB_PATH and ENABLE_SUBMIT_LD_PRELOAD have no effect any
         // more. The loader and interpreter variables of a submission reach the job, which
         // runs as its owner, and the shepherd drops them for the administrative procedures
         // which run as another user. Both are still parsed so that a configuration which
         // carries them is accepted.
         if (parse_bool_param(s, "ENABLE_SUBMIT_LIB_PATH", &enable_submit_lib_path)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_SUBMIT_LD_PRELOAD", &enable_submit_ld_preload)) {
            continue;
         }
         if (parse_string_param(s, "GPERF_NAME", gperf_name)) {
            continue;
         }
         if (parse_string_param(s, "GPERF_THREADS", gperf_threads)) {
            continue;
         }
      }
      SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_WRITE);
      sge_free_saved_vars(conf_context);
      conf_context = nullptr;

#ifdef LINUX
      /* enable/disable GNU malloc library facility for recording of all
         memory allocation/deallocation
         requires MALLOC_TRACE in environment (see mtrace(3) under Linux) */
      if (enable_mtrace != mtrace_before) {
         if (enable_mtrace) {
            DPRINTF("ENABLE_MTRACE=true ---> mtrace()\n");
            mtrace();
         } else {
            DPRINTF("ENABLE_MTRACE=false ---> muntrace()\n");
            muntrace();
         }
      }
#endif

      conf_update_thread_profiling(nullptr);

      /* always initialize to defaults before we check execd_params */
      SGE_LOCK(LOCK_MASTER_CONF, LOCK_WRITE);
#ifdef COMPILE_DC
      acct_reserved_usage = false;
      sharetree_reserved_usage = false;
#else
      acct_reserved_usage = false;
      sharetree_reserved_usage = true;
#endif
      notify_kill_type = 1;
      notify_susp_type = 1;
      ptf_max_priority = -999;
      ptf_min_priority = -999;
      keep_active = KEEP_ACTIVE_FALSE;
      usage_collection = USAGE_COLLECTION_DEFAULT;
      pdc_interval = sge_gmt32_to_gmt64(1);
      enable_mem_details = false;
      script_timeout = 120;
      systemd_timeout = SYSTEMD_TIMEOUT_DEFAULT;
      memory_max_factor = MEMORY_MAX_FACTOR_DEFAULT;
      enable_addgrp_kill = false;
      use_qsub_gid = false;
      prof_execd_thrd = false;
      inherit_env = true;
      enable_hwloc = true;
      set_lib_path = false;
      do_accounting = true;
      do_reporting = false;
      do_monitoring = false;
      do_joblog = false;
      reporting_flush_time = 15;
      accounting_flush_time = -1;
      reporting_sync_write = false;
      old_accounting = false;
      old_reporting = false;
      sharelog_time = 0;
      log_consumables = false;
      usage_patterns.clear();
      online_usage_vars.clear();
      enable_addgrp_kill = false;
      strcpy(s_descriptors, "UNDEFINED");
      strcpy(h_descriptors, "UNDEFINED");
      strcpy(s_maxproc, "UNDEFINED");
      strcpy(h_maxproc, "UNDEFINED");
      strcpy(s_memorylocked, "UNDEFINED");
      strcpy(h_memorylocked, "UNDEFINED");
      strcpy(s_locks, "UNDEFINED");
      strcpy(h_locks, "UNDEFINED");

      for (s=sge_strtok_r(execd_params, PARAMS_DELIMITER, &conf_context); s; s=sge_strtok_r(nullptr, PARAMS_DELIMITER, &conf_context)) {
         if (parse_bool_param(s, "USE_QIDLE", &use_qidle)) {
            continue;
         }
         if (progid == EXECD) {
            if (parse_bool_param(s, "NO_SECURITY", &do_credentials)) {
               /* reversed logic */
               do_credentials = do_credentials ? false : true;
               continue;
            }
            if (parse_bool_param(s, "NO_AUTHENTICATION", &do_authentication)) {
               /* reversed logic */
               do_authentication = do_authentication ? false : true;
               continue;
            }
            if (parse_bool_param(s, "DO_AUTHENTICATION", &do_authentication)) {
               continue;
            }
         }
         {
            if (const char *const keep_active_value = match_param_key(s, "KEEP_ACTIVE");
                keep_active_value != nullptr) {
               if (strncasecmp(keep_active_value, "ERROR", sizeof("ERROR")-1) == 0) {
                  keep_active = KEEP_ACTIVE_ERROR;
               } else if (strncasecmp(keep_active_value, TRUE_STR, sizeof(TRUE_STR)-1) == 0) {
                  keep_active = KEEP_ACTIVE_TRUE;
               } else {
                  keep_active = KEEP_ACTIVE_FALSE;
               }
               continue;
            }
         }
         {
            if (const char *const usage_collection_str = match_param_key(s, "USAGE_COLLECTION");
                usage_collection_str != nullptr) {
               if (strncasecmp(usage_collection_str, TRUE_STR, sizeof(TRUE_STR)-1) == 0) {
                  usage_collection = USAGE_COLLECTION_DEFAULT;
               } else if (strncasecmp(usage_collection_str, "PDC", sizeof("PDC")-1) == 0) {
                  usage_collection = USAGE_COLLECTION_PDC;
               } else if (strncasecmp(usage_collection_str, "HYBRID", sizeof("HYBRID")-1) == 0) {
                  usage_collection = USAGE_COLLECTION_HYBRID;
               } else {
                  usage_collection = USAGE_COLLECTION_NONE;
               }
               continue;
            }
         }
#if defined(WITH_EXTENSIONS)
         if (parse_bool_param(s, "ENABLE_MEM_DETAILS", &enable_mem_details)) {
            continue;
         }
#endif
         if (parse_time_param(s, "SCRIPT_TIMEOUT", &script_timeout)) {
            continue;
         }
         if (parse_time_param(s, "SYSTEMD_TIMEOUT", &systemd_timeout)) {
            // A value which cannot be parsed arrives here as zero, and so does an explicit zero.
            // Neither is a timeout anyone could want: it would leave the main loop waiting on
            // libsystemd's own 25 seconds per call.
            if (systemd_timeout == 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "execd_params", "SYSTEMD_TIMEOUT",
                                       SYSTEMD_TIMEOUT_DEFAULT);
               systemd_timeout = SYSTEMD_TIMEOUT_DEFAULT;
            }
            continue;
         }
         if (strncasecmp(s, "MEMORY_MAX_FACTOR=", sizeof("MEMORY_MAX_FACTOR=") - 1) == 0) {
            // 0 (no MemoryMax / MemoryHigh on the job scope), or a factor of at least 1: below 1
            // the kernel would kill a job before it reaches its limit
            const char *value = &s[sizeof("MEMORY_MAX_FACTOR=") - 1];
            char *end = nullptr;
            double factor = strtod(value, &end);
            if (end == value || *end != '\0' || !std::isfinite(factor) ||
                (factor != 0.0 && factor < 1.0)) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "execd_params",
                                       "MEMORY_MAX_FACTOR",
                                       static_cast<int>(MEMORY_MAX_FACTOR_DEFAULT));
               factor = MEMORY_MAX_FACTOR_DEFAULT;
            }
            memory_max_factor = factor;
            continue;
         }
         if (parse_bool_param(s, "SIMULATE_JOBS", &simulate_jobs)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_ADDGRP_KILL", &enable_addgrp_kill)) {
            continue;
         }
         if (parse_bool_param(s, "ACCT_RESERVED_USAGE", &acct_reserved_usage)) {
            continue;
         }
         if (parse_bool_param(s, "SHARETREE_RESERVED_USAGE", &sharetree_reserved_usage)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_EXECD", &prof_execd_thrd)) {
            continue;
         }
         if (!strncasecmp(s, "NOTIFY_KILL", sizeof("NOTIFY_KILL")-1)) {
            if (!strcasecmp(s, "NOTIFY_KILL=default")) {
               notify_kill_type = 1;
            } else if (!strcasecmp(s, "NOTIFY_KILL=none")) {
               notify_kill_type = 2;
            } else if (!strncasecmp(s, "NOTIFY_KILL=", sizeof("NOTIFY_KILL=")-1)){
               notify_kill_type = 0;
               if (notify_kill) {
                  sge_free(&notify_kill);
               }
               notify_kill = sge_strdup(nullptr, &(s[sizeof("NOTIFY_KILL")]));
            }
            continue;
         }
         if (!strncasecmp(s, "NOTIFY_SUSP", sizeof("NOTIFY_SUSP")-1)) {
            if (!strcasecmp(s, "NOTIFY_SUSP=default")) {
               notify_susp_type = 1;
            } else if (!strcasecmp(s, "NOTIFY_SUSP=none")) {
               notify_susp_type = 2;
            } else if (!strncasecmp(s, "NOTIFY_SUSP=", sizeof("NOTIFY_SUSP=")-1)){
               notify_susp_type = 0;
               if (notify_susp) {
                  sge_free(&notify_susp);
               }
               notify_susp = sge_strdup(nullptr, &(s[sizeof("NOTIFY_SUSP")]));
            }
            continue;
         }
         if (parse_bool_param(s, "USE_QSUB_GID", &use_qsub_gid)) {
            continue;
         }
         if (const char *const value = match_param_key(s, "PTF_MAX_PRIORITY"); value != nullptr) {
            ptf_max_priority = atoi(value);
            continue;
         }
         if (const char *const value = match_param_key(s, "PTF_MIN_PRIORITY"); value != nullptr) {
            ptf_min_priority = atoi(value);
            continue;
         }
         if (parse_bool_param(s, "SET_LIB_PATH", &set_lib_path)) {
            continue;
         }
         if (parse_bool_param(s, "INHERIT_ENV", &inherit_env)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_HWLOC", &enable_hwloc)) {
            continue;
         }
         if (!strncasecmp(s, "PDC_INTERVAL", sizeof("PDC_INTERVAL")-1)) {
            u_long32 tmp_pdc_interval;

            if (!strcasecmp(s, "PDC_INTERVAL=NEVER")) {
               pdc_interval = PDC_DISABLED;
            } else if (!strcasecmp(s, "PDC_INTERVAL=PER_LOAD_REPORT")) {
               pdc_interval = sge_gmt32_to_gmt64(load_report_time);
            } else if (parse_time_param(s, "PDC_INTERVAL", &tmp_pdc_interval)) {
               pdc_interval = sge_gmt32_to_gmt64(tmp_pdc_interval);
            } else {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "execd_params", "PDC_INTERVAL", 1);
               pdc_interval = sge_gmt32_to_gmt64(1);
            }
            continue;
         }
         if (const char *const value = match_param_key(s, "S_DESCRIPTORS"); value != nullptr) {
            sge_strlcpy(s_descriptors, value, sizeof(s_descriptors));
            continue;
         }
         if (const char *const value = match_param_key(s, "H_DESCRIPTORS"); value != nullptr) {
            sge_strlcpy(h_descriptors, value, sizeof(h_descriptors));
            continue;
         }
         if (const char *const value = match_param_key(s, "S_MAXPROC"); value != nullptr) {
            sge_strlcpy(s_maxproc, value, sizeof(s_maxproc));
            continue;
         }
         if (const char *const value = match_param_key(s, "H_MAXPROC"); value != nullptr) {
            sge_strlcpy(h_maxproc, value, sizeof(h_maxproc));
            continue;
         }
         if (const char *const value = match_param_key(s, "S_MEMORYLOCKED"); value != nullptr) {
            sge_strlcpy(s_memorylocked, value, sizeof(s_memorylocked));
            continue;
         }
         if (const char *const value = match_param_key(s, "H_MEMORYLOCKED"); value != nullptr) {
            sge_strlcpy(h_memorylocked, value, sizeof(h_memorylocked));
            continue;
         }
         if (const char *const value = match_param_key(s, "S_LOCKS"); value != nullptr) {
            sge_strlcpy(s_locks, value, sizeof(s_locks));
            continue;
         }
         if (const char *const value = match_param_key(s, "H_LOCKS"); value != nullptr) {
            sge_strlcpy(h_locks, value, sizeof(h_locks));
            continue;
         }
         if (parse_bool_param(s, "IGNORE_NGROUPS_MAX_LIMIT", &ignore_ngroups_max_limit)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_SYSTEMD", &enable_systemd)) {
            continue;
         }
      }
      SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_WRITE);
      sge_free_saved_vars(conf_context);
      conf_context = nullptr;

      /* If profiling configuration has changed,
         set_thread_prof_status_by_name has to be called for each thread
      */
      set_thread_prof_status_by_name("Execd Thread", prof_execd_thrd);

      SGE_LOCK(LOCK_MASTER_CONF, LOCK_WRITE);
      /* parse reporting parameters */
      for (s=sge_strtok_r(reporting_params, PARAMS_DELIMITER, &conf_context); s; s=sge_strtok_r(nullptr, PARAMS_DELIMITER, &conf_context)) {
         if (parse_bool_param(s, "accounting", &do_accounting)) {
            continue;
         }
         if (parse_bool_param(s, "reporting", &do_reporting)) {
            continue;
         }
         if (parse_bool_param(s, "monitoring", &do_monitoring)) {
            continue;
         }
         if (parse_bool_param(s, "joblog", &do_joblog)) {
            continue;
         }
         if (parse_int_param(s, "flush_time", &reporting_flush_time, TYPE_TIM)) {
            if (reporting_flush_time <= 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "reporting_params", "flush_time",
                                       15);
               reporting_flush_time = 15;
            }
            continue;
         }
         if (parse_int_param(s, "accounting_flush_time", &accounting_flush_time, TYPE_TIM)) {
            if (accounting_flush_time < 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "reporting_params", "accounting_flush_time",
                                       -1);
               accounting_flush_time = -1;
            }

            continue;
         }
         if (parse_bool_param(s, "sync_write", &reporting_sync_write)) {
            continue;
         }
         if (parse_bool_param(s, "old_accounting", &old_accounting)) {
            continue;
         }
         if (parse_bool_param(s, "old_reporting", &old_reporting)) {
            continue;
         }
         if (parse_int_param(s, "sharelog", &sharelog_time, TYPE_TIM)) {
            continue;
         }
         if (parse_bool_param(s, "log_consumables", &log_consumables)) {
            continue;
         }
         std::string usage_patterns_str;
         if (parse_string_param(s, "usage_patterns", usage_patterns_str)) {
            // check_config() in qmaster rejects invalid groups before they reach us.
            // A configuration spooled before that check existed can still contain
            // them: use the valid groups, the invalid ones are reported and left out.
            parse_usage_patterns_value(answer_list, usage_patterns_str.c_str(), usage_patterns);
            continue;
         }
         std::string online_usage_str;
         if (parse_string_param(s, "online_usage", online_usage_str)) {
            // The pre-commit validator in qmaster's check_config rejects bad
            // values before they reach us. Re-validate here as defence in
            // depth (e.g. for spool data written before validation existed).
            // On rejection, leave online_usage_vars unchanged.
            std::vector<std::string> new_online_usage_vars;
            if (parse_online_usage_value(answer_list, online_usage_str.c_str(),
                                         new_online_usage_vars)) {
               online_usage_vars = std::move(new_online_usage_vars);
            }
            continue;
         }
      }
      SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_WRITE);
      sge_free_saved_vars(conf_context);
      conf_context=nullptr;

      /* parse binding parameters */
      SGE_LOCK(LOCK_MASTER_CONF, LOCK_WRITE);
      for (s=sge_strtok_r(binding_params, PARAMS_DELIMITER, &conf_context); s; s=sge_strtok_r(nullptr, PARAMS_DELIMITER, &conf_context)) {
         if (parse_bool_param(s, "enabled", &is_binding_enabled)) {
            continue;
         }
         if (parse_bool_param(s, "implicit", &do_implicit_binding)) {
            continue;
         }
         if (parse_bool_param(s, "on_any_host", &schedule_on_any_host)) {
            continue;
         }
         std::string binding_mode_str;
         if (parse_string_param(s, "mode", binding_mode_str)) {
            if (binding_mode_str == "default" || binding_mode_str == "DEFAULT") {
               binding_mode = BINDING_MODE_DEFAULT;
            } else if (binding_mode_str == "ocs" || binding_mode_str == "OCS") {
               binding_mode = BINDING_MODE_OCS;
            } else if (binding_mode_str == "gcs" || binding_mode_str == "GCS") {
               binding_mode = BINDING_MODE_GCS;
            } else {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "binding_params", "mode", -1);
               binding_mode = BINDING_MODE_DEFAULT;
            }
            continue;
         }
         std::string default_binding_unit_str;
         if (parse_string_param(s, "default_unit", default_binding_unit_str)) {
            default_binding_unit = ocs::BindingUnit::from_string(default_binding_unit_str);

            if (default_binding_unit == ocs::BindingUnit::UNINITIALIZED) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "binding_params", "default_unit", -1);
               default_binding_unit = ocs::BindingUnit::CCORE;
               continue;
            }

            continue;
         }
         if (parse_string_param(s, "filter", binding_filter)) {
            if (const char *binding_filter_cstr = binding_filter.c_str();
                strcasecmp(binding_filter_cstr, NONE_STR) != 0 && strcasecmp(binding_filter_cstr, FIRST_CORE) != 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "binding_params", "filter", -1);
               binding_filter = NONE_STR;
               continue;
            }

            continue;
         }
      }
      SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_WRITE);
      sge_free_saved_vars(conf_context);
      conf_context=nullptr;

#if 0
      // @todo: implement parsing of jsv parameters
      // @todo: CS-1700: Add possibility to define a timeout for JSVs
      // @todo: CS-1701: Add possibility to define a threshold for JSV's
      /* parse JSV parameters */
      SGE_LOCK(LOCK_MASTER_CONF, LOCK_WRITE);
      for (s=sge_strtok_r(jsv_params, PARAMS_DELIMITER, &conf_context); s; s=sge_strtok_r(nullptr, PARAMS_DELIMITER, &conf_context)) {
         ;
      }
      SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_WRITE);
      sge_free_saved_vars(conf_context);
      conf_context=nullptr;
#endif

      sge_free(&qmaster_params);
      sge_free(&execd_params);
      sge_free(&reporting_params);
      sge_free(&binding_params);
      sge_free(&jsv_params);
   }

   lFreeList(&mlist);

   if (!global) {
      WARNING(SFNMAX, MSG_CONF_NOCONFIGFROMMASTER);
      DRETURN(-2);
   }

   DRETURN(0);
}

/**
 * \brief sge\_show\_conf
 *
 * \details
 * In debug mode, prints out the master configuration.
 *
 * \note
 * MT-NOTE: sge\_show\_conf() is MT safe.
 */
void sge_show_conf()
{
   DENTER(BASIS_LAYER);
   dstring dstr = DSTRING_INIT;

   // prevent logging function from writing to stderr but log into log file
   int old_verbose = log_state_get_log_verbose();
   log_state_set_log_verbose(0);

   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   INFO(MSG_CONF_USING_US, Master_Config.loglevel, "loglevel");
   INFO(MSG_CONF_USING_SS, Master_Config.execd_spool_dir != nullptr ? Master_Config.execd_spool_dir : NONE_STR, "execd_spool_dir");
   INFO(MSG_CONF_USING_SS, Master_Config.mailer != nullptr ? Master_Config.mailer : NONE_STR, "mailer");
   INFO(MSG_CONF_USING_SS, Master_Config.xterm != nullptr ? Master_Config.xterm : NONE_STR, "xterm");
   INFO(MSG_CONF_USING_SS, Master_Config.load_sensor != nullptr ? Master_Config.load_sensor : NONE_STR, "load_sensor");
   INFO(MSG_CONF_USING_SS, Master_Config.prolog != nullptr ? Master_Config.prolog : NONE_STR, "prolog");
   INFO(MSG_CONF_USING_SS, Master_Config.epilog != nullptr ? Master_Config.epilog : NONE_STR, "epilog");
   INFO(MSG_CONF_USING_SS, Master_Config.shell_start_mode != nullptr ? Master_Config.shell_start_mode : NONE_STR, "shell_start_mode");
   INFO(MSG_CONF_USING_SS, Master_Config.login_shells != nullptr ? Master_Config.login_shells : NONE_STR, "login_shells");
   INFO(MSG_CONF_USING_US, Master_Config.min_gid, "min_gid");
   INFO(MSG_CONF_USING_US, Master_Config.min_uid, "min_uid");
   INFO(MSG_CONF_USING_SS, Master_Config.gid_range != nullptr ? Master_Config.gid_range : NONE_STR, "gid_range");
   INFO(MSG_CONF_USING_SS, Master_Config.port_range != nullptr ? Master_Config.port_range : NONE_STR, "port_range");
   INFO(MSG_CONF_USING_US, Master_Config.load_report_time, "load_report_time");
   INFO(MSG_CONF_USING_SS, Master_Config.enforce_project != nullptr ? Master_Config.enforce_project : NONE_STR, "enforce_project");
   INFO(MSG_CONF_USING_SS, Master_Config.enforce_user != nullptr ? Master_Config.enforce_user : NONE_STR, "enforce_user");
   INFO(MSG_CONF_USING_US, Master_Config.max_unheard, "max_unheard");
   INFO(MSG_CONF_USING_SS, Master_Config.administrator_mail != nullptr ? Master_Config.administrator_mail : NONE_STR, "administrator_mail");
   INFO(MSG_CONF_USING_SS, Master_Config.mail_tag != nullptr ? Master_Config.mail_tag : NONE_STR, "mail_tag");
   INFO(MSG_CONF_USING_SS, Master_Config.set_token_cmd != nullptr ? Master_Config.set_token_cmd : NONE_STR, "set_token_cmd");
   INFO(MSG_CONF_USING_SS, Master_Config.pag_cmd != nullptr ? Master_Config.pag_cmd : NONE_STR, "pag_cmd");
   INFO(MSG_CONF_USING_US, Master_Config.token_extend_time, "token_extend_time");
   INFO(MSG_CONF_USING_SS, Master_Config.shepherd_cmd != nullptr ? Master_Config.shepherd_cmd : NONE_STR, "shepherd_cmd");
   INFO(MSG_CONF_USING_SS, Master_Config.reporting_params != nullptr ? Master_Config.reporting_params : NONE_STR, "reporting_params");
   INFO(MSG_CONF_USING_SS, Master_Config.binding_params != nullptr ? Master_Config.binding_params : NONE_STR, "binding_params");
   INFO(MSG_CONF_USING_SS, Master_Config.jsv_params != nullptr ? Master_Config.jsv_params : NONE_STR, "jsv_params");
   INFO(MSG_CONF_USING_US, Master_Config.zombie_jobs, "finished_jobs");
   INFO(MSG_CONF_USING_SS, Master_Config.qlogin_daemon != nullptr ? Master_Config.qlogin_daemon : NONE_STR, "qlogin_daemon");
   INFO(MSG_CONF_USING_SS, Master_Config.qlogin_command != nullptr ? Master_Config.qlogin_command : NONE_STR, "qlogin_command");
   INFO(MSG_CONF_USING_SS, Master_Config.rsh_daemon != nullptr ? Master_Config.rsh_daemon : NONE_STR, "rsh_daemon");
   INFO(MSG_CONF_USING_SS, Master_Config.rsh_command != nullptr ? Master_Config.rsh_command : NONE_STR, "rsh_command");
   INFO(MSG_CONF_USING_SS, Master_Config.jsv_url != nullptr ? Master_Config.jsv_url : NONE_STR, "jsv_url");
   INFO(MSG_CONF_USING_SS, Master_Config.jsv_allowed_mod != nullptr ? Master_Config.jsv_allowed_mod : NONE_STR, "jsv_allowed_mod");
   INFO(MSG_CONF_USING_SS, Master_Config.gdi_request_limits != nullptr ? Master_Config.gdi_request_limits : NONE_STR, "gdi_request_limits");
   INFO(MSG_CONF_USING_SS, Master_Config.rlogin_daemon != nullptr ? Master_Config.rlogin_daemon : NONE_STR, "rlogin_daemon");
   INFO(MSG_CONF_USING_SS, Master_Config.rlogin_command != nullptr ? Master_Config.rlogin_command : NONE_STR, "rlogin_command");
   INFO(MSG_CONF_USING_US, Master_Config.reschedule_unknown, "reschedule_unknown");
   INFO(MSG_CONF_USING_US, Master_Config.max_aj_instances, "max_aj_instances");
   INFO(MSG_CONF_USING_US, Master_Config.max_aj_tasks, "max_aj_tasks");
   INFO(MSG_CONF_USING_US, Master_Config.max_u_jobs, "max_u_jobs");
   INFO(MSG_CONF_USING_US, Master_Config.max_jobs, "max_jobs");
   INFO(MSG_CONF_USING_US, Master_Config.max_advance_reservations, "max_advance_reservations");
   INFO(MSG_CONF_USING_US, Master_Config.auto_user_oticket, "auto_user_oticket");
   INFO(MSG_CONF_USING_US, Master_Config.auto_user_fshare, "auto_user_fshare");
   INFO(MSG_CONF_USING_SS, Master_Config.auto_user_default_project != nullptr ? Master_Config.auto_user_default_project : NONE_STR, "auto_user_default_project");
   INFO(MSG_CONF_USING_US, Master_Config.auto_user_delete_time, "auto_user_delete_time");
   INFO(MSG_CONF_USING_SS, Master_Config.delegated_file_staging != nullptr ? Master_Config.delegated_file_staging : NONE_STR, "delegated_file_staging");
   INFO(MSG_CONF_USING_SS, Master_Config.libjvm_path != nullptr ? Master_Config.libjvm_path : NONE_STR, "libjvm_path");
   INFO(MSG_CONF_USING_SS, Master_Config.additional_jvm_args != nullptr ? Master_Config.additional_jvm_args : NONE_STR, "additional_jvm_args");

   INFO(MSG_CONF_USING_SS, Master_Config.qmaster_params != nullptr ? Master_Config.qmaster_params : NONE_STR, "qmaster_params");
   INFO(MSG_CONF_USING_SS, Master_Config.execd_params != nullptr ? Master_Config.execd_params : NONE_STR, "execd_params");

   userset_list_append_to_dstring(Master_Config.user_lists, &dstr);
   INFO(MSG_CONF_USING_SS, sge_dstring_get_string(&dstr), "user_lists");
   sge_dstring_clear(&dstr);

   userset_list_append_to_dstring(Master_Config.xuser_lists, &dstr);
   INFO(MSG_CONF_USING_SS, sge_dstring_get_string(&dstr), "xuser_lists");
   sge_dstring_clear(&dstr);

   prj_list_append_to_dstring(Master_Config.projects, &dstr);
   INFO(MSG_CONF_USING_SS, sge_dstring_get_string(&dstr), "projects");
   sge_dstring_clear(&dstr);

   prj_list_append_to_dstring(Master_Config.xprojects, &dstr);
   INFO(MSG_CONF_USING_SS, sge_dstring_get_string(&dstr), "xprojects");
   sge_dstring_clear(&dstr);

   INFO(MSG_CONF_USING_SS, Master_Config.topology_file != nullptr ? Master_Config.topology_file : NONE_STR, "topology_file");

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);

   // reset to original setting
   log_state_set_log_verbose(old_verbose);

   sge_dstring_free(&dstr);

   DRETURN_VOID;
}

/**
 * \brief clean\_conf
 *
 * \details
 * Frees the whole master configuration.
 *
 * \note
 * MT-NOTE: clean\_conf() is not MT safe, caller needs LOCK\_MASTER\_CONF as write lock.
 */
static void clean_conf() {

   DENTER(BASIS_LAYER);

   sge_free(&Master_Config.execd_spool_dir);
   sge_free(&Master_Config.mailer);
   sge_free(&Master_Config.xterm);
   sge_free(&Master_Config.load_sensor);
   sge_free(&Master_Config.prolog);
   sge_free(&Master_Config.epilog);
   sge_free(&Master_Config.shell_start_mode);
   sge_free(&Master_Config.login_shells);
   sge_free(&Master_Config.enforce_project);
   sge_free(&Master_Config.enforce_user);
   sge_free(&Master_Config.administrator_mail);
   sge_free(&Master_Config.mail_tag);
   lFreeList(&Master_Config.user_lists);
   lFreeList(&Master_Config.xuser_lists);
   lFreeList(&Master_Config.projects);
   lFreeList(&Master_Config.xprojects);
   sge_free(&Master_Config.set_token_cmd);
   sge_free(&Master_Config.pag_cmd);
   sge_free(&Master_Config.shepherd_cmd);
   sge_free(&Master_Config.qmaster_params);
   sge_free(&Master_Config.execd_params);
   sge_free(&Master_Config.reporting_params);
   sge_free(&Master_Config.binding_params);
   sge_free(&Master_Config.jsv_params);
   sge_free(&Master_Config.gid_range);
   sge_free(&Master_Config.port_range);
   sge_free(&Master_Config.qlogin_daemon);
   sge_free(&Master_Config.qlogin_command);
   sge_free(&Master_Config.rsh_daemon);
   sge_free(&Master_Config.rsh_command);
   sge_free(&Master_Config.jsv_url);
   sge_free(&Master_Config.jsv_allowed_mod);
   sge_free(&Master_Config.gdi_request_limits);
   sge_free(&Master_Config.rlogin_daemon);
   sge_free(&Master_Config.rlogin_command);
   sge_free(&Master_Config.auto_user_default_project);
   sge_free(&Master_Config.delegated_file_staging);
   sge_free(&Master_Config.libjvm_path);
   sge_free(&Master_Config.additional_jvm_args);
   sge_free(&Master_Config.topology_file);

   memset(&Master_Config, 0, sizeof(sge_conf_type));

   DRETURN_VOID;
}

/**
 * \brief
 * Enables or disables profiling for thread(s) according to the actual
 * global config, qmaster_params.
 *
 * If no thread name (nullptr pointer) is given, profiling information of all
 * threads is updated.
 * If a name is given, all threads with that name are updated.
 *
 * \param thread_name Thread name, nullptr for all threads.
 */
void conf_update_thread_profiling(const char *thread_name)
{
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   if (thread_name == nullptr) {
      set_thread_prof_status_by_name("Signal Thread", prof_signal_thrd);
      set_thread_prof_status_by_name("Scheduler Thread", prof_scheduler_thrd);
      set_thread_prof_status_by_name("Listener Thread", prof_listener_thrd);
      set_thread_prof_status_by_name("Worker Thread", prof_worker_thrd);
      set_thread_prof_status_by_name("Event Master Thread", prof_deliver_thrd);
      set_thread_prof_status_by_name("TEvent Thread", prof_tevent_thrd);
   } else {
      if (strcmp(thread_name, "Signal Thread") == 0) {
         set_thread_prof_status_by_name("Signal Thread", prof_signal_thrd);
      } else if (strcmp(thread_name, "Scheduler Thread") == 0) {
         set_thread_prof_status_by_name("Scheduler Thread", prof_scheduler_thrd);
      } else if (strcmp(thread_name, "Listener Thread") == 0) {
         set_thread_prof_status_by_name("Listener Thread", prof_listener_thrd);
      } else if (strcmp(thread_name, "Worker Thread") == 0) {
         set_thread_prof_status_by_name("Worker Thread", prof_worker_thrd);
      } else if (strcmp(thread_name, "Event Master Thread") == 0) {
         set_thread_prof_status_by_name("Event Master Thread", prof_deliver_thrd);
      } else if (strcmp(thread_name, "TEvent Thread") == 0) {
         set_thread_prof_status_by_name("TEvent Thread", prof_tevent_thrd);
      }
   }
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN_VOID;
}

/* returned pointer needs to be freed */
char* mconf_get_execd_spool_dir() {
   char* execd_spool_dir = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   execd_spool_dir = sge_strdup(execd_spool_dir, Master_Config.execd_spool_dir);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(execd_spool_dir);
}

/* returned pointer needs to be freed */
char* mconf_get_mailer() {
   char* mailer = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   mailer = sge_strdup(mailer, Master_Config.mailer);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(mailer);
}

/* returned pointer needs to be freed */
char* mconf_get_xterm() {
   char* xterm = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   xterm = sge_strdup(xterm, Master_Config.xterm);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(xterm);

}

/* returned pointer needs to be freed */
char* mconf_get_load_sensor() {
   char* load_sensor = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   load_sensor = sge_strdup(load_sensor, Master_Config.load_sensor);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(load_sensor);
}

/* returned pointer needs to be freed */
char* mconf_get_prolog() {
   char* prolog = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   prolog = sge_strdup(prolog, Master_Config.prolog);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(prolog);
}

/* returned pointer needs to be freed */
char* mconf_get_epilog() {
   char* epilog = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   epilog = sge_strdup(epilog, Master_Config.epilog);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(epilog);
}

/* returned pointer needs to be freed */
char* mconf_get_shell_start_mode() {
   char* shell_start_mode = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   shell_start_mode = sge_strdup(shell_start_mode, Master_Config.shell_start_mode);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(shell_start_mode);
}

/* returned pointer needs to be freed */
char* mconf_get_login_shells() {
   char* login_shells = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   login_shells = sge_strdup(login_shells, Master_Config.login_shells);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(login_shells);
}

u_long32 mconf_get_min_uid() {
   u_long32 min_uid;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   min_uid = Master_Config.min_uid;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(min_uid);
}

u_long32 mconf_get_min_gid() {
   u_long32 min_gid;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   min_gid = Master_Config.min_gid;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(min_gid);
}

u_long32 mconf_get_load_report_time() {
   u_long32 load_report_time;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   load_report_time = Master_Config.load_report_time;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(load_report_time);
}

u_long32 mconf_get_max_unheard() {
   u_long32 max_unheard;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   max_unheard = Master_Config.max_unheard;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(max_unheard);
}

u_long32 mconf_get_loglevel() {
   u_long32 loglevel;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   loglevel = Master_Config.loglevel;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(loglevel);
}

/* returned pointer needs to be freed */
char* mconf_get_enforce_project() {
   char* enforce_project = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   enforce_project = sge_strdup(enforce_project, Master_Config.enforce_project);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(enforce_project);
}

/* returned pointer needs to be freed */
char* mconf_get_enforce_user() {
   char* enforce_user = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   enforce_user = sge_strdup(enforce_user, Master_Config.enforce_user);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(enforce_user);
}


/* returned pointer needs to be freed */
char* mconf_get_administrator_mail() {
   char* administrator_mail = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   administrator_mail = sge_strdup(administrator_mail, Master_Config.administrator_mail);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(administrator_mail);
}

/* returned pointer needs to be freed */
char* mconf_get_mail_tag() {
   char* mail_tag = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   mail_tag = sge_strdup(mail_tag, Master_Config.mail_tag);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(mail_tag);
}

/* returned pointer needs to be freed */
lList* mconf_get_user_lists() {
   lList* user_lists = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   user_lists = lCopyList("user_lists", Master_Config.user_lists);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(user_lists);
}

/* returned pointer needs to be freed */
lList* mconf_get_xuser_lists() {
   lList* xuser_lists = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   xuser_lists = lCopyList("xuser_lists", Master_Config.xuser_lists);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(xuser_lists);
}

/* returned pointer needs to be freed */
lList* mconf_get_projects() {
   lList* projects = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   projects = lCopyList("projects", Master_Config.projects);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(projects);
}

/* returned pointer needs to be freed */
lList* mconf_get_xprojects() {
   lList* xprojects = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   xprojects = lCopyList("xprojects", Master_Config.xprojects);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(xprojects);
}

/* returned pointer needs to be freed */
char* mconf_get_set_token_cmd() {
   char* set_token_cmd = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   set_token_cmd = sge_strdup(set_token_cmd, Master_Config.set_token_cmd);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(set_token_cmd);
}

/* returned pointer needs to be freed */
char* mconf_get_pag_cmd() {
   char* pag_cmd = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   pag_cmd = sge_strdup(pag_cmd, Master_Config.pag_cmd);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(pag_cmd);
}

u_long32 mconf_get_token_extend_time() {
   u_long32 token_extend_time;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   token_extend_time = Master_Config.token_extend_time;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(token_extend_time);
}

/* returned pointer needs to be freed */
char* mconf_get_shepherd_cmd() {
   char* shepherd_cmd = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   shepherd_cmd = sge_strdup(shepherd_cmd, Master_Config.shepherd_cmd);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(shepherd_cmd);
}

/* returned pointer needs to be freed */
char* mconf_get_qmaster_params() {
   char* qmaster_params = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   qmaster_params = sge_strdup(qmaster_params, Master_Config.qmaster_params);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(qmaster_params);
}

/* returned pointer needs to be freed */
char* mconf_get_execd_params() {
   char* execd_params = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   execd_params = sge_strdup(execd_params, Master_Config.execd_params);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(execd_params);
}

/* returned pointer needs to be freed */
char* mconf_get_reporting_params() {
   char* reporting_params = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   reporting_params = sge_strdup(reporting_params, Master_Config.reporting_params);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(reporting_params);
}

/* returned pointer needs to be freed */
char* mconf_get_binding_params() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   char *binding_params = sge_strdup(nullptr, Master_Config.binding_params);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(binding_params);
}

/* returned pointer needs to be freed */
char* mconf_get_jsv_params() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   char *jsv_params = sge_strdup(nullptr, Master_Config.jsv_params);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(jsv_params);
}

/* returned pointer needs to be freed */
char* mconf_get_gid_range() {
   char* gid_range = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   gid_range = sge_strdup(gid_range, Master_Config.gid_range);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(gid_range);
}

u_long32 mconf_get_zombie_jobs() {
   u_long32 zombie_jobs;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   zombie_jobs = Master_Config.zombie_jobs;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(zombie_jobs);
}

/* returned pointer needs to be freed */
char* mconf_get_port_range() {
   char* port_range = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   port_range = sge_strdup(port_range, Master_Config.port_range);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(port_range);
}

/* returned pointer needs to be freed */
char* mconf_get_qlogin_daemon() {
   char* qlogin_daemon = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   qlogin_daemon = sge_strdup(qlogin_daemon, Master_Config.qlogin_daemon);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(qlogin_daemon);
}

/* returned pointer needs to be freed */
char* mconf_get_qlogin_command() {
   char* qlogin_command = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   qlogin_command = sge_strdup(qlogin_command, Master_Config.qlogin_command);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(qlogin_command);
}

/* returned pointer needs to be freed */
char* mconf_get_rsh_daemon() {
   char* rsh_daemon = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   rsh_daemon = sge_strdup(rsh_daemon, Master_Config.rsh_daemon);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(rsh_daemon);
}

void mconf_set_new_config(bool new_config)
{
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_WRITE);

   is_new_config = new_config;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_WRITE);
   DRETURN_VOID;
}

/* make chached values from configuration invalid. */
bool mconf_is_new_config() {
   bool is;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   is = is_new_config;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(is);
}

/* returned pointer needs to be freed */
char* mconf_get_rsh_command() {
   char* rsh_command = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   rsh_command = sge_strdup(rsh_command, Master_Config.rsh_command);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(rsh_command);
}

/* returned pointer needs to be freed */
char* mconf_get_jsv_url() {
   char* jsv_url = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   jsv_url = sge_strdup(jsv_url, Master_Config.jsv_url);
   sge_strip_white_space_at_eol(jsv_url);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(jsv_url);
}

/* returned pointer needs to be freed */
char* mconf_get_jsv_allowed_mod() {
   char* jsv_allowed_mod = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   jsv_allowed_mod = sge_strdup(jsv_allowed_mod, Master_Config.jsv_allowed_mod);
   sge_strip_white_space_at_eol(jsv_allowed_mod);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(jsv_allowed_mod);
}

/* returned pointer needs to be freed */
char* mconf_get_gdi_request_limits() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   char* gdi_request_limits = sge_strdup(nullptr, Master_Config.gdi_request_limits);
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   sge_strip_white_space_at_eol(gdi_request_limits);
   DRETURN(gdi_request_limits);
}

/* returned pointer needs to be freed */
char* mconf_get_rlogin_daemon() {
   char* rlogin_daemon = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   rlogin_daemon = sge_strdup(rlogin_daemon, Master_Config.rlogin_daemon);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(rlogin_daemon);
}

/* returned pointer needs to be freed */
char* mconf_get_rlogin_command() {
   char* rlogin_command = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   rlogin_command = sge_strdup(rlogin_command, Master_Config.rlogin_command);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(rlogin_command);
}

u_long32 mconf_get_reschedule_unknown() {
   u_long32 reschedule_unknown;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   reschedule_unknown = Master_Config.reschedule_unknown;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(reschedule_unknown);
}

u_long32 mconf_get_max_aj_instances() {
   u_long32 max_aj_instances;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   max_aj_instances = Master_Config.max_aj_instances;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(max_aj_instances);
}

u_long32 mconf_get_max_aj_tasks() {
   u_long32 max_aj_tasks;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   max_aj_tasks = Master_Config.max_aj_tasks;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(max_aj_tasks);
}

u_long32 mconf_get_max_u_jobs() {
   u_long32 max_u_jobs;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   max_u_jobs = Master_Config.max_u_jobs;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(max_u_jobs);
}

u_long32 mconf_get_max_jobs() {
   u_long32 max_jobs;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   max_jobs = Master_Config.max_jobs;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(max_jobs);
}

u_long32 mconf_get_max_advance_reservations() {
   u_long32 max_advance_reservations;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   max_advance_reservations = Master_Config.max_advance_reservations;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(max_advance_reservations);
}

u_long32 mconf_get_auto_user_fshare() {
   u_long32 auto_user_fshare;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   auto_user_fshare = Master_Config.auto_user_fshare;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(auto_user_fshare);
}

u_long32 mconf_get_auto_user_oticket() {
   u_long32 auto_user_oticket;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   auto_user_oticket = Master_Config.auto_user_oticket;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(auto_user_oticket);
}

/* returned pointer needs to be freed */
char* mconf_get_auto_user_default_project() {
   char* auto_user_default_project = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   auto_user_default_project = sge_strdup(auto_user_default_project, Master_Config.auto_user_default_project);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(auto_user_default_project);
}

u_long32 mconf_get_auto_user_delete_time() {
   u_long32 auto_user_delete_time;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   auto_user_delete_time = Master_Config.auto_user_delete_time;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(auto_user_delete_time);
}

/* returned pointer needs to be freed */
char* mconf_get_delegated_file_staging() {
   char* delegated_file_staging = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   delegated_file_staging = sge_strdup(delegated_file_staging, Master_Config.delegated_file_staging);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(delegated_file_staging);
}


/* params */
bool mconf_is_monitor_message() {
  bool is;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   is = is_monitor_message;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(is);
}

bool mconf_get_use_qidle() {
   bool idle;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   idle = use_qidle;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(idle);
}

bool mconf_get_forbid_reschedule() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = forbid_reschedule;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_forbid_apperror() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = forbid_apperror;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_do_credentials() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = do_credentials;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_do_authentication() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = do_authentication;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_acct_reserved_usage() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = acct_reserved_usage;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_sharetree_reserved_usage() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = sharetree_reserved_usage;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

keep_active_t mconf_get_keep_active() {
   keep_active_t ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = keep_active;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

usage_collection_t mconf_get_usage_collection() {
   DENTER(BASIS_LAYER);

   usage_collection_t ret;

   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   ret = usage_collection;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);

   DRETURN(ret);
}

bool mconf_get_enable_mem_details() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = enable_mem_details;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_enable_addgrp_kill() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = enable_addgrp_kill;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/** @brief Get the value of the PDC_INTERVAL configuration parameter.
 *
 * Returns the value of PDC_DISABLED if the PDC_INTERVAL has been set to NEVER.
 * Will correspond to the load_report_time if the PDC_INTERVAL has been set PER_LOAD_REPORT.
 * 1 if not other specified.
 *
 * @return The value of the pdc_interval configuration parameter.
 */
u_long64 mconf_get_pdc_interval() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   u_long64 ret = pdc_interval;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_enable_reschedule_kill() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = enable_reschedule_kill;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_enable_reschedule_slave() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = enable_reschedule_slave;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_old_reschedule_behavior() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = old_reschedule_behavior;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

std::string mconf_get_gperf_name() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   std::string ret = gperf_name;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

std::string mconf_get_gperf_threads() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   std::string ret = gperf_threads;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_old_reschedule_behavior_array_job() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = old_reschedule_behavior_array_job;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_simulate_execds() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = simulate_execds;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_simulate_jobs() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = simulate_jobs;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

long mconf_get_ptf_max_priority() {
   long ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = ptf_max_priority;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

long mconf_get_ptf_min_priority() {
   long ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = ptf_min_priority;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_use_qsub_gid() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = use_qsub_gid;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

int mconf_get_notify_susp_type() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = notify_susp_type;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/* returned pointer needs to be freed */
char* mconf_get_notify_susp() {
   char* ret = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = sge_strdup(ret, notify_susp);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

int mconf_get_notify_kill_type() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = notify_kill_type;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/* returned pointer needs to be freed */
char* mconf_get_notify_kill() {
   char* ret = nullptr;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = sge_strdup(ret, notify_kill);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_disable_reschedule() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = disable_reschedule;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_disable_secondary_ds() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = disable_secondary_ds;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_disable_secondary_ds_reader() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = disable_secondary_ds_reader;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_disable_secondary_ds_execd() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = disable_secondary_ds_execd;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_disable_automatic_session() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = disable_automatic_sessions;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

int mconf_get_scheduler_timeout() {
   int timeout;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   timeout = scheduler_timeout;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(timeout);
}

void mconf_set_max_dynamic_event_clients(int value) {

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_WRITE);

   max_dynamic_event_clients = value;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_WRITE);
   DRETURN_VOID;
}

int mconf_get_max_rsmap_ids() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = max_rsmap_ids;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

int mconf_get_max_dynamic_event_clients() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = max_dynamic_event_clients;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_set_lib_path() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = set_lib_path;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_inherit_env() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = inherit_env;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_enable_hwloc() {
   DENTER(BASIS_LAYER);

   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   const bool ret = enable_hwloc;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);

   DRETURN(ret);
}

// spooling interval in seconds
int mconf_get_spool_time() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = spool_time;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

int mconf_get_max_ds_deviation() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = max_ds_deviation;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

u_long32 mconf_get_monitor_time() {
   u_long32 monitor;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   monitor = monitor_time;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(monitor);

}

bool mconf_get_do_accounting() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = do_accounting;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);

}

bool mconf_get_do_reporting() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = do_reporting;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);

}

bool mconf_get_do_monitoring() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = do_monitoring;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);

}

bool mconf_get_do_joblog() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = do_joblog;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);

}

int mconf_get_reporting_flush_time() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_flush_time;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);

}

int mconf_get_accounting_flush_time() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = accounting_flush_time;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/**
 * Return whether accounting / reporting / monitoring files are to be flushed
 * with fsync(2) before close. Controlled by the reporting_params sub-option
 * sync_write; defaults to false. See CS-2411 for the NFSv3 "Stale file handle"
 * scenario that motivates this option.
 */
bool mconf_get_reporting_sync_write() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   bool ret = reporting_sync_write;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_old_accounting() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = old_accounting;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_old_reporting() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = old_reporting;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

int mconf_get_sharelog_time() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = sharelog_time;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

int mconf_get_log_consumables() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = log_consumables;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/**
 * @brief Return the custom usage groups configured in reporting_params usage_patterns.
 *
 * @return the groups as pairs of group name and expression, in configuration order;
 *         empty if no custom usage is configured
 * @see parse_usage_patterns_value()
 */
std::vector<std::pair<std::string, std::string>> mconf_get_usage_patterns() {
   DENTER(BASIS_LAYER);
   std::vector<std::pair<std::string, std::string>> ret;

   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = usage_patterns;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/**
 * @brief Parse and validate a usage_patterns value (the text after `usage_patterns=`).
 *
 * The value is a `;`-separated list of groups of the form `<name>:<expression>`.
 * The group name becomes a key of the `usage` object of an accounting record, next to
 * the built-in `rusage` and `eusage` objects. A group is invalid if
 *   - its name or its expression is empty, or the `:` is missing,
 *   - its name is one of the reserved names `rusage`, `eusage` or `usage` (compared
 *     case-insensitively, as some JSON readers match keys that way; `usage` is the
 *     name of the built-in usage object in records of older versions),
 *   - its name was already given for an earlier group (compared case-insensitively).
 * Empty entries (e.g. a trailing `;`) are skipped.
 *
 * Used by check_config() in qmaster to reject an invalid configuration from
 * qconf -mconf / -Mconf, and by merge_configuration(), which uses the valid groups
 * of a configuration spooled before the check existed.
 *
 * @param[out] answer_list gets one error per invalid group
 * @param[in] value the usage_patterns value, may be nullptr
 * @param[out] out_patterns the valid groups as pairs of group name and expression
 * @return true if all groups are valid, false if at least one was left out
 */
bool
parse_usage_patterns_value(lList **answer_list, const char *value,
                           std::vector<std::pair<std::string, std::string>> &out_patterns) {
   DENTER(BASIS_LAYER);
   out_patterns.clear();
   if (value == nullptr) {
      DRETURN(true);
   }

   static const char *const reserved_names[] = {"rusage", "eusage", "usage"};
   bool ret = true;
   const std::string value_str(value);
   size_t start = 0;
   while (start <= value_str.length()) {
      size_t end = value_str.find(';', start);
      if (end == std::string::npos) {
         end = value_str.length();
      }
      const std::string entry = value_str.substr(start, end - start);
      start = end + 1;
      if (entry.empty()) {
         continue;
      }

      const size_t colon = entry.find(':');
      if (colon == std::string::npos || colon == 0 || colon == entry.length() - 1) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_CONF_USAGEPATTERNS_SYNTAX_S, entry.c_str());
         ret = false;
         continue;
      }

      std::string name = entry.substr(0, colon);
      bool is_valid = true;
      for (const char *reserved : reserved_names) {
         if (strcasecmp(name.c_str(), reserved) == 0) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                    MSG_CONF_USAGEPATTERNS_RESERVED_S, name.c_str());
            is_valid = false;
            break;
         }
      }
      if (is_valid) {
         for (const std::pair<std::string, std::string> &group : out_patterns) {
            if (strcasecmp(name.c_str(), group.first.c_str()) == 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                       MSG_CONF_USAGEPATTERNS_DUPLICATE_S, name.c_str());
               is_valid = false;
               break;
            }
         }
      }
      if (!is_valid) {
         ret = false;
         continue;
      }

      out_patterns.emplace_back(std::move(name), entry.substr(colon + 1));
   }

   DRETURN(ret);
}

/**
 * Validate an online_usage value (the text after `online_usage=`).
 *
 * The value is a `|`-separated list of tokens. Each token must be a
 * valid complex_name (= object_name) per sge_types(1); empty tokens are
 * rejected. An empty whole value is the disabled case and is valid; it
 * produces an empty `out_vars`.
 *
 * On success: returns true; `out_vars` holds the parsed tokens.
 * On failure: returns false; explanatory entries are appended to
 * `answer_list`; `out_vars` content is unspecified.
 *
 * Used both by check_config() in qmaster (pre-commit rejection of bad
 * configurations from qconf -Mconf) and by merge_configuration()
 * (parse-time defence in depth).
 */
bool
parse_online_usage_value(lList **answer_list, const char *value,
                         std::vector<std::string> &out_vars) {
   out_vars.clear();
   if (value == nullptr || *value == '\0') {
      return true;
   }
   const char *start = value;
   for (const char *p = value;; ++p) {
      if (*p == '|' || *p == '\0') {
         const size_t len = static_cast<size_t>(p - start);
         if (len == 0) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                    MSG_CONF_INVALIDPARAM_EMPTYTOKEN_SS,
                                    "reporting_params", "online_usage");
            return false;
         }
         std::string token(start, len);
         if (verify_str_key(answer_list, token.c_str(), MAX_VERIFY_STRING,
                            "complex_name", KEY_TABLE) != STATUS_OK) {
            // verify_str_key has already added a descriptive message.
            return false;
         }
         out_vars.emplace_back(std::move(token));
         if (*p == '\0') {
            break;
         }
         start = p + 1;
      }
   }
   return true;
}

/**
 * Return the parsed online_usage variable names from the reporting_params.
 *
 * Set via `reporting_params=... online_usage=<var>[|<var>...]`.
 * An empty vector means the feature is disabled and no online_usage
 * records shall be written to the JSONL reporting file.
 *
 * @see merge_configuration()
 */
std::vector<std::string> mconf_get_online_usage_vars() {
   std::vector<std::string> ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = online_usage_vars;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_enable_forced_qdel() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = enable_forced_qdel;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);

}

bool mconf_get_enable_sup_grp_eval() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   bool ret = false;
#if defined(WITH_EXTENSIONS)
   ret = enable_sup_grp_eval;
#endif
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);

}

bool mconf_get_enable_enforce_master_limit() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   ret = enable_enforce_master_limit;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);

}

bool mconf_get_enable_test_sleep_after_request() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   ret = enable_test_sleep_after_request;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);

}

/*!
 * @brief Get the value of the test parameter __TEST_MIRROR_CALLBACK_ERROR.
 *
 * Whenever the value changes, each qmaster internal mirror thread fails that many of its
 * following event callbacks on purpose, see mir_produce_callback_failure().
 *
 * @return The number of callbacks to fail, 0 if the parameter is not set.
 */
int mconf_get_test_mirror_callback_error() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   int ret = test_mirror_callback_error;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_enable_forced_qdel_if_unknown() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   ret = enable_forced_qdel_if_unknown;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/**
 * @brief Shall sge_qmaster notify the sge_execds about a configuration change at once?
 *
 * Set via `qmaster_params NOTIFY_EXECDS_ON_CONF_CHANGE=true|false`, default true. Without the
 * notification an sge_execd gets a changed configuration only with the answer to its next
 * report, up to one load_report_time later.
 *
 * @return true if sge_qmaster notifies the sge_execds about a configuration change
 */
bool mconf_get_notify_execds_on_conf_change() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   bool ret = notify_execds_on_conf_change;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/**
 * Whether any host which can reach the qmaster counts as a submit host.
 *
 * It grants what a submit host is granted and no more. Requests which ask for an admin
 * host are unaffected, and so is everything which is decided by the user rather than by
 * the host the request came from.
 */
bool mconf_get_allow_any_submithosts() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   ret = allow_any_submithosts;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/**
 * The rules which let a host add itself to the cluster when its execution daemon registers.
 *
 * An empty value switches the automatic adding of hosts off, which is the default.
 * See ocs::AutoAddHosts for the syntax of the rules.
 */
std::string mconf_get_auto_add_hosts() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   std::string ret = auto_add_hosts;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/**
 * How long an exec host which added itself to the cluster may stay silent before it is removed
 * again.
 *
 * 0, which is the default, switches the automatic removal off. A host which an administrator
 * added is never removed, however long it has been unreachable.
 */
u_long32 mconf_get_auto_remove_hosts_after() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   u_long32 ret = auto_remove_hosts_after;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_ignore_ngroups_max_limit() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   ret = ignore_ngroups_max_limit;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_enable_systemd() {
   bool ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   ret = enable_systemd;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_enable_submit_lib_path() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = enable_submit_lib_path;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_get_enable_submit_ld_preload() {
   int ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = enable_submit_ld_preload;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

int mconf_get_max_job_deletion_time() {
   int deletion_time;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   deletion_time = max_job_deletion_time;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(deletion_time);
}

void mconf_get_h_descriptors(char **pret) {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   *pret = strdup(h_descriptors);
   
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN_VOID;
}

void mconf_get_s_descriptors(char **pret) {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   *pret = strdup(s_descriptors);
   
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN_VOID;
}

void mconf_get_h_maxproc(char **pret) {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   *pret = strdup(h_maxproc);
   
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN_VOID;
}

void mconf_get_s_maxproc(char **pret) {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   *pret = strdup(s_maxproc);
   
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN_VOID;
}

void mconf_get_h_memorylocked(char **pret) {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   *pret = strdup(h_memorylocked);
   
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN_VOID;
}

void mconf_get_s_memorylocked(char **pret) {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   *pret = strdup(s_memorylocked);
   
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN_VOID;
}

void mconf_get_h_locks(char **pret) {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   *pret = strdup(h_locks);
   
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN_VOID;
}

void mconf_get_s_locks(char **pret) {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   *pret = strdup(s_locks);
   
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN_VOID;
}

int mconf_get_jsv_threshold() {
   int threshold;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   threshold = jsv_threshold;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(threshold);
}

int mconf_get_jsv_timeout() {
   int timeout;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   timeout = jsv_timeout;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(timeout);
}

/** @brief Get the value of the SYSTEMD_TIMEOUT configuration parameter.
 *
 * The value bounds one systemd call of the execution daemon, in seconds. Every call is
 * synchronous and is made from the main loop, so it also bounds how long a systemd which stopped
 * answering can hold up the daemon.
 *
 * @return the configured timeout in seconds, SYSTEMD_TIMEOUT_DEFAULT if it was not configured
 */
u_long32 mconf_get_systemd_timeout() {
   DENTER(BASIS_LAYER);

   u_long32 ret;

   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   ret = systemd_timeout;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);

   DRETURN(ret);
}

/** @brief Get the value of the MEMORY_MAX_FACTOR configuration parameter.
 *
 * On a host with systemd, sge_shepherd sets MemoryMax and MemoryHigh of the job scope to the hard
 * and soft memory limits of the job multiplied by this factor. 0 means that neither is set.
 *
 * @return the configured factor, 0 or at least 1, MEMORY_MAX_FACTOR_DEFAULT if it was not
 *         configured
 */
double mconf_get_memory_max_factor() {
   DENTER(BASIS_LAYER);

   double ret;

   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   ret = memory_max_factor;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);

   DRETURN(ret);
}

u_long32 mconf_get_script_timeout() {
   u_long32 ret;

   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   ret = script_timeout;

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

std::tuple<u_long32, bool, bool> mconf_get_monitoring_options() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);

   auto ret =  std::make_tuple(monitor_time, is_monitor_message, do_monitoring);

   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

/** @brief Returns true if binding is enabled
 *
 * This value is cached in the assignment structure for the scheduler to avoid calling this function.
 */
bool mconf_is_binding_enabled() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   bool ret = is_binding_enabled;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_do_implicit_binding() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   bool ret = do_implicit_binding;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

bool mconf_schedule_on_any_host() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   bool ret = schedule_on_any_host;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

binding_mode_t mconf_get_binding_mode() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   binding_mode_t ret = binding_mode;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

ocs::BindingUnit::Unit mconf_get_default_binding_unit() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   ocs::BindingUnit::Unit ret = default_binding_unit;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

std::string mconf_get_binding_filter() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   std::string ret = binding_filter;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

std::string mconf_get_topology_file() {
   DENTER(BASIS_LAYER);
   SGE_LOCK(LOCK_MASTER_CONF, LOCK_READ);
   std::string ret = Master_Config.topology_file;
   SGE_UNLOCK(LOCK_MASTER_CONF, LOCK_READ);
   DRETURN(ret);
}

