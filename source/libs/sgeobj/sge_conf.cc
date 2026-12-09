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
 * @brief The cluster configuration: defaults, merging, and thread safe access
 *
 * The global and each host's local configuration arrive as lists.
 * #merge_configuration layers them - compiled in defaults, then the global
 * configuration, then the local one - and writes the result into the file
 * static `Master_Config`, which the rest of the component reads through the
 * `mconf_get_*` accessors rather than by parsing lists again.
 *
 * Every accessor takes `LOCK_MASTER_CONF` as a read lock, so a caller sees a
 * consistent value even while a new configuration is being applied. The two
 * free form attributes `qmaster_params` and `execd_params` are parsed into
 * separate file static variables, which is why many accessors do not name a
 * #confel member.
 *
 * @see sge_conf.h
 */
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef LINUX
#include <mcheck.h>
#endif

#include "tom/ocs_Types.h"

#include "uti/sge.h"
#include "uti/config_file.h"
#include "uti/ocs_FaultPoint.h"
#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_component.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_profiling.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"

#include "comm/commlib.h"

#include "sgeobj/ocs_TopologyString.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "sgeobj/tom/ocs_tom_UA.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/sge_userprj.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_utility.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_FieldException.h"
#include "tom/ocs_List.h"
#include "tom/ocs_ListCore.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_CF.h"

#include <cinttypes>

/// Name of the binary directory below `$SGE_ROOT`
#define SGE_BIN "bin"
/// Default `stree_spool_time`: seconds between two share tree spool runs
#define STREESPOOLTIMEDEF 240

/**
 * @name matcher_cache_time bounds
 *
 * CS-2680. How long an entry of the matching cache stays valid, in seconds.
 *
 * The cache remembers hosts a host group matcher has admitted, so that the
 * second request of such a host does not repeat the matcher walk. It is bounded
 * by the working set rather than by the uptime of the qmaster: in an environment
 * that does not reuse instance names it would otherwise grow without bound.
 *
 * Expiry has no security dimension. An entry is invalidated event driven and
 * immediately as soon as the matchers of its group change; this value decides
 * only how long an unused entry is kept, never what matches. What remains is a
 * trade between memory and hit rate, and it falls to the hit rate: a day keeps
 * every host warm that was active once within a working day.
 *
 * `0` means an entry does not expire, which is the meaning `0` already has for
 * `auto_user_delete_time`, in the same unit.
 * @{
 */
#define MATCHER_CACHE_TIME_DEF 86400   ///< default when `qmaster_params` does not set it
/** @} */

/**
 * @name STREE_TICK_INTERVAL bounds
 *
 * Seconds between two runs of the periodic share tree decay and republish
 * tick, which the Timed Event Thread drives (CS-1239). A configured value
 * outside the range is clamped when it is read.
 * @{
 */
#define STREE_TICK_INTERVAL_DEF 5   ///< default when `qmaster_params` does not set it
#define STREE_TICK_INTERVAL_MIN 1   ///< smallest accepted value
#define STREE_TICK_INTERVAL_MAX 300 ///< largest accepted value
/** @} */

/**
 * @name Finished job sweep bounds
 *
 * Bounds for the sweep behaviour pair `finished_jobs_sweep_interval` and
 * `finished_jobs_sweep_batch` (CS-1908). These are tuning knobs, so they live
 * in `qmaster_params`. The retention semantics pair - `finished_jobs_keep_time`
 * and `finished_jobs_max` - are top level global configuration attributes
 * instead; see #confel.
 * @{
 */
#define FINISHED_JOBS_SWEEP_INTERVAL_DEF   10       ///< default seconds between sweep ticks
#define FINISHED_JOBS_SWEEP_INTERVAL_MIN   1        ///< smallest accepted interval
#define FINISHED_JOBS_SWEEP_INTERVAL_MAX   3600     ///< largest accepted interval, one hour
#define FINISHED_JOBS_SWEEP_BATCH_DEF      100      ///< default maximum prunes per tick
#define FINISHED_JOBS_SWEEP_BATCH_MIN      1        ///< smallest accepted batch size
#define FINISHED_JOBS_SWEEP_BATCH_MAX      100000   ///< largest accepted batch size
/** @} */

/* This list is *ONLY* used by the execd and should be moved eventually */
ocs::tom::ListData *Execd_Config_List = nullptr;

/// The cluster configuration, as one struct rather than an element
///
/// A string setting has no value until a configuration that names it has been applied
/// (the getters hand that on as an empty std::optional, as the former nullptr).
struct confel {
   std::optional<std::string> execd_spool_dir; ///< sge_spool directory base path
   std::optional<std::string> mailer; ///< path to e-mail delivery agent
   std::optional<std::string> xterm; ///< xterm path for interactive jobs
   std::optional<std::string> load_sensor; ///< path to a load sensor executable
   std::optional<std::string> prolog; ///< start before jobscript may be none
   std::optional<std::string> epilog; ///< start after jobscript may be none
   std::optional<std::string> shell_start_mode; ///< script_from_stdin/posix_compliant/unix_behavior
   std::optional<std::string> login_shells; ///< list of shells to call as login shell
   uint32_t    min_uid{};              ///< lower bound on UIDs that can qsub
   uint32_t    min_gid{};              ///< lower bound on GIDs that can qsub
   uint32_t    load_report_time{};     ///< how often to send in load
   uint32_t    max_unheard{};          ///< how long before sge_execd considered dead
   uint32_t    loglevel{};             ///< qmaster event logging level
   std::optional<std::string> enforce_project; ///< SGEEE attribute: "true" or "false"
   std::optional<std::string> enforce_user; ///< SGEEE attribute: "true" or "false"
   std::optional<std::string> administrator_mail; ///< list of mail addresses
   std::optional<std::string> mail_tag; ///< mail tag
   ocs::tom::ListData       *user_lists{};          ///< allowed user lists
   ocs::tom::ListData       *xuser_lists{};         ///< forbidden users lists
   ocs::tom::ListData       *projects{};            ///< allowed project list
   ocs::tom::ListData       *xprojects{};           ///< forbiddent project list
   std::optional<std::string> shepherd_cmd; ///< replacement for the built in shepherd, from `shepherd_cmd`
   std::optional<std::string> qmaster_params; ///< free form `KEY=VALUE` list of qmaster tuning parameters
   std::optional<std::string> execd_params; ///< free form `KEY=VALUE` list of execd tuning parameters
   std::optional<std::string> reporting_params; ///< free form `KEY=VALUE` list of reporting parameters
   std::optional<std::string> gid_range; ///< Range of additional group ids
   std::optional<std::string> port_range; ///< Range of ports for qrsh client to bind to
   std::optional<std::string> qlogin_daemon; ///< eg /usr/sbin/in.telnetd
   std::optional<std::string> qlogin_command; ///< eg telnet $HOST $PORT
   std::optional<std::string> rsh_daemon; ///< eg /usr/sbin/in.rshd
   std::optional<std::string> rsh_command; ///< eg rsh -p $PORT $HOST command
   std::optional<std::string> gdi_request_limits; ///< request limits for GDI commands
   std::optional<std::string> rlogin_daemon; ///< eg /usr/sbin/in.rlogind
   std::optional<std::string> rlogin_command; ///< eg rlogin -p $PORT $HOST
   uint32_t    reschedule_unknown{};   ///< timout value used for auto. resch.
   uint32_t    max_aj_instances{};     ///< max. number of ja instances of a job
   uint32_t    max_aj_tasks{};         ///< max. size of an array job
   uint32_t    max_u_jobs{};           ///< max. number of jobs per user
   uint32_t    max_jobs{};             ///< max. number of jobs in the system
   uint32_t    max_advance_reservations{}; ///< max. number of advance reservations in the system
   uint32_t    auto_user_fshare{};     ///< SGEEE automatic user fshare
   uint32_t    auto_user_oticket{};    ///< SGEEE automatic user oticket
   std::optional<std::string> auto_user_default_project; ///< SGEEE automatic user default project
   uint32_t    auto_user_delete_time{}; ///< SGEEE automatic user delete time
   std::optional<std::string> delegated_file_staging; ///< drmaa attribute: "true" or "false"
   std::optional<std::string> libjvm_path; ///< libjvm_path for jvm_thread
   std::optional<std::string> additional_jvm_args; ///< additional_jvm_args for jvm_thread
   std::optional<std::string> binding_params; ///< string containing al binding specific parameters
   std::optional<std::string> jsv_params; ///< string containing jsv specific parameters
   std::optional<std::string> topology_file; ///< None or path to a hwloc topology file
   uint32_t    finished_jobs_keep_time{}; ///< CS-1908: seconds a finished ja_task is retained; 0 = time dimension off
   /// CS-1908: global count ceiling on retained finished ja_tasks; 0 = count dimension off
   uint32_t    finished_jobs_max{};
};

/// The cluster configuration; see #confel
typedef struct confel sge_conf_type;

// allocated once and never destroyed on purpose: no destructor may run at exit() or in a forked child (CS-3105)
static sge_conf_type &Master_Config = *new sge_conf_type;
static bool is_new_config = false;

/// Default for `DISABLE_SECONDARY_DS_READER`: reader threads use the snapshot store
#define DEFAULT_DISABLE_SECONDARY_DS_READER (false)

/// Default for `DISABLE_SECONDARY_DS_EXECD`: execd requests use the snapshot store
#define DEFAULT_DISABLE_SECONDARY_DS_EXECD (false)

/// Default for `DISABLE_AUTOMATIC_SESSIONS`: sessions are created automatically
#define DEFAULT_DISABLE_AUTOMATIC_SESSIONS (false)


#ifdef LINUX
#endif




/// Everything #merge_configuration parses out of `reporting_params`
///
/// The default of each setting is written here and nowhere else -- adding a
/// member is all it takes, there is no second list to keep in step. See
/// #binding_params_t for why that matters.
struct reporting_params_t {
   /// `accounting` -- write the accounting file that qacct(1) reads
   bool do_accounting = true;
   /// `reporting` -- write the reporting file
   bool do_reporting = false;
   /// `monitoring` -- write monitoring records to the reporting file
   bool do_monitoring = false;
   /// `joblog` -- write job log records to the reporting file
   bool do_joblog = false;
   /// `flush_time` -- how long reporting records may be buffered, in seconds
   int reporting_flush_time = 15;
   /// `accounting_flush_time` -- same for accounting, negative means "with the reporting flush"
   int accounting_flush_time = -1;
   /// `sync` -- flush every record to disk as it is written
   bool reporting_sync_write = false;
   /// `old_accounting` -- write the accounting file in the pre-9.0 format
   bool old_accounting = false;
   /// `old_reporting` -- write the reporting file in the pre-9.0 format
   bool old_reporting = false;
   /// `sharelog` -- interval of share tree log records, 0 switches them off
   int sharelog_time = 0;
   /// `log_consumables` -- include consumable values in the reporting records
   bool log_consumables = false;
   /// `usage_patterns` -- custom usage groups (group name, expression) for the accounting
   /// record, see parse_usage_patterns_value()
   std::vector<std::pair<std::string, std::string>> usage_patterns;
   /// `online_usage` -- usage values reported while a job is still running
   std::vector<std::string> online_usage_vars;
};
static reporting_params_t reporting_conf;

/// Everything #merge_configuration parses out of `binding_params`
///
/// The default of each setting is written here and nowhere else. Before parsing
/// the string, #merge_configuration restores all of them at once with
/// `binding_conf = {}`, so that removing a token from the configuration reverts
/// that setting instead of leaving the previously parsed value in place. A
/// hand-written list of assignments would have to be kept in step with the
/// members, and drifting apart is what CS-2495 and CS-2564 were.
struct binding_params_t {
   /// `enabled` -- whether binding requests are honoured at all
   bool is_binding_enabled = true;
   /// `implicit` -- bind jobs that did not ask for binding themselves
   bool do_implicit_binding = false;
   /// `on_any_host` -- schedule binding jobs on hosts that report no topology
   bool schedule_on_any_host = true;
   /// `mode` -- how the topology of an execution host is reported
   binding_mode_t binding_mode = BINDING_MODE_DEFAULT;
   /// `default_unit` -- unit an implicit binding request is counted in
   ocs::BindingUnit::Unit default_binding_unit = ocs::BindingUnit::CCORE;
   /// `filter` -- cores that are kept free of job binding
   std::string binding_filter = NONE_STR;
};
static binding_params_t binding_conf;

/// Everything #merge_configuration parses out of `jsv_params`
///
/// Like #binding_params_t, the defaults are written here only and restored with
/// `jsv_conf = {}` before the string is parsed, so a removed key reverts (CS-2568).
/// Before 9.2 the url and the allowed modifications were the attributes `jsv_url` and
/// `jsv_allowed_mod`, which are gone, and the timeout and the threshold were the tokens
/// `jsv_timeout` and `jsv_threshold` of `qmaster_params`, where they have no effect any more.
struct jsv_params_t {
   /// `url` -- the server JSV, `[script:][user@]path`, or NONE
   std::string url = JSV_URL_DEFAULT;
   /// `allowed_mod` -- qalter switches allowed while a server JSV is configured, separated by `;`, or NONE
   std::string allowed_mod = JSV_ALLOWED_MOD_DEFAULT;
   /// `timeout` -- seconds a JSV script may take to answer (CS-1700)
   int timeout = JSV_TIMEOUT_DEFAULT;
   /// `threshold` -- JSV runtime above which a job is logged, in ms; 0 logs every job (CS-1701)
   int threshold = JSV_THRESHOLD_DEFAULT;
};
static jsv_params_t jsv_conf;

/* generally simulate all execd's */

/* allow the simulation of jobs (job spooling and execution on execd side is disabled) */

/*
 * This value overrides the default scheduler timeout (10 minutes)
 * to allow graceful degradation on extremely busy systems with
 * tens of thousands or hundreds of thousands of pending jobs.
 */


/**
 * This value specifies the minimum time for spooling the sharetree usage.
 * It is used and evaluated in the sge_follow module. The users and
 * projects are spooled, when the qmaster goes down.
 */

/* CS-1239: STREE_TICK_INTERVAL qmaster_param - seconds between periodic
 * decay ticks driven from the Timed Event Thread. See
 * mconf_get_sharetree_tick_interval(). */

/* CS-1908: finished-job retention sweep-behaviour qmaster_params.
 * (Retention semantics -- finished_jobs_keep_time, finished_jobs_max -- are
 * top-level Master_Config attributes, not qmaster_params.)
 * See mconf_get_finished_jobs_sweep_{interval,batch} accessors. */

/// Default `MAX_DS_DEVIATION`: milliseconds before an update of the secondary data store is enforced
#define DEFAULT_DS_DEVIATION (1000)
/// Default `MAX_DYN_EC`: dynamic event clients, also used when the value is no number
#define DEFAULT_MAX_DYN_EC (1000)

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


/*
 * Use primary group of qsub-host also for the job execution
 */

/*
 * Job environment inheritance
 */
/* This should match the default set in
 * shepherd/builtin_starter.c:inherit_env(). */

/// Default `GPERF_NAME`: base name of the gperftools profile files
#define GPERF_NAME_DEFAULT "gperf"
/// Default `GPERF_THREADS`: which threads are profiled
#define GPERF_THREADS_DEFAULT "none"

/// Everything #merge_configuration parses out of `qmaster_params`
///
/// The default of each setting is written here and nowhere else. Before parsing
/// the string, #merge_configuration restores all of them at once with
/// `qmaster_conf = {}`, so that removing a token reverts that setting instead of
/// leaving the previously parsed value in place (CS-2564).
struct qmaster_params_t {
   /// `FORBID_RESCHEDULE` -- refuse to reschedule a job that asks for it
   bool forbid_reschedule = false;
   /// `FORBID_APPERROR` -- treat an application error as a job error
   bool forbid_apperror = false;
   /// `ENABLE_FORCED_QDEL` -- let a plain user force the deletion of a job
   bool enable_forced_qdel = false;
   /// `ENABLE_SUP_GRP_EVAL` -- evaluate supplementary groups in access lists
   bool enable_sup_grp_eval = false;
   /// `ENABLE_ENFORCE_MASTER_LIMIT` -- apply the limit to the master task alone
   bool enable_enforce_master_limit = false;
   /// `__TEST_SLEEP_AFTER_REQUEST` -- test hook that delays every request
   bool enable_test_sleep_after_request = false;
   /// `__TEST_MIRROR_CALLBACK_ERROR` -- test hook that fails mirror callbacks (CS-3032)
   int test_mirror_callback_error = 0;
   /// `__TEST_FAULT` -- test hook: the name of the fault point qmaster arms, see ocs_FaultPoint.h
   std::string test_fault;
   /// `ENABLE_FORCED_QDEL_IF_UNKNOWN` -- force deletion while the host is unknown
   bool enable_forced_qdel_if_unknown = false;
   /// `NOTIFY_EXECDS_ON_CONF_CHANGE` -- notify the execution daemons about a configuration change
   bool notify_execds_on_conf_change = true;
   /// `ALLOW_ANY_SUBMITHOSTS` -- allow any host to be submit host
   bool allow_any_submithosts = false;
   /// `AUTO_ADD_HOSTS` -- rules which let a host add itself as execution host
   std::string auto_add_hosts;
   /// `AUTO_REMOVE_HOSTS_AFTER` -- seconds without contact after which an automatically
   /// added execution host is removed again, 0 switches the removal off
   uint32_t auto_remove_hosts_after = 0;
   /// `LOG_MONITOR_MESSAGE` -- write monitoring output to the messages file
   bool is_monitor_message = true;
   /// `DISABLE_AUTO_RESCHEDULING` -- never reschedule a job automatically
   bool disable_reschedule = false;
   /// `DISABLE_SECONDARY_DS` -- do not serve requests from the secondary data store
   bool disable_secondary_ds = false;
   /// `DISABLE_SECONDARY_DS_READER` -- same, for the reader threads only
   bool disable_secondary_ds_reader = DEFAULT_DISABLE_SECONDARY_DS_READER;
   /// `DISABLE_SECONDARY_DS_EXECD` -- same, for execution daemon requests only
   bool disable_secondary_ds_execd = DEFAULT_DISABLE_SECONDARY_DS_EXECD;
   /// `DISABLE_AUTOMATIC_SESSIONS` -- do not open a session per client automatically
   bool disable_automatic_sessions = DEFAULT_DISABLE_AUTOMATIC_SESSIONS;
   /// `ijs_escape_char` -- IJS disconnect escape char, `\0` disables it
   char s_ijs_escape_char = '~';
   /// `ijs_keepalive_interval` -- seconds between IJS keepalive probes, 0 disables them
   int s_ijs_keepalive_interval = 60;
   /// `ijs_keepalive_count` -- unanswered keepalives tolerated before disconnect
   int s_ijs_keepalive_count = 3;
   /// `ijs_reconnect_timeout` -- seconds the shepherd waits for a reconnect, 0 disables it
   int s_ijs_reconnect_timeout = 0;
   /// `PROF_LISTENER` -- profile the listener threads
   bool prof_listener_thrd = false;
   /// `PROF_WORKER` -- profile the worker threads
   bool prof_worker_thrd = false;
   /// `PROF_SIGNAL` -- profile the signal thread
   bool prof_signal_thrd = false;
   /// `PROF_SCHEDULER` -- profile the scheduler thread
   bool prof_scheduler_thrd = false;
   /// `PROF_DELIVER` -- profile the delivery thread
   bool prof_deliver_thrd = false;
   /// `PROF_TEVENT` -- profile the timed event thread
   bool prof_tevent_thrd = false;
   /// `MONITOR_TIME` -- interval of the monitoring output, 0 switches it off
   uint32_t monitor_time = 0;
   /// `ENABLE_RESCHEDULE_KILL` -- kill a job that is being rescheduled
   bool enable_reschedule_kill = false;
   /// `ENABLE_RESCHEDULE_SLAVE` -- reschedule slave tasks along with the master
   bool enable_reschedule_slave = false;
   /// `OLD_RESCHEDULE_BEHAVIOR` -- reschedule as releases before 9.0 did
   bool old_reschedule_behavior = false;
   /// `OLD_RESCHEDULE_BEHAVIOR_ARRAY_JOB` -- same, for array jobs
   bool old_reschedule_behavior_array_job = false;
   /// `ENABLE_MTRACE` -- switch on the glibc allocation trace
   bool enable_mtrace = false;
   /// `MAX_DYN_EC` -- how many dynamic event clients may register
   int max_dynamic_event_clients = DEFAULT_MAX_DYN_EC;
   /// `MAX_RSMAP_IDS` -- how many RSMAP ids will in max be created for bare RSMAP specification
   int max_rsmap_ids = DEFAULT_MAX_RSMAP_IDS;
   /// `SIMULATE_EXECDS` -- pretend that execution daemons are there
   bool simulate_execds = false;
   /// `SCHEDULER_TIMEOUT` -- seconds the qmaster waits for the scheduler
   int scheduler_timeout = 0;
   /// `STREE_SPOOL_INTERVAL` -- how often the share tree usage is spooled
   int spool_time = STREESPOOLTIMEDEF;
   /// `STREE_TICK_INTERVAL` -- how often share tree usage is decayed
   int sharetree_tick_interval = STREE_TICK_INTERVAL_DEF;
   /// `matcher_cache_time` -- how long an entry of the matching cache stays valid
   int matcher_cache_time = MATCHER_CACHE_TIME_DEF;
   /// `FINISHED_JOBS_SWEEP_INTERVAL` -- how often finished jobs are swept
   int finished_jobs_sweep_interval = FINISHED_JOBS_SWEEP_INTERVAL_DEF;
   /// `FINISHED_JOBS_SWEEP_BATCH` -- how many finished jobs one sweep removes
   int finished_jobs_sweep_batch = FINISHED_JOBS_SWEEP_BATCH_DEF;
   /// `MAX_DS_DEVIATION` -- how far the secondary data store may lag behind
   int max_ds_deviation = DEFAULT_DS_DEVIATION;
   /// `ENABLE_SUBMIT_LIB_PATH` -- without effect since CS-2764, still parsed
   bool enable_submit_lib_path = false;
   /// `ENABLE_SUBMIT_LD_PRELOAD` -- without effect since CS-2764, still parsed
   bool enable_submit_ld_preload = false;
   /// `max_job_deletion_time` -- seconds one job deletion request may take
   int max_job_deletion_time = 3;
   /// `GPERF_NAME` -- name of the gperftools profile
   std::string gperf_name = GPERF_NAME_DEFAULT;
   /// `GPERF_THREADS` -- which threads gperftools profiles
   std::string gperf_threads = GPERF_THREADS_DEFAULT;
};
static qmaster_params_t qmaster_conf;

/*
 * notify_kill_default and notify_susp_default
 *       0  -> use the signal type stored in notify_kill and notify_susp
 *       1  -> user default signale (USR1 for susp and usr2 for kill)
 *       2  -> do not send a signal
 *
 * notify_kill and notify_susp:
 *       !nullptr -> Name of the signale (later used in sys_string2signal)
 *
 * These two are deliberately not members of execd_params_t: the struct is
 * reset with `execd_conf = {}`, and a configuration without NOTIFY_KILL or
 * NOTIFY_SUSP has always kept the last name. They stay meaningful only while
 * the matching notify_*_type is 0, and that type does revert with the struct.
 * Both are allocated once and never destroyed on purpose, so that no destructor
 * runs at exit() or in a forked child (CS-3105).
 */
static std::optional<std::string> &notify_susp = *new std::optional<std::string>;
static std::optional<std::string> &notify_kill = *new std::optional<std::string>;

/// Everything #merge_configuration parses out of `execd_params`
///
/// The default of each setting is written here and nowhere else. Before parsing
/// the string, #merge_configuration restores all of them at once with
/// `execd_conf = {}`. `PDC_INTERVAL` surviving a configuration that no longer
/// mentioned it is what CS-2495 was: the execution daemon then stopped
/// registering jobs and silently enforced no wallclock limits.
struct execd_params_t {
   /// `ACCT_RESERVED_USAGE` -- account the reserved rather than the measured usage
   bool acct_reserved_usage = false;
#ifdef COMPILE_DC
   /// `SHARETREE_RESERVED_USAGE` -- same for the share tree
   bool sharetree_reserved_usage = false;
#else
   /// `SHARETREE_RESERVED_USAGE` -- same for the share tree
   bool sharetree_reserved_usage = true;
#endif
   /// `ENABLE_ADDGRP_KILL` -- kill a job by its supplementary group id
   bool enable_addgrp_kill = false;
   /// `ENABLE_HWLOC` -- read the execution host topology through hwloc
   bool enable_hwloc = true;
   /// `ENABLE_MEM_DETAILS` -- report the detailed memory usage of a job
   bool enable_mem_details = false;
   /// `ENABLE_SYSTEMD` -- start jobs inside a systemd scope where available
   bool enable_systemd = true;
   /// `IGNORE_NGROUPS_MAX_LIMIT` -- keep going when NGROUPS_MAX looks too small
   bool ignore_ngroups_max_limit = false;
   /// `INHERIT_ENV` -- a job inherits the environment of the execution daemon
   bool inherit_env = true;
   /// `KEEP_ACTIVE` -- keep the active_jobs directory of a finished job
   keep_active_t keep_active = KEEP_ACTIVE_FALSE;
   /// `NOTIFY_KILL` -- 0 uses the signal name kept outside this struct,
   /// 1 the default signal, 2 sends none
   int notify_kill_type = 1;
   /// `NOTIFY_SUSP` -- as #execd_params_t::notify_kill_type, for suspension
   int notify_susp_type = 1;
   /// `PDC_INTERVAL` -- how often the usage collector runs, #PDC_DISABLED switches it off
   uint64_t pdc_interval = sge_gmt32_to_gmt64(1);
   /// `PROF_EXECD_THRD` -- profile the execution daemon main thread
   bool prof_execd_thrd = false;
   /// `PTF_MAX_PRIORITY` -- upper bound the PTF may give a job
   long ptf_max_priority = -999;
   /// `PTF_MIN_PRIORITY` -- lower bound the PTF may give a job
   long ptf_min_priority = -999;
   /// `SCRIPT_TIMEOUT` -- runtime allowed to prolog, epilog and PE scripts, in seconds
   uint32_t script_timeout = 120;
   /// `SYSTEMD_TIMEOUT` -- time one systemd call of the execution daemon may take, in seconds
   uint32_t systemd_timeout = SYSTEMD_TIMEOUT_DEFAULT;
   /// `MEMORY_MAX_FACTOR` -- factor for MemoryMax / MemoryHigh of the job scope, 0 or at least 1
   double memory_max_factor = MEMORY_MAX_FACTOR_DEFAULT;
   /// `SET_LIB_PATH` -- put the product library path into the job environment
   bool set_lib_path = false;
   /// `SIMULATE_JOBS` -- do not start jobs, only pretend that they ran
   bool simulate_jobs = false;
   /// `USAGE_COLLECTION` -- where job usage is read from
   usage_collection_t usage_collection = USAGE_COLLECTION_DEFAULT;
   /// `USE_QIDLE` -- take idle time into account
   bool use_qidle = false;
   /// `USE_QSUB_GID` -- run the job under the group id of the submitting client
   bool use_qsub_gid = false;
   /// `S_DESCRIPTORS` -- soft limit on open file descriptors
   char s_descriptors[100] = "UNDEFINED";
   /// `H_DESCRIPTORS` -- hard limit on open file descriptors
   char h_descriptors[100] = "UNDEFINED";
   /// `S_MAXPROC` -- soft limit on processes
   char s_maxproc[100] = "UNDEFINED";
   /// `H_MAXPROC` -- hard limit on processes
   char h_maxproc[100] = "UNDEFINED";
   /// `S_MEMORYLOCKED` -- soft limit on locked memory
   char s_memorylocked[100] = "UNDEFINED";
   /// `H_MEMORYLOCKED` -- hard limit on locked memory
   char h_memorylocked[100] = "UNDEFINED";
   /// `S_LOCKS` -- soft limit on file locks
   char s_locks[100] = "UNDEFINED";
   /// `H_LOCKS` -- hard limit on file locks
   char h_locks[100] = "UNDEFINED";
};
static execd_params_t execd_conf;

/// One entry of the built in default configuration
typedef struct {
  const char *name;              ///< name of parameter
  int local;               ///< 0 | 1 -> local -> may be overidden by local conf
  const char *value;             ///< value of parameter
  int isSet;               ///< 0 | 1 -> is already set
  char *envp;              ///< pointer to environment variable
} tConfEntry;

static ocs::tom::ListPtr<ocs::tom::CF> sge_set_defined_defaults(const char *cell_root);
static void setConfFromList(ocs::tom::ConstList<ocs::tom::CF> lpCfg);
static tConfEntry *getConfEntry(const char *name, tConfEntry conf_entries[]);
static void clean_conf();

/*
 * This value is used to override the default value for time
 * in which the qmaster tries deleting jobs, after which it
 * stops deleting and deletes remaining jobs at a later time.
 */


/**
 * @name Compiled in defaults of the global configuration
 *
 * These are what `sge_set_defined_defaults` writes into a configuration that
 * an administrator has never touched. Each corresponds to one attribute of
 * `qconf -sconf`.
 * @{
 */
/// `mailer`: the mail delivery agent
#define MAILER                    "/bin/mail"
/// `prolog`: script run before the job script
#define PROLOG                    "none"
/// `epilog`: script run after the job script
#define EPILOG                    "none"
/// `shell_start_mode`: how the job script is handed to the shell
#define SHELL_START_MODE          "posix_compliant"
/// `login_shells`: shells that are started as a login shell
#define LOGIN_SHELLS              "none"
/// `min_uid`: lowest uid allowed to submit
#define MIN_UID                   "0"
/// `min_gid`: lowest gid allowed to submit
#define MIN_GID                   "0"
/// `max_unheard`: how long an execd may stay silent before it counts as unknown
#define MAX_UNHEARD               "0:2:30"
/// `load_report_time`: how often an execd reports load
#define LOAD_LOG_TIME             "0:0:40"
/// `stat_log_time`: how often statistics are logged
#define STAT_LOG_TIME             "0:15:0"
/// `loglevel`: how much qmaster logs
#define LOGLEVEL                  "log_info"
/// `admin_user`: the account the daemons run as
#define ADMIN_USER                "none"
/// `reschedule_unknown`: how long to wait before rescheduling jobs of an unknown host
#define RESCHEDULE_UNKNOWN        "0:0:0"
/// `ignore_fqdn`: compare host names without their domain
#define IGNORE_FQDN               "true"
/// `max_aj_instances`: how many tasks of one array job may run at a time
#define MAX_AJ_INSTANCES          "2000"
/// `max_aj_tasks`: largest array job that may be submitted
#define MAX_AJ_TASKS              "75000"
/// `max_u_jobs`: jobs one user may have in the system; 0 is unlimited
#define MAX_U_JOBS                "0"
/// `max_jobs`: jobs in the whole system; 0 is unlimited
#define MAX_JOBS                  "0"
/// `max_advance_reservations`: advance reservations in the system; 0 is unlimited
#define MAX_ADVANCE_RESERVATIONS  "0"
/// `finished_jobs_keep_time`: seconds a finished task is retained; 0 turns the time dimension off
#define FINISHED_JOBS_KEEP_TIME   "0"
/// `finished_jobs_max`: ceiling on retained finished tasks; 0 turns the count dimension off
#define FINISHED_JOBS_MAX         "0"
/// `reporting_params`: what is written to the reporting and accounting files
#define REPORTING_PARAMS          "accounting=true reporting=false flush_time=00:00:15 joblog=false sharelog=00:00:00"
/** @} */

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
 { "shepherd_cmd",               1, NONE_STR,                  1, nullptr},
 { "qmaster_params",             0, NONE_STR,                  1, nullptr},
 { "execd_params",               1, NONE_STR,                  1, nullptr},
 { "reporting_params",           1, REPORTING_PARAMS,          1, nullptr},
 { "binding_params",             0, BINDING_PARAMS_DEFAULT,    1, nullptr},
 { "gdi_request_limits",         0, NONE_STR,                  1, nullptr},
 { "jsv_params",                 0, JSV_PARAMS_DEFAULT,        1, nullptr},
 { "gid_range",                  1, NONE_STR,                  1, nullptr},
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
 { "finished_jobs_keep_time",    0, FINISHED_JOBS_KEEP_TIME,   1, nullptr},
 { "finished_jobs_max",          0, FINISHED_JOBS_MAX,         1, nullptr},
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
 * @brief Whether a configuration attribute takes the rest of its line as value
 *
 * These attributes hold lists or command lines with blanks in them. Every other attribute
 * is a single word. Both the reader of configuration files and the qmaster, for a
 * configuration that arrives by GDI without passing that reader, normalize the value of
 * these attributes with #ocs_conf_normalize_rest_of_line (CS-3252). jsv_url and
 * jsv_allowed_mod are no attributes since 9.2 (CS-2568), but are still read whole, so that
 * the qmaster can refuse them with a hint to jsv_params instead of a complaint about a
 * second word.
 *
 * @param name the attribute name
 * @return true if the attribute takes the rest of the line
 */
bool ocs_conf_is_rest_of_line(const char *name) {
   static constexpr const char *rest_of_line[] = {
      "user_lists", "xuser_lists", "projects", "xprojects", "prolog", "epilog", "starter_method",
      "suspend_method", "resume_method", "terminate_method", "qmaster_params", "execd_params",
      "reporting_params", "jsv_params", "qlogin_command", "rlogin_command", "rsh_command", "jsv_url",
      "jsv_allowed_mod", "gdi_request_limits", "qlogin_daemon", "rlogin_daemon", "rsh_daemon",
      "additional_jvm_args",
   };
   if (name == nullptr) {
      return false;
   }
   return std::any_of(std::begin(rest_of_line), std::end(rest_of_line),
                      [name](const char *entry) { return strcmp(name, entry) == 0; });
}

/**
 * @brief The value of a rest of the line attribute in its stored form (CS-3252)
 *
 * A tab, a carriage return or a newline separates like a blank and is turned into one; the
 * white space at the start and at the end is dropped. Up to 9.1 a tab ended the value of
 * these attributes and the words after it were lost.
 *
 * @param value the value as given
 * @return the normalized value, empty if the value holds nothing but white space
 */
std::string ocs_conf_normalize_rest_of_line(const std::string_view value) {
   std::string ret(value);
   std::replace_if(ret.begin(), ret.end(), [](const char c) { return c == '\t' || c == '\r' || c == '\n'; }, ' ');
   constexpr const char *blanks = " \f\v";
   const size_t first = ret.find_first_not_of(blanks);
   if (first == std::string::npos) {
      return {};
   }
   return ret.substr(first, ret.find_last_not_of(blanks) - first + 1);
}

/**
 * @brief Classify a config parameter's list-ness for JSON rendering (CS-2313a).
 *
 * The two sets below mirror exactly how the config loader parses them above: the value
 * lists are split at " \t," (chg_conf_list()); the *_params are tokenized via
 * ocs::uti::Tokenizer(..., PARAMS_DELIMITER) into KEY=VALUE entries. Everything else is a
 * plain scalar string.
 *
 * @param name  config parameter name
 * @return CONF_PARAM_VALUE_LIST, CONF_PARAM_NAMEVALUE_LIST, or CONF_PARAM_SCALAR
 */
conf_param_list_type_t
config_param_list_type(const char *name) {
   if (name == nullptr) {
      return CONF_PARAM_SCALAR;
   }
   static const char *const value_lists[] = {
      "user_lists", "xuser_lists", "projects", "xprojects",
      "login_shells", "load_sensor", "administrator_mail",
      "gid_range", "port_range", nullptr
   };
   static const char *const namevalue_lists[] = {
      "qmaster_params", "execd_params", "reporting_params", "binding_params", "jsv_params", nullptr
   };
   for (const char *const *p = value_lists; *p != nullptr; p++) {
      if (strcmp(name, *p) == 0) {
         return CONF_PARAM_VALUE_LIST;
      }
   }
   for (const char *const *p = namevalue_lists; *p != nullptr; p++) {
      if (strcmp(name, *p) == 0) {
         return CONF_PARAM_NAMEVALUE_LIST;
      }
   }
   return CONF_PARAM_SCALAR;
}

/**
 * @brief Numeric value type of a config scalar parameter (CS-2313a).
 *
 * Mirrors the chg_conf_val(..., &intval, INT|TIME) calls in the config loader (params
 * parsed into a numeric/time field). Everything else (string targets) is NONE ->
 * rendered as a string.
 *
 * @param name  config parameter name
 * @return the complex entry type (INT/TIME), or NONE for a plain string parameter
 */
ocs::CEntry::Type
config_param_value_type(const char *name) {
   if (name == nullptr) {
      return ocs::CEntry::Type::NONE;
   }
   static const char *const int_params[] = {
      "min_uid", "min_gid", "max_aj_instances", "max_aj_tasks", "max_u_jobs",
      "max_jobs", "max_advance_reservations", "finished_jobs_max",
      "auto_user_oticket", "auto_user_fshare", nullptr
   };
   static const char *const time_params[] = {
      "load_report_time", "max_unheard", "reschedule_unknown",
      "finished_jobs_keep_time", "auto_user_delete_time", nullptr
   };
   for (const char *const *p = int_params; *p != nullptr; p++) {
      if (strcmp(name, *p) == 0) {
         return ocs::CEntry::Type::INT;
      }
   }
   for (const char *const *p = time_params; *p != nullptr; p++) {
      if (strcmp(name, *p) == 0) {
         return ocs::CEntry::Type::TIME;
      }
   }
   return ocs::CEntry::Type::NONE;
}

/**
 * @brief Create a configuration list with the compiled in values
 *
 * @details
 * This function sets the spool directories from the cell and initializes
 * the configuration list with compiled in values.
 *
 * @param cell_root The root directory of the cell.
 * @return the configuration list, one entry per compiled in parameter
 */
static ocs::tom::ListPtr<ocs::tom::CF> sge_set_defined_defaults(const char *cell_root) {
   DENTER(BASIS_LAYER);

   int i = 0;
   tConfEntry *pConf = nullptr;

   pConf = getConfEntry("execd_spool_dir", conf_entries);
   if ( pConf->value == nullptr ) {
      // referenced by the static table for the rest of the process, never destroyed
      const auto *default_spool_dir = ocs::uti::create<std::string>(std::string(cell_root) + "/" + SPOOL_DIR);
      pConf->value = default_spool_dir->c_str();
   }

   auto config = ocs::tom::ListPtr<ocs::tom::CF>::create("");
   while (conf_entries[i].name) {
      auto ep = config->emplace_back<CF_name>(conf_entries[i].name);
      ep.set<CF_value>(conf_entries[i].value);
      ep.set<CF_local>(conf_entries[i].local);

      i++;
   }

   DRETURN(config);
}

/**
 * @brief Sort the entries of a configuration into the defined order
 *
 * Sorts the entries of a global or local configuration into the order of the conf_entries
 * array. This is the order in which a configuration is shown by qconf -sconf and written
 * to the spool file. Configurations entering the qmaster via qconf -aconf/-Aconf/-mconf/
 * -Mconf carry their entries in whatever order the client sent them, so they are sorted
 * here before they are stored.
 *
 * Entries which are not known in the conf_entries array are kept and appended at the end,
 * in the order in which they came in. They have no effect (merge_configuration() ignores
 * them), but dropping them here would hide a typo from the administrator.
 *
 * @param conf the global or local configuration whose entries are sorted in place
 */
void
conf_sort_entries(const ocs::tom::Element<ocs::tom::CONF> conf) {
   DENTER(BASIS_LAYER);

   const ocs::tom::List<ocs::tom::CF> entries = conf.get<CONF_entries>();
   if (entries == nullptr) {
      DRETURN_VOID;
   }

   auto sorted = ocs::tom::ListPtr<ocs::tom::CF>::create(entries.name());
   for (int i = 0; conf_entries[i].name != nullptr; i++) {
      // a well formed configuration holds every name at most once, but a hand written
      // one might repeat a name - keep all occurrences, next to each other
      for (auto ep = entries.find_first_nocase<CF_name>(conf_entries[i].name); ep;
           ep = entries.find_first_nocase<CF_name>(conf_entries[i].name)) {
         sorted->push_back(entries.extract(ep));
      }
   }

   for (auto ep = entries.front(); ep; ep = entries.front()) {
      sorted->push_back(entries.extract(ep));
   }

   conf.set<CONF_entries>(std::move(sorted));

   DRETURN_VOID;
}

/**
 * @brief Seeks for a config attribute "name" and writes its value into *cpp or *val.
 *
 * @details
 * This function searches for a configuration attribute by its name. A string attribute replaces
 * the old value in *cpp (an attribute without a value leaves no value), a numeric one is parsed into *val.
 * Nothing changes when the attribute is not in the list.
 *
 * @param lp_cfg The configuration list.
 * @param name The name of the configuration attribute.
 * @param cpp The string setting to be replaced, or nullptr for a numeric attribute.
 * @param val The numeric setting to be set, used when cpp is nullptr.
 * @param type The type of the value.
 */
static void
chg_conf_val(const ocs::tom::ConstList<ocs::tom::CF> lp_cfg, const char *name, std::optional<std::string> *cpp,
             uint32_t *val, const ocs::CEntry::Type type) {
   DENTER(BASIS_LAYER);

   if (const auto ep = lp_cfg.find_first<CF_name>(name)) {
      const char *s = ep.get<CF_value>();
      if (cpp != nullptr) {
         if (s != nullptr) {
            cpp->emplace(s);
         } else {
            cpp->reset();
         }
      } else {
         parse_ulong_val(nullptr, val, type, s);
      }
   }

   DRETURN_VOID;
}

/**
 * @brief Seeks for a config attribute "name" holding a list of names and replaces *target with its value
 *
 * The value is split at blanks, tabs and commas; `none` gives no list. A value that cannot be parsed, such as
 * `none` beside other names, keeps the old list, as does an entry without a value.
 *
 * @tparam T the object type of the list
 * @tparam F the name field of T the names go into
 * @param lp_cfg The configuration list.
 * @param name The name of the configuration attribute.
 * @param[in,out] target the process-lifetime list of the master configuration to replace; the old list is freed
 */
template <typename T, auto F>
static void
chg_conf_list(const ocs::tom::ConstList<ocs::tom::CF> lp_cfg, const char *name, ocs::tom::ListData *&target) {
   DENTER(BASIS_LAYER);

   const auto ep = lp_cfg.find_first<CF_name>(name);
   const char *value = ep ? ep.get<CF_value>() : nullptr;
   if (value != nullptr) {
      try {
         auto names = ocs::tom::ListPtr<T>::template from_string<F>(value, " \t,", ocs::tom::NoneName::Empty);
         // the master configuration is a process-lifetime static, so it holds the raw list
         ocs::tom::free_raw_list(target);
         target = names.release();
      } catch (const ocs::tom::ListCoreError &) {
         // keep the old list, as on an error of lString2ListNone(); from_string() skips duplicate names
      }
   }

   DRETURN_VOID;
}

/**
 * @brief set the master configuration from its element
 *
 * @details
 * This function sets the master configuration from its element.
 *
 * @param lpCfg The configuration list.
 *
 * @note
 * MT-NOTE: setConfFromList() is not MT safe, caller needs LOCK_MASTER_CONF as write lock.
 */
static void
setConfFromList(const ocs::tom::ConstList<ocs::tom::CF> lpCfg) {
   DENTER(BASIS_LAYER);

   /* get following logging entries logged if log_info is selected */
   chg_conf_val(lpCfg, "loglevel", nullptr, &Master_Config.loglevel, ocs::CEntry::Type::TYPE_LOG);
   log_state_set_log_level(Master_Config.loglevel);

   chg_conf_val(lpCfg, "execd_spool_dir", &Master_Config.execd_spool_dir, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "mailer", &Master_Config.mailer, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "xterm", &Master_Config.xterm, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "load_sensor", &Master_Config.load_sensor, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "prolog", &Master_Config.prolog, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "epilog", &Master_Config.epilog, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "shell_start_mode", &Master_Config.shell_start_mode, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "login_shells", &Master_Config.login_shells, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "min_uid", nullptr, &Master_Config.min_uid, ocs::CEntry::Type::INT);
   chg_conf_val(lpCfg, "min_gid", nullptr, &Master_Config.min_gid, ocs::CEntry::Type::INT);
   chg_conf_val(lpCfg, "gid_range", &Master_Config.gid_range, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "port_range", &Master_Config.port_range, nullptr, ocs::CEntry::Type::NONE);

   chg_conf_list<ocs::tom::US, US_name>(lpCfg, "user_lists", Master_Config.user_lists);
   chg_conf_list<ocs::tom::US, US_name>(lpCfg, "xuser_lists", Master_Config.xuser_lists);
   chg_conf_list<ocs::tom::PR, PR_name>(lpCfg, "projects", Master_Config.projects);
   chg_conf_list<ocs::tom::PR, PR_name>(lpCfg, "xprojects", Master_Config.xprojects);

   chg_conf_val(lpCfg, "load_report_time", nullptr, &Master_Config.load_report_time, ocs::CEntry::Type::TIME);
   chg_conf_val(lpCfg, "enforce_project", &Master_Config.enforce_project, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "enforce_user", &Master_Config.enforce_user, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "max_unheard", nullptr, &Master_Config.max_unheard, ocs::CEntry::Type::TIME);
   chg_conf_val(lpCfg, "administrator_mail", &Master_Config.administrator_mail, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "mail_tag", &Master_Config.mail_tag, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "shepherd_cmd", &Master_Config.shepherd_cmd, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "qmaster_params", &Master_Config.qmaster_params, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "execd_params",  &Master_Config.execd_params, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "reporting_params",  &Master_Config.reporting_params, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "binding_params",  &Master_Config.binding_params, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "jsv_params",  &Master_Config.jsv_params, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "qlogin_daemon", &Master_Config.qlogin_daemon, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "qlogin_command", &Master_Config.qlogin_command, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "rsh_daemon", &Master_Config.rsh_daemon, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "rsh_command", &Master_Config.rsh_command, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "gdi_request_limits", &Master_Config.gdi_request_limits, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "rlogin_daemon", &Master_Config.rlogin_daemon, nullptr, ocs::CEntry::Type::NONE);
   chg_conf_val(lpCfg, "rlogin_command", &Master_Config.rlogin_command, nullptr, ocs::CEntry::Type::NONE);

   chg_conf_val(lpCfg, "reschedule_unknown", nullptr, &Master_Config.reschedule_unknown, ocs::CEntry::Type::TIME);

   chg_conf_val(lpCfg, "max_aj_instances", nullptr, &Master_Config.max_aj_instances, ocs::CEntry::Type::INT);
   chg_conf_val(lpCfg, "max_aj_tasks", nullptr, &Master_Config.max_aj_tasks, ocs::CEntry::Type::INT);
   chg_conf_val(lpCfg, "max_u_jobs", nullptr, &Master_Config.max_u_jobs, ocs::CEntry::Type::INT);
   chg_conf_val(lpCfg, "max_jobs", nullptr, &Master_Config.max_jobs, ocs::CEntry::Type::INT);
   chg_conf_val(lpCfg, "max_advance_reservations", nullptr, &Master_Config.max_advance_reservations, ocs::CEntry::Type::INT);
   chg_conf_val(lpCfg, "finished_jobs_keep_time", nullptr, &Master_Config.finished_jobs_keep_time, ocs::CEntry::Type::TIME);
   chg_conf_val(lpCfg, "finished_jobs_max", nullptr, &Master_Config.finished_jobs_max, ocs::CEntry::Type::INT);
   chg_conf_val(lpCfg, "auto_user_oticket", nullptr, &Master_Config.auto_user_oticket, ocs::CEntry::Type::INT);
   chg_conf_val(lpCfg, "auto_user_fshare", nullptr, &Master_Config.auto_user_fshare, ocs::CEntry::Type::INT);
   chg_conf_val(lpCfg, "auto_user_default_project", &Master_Config.auto_user_default_project, nullptr, ocs::CEntry::Type::TIME);
   chg_conf_val(lpCfg, "auto_user_delete_time", nullptr, &Master_Config.auto_user_delete_time, ocs::CEntry::Type::TIME);
   chg_conf_val(lpCfg, "delegated_file_staging", &Master_Config.delegated_file_staging, nullptr, ocs::CEntry::Type::TIME);
   chg_conf_val(lpCfg, "libjvm_path", &Master_Config.libjvm_path, nullptr, ocs::CEntry::Type::TIME);
   chg_conf_val(lpCfg, "additional_jvm_args", &Master_Config.additional_jvm_args, nullptr, ocs::CEntry::Type::TIME);
   chg_conf_val(lpCfg, "topology_file", &Master_Config.topology_file, nullptr, ocs::CEntry::Type::TIME);
   DRETURN_VOID;
}

/**
 * @brief Find a configuration entry by name
 *
 * @param name The name of the configuration element.
 * @param conf The array of configuration entries.
 *
 * @return A pointer to the configuration entry.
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
 * @brief Whether a `qmaster_params` token is one of the JSV settings that moved to `jsv_params`
 *
 * Up to 9.1 the tokens `jsv_timeout` and `jsv_threshold` of `qmaster_params` set the JSV
 * timeout and threshold. Since 9.2 they are the keys `timeout` and `threshold` of `jsv_params`
 * (CS-2568). The name is matched without regard to case, with or without a value, as
 * parse_int_param() did when the tokens still had an effect.
 *
 * @param token one `name[=value]` entry of `qmaster_params`
 * @return the key in `jsv_params` that replaces the token, or nullptr if the token is none of them
 */
static const char *ocs_conf_moved_jsv_param(const char *token) {
   static constexpr std::pair<const char *, const char *> moved[] = {
      {"jsv_timeout", "timeout"},
      {"jsv_threshold", "threshold"},
   };
   for (const auto &[old_name, new_key] : moved) {
      const size_t len = strlen(old_name);
      if (strncasecmp(token, old_name, len) == 0 && (token[len] == '=' || token[len] == '\0')) {
         return new_key;
      }
   }
   return nullptr;
}

/**
 * @brief Parse a number of milliseconds, a plain decimal integer
 *
 * Unlike parse_int_param(), it accepts nothing but digits: no sign, no time format such as
 * `0:0:5`, no unit and no hexadecimal or octal notation, and no value above INT_MAX.
 *
 * @param text the value as written in the configuration
 * @param[out] value receives the number, left unchanged when the text is invalid
 * @return true when the text was a valid number of milliseconds
 */
static bool ocs_conf_parse_milliseconds(const std::string &text, int &value) {
   if (text.empty() || text.front() < '0' || text.front() > '9') {
      return false;
   }
   int parsed = 0;
   const char *const end = text.data() + text.size();
   const auto [ptr, ec] = std::from_chars(text.data(), end, parsed);
   if (ec != std::errc{} || ptr != end) {
      return false;
   }
   value = parsed;
   return true;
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
 * @brief Parse the value of a numeric `KEY=value` entry of qmaster_params or execd_params strictly
 *
 * Replaces atoi() (CS-3438), which took "12x" as 12 and "x" as 0. An empty value, also the bare key, stays 0 as
 * before (CS-3408). Any other value that is not exactly one int is reported as a warning and @p default_value is
 * used instead.
 *
 * @param answer_list receives the warning
 * @param conf_name the configuration attribute, "qmaster_params" or "execd_params"
 * @param key the parameter name
 * @param value the text after the `=`
 * @param default_value the value used when @p value is no number
 * @return the number, or @p default_value
 */
static int
parse_param_number(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *const conf_name, const char *const key,
                   const char *const value, const int default_value) {
   if (int number = 0; *value == '\0' || ocs::uti::parse_number(value, number)) {
      return number;
   }
   answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING, MSG_CONF_INVALIDPARAM_SSI, conf_name,
                           key, default_value);
   return default_value;
}

/**
 * @brief merge global and local configuration
 *
 * @details
 * Merge the global and the local configuration into the compiled in defaults
 * and set the conf struct from the result.
 *
 * @param[out] answer_list receives error messages
 * @param progid the component asking, so component specific parameters are applied
 * @param cell_root the cell directory, used to build the compiled in defaults
 * @param global Global configuration, or an empty handle
 * @param local Local configuration, or an empty handle
 *
 * @return 0 on success, -2 if no global configuration, and the merged configuration list, also on -2
 *
 * @note
 * MT-NOTE: merge_configuration() is MT safe.
 */
std::pair<int, ocs::tom::ListPtr<ocs::tom::CF>>
merge_configuration(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const uint32_t progid, const char *cell_root,
                    const ocs::tom::ConstElement<ocs::tom::CONF> global,
                    const ocs::tom::ConstElement<ocs::tom::CONF> local) {
   DENTER(BASIS_LAYER);

   auto merged = sge_set_defined_defaults(cell_root);

   /* Merge global configuration */
   /*
   ** the error global == nullptr is not ignored
   ** handled later
   */
   if (global) {
      for (const auto elem : global.get<CONF_entries>()) {
         const auto ep2 = merged->find_first_nocase<CF_name>(elem.get<CF_name>());
         if (ep2) {
            ep2.set<CF_value>(elem.get<CF_value>());
         }
      }
   }


   /* Merge in local configuration */
   if (local) {
      for (const auto elem : local.get<CONF_entries>()) {
         const auto ep2 = merged->find_first_nocase<CF_name>(elem.get<CF_name>());
         if (ep2 && ep2.get<CF_local>()) {
            ep2.set<CF_value>(elem.get<CF_value>());
         }
      }
   }

   // one guard for the whole function: it is released wherever other code runs or the mconf_get_*()
   // getters take the read lock, and holds nothing on every return
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_WRITE);
   clean_conf();
   setConfFromList(*merged);
   conf_lock.unlock();

   /* put contents of qmaster_params and execd_params
      into some convenient global variables */
   {
      // the current entry of a *_params value, as a C string for the parse_*_param() helpers
      std::string param;
      const std::optional<std::string> qmaster_params = mconf_get_qmaster_params();
      const std::optional<std::string> execd_params = mconf_get_execd_params();
      const std::optional<std::string> reporting_params = mconf_get_reporting_params();
      const std::optional<std::string> binding_params = mconf_get_binding_params();
      const std::optional<std::string> jsv_params = mconf_get_jsv_params();
      uint32_t load_report_time = mconf_get_load_report_time();
#ifdef LINUX
      bool mtrace_before = qmaster_conf.enable_mtrace;
#endif

      conf_lock.lock();
      // every default comes from qmaster_params_t, so a removed token reverts.
      // It has to happen after mtrace_before was taken above, otherwise both are
      // always equal and removing ENABLE_MTRACE would never reach muntrace().
      qmaster_conf = {};

      for (ocs::uti::Tokenizer tok{ocs_conf_c_str(qmaster_params), PARAMS_DELIMITER};
           const auto token = tok.next();) {
         param.assign(*token);
         const char *const s = param.c_str();
         if (parse_bool_param(s, "FORBID_RESCHEDULE", &qmaster_conf.forbid_reschedule)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_SIGNAL", &qmaster_conf.prof_signal_thrd)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_SCHEDULER", &qmaster_conf.prof_scheduler_thrd)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_LISTENER", &qmaster_conf.prof_listener_thrd)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_WORKER", &qmaster_conf.prof_worker_thrd)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_DELIVER", &qmaster_conf.prof_deliver_thrd)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_TEVENT", &qmaster_conf.prof_tevent_thrd)) {
            continue;
         }
         if (parse_int_param(s, "STREE_SPOOL_INTERVAL", &qmaster_conf.spool_time, ocs::CEntry::Type::TIME)) {
            if (qmaster_conf.spool_time <= 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "STREE_SPOOL_INTERVAL",
                                       STREESPOOLTIMEDEF);
               qmaster_conf.spool_time = STREESPOOLTIMEDEF;
            }
            continue;
         }
         /* CS-1239: STREE_TICK_INTERVAL = seconds between share-tree decay
          * ticks. Out-of-range values (<= 0) reject + warn + fall back to
          * the default. Values above the upper bound are clamped silently
          * at read time in mconf_get_sharetree_tick_interval(). */
         /* CS-2680: matcher_cache_time = how long an entry of the matching
          * cache stays valid. 0 means it does not expire, as it does for
          * auto_user_delete_time; only a negative value is refused, with a
          * warning and the default. */
         if (parse_int_param(s, "matcher_cache_time", &qmaster_conf.matcher_cache_time, ocs::CEntry::Type::TIME)) {
            if (qmaster_conf.matcher_cache_time < 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "matcher_cache_time",
                                       MATCHER_CACHE_TIME_DEF);
               qmaster_conf.matcher_cache_time = MATCHER_CACHE_TIME_DEF;
            }
            continue;
         }
         if (parse_int_param(s, "STREE_TICK_INTERVAL", &qmaster_conf.sharetree_tick_interval, ocs::CEntry::Type::TIME)) {
            if (qmaster_conf.sharetree_tick_interval <= 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "STREE_TICK_INTERVAL",
                                       STREE_TICK_INTERVAL_DEF);
               qmaster_conf.sharetree_tick_interval = STREE_TICK_INTERVAL_DEF;
            }
            continue;
         }
         /* CS-1908: finished-job retention sweep-behaviour qmaster_params.
          * (Retention semantics keep_time / max are top-level global-config
          * attributes; see chg_conf_val above.) SWEEP_INTERVAL and SWEEP_BATCH
          * reject <= 0 and fall back to DEF. Values above the upper bound are
          * clamped silently at read time in their mconf_get accessors. */
         if (parse_int_param(s, "FINISHED_JOBS_SWEEP_INTERVAL", &qmaster_conf.finished_jobs_sweep_interval, ocs::CEntry::Type::TIME)) {
            if (qmaster_conf.finished_jobs_sweep_interval <= 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "FINISHED_JOBS_SWEEP_INTERVAL",
                                       FINISHED_JOBS_SWEEP_INTERVAL_DEF);
               qmaster_conf.finished_jobs_sweep_interval = FINISHED_JOBS_SWEEP_INTERVAL_DEF;
            }
            continue;
         }
         if (parse_int_param(s, "FINISHED_JOBS_SWEEP_BATCH", &qmaster_conf.finished_jobs_sweep_batch, ocs::CEntry::Type::INT)) {
            if (qmaster_conf.finished_jobs_sweep_batch <= 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "FINISHED_JOBS_SWEEP_BATCH",
                                       FINISHED_JOBS_SWEEP_BATCH_DEF);
               qmaster_conf.finished_jobs_sweep_batch = FINISHED_JOBS_SWEEP_BATCH_DEF;
            }
            continue;
         }
         if (parse_bool_param(s, "FORBID_APPERROR", &qmaster_conf.forbid_apperror)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_FORCED_QDEL", &qmaster_conf.enable_forced_qdel)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_SUP_GRP_EVAL", &qmaster_conf.enable_sup_grp_eval)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_ENFORCE_MASTER_LIMIT", &qmaster_conf.enable_enforce_master_limit)) {
            continue;
         }
         if (parse_bool_param(s, "__TEST_SLEEP_AFTER_REQUEST", &qmaster_conf.enable_test_sleep_after_request)) {
            continue;
         }
         if (parse_int_param(s, "__TEST_MIRROR_CALLBACK_ERROR",
                             &qmaster_conf.test_mirror_callback_error, ocs::CEntry::Type::INT)) {
            if (qmaster_conf.test_mirror_callback_error < 0) {
               qmaster_conf.test_mirror_callback_error = 0;
            }
            continue;
         }
         if (parse_string_param(s, "__TEST_FAULT", qmaster_conf.test_fault)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_FORCED_QDEL_IF_UNKNOWN", &qmaster_conf.enable_forced_qdel_if_unknown)) {
            continue;
         }
         if (parse_bool_param(s, "NOTIFY_EXECDS_ON_CONF_CHANGE", &qmaster_conf.notify_execds_on_conf_change)) {
            continue;
         }
         if (parse_bool_param(s, "ALLOW_ANY_SUBMITHOSTS", &qmaster_conf.allow_any_submithosts)) {
            continue;
         }
         if (parse_string_param(s, "AUTO_ADD_HOSTS", qmaster_conf.auto_add_hosts)) {
            // the rules are verified when the configuration is modified, see check_config()
            continue;
         }
         if (parse_time_param(s, "AUTO_REMOVE_HOSTS_AFTER",
                              &qmaster_conf.auto_remove_hosts_after)) {
            // the time is verified when the configuration is modified, see check_config()
            continue;
         }
#ifdef LINUX
         if (parse_bool_param(s, "ENABLE_MTRACE", &qmaster_conf.enable_mtrace)) {
            continue;
         }
#endif
         if (parse_time_param(s, "MONITOR_TIME", &qmaster_conf.monitor_time)) {
            continue;
         }
         if (const char *const value = match_param_key(s, "MAX_DYN_EC"); value != nullptr) {
            qmaster_conf.max_dynamic_event_clients =
                  parse_param_number(answer_list, "qmaster_params", "MAX_DYN_EC", value, DEFAULT_MAX_DYN_EC);
            continue;
         }
         if (parse_bool_param(s, "DISABLE_AUTO_RESCHEDULING", &qmaster_conf.disable_reschedule)) {
            continue;
         }
         if (parse_bool_param(s, "DISABLE_SECONDARY_DS", &qmaster_conf.disable_secondary_ds)) {
            continue;
         }
         if (parse_bool_param(s, "DISABLE_SECONDARY_DS_READER", &qmaster_conf.disable_secondary_ds_reader)) {
            continue;
         }
         if (parse_bool_param(s, "DISABLE_SECONDARY_DS_EXECD", &qmaster_conf.disable_secondary_ds_execd)) {
            continue;
         }
         if (parse_bool_param(s, "DISABLE_AUTOMATIC_SESSIONS", &qmaster_conf.disable_automatic_sessions)) {
            continue;
         }
         if (parse_int_param(s, "MAX_DS_DEVIATION", &qmaster_conf.max_ds_deviation, ocs::CEntry::Type::TIME)) {
            if (qmaster_conf.max_ds_deviation < 0 || qmaster_conf.max_ds_deviation > 5000) {
               qmaster_conf.max_ds_deviation = DEFAULT_DS_DEVIATION;
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "MAX_DS_DEVIATION", DEFAULT_DS_DEVIATION);
            }
            continue;
         }
         if (parse_int_param(s, "MAX_RSMAP_IDS", &qmaster_conf.max_rsmap_ids, ocs::CEntry::Type::INT)) {
            if (qmaster_conf.max_rsmap_ids < 0 || qmaster_conf.max_rsmap_ids > LIMIT_MAX_RSMAP_IDS) {
               qmaster_conf.max_rsmap_ids = DEFAULT_MAX_RSMAP_IDS;
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "MAX_RSMAP_IDS",
                                       DEFAULT_MAX_RSMAP_IDS);
            }
            continue;
         }
         if (parse_bool_param(s, "LOG_MONITOR_MESSAGE", &qmaster_conf.is_monitor_message)) {
            continue;
         }
         if (parse_bool_param(s, "SIMULATE_EXECDS", &qmaster_conf.simulate_execds)) {
            continue;
         }
         if (const char *const value = match_param_key(s, "SCHEDULER_TIMEOUT"); value != nullptr) {
            qmaster_conf.scheduler_timeout =
                  parse_param_number(answer_list, "qmaster_params", "SCHEDULER_TIMEOUT", value, 0);
            continue;
         }
         if (parse_int_param(s, "max_job_deletion_time", &qmaster_conf.max_job_deletion_time, ocs::CEntry::Type::TIME)) {
            if (qmaster_conf.max_job_deletion_time <= 0 || qmaster_conf.max_job_deletion_time > 5) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "qmaster_params", "max_job_deletion_time",
                                       3);
               qmaster_conf.max_job_deletion_time = 3;
            }
            continue;
         }
         if (parse_bool_param(s, "ENABLE_RESCHEDULE_KILL", &qmaster_conf.enable_reschedule_kill)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_RESCHEDULE_SLAVE", &qmaster_conf.enable_reschedule_slave)) {
            continue;
         }

         // if enabled does not change submit time when a job is rescheduled
         if (parse_bool_param(s, "OLD_RESCHEDULE_BEHAVIOR", &qmaster_conf.old_reschedule_behavior)) {
            continue;
         }

         // if enabled does not change submit time when a job array task is rescheduled
         if (parse_bool_param(s, "OLD_RESCHEDULE_BEHAVIOR_ARRAY_JOB", &qmaster_conf.old_reschedule_behavior_array_job)) {
            continue;
         }

         // CS-2568: jsv_threshold and jsv_timeout moved to jsv_params in 9.2. Here they have no
         // effect any more, which is reported whenever the configuration is applied, so a cluster
         // that still carries them does not lose its setting without a word.
         if (const char *jsv_key = ocs_conf_moved_jsv_param(s); jsv_key != nullptr) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                    MSG_CONF_PARAM_MOVED_SSSS, s, "qmaster_params", jsv_key, "jsv_params");
            continue;
         }
         // CS-2764: ENABLE_SUBMIT_LIB_PATH and ENABLE_SUBMIT_LD_PRELOAD have no effect any
         // more. The loader and interpreter variables of a submission reach the job, which
         // runs as its owner, and the shepherd drops them for the administrative procedures
         // which run as another user. Both are still parsed so that a configuration which
         // carries them is accepted.
         if (parse_bool_param(s, "ENABLE_SUBMIT_LIB_PATH", &qmaster_conf.enable_submit_lib_path)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_SUBMIT_LD_PRELOAD", &qmaster_conf.enable_submit_ld_preload)) {
            continue;
         }
         if (parse_string_param(s, "GPERF_NAME", qmaster_conf.gperf_name)) {
            continue;
         }
         if (parse_string_param(s, "GPERF_THREADS", qmaster_conf.gperf_threads)) {
            continue;
         }
         {
            std::string ijs_escape_char_val;
            if (parse_string_param(s, "ijs_escape_char", ijs_escape_char_val)) {
               if (ijs_escape_char_val == "none" || ijs_escape_char_val.empty()) {
                  qmaster_conf.s_ijs_escape_char = '\0';
               } else {
                  qmaster_conf.s_ijs_escape_char = ijs_escape_char_val[0];
               }
               continue;
            }
         }
         {
            std::string kv;
            if (parse_string_param(s, "ijs_keepalive_interval", kv)) {
               const int v =
                     parse_param_number(answer_list, "qmaster_params", "ijs_keepalive_interval", kv.c_str(), 60);
               qmaster_conf.s_ijs_keepalive_interval = (v >= 0) ? v : 60;
               continue;
            }
            if (parse_string_param(s, "ijs_keepalive_count", kv)) {
               const int v = parse_param_number(answer_list, "qmaster_params", "ijs_keepalive_count", kv.c_str(), 3);
               qmaster_conf.s_ijs_keepalive_count = (v > 0) ? v : 3;
               continue;
            }
            if (parse_string_param(s, "ijs_reconnect_timeout", kv)) {
               const int v = parse_param_number(answer_list, "qmaster_params", "ijs_reconnect_timeout", kv.c_str(), 0);
               qmaster_conf.s_ijs_reconnect_timeout = (v >= 0) ? v : 0;
               continue;
            }
         }
      }
      const std::string test_fault = qmaster_conf.test_fault;
      conf_lock.unlock();

      // only qmaster arms a fault point: a client that merges the configuration must not throw in its own copy
      // of a region (e.g. the client side of jsv_do_verify())
      if (component_get_component_id() == QMASTER) {
         ocs::uti::fault_point_arm(test_fault);
      }

#ifdef LINUX
      /* enable/disable GNU malloc library facility for recording of all
         memory allocation/deallocation
         requires MALLOC_TRACE in environment (see mtrace(3) under Linux) */
      if (qmaster_conf.enable_mtrace != mtrace_before) {
         if (qmaster_conf.enable_mtrace) {
            DPRINTF("ENABLE_MTRACE=true ---> mtrace()\n");
            mtrace();
         } else {
            DPRINTF("ENABLE_MTRACE=false ---> muntrace()\n");
            muntrace();
         }
      }
#endif

      conf_update_thread_profiling(nullptr);

      conf_lock.lock();
      // every default comes from execd_params_t, so a removed token reverts
      execd_conf = {};

      for (ocs::uti::Tokenizer tok{ocs_conf_c_str(execd_params), PARAMS_DELIMITER};
           const auto token = tok.next();) {
         param.assign(*token);
         const char *const s = param.c_str();
         if (parse_bool_param(s, "USE_QIDLE", &execd_conf.use_qidle)) {
            continue;
         }
         {
            if (const char *const keep_active_value = match_param_key(s, "KEEP_ACTIVE");
                keep_active_value != nullptr) {

               if (strncasecmp(keep_active_value, "ERROR", sizeof("ERROR")-1) == 0) {
                  execd_conf.keep_active = KEEP_ACTIVE_ERROR;
               } else if (strncasecmp(keep_active_value, TRUE_STR, sizeof(TRUE_STR)-1) == 0) {
                  execd_conf.keep_active = KEEP_ACTIVE_TRUE;
               } else {
                  execd_conf.keep_active = KEEP_ACTIVE_FALSE;
               }
               continue;
            }
         }
         {
            if (const char *const usage_collection_str = match_param_key(s, "USAGE_COLLECTION");
                usage_collection_str != nullptr) {

               if (strncasecmp(usage_collection_str, TRUE_STR, sizeof(TRUE_STR)-1) == 0) {
                  execd_conf.usage_collection = USAGE_COLLECTION_DEFAULT;
               } else if (strncasecmp(usage_collection_str, "PDC", sizeof("PDC")-1) == 0) {
                  execd_conf.usage_collection = USAGE_COLLECTION_PDC;
               } else if (strncasecmp(usage_collection_str, "HYBRID", sizeof("HYBRID")-1) == 0) {
                  execd_conf.usage_collection = USAGE_COLLECTION_HYBRID;
               } else {
                  execd_conf.usage_collection = USAGE_COLLECTION_NONE;
               }
               continue;
            }
         }
#if defined(WITH_EXTENSIONS)
         if (parse_bool_param(s, "ENABLE_MEM_DETAILS", &execd_conf.enable_mem_details)) {
            continue;
         }
#endif
         if (parse_time_param(s, "SCRIPT_TIMEOUT", &execd_conf.script_timeout)) {
            continue;
         }
         if (parse_time_param(s, "SYSTEMD_TIMEOUT", &execd_conf.systemd_timeout)) {
            // A value which cannot be parsed arrives here as zero, and so does an explicit zero.
            // Neither is a timeout anyone could want: it would leave the main loop waiting on
            // libsystemd's own 25 seconds per call.
            if (execd_conf.systemd_timeout == 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "execd_params", "SYSTEMD_TIMEOUT",
                                       SYSTEMD_TIMEOUT_DEFAULT);
               execd_conf.systemd_timeout = SYSTEMD_TIMEOUT_DEFAULT;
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
            execd_conf.memory_max_factor = factor;
            continue;
         }
         if (parse_bool_param(s, "SIMULATE_JOBS", &execd_conf.simulate_jobs)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_ADDGRP_KILL", &execd_conf.enable_addgrp_kill)) {
            continue;
         }
         if (parse_bool_param(s, "ACCT_RESERVED_USAGE", &execd_conf.acct_reserved_usage)) {
            continue;
         }
         if (parse_bool_param(s, "SHARETREE_RESERVED_USAGE", &execd_conf.sharetree_reserved_usage)) {
            continue;
         }
         if (parse_bool_param(s, "PROF_EXECD", &execd_conf.prof_execd_thrd)) {
            continue;
         }
         if (!strncasecmp(s, "NOTIFY_KILL", sizeof("NOTIFY_KILL")-1)) {
            if (!strcasecmp(s, "NOTIFY_KILL=default")) {
               execd_conf.notify_kill_type = 1;
            } else if (!strcasecmp(s, "NOTIFY_KILL=none")) {
               execd_conf.notify_kill_type = 2;
            } else if (!strncasecmp(s, "NOTIFY_KILL=", sizeof("NOTIFY_KILL=")-1)){
               execd_conf.notify_kill_type = 0;
               notify_kill.emplace(&(s[sizeof("NOTIFY_KILL")]));
            }
            continue;
         }
         if (!strncasecmp(s, "NOTIFY_SUSP", sizeof("NOTIFY_SUSP")-1)) {
            if (!strcasecmp(s, "NOTIFY_SUSP=default")) {
               execd_conf.notify_susp_type = 1;
            } else if (!strcasecmp(s, "NOTIFY_SUSP=none")) {
               execd_conf.notify_susp_type = 2;
            } else if (!strncasecmp(s, "NOTIFY_SUSP=", sizeof("NOTIFY_SUSP=")-1)){
               execd_conf.notify_susp_type = 0;
               notify_susp.emplace(&(s[sizeof("NOTIFY_SUSP")]));
            }
            continue;
         }
         if (parse_bool_param(s, "USE_QSUB_GID", &execd_conf.use_qsub_gid)) {
            continue;
         }
         if (const char *const value = match_param_key(s, "PTF_MAX_PRIORITY"); value != nullptr) {
            execd_conf.ptf_max_priority =
                  parse_param_number(answer_list, "execd_params", "PTF_MAX_PRIORITY", value, -999);
            continue;
         }
         if (const char *const value = match_param_key(s, "PTF_MIN_PRIORITY"); value != nullptr) {
            execd_conf.ptf_min_priority =
                  parse_param_number(answer_list, "execd_params", "PTF_MIN_PRIORITY", value, -999);
            continue;
         }
         if (parse_bool_param(s, "SET_LIB_PATH", &execd_conf.set_lib_path)) {
            continue;
         }
         if (parse_bool_param(s, "INHERIT_ENV", &execd_conf.inherit_env)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_HWLOC", &execd_conf.enable_hwloc)) {
            continue;
         }
         if (!strncasecmp(s, "PDC_INTERVAL", sizeof("PDC_INTERVAL")-1)) {
            uint32_t tmp_pdc_interval;

            if (!strcasecmp(s, "PDC_INTERVAL=NEVER")) {
               execd_conf.pdc_interval = PDC_DISABLED;
            } else if (!strcasecmp(s, "PDC_INTERVAL=PER_LOAD_REPORT")) {
               execd_conf.pdc_interval = sge_gmt32_to_gmt64(load_report_time);
            } else if (parse_time_param(s, "PDC_INTERVAL", &tmp_pdc_interval)) {
               execd_conf.pdc_interval = sge_gmt32_to_gmt64(tmp_pdc_interval);
            } else {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "execd_params", "PDC_INTERVAL", 1);
               execd_conf.pdc_interval = sge_gmt32_to_gmt64(1);
            }
            continue;
         }
         if (const char *const value = match_param_key(s, "S_DESCRIPTORS"); value != nullptr) {
            sge_strlcpy(execd_conf.s_descriptors, value, sizeof(execd_conf.s_descriptors));
            continue;
         }
         if (const char *const value = match_param_key(s, "H_DESCRIPTORS"); value != nullptr) {
            sge_strlcpy(execd_conf.h_descriptors, value, sizeof(execd_conf.h_descriptors));
            continue;
         }
         if (const char *const value = match_param_key(s, "S_MAXPROC"); value != nullptr) {
            sge_strlcpy(execd_conf.s_maxproc, value, sizeof(execd_conf.s_maxproc));
            continue;
         }
         if (const char *const value = match_param_key(s, "H_MAXPROC"); value != nullptr) {
            sge_strlcpy(execd_conf.h_maxproc, value, sizeof(execd_conf.h_maxproc));
            continue;
         }
         if (const char *const value = match_param_key(s, "S_MEMORYLOCKED"); value != nullptr) {
            sge_strlcpy(execd_conf.s_memorylocked, value, sizeof(execd_conf.s_memorylocked));
            continue;
         }
         if (const char *const value = match_param_key(s, "H_MEMORYLOCKED"); value != nullptr) {
            sge_strlcpy(execd_conf.h_memorylocked, value, sizeof(execd_conf.h_memorylocked));
            continue;
         }
         if (const char *const value = match_param_key(s, "S_LOCKS"); value != nullptr) {
            sge_strlcpy(execd_conf.s_locks, value, sizeof(execd_conf.s_locks));
            continue;
         }
         if (const char *const value = match_param_key(s, "H_LOCKS"); value != nullptr) {
            sge_strlcpy(execd_conf.h_locks, value, sizeof(execd_conf.h_locks));
            continue;
         }
         if (parse_bool_param(s, "IGNORE_NGROUPS_MAX_LIMIT", &execd_conf.ignore_ngroups_max_limit)) {
            continue;
         }
         if (parse_bool_param(s, "ENABLE_SYSTEMD", &execd_conf.enable_systemd)) {
            continue;
         }
      }
      conf_lock.unlock();

      /* If profiling configuration has changed,
         set_thread_prof_status_by_name has to be called for each thread
      */
      set_thread_prof_status_by_name("Execd Thread", execd_conf.prof_execd_thrd);

      conf_lock.lock();
      /* parse reporting parameters */
      // every default comes from reporting_params_t, so a removed token reverts
      reporting_conf = {};

      for (ocs::uti::Tokenizer tok{ocs_conf_c_str(reporting_params), PARAMS_DELIMITER};
           const auto token = tok.next();) {
         param.assign(*token);
         const char *const s = param.c_str();
         if (parse_bool_param(s, "accounting", &reporting_conf.do_accounting)) {
            continue;
         }
         if (parse_bool_param(s, "reporting", &reporting_conf.do_reporting)) {
            continue;
         }
         if (parse_bool_param(s, "monitoring", &reporting_conf.do_monitoring)) {
            continue;
         }
         if (parse_bool_param(s, "joblog", &reporting_conf.do_joblog)) {
            continue;
         }
         if (parse_int_param(s, "flush_time", &reporting_conf.reporting_flush_time, ocs::CEntry::Type::TIME)) {
            if (reporting_conf.reporting_flush_time <= 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "reporting_params", "flush_time",
                                       15);
               reporting_conf.reporting_flush_time = 15;
            }
            continue;
         }
         if (parse_int_param(s, "accounting_flush_time", &reporting_conf.accounting_flush_time, ocs::CEntry::Type::TIME)) {
            if (reporting_conf.accounting_flush_time < 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "reporting_params", "accounting_flush_time",
                                       -1);
               reporting_conf.accounting_flush_time = -1;
            }

            continue;
         }
         if (parse_bool_param(s, "sync_write", &reporting_conf.reporting_sync_write)) {
            continue;
         }
         if (parse_bool_param(s, "old_accounting", &reporting_conf.old_accounting)) {
            continue;
         }
         if (parse_bool_param(s, "old_reporting", &reporting_conf.old_reporting)) {
            continue;
         }
         if (parse_int_param(s, "sharelog", &reporting_conf.sharelog_time, ocs::CEntry::Type::TIME)) {
            continue;
         }
         if (parse_bool_param(s, "log_consumables", &reporting_conf.log_consumables)) {
            continue;
         }
         std::string usage_patterns_str;
         if (parse_string_param(s, "usage_patterns", usage_patterns_str)) {
            // check_config() in qmaster rejects invalid groups before they reach us.
            // A configuration spooled before that check existed can still contain
            // them: use the valid groups, the invalid ones are reported and left out.
            parse_usage_patterns_value(answer_list, usage_patterns_str.c_str(),
                                       reporting_conf.usage_patterns);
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
               reporting_conf.online_usage_vars = std::move(new_online_usage_vars);
            }
            continue;
         }
      }
      conf_lock.unlock();

      /* parse binding parameters */
      conf_lock.lock();

      // every default comes from binding_params_t, so a removed token reverts
      binding_conf = {};

      for (ocs::uti::Tokenizer tok{ocs_conf_c_str(binding_params), PARAMS_DELIMITER};
           const auto token = tok.next();) {
         param.assign(*token);
         const char *const s = param.c_str();
         if (parse_bool_param(s, "enabled", &binding_conf.is_binding_enabled)) {
            continue;
         }
         if (parse_bool_param(s, "implicit", &binding_conf.do_implicit_binding)) {
            continue;
         }
         if (parse_bool_param(s, "on_any_host", &binding_conf.schedule_on_any_host)) {
            continue;
         }
         std::string binding_mode_str;
         if (parse_string_param(s, "mode", binding_mode_str)) {
            if (binding_mode_str == "default" || binding_mode_str == "DEFAULT") {
               binding_conf.binding_mode = BINDING_MODE_DEFAULT;
            } else if (binding_mode_str == "ocs" || binding_mode_str == "OCS") {
               binding_conf.binding_mode = BINDING_MODE_OCS;
            } else if (binding_mode_str == "gcs" || binding_mode_str == "GCS") {
               binding_conf.binding_mode = BINDING_MODE_GCS;
            } else {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "binding_params", "mode", -1);
               binding_conf.binding_mode = BINDING_MODE_DEFAULT;
            }
            continue;
         }
         std::string default_binding_unit_str;
         if (parse_string_param(s, "default_unit", default_binding_unit_str)) {
            binding_conf.default_binding_unit = ocs::BindingUnit::from_string(default_binding_unit_str);

            if (binding_conf.default_binding_unit == ocs::BindingUnit::UNINITIALIZED) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "binding_params", "default_unit", -1);
               binding_conf.default_binding_unit = ocs::BindingUnit::CCORE;
               continue;
            }

            continue;
         }
         if (parse_string_param(s, "filter", binding_conf.binding_filter)) {
            if (const char *binding_filter_cstr = binding_conf.binding_filter.c_str();
                strcasecmp(binding_filter_cstr, NONE_STR) != 0 && strcasecmp(binding_filter_cstr, FIRST_CORE) != 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "binding_params", "filter", -1);
               binding_conf.binding_filter = NONE_STR;
               continue;
            }

            continue;
         }
      }
      conf_lock.unlock();

      /* parse JSV parameters */
      conf_lock.lock();

      // every default comes from jsv_params_t, so a removed key reverts (CS-2568)
      jsv_conf = {};

      for (ocs::uti::Tokenizer tok{ocs_conf_c_str(jsv_params), PARAMS_DELIMITER};
           const auto token = tok.next();) {
         param.assign(*token);
         const char *const s = param.c_str();
         // CS-2568: the server JSV; the qmaster checks the syntax before it stores a configuration
         if (parse_string_param(s, "url", jsv_conf.url)) {
            if (jsv_conf.url.empty()) {
               jsv_conf.url = JSV_URL_DEFAULT;
            }
            continue;
         }
         // CS-2568: qalter switches allowed while a server JSV is configured
         if (parse_string_param(s, "allowed_mod", jsv_conf.allowed_mod)) {
            if (jsv_conf.allowed_mod.empty()) {
               jsv_conf.allowed_mod = NONE_STR;
            }
            continue;
         }
         // CS-1700: seconds a JSV script may take to answer
         if (parse_int_param(s, "timeout", &jsv_conf.timeout, ocs::CEntry::Type::TIME)) {
            if (jsv_conf.timeout <= 0) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "jsv_params", "timeout", JSV_TIMEOUT_DEFAULT);
               jsv_conf.timeout = JSV_TIMEOUT_DEFAULT;
            }
            continue;
         }
         // CS-1701: JSV runtime in milliseconds above which a job is logged, 0 logs every job
         if (std::string threshold; parse_string_param(s, "threshold", threshold)) {
            if (!ocs_conf_parse_milliseconds(threshold, jsv_conf.threshold)) {
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING,
                                       MSG_CONF_INVALIDPARAM_SSI, "jsv_params", "threshold", JSV_THRESHOLD_DEFAULT);
               jsv_conf.threshold = JSV_THRESHOLD_DEFAULT;
            }
            continue;
         }
      }
      conf_lock.unlock();
   }

   if (!global) {
      WARNING(SFNMAX, MSG_CONF_NOCONFIGFROMMASTER);
      DRETURN(std::make_pair(-2, std::move(merged)));
   }

   DRETURN(std::make_pair(0, std::move(merged)));
}

/**
 * @brief The C string of a string setting for a log message, NONE_STR when it is not set
 *
 * @param value the setting
 * @return the setting's C string, valid as long as the setting is unchanged, or NONE_STR
 */
static const char *ocs_conf_str_or_none(const std::optional<std::string> &value) {
   return value ? value->c_str() : NONE_STR;
}

/**
 * @brief Print the master configuration, in debug mode only
 *
 * @note
 * MT-NOTE: sge_show_conf() is MT safe.
 */
void sge_show_conf() {
   DENTER(BASIS_LAYER);
   dstring dstr = DSTRING_INIT;

   // prevent logging function from writing to stderr but log into log file
   int old_verbose = log_state_get_log_verbose();
   log_state_set_log_verbose(0);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   INFO(MSG_CONF_USING_US, Master_Config.loglevel, "loglevel");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.execd_spool_dir), "execd_spool_dir");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.mailer), "mailer");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.xterm), "xterm");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.load_sensor), "load_sensor");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.prolog), "prolog");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.epilog), "epilog");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.shell_start_mode), "shell_start_mode");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.login_shells), "login_shells");
   INFO(MSG_CONF_USING_US, Master_Config.min_gid, "min_gid");
   INFO(MSG_CONF_USING_US, Master_Config.min_uid, "min_uid");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.gid_range), "gid_range");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.port_range), "port_range");
   INFO(MSG_CONF_USING_US, Master_Config.load_report_time, "load_report_time");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.enforce_project), "enforce_project");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.enforce_user), "enforce_user");
   INFO(MSG_CONF_USING_US, Master_Config.max_unheard, "max_unheard");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.administrator_mail), "administrator_mail");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.mail_tag), "mail_tag");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.shepherd_cmd), "shepherd_cmd");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.reporting_params), "reporting_params");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.binding_params), "binding_params");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.jsv_params), "jsv_params");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.qlogin_daemon), "qlogin_daemon");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.qlogin_command), "qlogin_command");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.rsh_daemon), "rsh_daemon");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.rsh_command), "rsh_command");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.gdi_request_limits), "gdi_request_limits");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.rlogin_daemon), "rlogin_daemon");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.rlogin_command), "rlogin_command");
   INFO(MSG_CONF_USING_US, Master_Config.reschedule_unknown, "reschedule_unknown");
   INFO(MSG_CONF_USING_US, Master_Config.max_aj_instances, "max_aj_instances");
   INFO(MSG_CONF_USING_US, Master_Config.max_aj_tasks, "max_aj_tasks");
   INFO(MSG_CONF_USING_US, Master_Config.max_u_jobs, "max_u_jobs");
   INFO(MSG_CONF_USING_US, Master_Config.max_jobs, "max_jobs");
   INFO(MSG_CONF_USING_US, Master_Config.max_advance_reservations, "max_advance_reservations");
   INFO(MSG_CONF_USING_US, Master_Config.auto_user_oticket, "auto_user_oticket");
   INFO(MSG_CONF_USING_US, Master_Config.auto_user_fshare, "auto_user_fshare");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.auto_user_default_project), "auto_user_default_project");
   INFO(MSG_CONF_USING_US, Master_Config.auto_user_delete_time, "auto_user_delete_time");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.delegated_file_staging), "delegated_file_staging");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.libjvm_path), "libjvm_path");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.additional_jvm_args), "additional_jvm_args");

   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.qmaster_params), "qmaster_params");
   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.execd_params), "execd_params");

   userset_list_append_to_dstring(ocs::tom::ConstList<ocs::tom::US>(Master_Config.user_lists), &dstr);
   INFO(MSG_CONF_USING_SS, sge_dstring_get_string(&dstr), "user_lists");
   sge_dstring_clear(&dstr);

   userset_list_append_to_dstring(ocs::tom::ConstList<ocs::tom::US>(Master_Config.xuser_lists), &dstr);
   INFO(MSG_CONF_USING_SS, sge_dstring_get_string(&dstr), "xuser_lists");
   sge_dstring_clear(&dstr);

   prj_list_append_to_dstring(ocs::tom::ConstList<ocs::tom::PR>(Master_Config.projects), &dstr);
   INFO(MSG_CONF_USING_SS, sge_dstring_get_string(&dstr), "projects");
   sge_dstring_clear(&dstr);

   prj_list_append_to_dstring(ocs::tom::ConstList<ocs::tom::PR>(Master_Config.xprojects), &dstr);
   INFO(MSG_CONF_USING_SS, sge_dstring_get_string(&dstr), "xprojects");
   sge_dstring_clear(&dstr);

   INFO(MSG_CONF_USING_SS, ocs_conf_str_or_none(Master_Config.topology_file), "topology_file");

   conf_lock.unlock();

   // reset to original setting
   log_state_set_log_verbose(old_verbose);

   sge_dstring_free(&dstr);

   DRETURN_VOID;
}

/**
 * @brief Free the whole master configuration and reset every setting to "not set"
 *
 * @note
 * MT-NOTE: clean_conf() is not MT safe, caller needs LOCK_MASTER_CONF as write lock.
 */
static void clean_conf() {
   DENTER(BASIS_LAYER);

   ocs::tom::free_raw_list(Master_Config.user_lists);
   ocs::tom::free_raw_list(Master_Config.xuser_lists);
   ocs::tom::free_raw_list(Master_Config.projects);
   ocs::tom::free_raw_list(Master_Config.xprojects);

   // the strings release their memory with the assignment, the raw lists were freed above
   Master_Config = {};

   DRETURN_VOID;
}

/**
 * @brief Enable or disable profiling for threads
 *
 * Follows the actual
 * global config, qmaster_params.
 *
 * If no thread name (nullptr pointer) is given, profiling information of all
 * threads is updated.
 * If a name is given, all threads with that name are updated.
 *
 * @param thread_name Thread name, nullptr for all threads.
 */
void conf_update_thread_profiling(const char *thread_name) {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   if (thread_name == nullptr) {
      set_thread_prof_status_by_name("Signal Thread", qmaster_conf.prof_signal_thrd);
      set_thread_prof_status_by_name("Scheduler Thread", qmaster_conf.prof_scheduler_thrd);
      set_thread_prof_status_by_name("Listener Thread", qmaster_conf.prof_listener_thrd);
      set_thread_prof_status_by_name("Worker Thread", qmaster_conf.prof_worker_thrd);
      set_thread_prof_status_by_name("Event Master Thread", qmaster_conf.prof_deliver_thrd);
      set_thread_prof_status_by_name("TEvent Thread", qmaster_conf.prof_tevent_thrd);
   } else {
      if (strcmp(thread_name, "Signal Thread") == 0) {
         set_thread_prof_status_by_name("Signal Thread", qmaster_conf.prof_signal_thrd);
      } else if (strcmp(thread_name, "Scheduler Thread") == 0) {
         set_thread_prof_status_by_name("Scheduler Thread", qmaster_conf.prof_scheduler_thrd);
      } else if (strcmp(thread_name, "Listener Thread") == 0) {
         set_thread_prof_status_by_name("Listener Thread", qmaster_conf.prof_listener_thrd);
      } else if (strcmp(thread_name, "Worker Thread") == 0) {
         set_thread_prof_status_by_name("Worker Thread", qmaster_conf.prof_worker_thrd);
      } else if (strcmp(thread_name, "Event Master Thread") == 0) {
         set_thread_prof_status_by_name("Event Master Thread", qmaster_conf.prof_deliver_thrd);
      } else if (strcmp(thread_name, "TEvent Thread") == 0) {
         set_thread_prof_status_by_name("TEvent Thread", qmaster_conf.prof_tevent_thrd);
      }
   }
   conf_lock.unlock();
   DRETURN_VOID;
}

/**
 * @brief Remove trailing blanks and tabs from a configuration value
 *
 * The std::string counterpart of sge_strip_trailing_blanks().
 *
 * @param[in,out] str the value to strip; no value is left as it is
 */
static void ocs_strip_trailing_blanks(std::optional<std::string> &str) {
   if (str) {
      const auto pos = str->find_last_not_of(" \t");
      str->erase(pos == std::string::npos ? 0 : pos + 1);
   }
}

/**
 * @brief The `execd_spool_dir` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_execd_spool_dir() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.execd_spool_dir;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `mailer` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_mailer() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.mailer;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `xterm` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_xterm() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.xterm;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `load_sensor` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_load_sensor() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.load_sensor;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `prolog` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_prolog() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.prolog;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `epilog` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_epilog() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.epilog;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `shell_start_mode` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_shell_start_mode() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.shell_start_mode;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `login_shells` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_login_shells() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.login_shells;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `min_uid` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_min_uid() {
   DENTER(BASIS_LAYER);

   uint32_t min_uid;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   min_uid = Master_Config.min_uid;

   conf_lock.unlock();
   DRETURN(min_uid);
}

/**
 * @brief The `min_gid` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_min_gid() {
   DENTER(BASIS_LAYER);

   uint32_t min_gid;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   min_gid = Master_Config.min_gid;

   conf_lock.unlock();
   DRETURN(min_gid);
}

/**
 * @brief The `load_report_time` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_load_report_time() {
   DENTER(BASIS_LAYER);

   uint32_t load_report_time;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   load_report_time = Master_Config.load_report_time;

   conf_lock.unlock();
   DRETURN(load_report_time);
}

/**
 * @brief The `max_unheard` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_max_unheard() {
   DENTER(BASIS_LAYER);

   uint32_t max_unheard;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   max_unheard = Master_Config.max_unheard;

   conf_lock.unlock();
   DRETURN(max_unheard);
}

/**
 * @brief The `loglevel` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_loglevel() {
   DENTER(BASIS_LAYER);

   uint32_t loglevel;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   loglevel = Master_Config.loglevel;

   conf_lock.unlock();
   DRETURN(loglevel);
}

/**
 * @brief The `enforce_project` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_enforce_project() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.enforce_project;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `enforce_user` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_enforce_user() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.enforce_user;

   conf_lock.unlock();
   DRETURN(ret);
}


/**
 * @brief The `administrator_mail` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_administrator_mail() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.administrator_mail;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `mail_tag` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_mail_tag() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.mail_tag;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `user_lists` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured list, owned by the caller; an empty handle if none is configured
 */
ocs::tom::ListPtr<ocs::tom::US> mconf_get_user_lists() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   auto user_lists = ocs::tom::ConstList<ocs::tom::US>(Master_Config.user_lists).clone("user_lists");

   conf_lock.unlock();
   DRETURN(user_lists);
}

/**
 * @brief The `xuser_lists` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured list, owned by the caller; an empty handle if none is configured
 */
ocs::tom::ListPtr<ocs::tom::US> mconf_get_xuser_lists() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   auto xuser_lists = ocs::tom::ConstList<ocs::tom::US>(Master_Config.xuser_lists).clone("xuser_lists");

   conf_lock.unlock();
   DRETURN(xuser_lists);
}

/**
 * @brief The `projects` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured list, owned by the caller; an empty handle if none is configured
 */
ocs::tom::ListPtr<ocs::tom::PR> mconf_get_projects() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   auto projects = ocs::tom::ConstList<ocs::tom::PR>(Master_Config.projects).clone("projects");

   conf_lock.unlock();
   DRETURN(projects);
}

/**
 * @brief The `xprojects` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured list, owned by the caller; an empty handle if none is configured
 */
ocs::tom::ListPtr<ocs::tom::PR> mconf_get_xprojects() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   auto xprojects = ocs::tom::ConstList<ocs::tom::PR>(Master_Config.xprojects).clone("xprojects");

   conf_lock.unlock();
   DRETURN(xprojects);
}

/**
 * @brief The `shepherd_cmd` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_shepherd_cmd() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.shepherd_cmd;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `qmaster_params` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_qmaster_params() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.qmaster_params;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `execd_params` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_execd_params() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.execd_params;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `reporting_params` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_reporting_params() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.reporting_params;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `binding_params` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_binding_params() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.binding_params;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `jsv_params` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_jsv_params() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.jsv_params;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `gid_range` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_gid_range() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.gid_range;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `port_range` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_port_range() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.port_range;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `qlogin_daemon` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_qlogin_daemon() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.qlogin_daemon;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `qlogin_command` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_qlogin_command() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.qlogin_command;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `rsh_daemon` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_rsh_daemon() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.rsh_daemon;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief Set the `is_new_config` setting of the master configuration
 *
 * Takes the master configuration write lock.
 *
 * @param new_config the new value
 */
void mconf_set_new_config(bool new_config) {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_WRITE);

   is_new_config = new_config;

   conf_lock.unlock();
   DRETURN_VOID;
}

/* make chached values from configuration invalid. */
/**
 * @brief The `is_new_config` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_is_new_config() {
   DENTER(BASIS_LAYER);

   bool is;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   is = is_new_config;

   conf_lock.unlock();
   DRETURN(is);
}

/**
 * @brief The `rsh_command` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_rsh_command() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.rsh_command;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `url` of the `jsv_params` of the master configuration (CS-2568)
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the server JSV url, #JSV_URL_DEFAULT unless configured
 */
std::optional<std::string> mconf_get_jsv_url() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = jsv_conf.url;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `allowed_mod` of the `jsv_params` of the master configuration (CS-2568)
 *
 * The configuration separates the switches by `;`, because `jsv_params` itself is separated
 * by commas. The copy separates them by commas, as the `jsv_allowed_mod` attribute did, so
 * that the callers can keep splitting it there.
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the allowed switches, comma separated, or NONE; unless configured
 *         #JSV_ALLOWED_MOD_DEFAULT with its `;` turned into commas
 */
std::optional<std::string> mconf_get_jsv_allowed_mod() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::string allowed = jsv_conf.allowed_mod;

   conf_lock.unlock();

   std::replace(allowed.begin(), allowed.end(), ';', ',');
   std::optional<std::string> ret = std::move(allowed);
   DRETURN(ret);
}

/**
 * @brief The `gdi_request_limits` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 * Trailing blanks and tabs are removed from the copy.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_gdi_request_limits() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.gdi_request_limits;

   conf_lock.unlock();
   ocs_strip_trailing_blanks(ret);
   DRETURN(ret);
}

/**
 * @brief The `rlogin_daemon` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_rlogin_daemon() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.rlogin_daemon;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `rlogin_command` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_rlogin_command() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.rlogin_command;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `reschedule_unknown` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_reschedule_unknown() {
   DENTER(BASIS_LAYER);

   uint32_t reschedule_unknown;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   reschedule_unknown = Master_Config.reschedule_unknown;

   conf_lock.unlock();
   DRETURN(reschedule_unknown);
}

/**
 * @brief The `max_aj_instances` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_max_aj_instances() {
   DENTER(BASIS_LAYER);

   uint32_t max_aj_instances;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   max_aj_instances = Master_Config.max_aj_instances;

   conf_lock.unlock();
   DRETURN(max_aj_instances);
}

/**
 * @brief The `max_aj_tasks` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_max_aj_tasks() {
   DENTER(BASIS_LAYER);

   uint32_t max_aj_tasks;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   max_aj_tasks = Master_Config.max_aj_tasks;

   conf_lock.unlock();
   DRETURN(max_aj_tasks);
}

/**
 * @brief The `max_u_jobs` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_max_u_jobs() {
   DENTER(BASIS_LAYER);

   uint32_t max_u_jobs;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   max_u_jobs = Master_Config.max_u_jobs;

   conf_lock.unlock();
   DRETURN(max_u_jobs);
}

/**
 * @brief The `max_jobs` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_max_jobs() {
   DENTER(BASIS_LAYER);

   uint32_t max_jobs;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   max_jobs = Master_Config.max_jobs;

   conf_lock.unlock();
   DRETURN(max_jobs);
}

/**
 * @brief The `max_advance_reservations` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_max_advance_reservations() {
   DENTER(BASIS_LAYER);

   uint32_t max_advance_reservations;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   max_advance_reservations = Master_Config.max_advance_reservations;

   conf_lock.unlock();
   DRETURN(max_advance_reservations);
}

/* CS-1908: retention "age at which a finished ja_task is prunable", in seconds.
 * 0 disables the time dimension (retention bounded only by finished_jobs_max).
 * Default 0 = feature off. Top-level global-config attribute. */
/**
 * @brief The `finished_jobs_keep_time` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_finished_jobs_keep_time() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   const uint32_t value = Master_Config.finished_jobs_keep_time;

   conf_lock.unlock();
   DRETURN(value);
}

/* CS-1908: retention global count ceiling across master_job_list. 0 disables
 * the count dimension (retention bounded only by finished_jobs_keep_time).
 * Default 0 = feature off. Top-level global-config attribute. */
/**
 * @brief The `finished_jobs_max` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_finished_jobs_max() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   const uint32_t value = Master_Config.finished_jobs_max;

   conf_lock.unlock();
   DRETURN(value);
}

/**
 * @brief The `auto_user_fshare` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_auto_user_fshare() {
   DENTER(BASIS_LAYER);

   uint32_t auto_user_fshare;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   auto_user_fshare = Master_Config.auto_user_fshare;

   conf_lock.unlock();
   DRETURN(auto_user_fshare);
}

/**
 * @brief The `auto_user_oticket` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_auto_user_oticket() {
   DENTER(BASIS_LAYER);

   uint32_t auto_user_oticket;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   auto_user_oticket = Master_Config.auto_user_oticket;

   conf_lock.unlock();
   DRETURN(auto_user_oticket);
}

/**
 * @brief The `auto_user_default_project` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_auto_user_default_project() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.auto_user_default_project;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `auto_user_delete_time` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_auto_user_delete_time() {
   DENTER(BASIS_LAYER);

   uint32_t auto_user_delete_time;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   auto_user_delete_time = Master_Config.auto_user_delete_time;

   conf_lock.unlock();
   DRETURN(auto_user_delete_time);
}

/**
 * @brief The `delegated_file_staging` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_delegated_file_staging() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = Master_Config.delegated_file_staging;

   conf_lock.unlock();
   DRETURN(ret);
}


/* params */
/**
 * @brief The `is_monitor_message` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_is_monitor_message() {
   DENTER(BASIS_LAYER);

  bool is;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   is = qmaster_conf.is_monitor_message;

   conf_lock.unlock();
   DRETURN(is);
}

/**
 * @brief The `use_qidle` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_use_qidle() {
   DENTER(BASIS_LAYER);

   bool idle;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   idle = execd_conf.use_qidle;

   conf_lock.unlock();
   DRETURN(idle);
}

/**
 * @brief The `forbid_reschedule` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_forbid_reschedule() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.forbid_reschedule;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `forbid_apperror` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_forbid_apperror() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.forbid_apperror;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `acct_reserved_usage` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_acct_reserved_usage() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.acct_reserved_usage;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `sharetree_reserved_usage` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_sharetree_reserved_usage() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.sharetree_reserved_usage;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `keep_active` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
keep_active_t mconf_get_keep_active() {
   DENTER(BASIS_LAYER);

   keep_active_t ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.keep_active;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `usage_collection` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
usage_collection_t mconf_get_usage_collection() {
   DENTER(BASIS_LAYER);

   usage_collection_t ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = execd_conf.usage_collection;
   conf_lock.unlock();

   DRETURN(ret);
}

/**
 * @brief The `enable_mem_details` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_mem_details() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.enable_mem_details;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `enable_addgrp_kill` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_addgrp_kill() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.enable_addgrp_kill;
   conf_lock.unlock();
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
/**
 * @brief The `pdc_interval` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint64_t mconf_get_pdc_interval() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   uint64_t ret = execd_conf.pdc_interval;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `enable_reschedule_kill` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_reschedule_kill() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.enable_reschedule_kill;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `enable_reschedule_slave` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_reschedule_slave() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.enable_reschedule_slave;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `old_reschedule_behavior` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_old_reschedule_behavior() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.old_reschedule_behavior;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `GPERF_NAME` setting from `qmaster_params`
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
std::string mconf_get_gperf_name() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   std::string ret = qmaster_conf.gperf_name;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `GPERF_THREADS` setting from `qmaster_params`
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
std::string mconf_get_gperf_threads() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   std::string ret = qmaster_conf.gperf_threads;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `old_reschedule_behavior_array_job` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_old_reschedule_behavior_array_job() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.old_reschedule_behavior_array_job;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `simulate_execds` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_simulate_execds() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.simulate_execds;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `simulate_jobs` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_simulate_jobs() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.simulate_jobs;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `ptf_max_priority` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
long mconf_get_ptf_max_priority() {
   DENTER(BASIS_LAYER);

   long ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.ptf_max_priority;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `ptf_min_priority` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
long mconf_get_ptf_min_priority() {
   DENTER(BASIS_LAYER);

   long ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.ptf_min_priority;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `use_qsub_gid` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_use_qsub_gid() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.use_qsub_gid;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `notify_susp_type` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_notify_susp_type() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.notify_susp_type;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `notify_susp` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_notify_susp() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = notify_susp;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `notify_kill_type` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_notify_kill_type() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.notify_kill_type;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `notify_kill` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, no value when it is not set
 */
std::optional<std::string> mconf_get_notify_kill() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::optional<std::string> ret = notify_kill;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `disable_reschedule` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_disable_reschedule() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.disable_reschedule;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `disable_secondary_ds` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_disable_secondary_ds() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.disable_secondary_ds;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `disable_secondary_ds_reader` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_disable_secondary_ds_reader() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.disable_secondary_ds_reader;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `disable_secondary_ds_execd` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_disable_secondary_ds_execd() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.disable_secondary_ds_execd;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `disable_automatic_sessions` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_disable_automatic_session() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.disable_automatic_sessions;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `scheduler_timeout` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_scheduler_timeout() {
   DENTER(BASIS_LAYER);

   int timeout;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   timeout = qmaster_conf.scheduler_timeout;

   conf_lock.unlock();
   DRETURN(timeout);
}

/**
 * @brief Set the `max_dynamic_event_clients` setting of the master configuration
 *
 * Takes the master configuration write lock.
 *
 * @param value the new value
 */
void mconf_set_max_dynamic_event_clients(int value) {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_WRITE);

   qmaster_conf.max_dynamic_event_clients = value;

   conf_lock.unlock();
   DRETURN_VOID;
}

/**
 * @brief The maximum number of dynamic event clients of the master configuration
 *
 * @return the `max_dynamic_event_clients` value from `qmaster_params`
 */
int mconf_get_max_dynamic_event_clients() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.max_dynamic_event_clients;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The maximum number of ids of an RSMAP complex
 *
 * @return the configured maximum
 */
int mconf_get_max_rsmap_ids() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = max_rsmap_ids;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `set_lib_path` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_set_lib_path() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.set_lib_path;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `inherit_env` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_inherit_env() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.inherit_env;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `enable_hwloc` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_hwloc() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   const bool ret = execd_conf.enable_hwloc;
   conf_lock.unlock();

   DRETURN(ret);
}

// spooling interval in seconds
/**
 * @brief The `spool_time` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_spool_time() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.spool_time;

   conf_lock.unlock();
   DRETURN(ret);
}

/* CS-1239: share-tree decay tick interval in seconds, as used by the
 * Timed Event Thread decay task. Returns the configured qmaster_params
 * STREE_TICK_INTERVAL value, clamped into
 * [STREE_TICK_INTERVAL_MIN, STREE_TICK_INTERVAL_MAX]. The configured
 * value defaults to STREE_TICK_INTERVAL_DEF if not set. */
/**
 * @brief The `sharetree_tick_interval` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
/**
 * @brief The `matcher_cache_time` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * A change to it affects subsequent expiry checks and does **not** invalidate
 * the matching cache: it governs how long an entry is valid, not what matches.
 *
 * @return the configured number of seconds; 0 means an entry does not expire
 */
int mconf_get_matcher_cache_time() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   int value = qmaster_conf.matcher_cache_time;
   conf_lock.unlock();

   if (value < 0) {
      value = MATCHER_CACHE_TIME_DEF;
   }

   DRETURN(value);
}

/**
 * @brief The sharetree tick interval of the master configuration
 *
 * @return the configured interval, clamped to the range STREE_TICK_INTERVAL_MIN to STREE_TICK_INTERVAL_MAX
 */
int mconf_get_sharetree_tick_interval() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   int value = qmaster_conf.sharetree_tick_interval;
   conf_lock.unlock();

   if (value < STREE_TICK_INTERVAL_MIN) {
      value = STREE_TICK_INTERVAL_MIN;
   } else if (value > STREE_TICK_INTERVAL_MAX) {
      value = STREE_TICK_INTERVAL_MAX;
   }

   DRETURN(value);
}

/* CS-1908: retention sweep tick interval in seconds. Dedicated to CS-1908 —
 * NOT shared with sharetree_tick_interval. Clamped into [MIN, MAX] at read time. */
/**
 * @brief The `finished_jobs_sweep_interval` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_finished_jobs_sweep_interval() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   int value = qmaster_conf.finished_jobs_sweep_interval;
   conf_lock.unlock();

   if (value < FINISHED_JOBS_SWEEP_INTERVAL_MIN) {
      value = FINISHED_JOBS_SWEEP_INTERVAL_MIN;
   } else if (value > FINISHED_JOBS_SWEEP_INTERVAL_MAX) {
      value = FINISHED_JOBS_SWEEP_INTERVAL_MAX;
   }

   DRETURN(value);
}

/* CS-1908: retention sweep per-tick prune cap enforcing R18. When the
 * eligible-prune queue exceeds this cap, overflow defers to subsequent ticks.
 * Clamped into [MIN, MAX] at read time. */
/**
 * @brief The `finished_jobs_sweep_batch` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_finished_jobs_sweep_batch() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   int value = qmaster_conf.finished_jobs_sweep_batch;
   conf_lock.unlock();

   if (value < FINISHED_JOBS_SWEEP_BATCH_MIN) {
      value = FINISHED_JOBS_SWEEP_BATCH_MIN;
   } else if (value > FINISHED_JOBS_SWEEP_BATCH_MAX) {
      value = FINISHED_JOBS_SWEEP_BATCH_MAX;
   }

   DRETURN(value);
}

/**
 * @brief The `max_ds_deviation` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_max_ds_deviation() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.max_ds_deviation;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `monitor_time` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_monitor_time() {
   DENTER(BASIS_LAYER);

   uint32_t monitor;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   monitor = qmaster_conf.monitor_time;

   conf_lock.unlock();
   DRETURN(monitor);

}

/**
 * @brief The `do_accounting` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_do_accounting() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.do_accounting;

   conf_lock.unlock();
   DRETURN(ret);

}

/**
 * @brief The `do_reporting` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_do_reporting() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.do_reporting;

   conf_lock.unlock();
   DRETURN(ret);

}

/**
 * @brief The `do_monitoring` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_do_monitoring() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.do_monitoring;

   conf_lock.unlock();
   DRETURN(ret);

}

/**
 * @brief The `do_joblog` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_do_joblog() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.do_joblog;

   conf_lock.unlock();
   DRETURN(ret);

}

/**
 * @brief The `reporting_flush_time` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_reporting_flush_time() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.reporting_flush_time;

   conf_lock.unlock();
   DRETURN(ret);

}

/**
 * @brief The `accounting_flush_time` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_accounting_flush_time() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.accounting_flush_time;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * Return whether accounting / reporting / monitoring files are to be flushed
 * with fsync(2) before close. Controlled by the reporting_params sub-option
 * sync_write; defaults to false. See CS-2411 for the NFSv3 "Stale file handle"
 * scenario that motivates this option.
 */
/**
 * @brief The `reporting_sync_write` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_reporting_sync_write() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   bool ret = reporting_conf.reporting_sync_write;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `old_accounting` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_old_accounting() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.old_accounting;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `old_reporting` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_old_reporting() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.old_reporting;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `sharelog_time` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_sharelog_time() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.sharelog_time;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `log_consumables` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_log_consumables() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.log_consumables;

   conf_lock.unlock();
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

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.usage_patterns;

   conf_lock.unlock();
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
parse_usage_patterns_value(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *value,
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
 * Used both by `check_config()` in qmaster (pre-commit rejection of bad
 * configurations from `qconf -Mconf`) and by #merge_configuration
 * (parse-time defence in depth).
 *
 * @param[out] answer_list receives the explanation when the value is rejected
 * @param value the `online_usage` value to parse; nullptr and the empty
 *              string are the disabled case and are valid
 * @param[out] out_vars receives the parsed tokens; its content is unspecified
 *                      when the function fails
 * @return true when the whole value was accepted
 */
bool
parse_online_usage_value(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *value,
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
/**
 * @brief The `online_usage_vars` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
std::vector<std::string> mconf_get_online_usage_vars() {
   DENTER(BASIS_LAYER);

   std::vector<std::string> ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = reporting_conf.online_usage_vars;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `enable_forced_qdel` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_forced_qdel() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.enable_forced_qdel;

   conf_lock.unlock();
   DRETURN(ret);

}

/**
 * @brief The `enable_sup_grp_eval` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_sup_grp_eval() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   bool ret = false;
#if defined(WITH_EXTENSIONS)
   ret = qmaster_conf.enable_sup_grp_eval;
#endif
   conf_lock.unlock();
   DRETURN(ret);

}

/**
 * @brief Set the `enable_sup_grp_eval` setting of the master configuration
 *
 * Takes the master configuration write lock.
 *
 * @param value the new value
 *
 * @note The assignment is compiled only with `WITH_EXTENSIONS`. Without it the
 *       call still takes the write lock and then does nothing.
 */
void mconf_set_enable_sup_grp_eval(bool value) {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_WRITE);
#if defined(WITH_EXTENSIONS)
   qmaster_conf.enable_sup_grp_eval = value;
#endif
   conf_lock.unlock();
   DRETURN_VOID;
}

/**
 * @brief The `enable_enforce_master_limit` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_enforce_master_limit() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = qmaster_conf.enable_enforce_master_limit;
   conf_lock.unlock();
   DRETURN(ret);

}

/**
 * @brief The `enable_test_sleep_after_request` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_test_sleep_after_request() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = qmaster_conf.enable_test_sleep_after_request;
   conf_lock.unlock();
   DRETURN(ret);

}

/**
 * @brief Get the value of the test parameter `__TEST_MIRROR_CALLBACK_ERROR`.
 *
 * Whenever the value changes, each qmaster internal mirror thread fails that many of its
 * following event callbacks on purpose, see mir_produce_callback_failure().
 *
 * @return The number of callbacks to fail, 0 if the parameter is not set.
 */
int mconf_get_test_mirror_callback_error() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   int ret = qmaster_conf.test_mirror_callback_error;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `enable_forced_qdel_if_unknown` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_forced_qdel_if_unknown() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = qmaster_conf.enable_forced_qdel_if_unknown;
   conf_lock.unlock();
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
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   bool ret = qmaster_conf.notify_execds_on_conf_change;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * Whether any host which can reach the qmaster counts as a submit host.
 *
 * It grants what a submit host is granted and no more. Requests which ask for an admin
 * host are unaffected, and so is everything which is decided by the user rather than by
 * the host the request came from.
 *
 * @return true when any reachable host counts as a submit host
 */
bool mconf_get_allow_any_submithosts() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = qmaster_conf.allow_any_submithosts;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `AUTO_ADD_HOSTS` setting of the master configuration
 *
 * The rules which let a host add itself to the cluster as an execution host when its
 * execution daemon registers. An empty value switches the automatic adding of hosts off,
 * which is the default. See ocs::AutoAddHosts for the syntax of the rules.
 *
 * @return the rules as they are configured, empty when there are none
 */
std::string mconf_get_auto_add_hosts() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   std::string ret = qmaster_conf.auto_add_hosts;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `AUTO_REMOVE_HOSTS_AFTER` setting of the master configuration
 *
 * How long an execution host which added itself to the cluster may stay silent before it is
 * removed again. 0, which is the default, switches the automatic removal off. A host which an
 * administrator added is never removed, however long it has been unreachable.
 *
 * @return the time in seconds, 0 when the automatic removal is switched off
 */
uint32_t mconf_get_auto_remove_hosts_after() {
   DENTER(BASIS_LAYER);

   uint32_t ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = qmaster_conf.auto_remove_hosts_after;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `ignore_ngroups_max_limit` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_ignore_ngroups_max_limit() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = execd_conf.ignore_ngroups_max_limit;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `enable_systemd` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_systemd() {
   DENTER(BASIS_LAYER);

   bool ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = execd_conf.enable_systemd;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `enable_submit_lib_path` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_submit_lib_path() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.enable_submit_lib_path;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `enable_submit_ld_preload` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_get_enable_submit_ld_preload() {
   DENTER(BASIS_LAYER);

   int ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = qmaster_conf.enable_submit_ld_preload;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `max_job_deletion_time` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_max_job_deletion_time() {
   DENTER(BASIS_LAYER);

   int deletion_time;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   deletion_time = qmaster_conf.max_job_deletion_time;

   conf_lock.unlock();
   DRETURN(deletion_time);
}

/**
 * @brief The `h_descriptors` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, "UNDEFINED" when it is not set
 */
std::string mconf_get_h_descriptors() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::string ret = execd_conf.h_descriptors;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `s_descriptors` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, "UNDEFINED" when it is not set
 */
std::string mconf_get_s_descriptors() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::string ret = execd_conf.s_descriptors;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `h_maxproc` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, "UNDEFINED" when it is not set
 */
std::string mconf_get_h_maxproc() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::string ret = execd_conf.h_maxproc;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `s_maxproc` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, "UNDEFINED" when it is not set
 */
std::string mconf_get_s_maxproc() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::string ret = execd_conf.s_maxproc;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `h_memorylocked` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, "UNDEFINED" when it is not set
 */
std::string mconf_get_h_memorylocked() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::string ret = execd_conf.h_memorylocked;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `s_memorylocked` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, "UNDEFINED" when it is not set
 */
std::string mconf_get_s_memorylocked() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::string ret = execd_conf.s_memorylocked;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `h_locks` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, "UNDEFINED" when it is not set
 */
std::string mconf_get_h_locks() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::string ret = execd_conf.h_locks;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `s_locks` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return a copy of the configured value, "UNDEFINED" when it is not set
 */
std::string mconf_get_s_locks() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   std::string ret = execd_conf.s_locks;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `threshold` of the `jsv_params` of the master configuration (CS-1701)
 *
 * A job whose server JSV verification takes longer than this is logged; 0 logs every job.
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the threshold in milliseconds, #JSV_THRESHOLD_DEFAULT unless configured
 */
int mconf_get_jsv_threshold() {
   DENTER(BASIS_LAYER);

   int threshold;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   threshold = jsv_conf.threshold;

   conf_lock.unlock();
   DRETURN(threshold);
}

/**
 * @brief The `timeout` of the `jsv_params` of the master configuration (CS-1700)
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the seconds a JSV script may take to answer, #JSV_TIMEOUT_DEFAULT unless configured
 */
int mconf_get_jsv_timeout() {
   DENTER(BASIS_LAYER);

   int timeout;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   timeout = jsv_conf.timeout;

   conf_lock.unlock();
   DRETURN(timeout);
}

/**
 * @brief The `systemd_timeout` setting of the master configuration
 *
 * It bounds one systemd call of the execution daemon, in seconds. Every call is synchronous and
 * is made from the main loop, so it also bounds how long a systemd which has stopped answering
 * can hold up the daemon.
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_systemd_timeout() {
   DENTER(BASIS_LAYER);

   uint32_t ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.systemd_timeout;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `memory_max_factor` setting of the master configuration
 *
 * On a host with systemd, sge_shepherd sets MemoryMax and MemoryHigh of the job scope to the hard
 * and soft memory limits of the job multiplied by this factor. 0 means that neither is set.
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured factor, 0 or at least 1
 */
double mconf_get_memory_max_factor() {
   DENTER(BASIS_LAYER);

   double ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.memory_max_factor;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `script_timeout` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
uint32_t mconf_get_script_timeout() {
   DENTER(BASIS_LAYER);

   uint32_t ret;

   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   ret = execd_conf.script_timeout;

   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `do_monitoring` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
std::tuple<uint32_t, bool, bool> mconf_get_monitoring_options() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);

   auto ret =  std::make_tuple(qmaster_conf.monitor_time, qmaster_conf.is_monitor_message, reporting_conf.do_monitoring);

   conf_lock.unlock();
   DRETURN(ret);
}

/** @brief Returns true if binding is enabled
 *
 * This value is cached in the assignment structure for the scheduler to avoid calling this function.
 */
/**
 * @brief The `is_binding_enabled` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_is_binding_enabled() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   bool ret = binding_conf.is_binding_enabled;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `do_implicit_binding` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_do_implicit_binding() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   bool ret = binding_conf.do_implicit_binding;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `schedule_on_any_host` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
bool mconf_schedule_on_any_host() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   bool ret = binding_conf.schedule_on_any_host;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `binding_mode` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
binding_mode_t mconf_get_binding_mode() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   binding_mode_t ret = binding_conf.binding_mode;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `default_binding_unit` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
ocs::BindingUnit::Unit mconf_get_default_binding_unit() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ocs::BindingUnit::Unit ret = binding_conf.default_binding_unit;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `binding_filter` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
std::string mconf_get_binding_filter() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   std::string ret = binding_conf.binding_filter;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `topology_file` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value, an empty string when it is not set
 */
std::string mconf_get_topology_file() {
   DENTER(BASIS_LAYER);
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   std::string ret = Master_Config.topology_file.value_or(std::string{});
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `s_ijs_escape_char` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
char mconf_get_ijs_escape_char() {
   DENTER(BASIS_LAYER);

   char ret;
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = qmaster_conf.s_ijs_escape_char;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `s_ijs_keepalive_interval` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_ijs_keepalive_interval() {
   DENTER(BASIS_LAYER);

   int ret;
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = qmaster_conf.s_ijs_keepalive_interval;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `s_ijs_keepalive_count` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_ijs_keepalive_count() {
   DENTER(BASIS_LAYER);

   int ret;
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = qmaster_conf.s_ijs_keepalive_count;
   conf_lock.unlock();
   DRETURN(ret);
}

/**
 * @brief The `s_ijs_reconnect_timeout` setting of the master configuration
 *
 * Takes the master configuration read lock, so the value is a consistent
 * snapshot even while a new configuration is being applied.
 *
 * @return the configured value
 */
int mconf_get_ijs_reconnect_timeout() {
   DENTER(BASIS_LAYER);

   int ret;
   ocs::uti::ScopedLock conf_lock(LOCK_MASTER_CONF, LOCK_READ);
   ret = qmaster_conf.s_ijs_reconnect_timeout;
   conf_lock.unlock();
   DRETURN(ret);
}

