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
 * @brief The scheduler configuration: cached access to what `qconf -msconf` sets
 *
 * The configuration itself lives in the master list as a single element.
 * #config_pos_type caches the parsed form of the attributes that would
 * otherwise be re-parsed on every read.
 *
 * Two kinds of state live here and must not be confused:
 *
 * - the configuration, guarded by the `Sched_Conf_Lock` mutex and shared by
 *   every thread, and
 * - #sc_state_t, which is **thread local** and holds what one scheduling run
 *   accumulates - counters, the message stores, and per run overrides such as
 *   the one #sconf_enable_schedd_job_info sets.
 *
 * @see sge_schedd_conf.h
 */

#include <cstring>
#include <pthread.h>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

#include "tom/ocs_Types.h"

#include "uti/ocs_ScopedLock.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_Tokenizer.h"
#include "uti/sge_lock.h"
#include "uti/sge_log.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_parse_num_par.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/ocs_Alloc.h"
#include "uti/sge_string.h"

#include "sched/msg_schedd.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_usage.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/ocs_parse_util.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_PARA.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "sgeobj/tom/ocs_tom_SC.h"
#include "sgeobj/tom/ocs_tom_SME.h"
#include "sgeobj/tom/ocs_tom_UA.h"

#include "msg_common.h"
#include "uti/sge.h"

/******************************************************
 *
 * All configuration values are stored in one
 * master list: Master_Sched_Config_List. This list
 * has only one element: the config element (SC).
 *
 * The configuration is stored in a list due to the
 * current configuration handling in the system. There
 * are methods outside this module, which need complete
 * access to the list. Therefore a method exists to
 * access the whole configuration:
 *
 * - sconf_get_config_list
 *     (returns a pointer to the list
 *
 * It should only be used, when there is no
 * other way. Usualy the values in the configuration
 * should be accessed via access-function. The module
 * validates the configuration, when it is changed, and
 * pre-computes some values to return them in the right
 * way.
 *
 * If the configuration is changed directly in the
 * list without using
 *                "sconf_set_config"
 * , the
 *               "sconf_validate_config"
 * needs to be called to ensure that the internal data
 * is updated.
 *
 * The access is not thread save. The current implementation
 * of the configuration does not allow an easy way to
 * make it thread save. But if only access functions
 * are used it should be easy to make this module thread
 * save, when the configuration is made thread save.
 *
 ******************************************************/



/**
 * @name Compiled in defaults of the scheduler configuration
 *
 * Not every attribute has its default here. The pairs whose second member
 * starts with `_` are the same value twice: once as the text an administrator
 * sees and once as the number the code computes with. **They have to be kept
 * in sync by hand.**
 * @{
 */
#define DEFAULT_LOAD_ADJUSTMENTS_DECAY_TIME "0:7:30"        ///< `load_adjustment_decay_time`, as text
#define _DEFAULT_LOAD_ADJUSTMENTS_DECAY_TIME 7*60+30        ///< the same, in seconds
#define DEFAULT_LOAD_FORMULA                "np_load_avg"   ///< `load_formula`: sort hosts by normalised load average
#define SCHEDULE_TIME                       "0:0:15"        ///< `schedule_interval`, as text
#define _SCHEDULE_TIME                      15              ///< the same, in seconds
#define REPRIORITIZE_INTERVAL               "0:0:0"         ///< `reprioritize_interval`, as text; 0 switches it off
#define REPRIORITIZE_INTERVAL_I             0               ///< the same, in seconds
#define MAXUJOBS                            0               ///< `maxujobs`: jobs per user; 0 is unlimited
#define MAXGJOBS                            0               ///< jobs in the cluster; 0 is unlimited
#define SCHEDD_JOB_INFO                     "true"          ///< `schedd_job_info`: keep a reason message per pending job
#define DEFAULT_DURATION                    INFINITY_STR    ///< `default_duration`, as text; must stay in sync with #DEFAULT_DURATION_I
#define DEFAULT_DURATION_I                  600             ///< the same, in seconds
#define DEFAULT_DURATION_OFFSET             60              ///< seconds added to a job's duration when reserving
/** @} */

/**
 * multithreading support, thread local
 **/

static pthread_key_t sc_state_key;

static pthread_once_t sc_once = PTHREAD_ONCE_INIT;

/* a scheduling configuration structure which is stored thread local */
/**
 * @brief What one scheduling thread accumulates during a run
 *
 * Thread local, so several scheduler threads never share it. `sc_state_init`
 * resets it at the start of a run.
 */
struct sc_state_t {
   qs_state_t queue_state;              ///< whether queue state is fully evaluated or only approximated
   bool       global_load_correction;   ///< apply load correction for jobs that just started
   int        schedd_job_info;          ///< thread local override of `schedd_job_info`; see #sconf_get_schedd_job_info
   bool       host_order_changed;       ///< the host sort order has to be recomputed
   int        last_dispatch_type;       ///< what the previous dispatch was, so the next can reuse work
   int        search_alg[SCHEDD_PE_ALG_MAX]; ///< stores the weighting for the different algorithms
   int        scheduled_pe_jobs;        ///< counts the dispatched pe jobs
   int        scheduled_fast_jobs;      ///< counts the dispatched sequential jobs
   double     decay_constant;           ///< used in the share tree
   ocs::tom::ElementData *sme;                      ///< Job scheduling informations store if not disabled
   ocs::tom::ElementData *tmp_sme;                  ///< the same, for the run in progress
   bool mes_schedd_info;                ///< write scheduling information into logfile
   int log_schedd_info;                 ///< write scheduling information into logfile
};

/**
 * @brief Resets the thread local structure
 *
 * resets the thread local structure, which collects information during
 * a scheduling run.
 *
 * @param state the thread local structure
 *
 * @note MT-NOTE: sc_state_init() is MT safe
 */
static void sc_state_init(sc_state_t *state) {
   state->queue_state = QS_STATE_FULL;
   state->global_load_correction = true;
   state->schedd_job_info = SCHEDD_JOB_INFO_FALSE;
   state->host_order_changed = true;
   state->last_dispatch_type = 0;
   state->search_alg[SCHEDD_PE_LOW_FIRST] = 0;
   state->search_alg[SCHEDD_PE_HIGH_FIRST] = 0;
   state->search_alg[SCHEDD_PE_BINARY] = 0;
   state->scheduled_fast_jobs = 0;
   state->scheduled_pe_jobs = 0;
   state->decay_constant = 0.0;
   /* temp data for scheduler messages */
   state->sme = nullptr;
   state->tmp_sme = nullptr;
   state->mes_schedd_info = false;
   state->log_schedd_info = 0;
}

/**
 * @brief Release the scheduling state of an exiting thread
 *
 * Registered with `pthread_key_create()`; the state was made with ocs::uti::create() by GET_SPECIFIC.
 * `sme` and `tmp_sme` are not released here.
 *
 * @param state the thread's sc_state_t
 */
static void sc_state_destroy(void *state) {
   auto *sc_state = static_cast<sc_state_t *>(state);
   ocs::uti::destroy(sc_state);
}

static void
sc_thread_local_once_init() {
   pthread_key_create(&sc_state_key, &sc_state_destroy);
}


static void sc_mt_init() {
   pthread_once(&sc_once, sc_thread_local_once_init);
}

/// Runs the one time initialiser from its constructor, so the pthread key exists before main()
class ScThreadInit {
public:
   /// Triggers the one time initialiser
   ScThreadInit() {
      sc_mt_init();
   }
};

// although not used the constructor call has the side effect to initialize the pthread_key => do not delete
static ScThreadInit sc_obj{};

/*-----*/
/* end */
/*-----*/

/**
 * @brief Parses one entry of the scheduler `params` attribute
 *
 * Adds the parsed setting to `param_list` and validates it. Returns true when
 * the entry was understood, false with a message in `answer_list` otherwise.
 *
 * @see `sconf_eval_set_profiling`
 */
typedef bool (*setParam_func)(ocs::tom::List<ocs::tom::PARA> param_list, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                              const char *param);

/**
 * specifies an array of valid parameters and its validation functions
 */
struct parameters_t {
      const char* name;       ///< the key as it is written in `params`, e.g. `PROFILE`
      setParam_func setParam; ///< the function that parses and validates its value
};

/**
 * @brief Lock and precomputed settings of the scheduler configuration
 *
 * The `c_*` members hold values that would otherwise be parsed again on every
 * read.
 *
 * @note Add a default to the initializer of #pos whenever a member is added.
 */
struct config_pos_type {
   pthread_mutex_t  mutex;                           ///< guards every member below; the accessors take it, never the caller

   int c_is_schedd_job_info;                         ///< cached `schedd_job_info` mode, so the common case needs no parsing
   uint32_t s_duration_offset;                       ///< cached `DURATION_OFFSET` from `params`, in seconds
   ocs::tom::ListData *c_schedd_job_info_range;                   ///< cached parsed range of `schedd_job_info`
   ocs::tom::ListData *c_halflife_decay_list;                     ///< cached parsed `halflife_decay_list`
   ocs::tom::ListData *c_params;                                  ///< cached parsed `params`
   uint32_t c_default_duration;                      ///< cached `default_duration`, in seconds

   bool new_config;                                  ///< identifies an update in the configuration
};

static bool schedd_profiling = false;
static bool current_serf_do_monitoring = false;
static schedd_pe_algorithm  pe_algorithm = SCHEDD_PE_AUTO;

static void ocs_sconf_reset_cache();

static ocs::tom::ConstElement<ocs::tom::SC> ocs_sconf_elem();

static ocs::tom::Element<ocs::tom::SC> ocs_sconf_elem_rw();

static bool is_config_set();
static const char * get_algorithm();
static const char *get_schedule_interval_str();
static const char *get_load_adjustment_decay_time_str();
static const char *reprioritize_interval_str();
static const char *get_halflife_decay_list_str();
static const char *get_default_duration_str();
static ocs::tom::ConstList<ocs::tom::UA> get_usage_weight_list();
static ocs::tom::ConstList<ocs::tom::CE> get_job_load_adjustments();
static const char* get_load_formula();

static bool
sconf_eval_set_profiling(ocs::tom::List<ocs::tom::PARA> param_list, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                         const char *param);

static bool
sconf_eval_set_monitoring(ocs::tom::List<ocs::tom::PARA> param_list, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                          const char *param);

static bool
sconf_eval_set_duration_offset(ocs::tom::List<ocs::tom::PARA> param_list, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                               const char *param);

static bool
sconf_eval_set_pe_range_alg(ocs::tom::List<ocs::tom::PARA> param_list, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                            const char *param);

static char policy_hierarchy_enum2char(policy_type_t value);

static policy_type_t policy_hierarchy_char2enum(char character);

static int policy_hierarchy_verify_value(const char* value);

/* array structure. pre-init. Make sure that a default value is added
 * when the config_pos_type is edited
 */
static config_pos_type pos = {PTHREAD_MUTEX_INITIALIZER,
                       SCHEDD_JOB_INFO_UNDEF, 0, nullptr, nullptr, nullptr, std::numeric_limits<uint32_t>::max(),

                       false};

/*
 * a list of all valid "params" parameters
 *
 * The implementation has a problem. If an entry is removed, its setting is not
 * changed, but it should be turned off. This means we have to turn everything off,
 * before we work on the params
 */
/// The keys the scheduler `params` attribute accepts, and what parses each
const parameters_t params[] = {
   {"PROFILE",         sconf_eval_set_profiling},
   {"MONITOR",         sconf_eval_set_monitoring},
   {"DURATION_OFFSET", sconf_eval_set_duration_offset},
   {"PE_RANGE_ALG",    sconf_eval_set_pe_range_alg},
   {NONE_STR,          nullptr},
   {nullptr,           nullptr}
};

/// The letters a `policy_hierarchy` value is spelled with: override, functional, share tree
const char *const policy_hierarchy_chars = "OFS";

/* SG: TODO: should be const */
/// The two attributes a `job_load_adjustments` entry is parsed into
int load_adjustment_fields[] = { CE_name, CE_stringval, 0 };
/* SG: TODO: should be const */
/// The two attributes a `usage_weight_list` entry is parsed into
int usage_fields[] = { UA_name, UA_value, 0 };
/// Delimiters of the `name=value,name=value` lists parsed here
const char *delis[] = {"=", ",", ""};
/// The longest text of `usage_weight_list` and `job_load_adjustments` the validation accepts
static constexpr std::size_t OCS_SCONF_LIST_MAX_TEXT = 1023;

/**
 * @brief The text form of a list attribute of the scheduler configuration, of any length
 *
 * Used for error messages about a list that could not be printed; the text printed before the error is kept.
 *
 * @param lp the list, e.g. the job load adjustments (`CE`) or the usage weights (`UA`)
 * @param fields the fields to print, ended by 0
 * @return the list as `name=value,...`; `NONE` for a nullptr list, as uni_print_list() prints it
 */
static std::string ocs_sconf_list_string(const ocs::tom::ConstRawList lp, const int *fields) {
   ocs::OutputBuffer out;
   uni_print_list(out, lp, fields, delis, 0);
   return std::string(out.view());
}

/**
 * @brief The text form of a list attribute of the scheduler configuration for the log, of any length
 *
 * @param lp the list, e.g. the job load adjustments (`CE`) or the usage weights (`UA`)
 * @param fields the fields to print, ended by 0
 * @return the list as `name=value,...`; `NONE` for a nullptr list; an empty text if the list cannot be printed,
 *         as the fixed size buffer held before (CS-3559)
 */
static std::string ocs_sconf_list_text(const ocs::tom::ConstRawList lp, const int *fields) {
   ocs::OutputBuffer out;
   if (uni_print_list(out, lp, fields, delis, 0) != 0) {
      return {};
   }
   return std::string(out.view());
}

/**
 * @brief Whether a list attribute of the scheduler configuration is valid for the validation
 *
 * A list is refused if it cannot be printed or if its text is longer than #OCS_SCONF_LIST_MAX_TEXT bytes, the
 * limit the validation has always applied.
 *
 * @param lp the list, e.g. the job load adjustments (`CE`) or the usage weights (`UA`)
 * @param fields the fields to print, ended by 0
 * @return true if the list can be printed and its text is within the limit
 */
static bool ocs_sconf_list_fits(const ocs::tom::ConstRawList lp, const int *fields) {
   ocs::OutputBuffer out;
   return uni_print_list(out, lp, fields, delis, 0) == 0 && out.view().size() <= OCS_SCONF_LIST_MAX_TEXT;
}

/**
 * @brief Resets the values cached from the configuration
 *
 * Is needed when a new configuration is set.
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(write)
 */
static void ocs_sconf_reset_cache() {
   pos.c_is_schedd_job_info = SCHEDD_JOB_INFO_UNDEF;
   ocs::tom::free_raw_list(pos.c_schedd_job_info_range);
   ocs::tom::free_raw_list(pos.c_halflife_decay_list);
   ocs::tom::free_raw_list(pos.c_params);
   pos.c_default_duration = DEFAULT_DURATION_I;
}

/**
 * @brief The scheduler configuration element
 *
 * The element is always complete: every source yields a full SC object,
 * and the qmaster rejects a reduced one in the modify request.
 *
 * @return the configuration, or nullptr if none is set; the getters return
 *         their default then
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to hold the Sched_Conf_Lock
 */
static ocs::tom::ConstElement<ocs::tom::SC> ocs_sconf_elem() {
   // the master list is a process-lifetime global and holds SC elements only;
   // read on the scheduler hot path, so the handle is made without a check
   return ocs::DataStore::master_list<SGE_TYPE_SCHEDD_CONF>().front();
}

/**
 * @brief The scheduler configuration element, for a change
 *
 * @return the configuration, or an empty handle if none is set
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to hold the Sched_Conf_Lock
 */
static ocs::tom::Element<ocs::tom::SC> ocs_sconf_elem_rw() {
   // the master list is a process-lifetime global and holds SC elements only
   return ocs::DataStore::master_list_rw<SGE_TYPE_SCHEDD_CONF>().front();
}

/**
 * @brief Overwrites the existing configuration
 *
 * - validates the new configuration
 * - precalculates some values and caches them
 * - and sets the new configuration, if the validation worked
 * An empty @p config deletes the current configuration.
 *
 * If the validation fails, the previous configuration stays (or a default
 * one is installed if there was none) and @p config is left with the caller.
 *
 * @param[in,out] config new configuration (SC); taken over, i.e. left empty, on success
 * @param answer_list error messages
 *
 * @return true, if it worked SG TODO: use a internal eval config function and not the external one.
 *
 * @note MT-NOTE: is MT-safe, uses LOCK_SCHED_CONF(write)
 */
bool sconf_set_config(ocs::tom::ListPtr<ocs::tom::SC> &config, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   // the new configuration goes into the master list for the validation; the previous one is kept aside
   auto store = ocs::DataStore::replace_master_list<SGE_TYPE_SCHEDD_CONF>(std::move(config));

   guard.unlock();
   const bool ret = sconf_validate_config_(answer_list);
   guard.lock();

   if (ret) {
      // the configuration now belongs to the master list, the previous one is freed
      store.reset();
   } else {
      // the previous configuration goes back into the master list, the rejected one back to the caller
      config = ocs::DataStore::replace_master_list<SGE_TYPE_SCHEDD_CONF>(std::move(store));
      if (!ocs::DataStore::master_list<SGE_TYPE_SCHEDD_CONF>()) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_WARNING, SFNMAX, MSG_USE_DEFAULT_CONFIG);

         auto default_list = ocs::tom::ListPtr<ocs::tom::SC>::create("schedd config list");
         default_list->push_back(sconf_create_default());
         // the slot held nullptr: nothing comes back
         ocs::DataStore::replace_master_list<SGE_TYPE_SCHEDD_CONF>(std::move(default_list)).reset();
      }
      guard.unlock();
      sconf_validate_config_(nullptr);
      guard.lock();
   }

   guard.unlock();
   DRETURN(ret);
}


/**
 * @brief Does the configured `load_formula` name only existing complex entries?
 *
 * @param[out] answer_list receives the reason the formula was rejected
 * @param centry_list the complex entries the formula may refer to (CE), may be an empty handle
 *
 * @return true when the formula is usable
 *
 * @note MT-NOTE:  is MT safe, uses LOCK_SCHED_CONF(read)
 */
bool sconf_is_valid_load_formula(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                 const ocs::tom::ConstList<ocs::tom::CE> centry_list) {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   const auto schedd_conf = ocs_sconf_elem();
   const char *load_formula = schedd_conf.get<SC_load_formula>();
   sge_strip_blanks((char *)load_formula);
   bool is_valid = validate_load_formula(load_formula, answer_list, centry_list, SGE_ATTR_LOAD_FORMULA);

   guard.unlock();
   DRETURN(is_valid);
}

/**
 * @brief Verify that the job load adjustments name complex attributes and their values fit their types (CS-2916)
 *
 * The scheduler adds an adjustment to the load value of the attribute it names; a name that is no complex attribute
 * adjusts nothing. Checked when the configuration is changed, not when it is read from the spool or the event
 * mirror, so that a stored configuration that predates the check still loads. Fills a copy of the list in.
 *
 * @param adjustments the job load adjustments of a configuration (CE), may be an empty handle
 * @param[out] answer_list receives the reason the list was rejected
 * @param master_centry_list the defined complex attributes; an empty handle skips the check
 * @return true when every adjustment is usable
 */
bool sconf_verify_job_load_adjustments(const ocs::tom::ConstList<ocs::tom::CE> adjustments,
                                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                       const ocs::tom::ConstList<ocs::tom::CE> master_centry_list) {
   DENTER(TOP_LAYER);
   if (adjustments == nullptr || master_centry_list == nullptr) {
      DRETURN(true);
   }
   auto copy = adjustments.clone("");
   DRETURN(centry_list_fill_request(*copy, answer_list, master_centry_list, true, false, false) == 0);
}

/**
 * @brief Returns a default configuration
 *
 * Creates a default configuration, but does not change the current
 * active configuration. A set config has to be used to make the
 * current configuration the active one.
 *
 * @return default configuration (SC), owned by the caller
 *
 * @note MT-NOTE: is MT-safe, does not use global variables
 */
ocs::tom::ElementPtr<ocs::tom::SC> sconf_create_default() {
   DENTER(TOP_LAYER);

   auto ep = ocs::tom::ElementPtr<ocs::tom::SC>::create();

   ep->set<SC_algorithm>("default");
   ep->set<SC_schedule_interval>(SCHEDULE_TIME);
   ep->set<SC_maxujobs>(MAXUJOBS);

   ep->set<SC_queue_sort_method>(QSM_LOAD);

   const auto added = ep->emplace_back_in<SC_job_load_adjustments, CE_name>("np_load_avg");
   added.set<CE_stringval>("0.50");

   ep->set<SC_load_adjustment_decay_time>(
                     DEFAULT_LOAD_ADJUSTMENTS_DECAY_TIME);
   ep->set<SC_load_formula>(DEFAULT_LOAD_FORMULA);
   ep->set<SC_schedd_job_info>(SCHEDD_JOB_INFO);
   ep->set<SC_flush_submit_sec>(0);
   ep->set<SC_flush_finish_sec>(0);
   ep->set<SC_params>("none");

   ep->set<SC_reprioritize_interval>(REPRIORITIZE_INTERVAL);
   ep->set<SC_halftime>(168);

   const auto added_ua = ep->emplace_back_in<SC_usage_weight_list, UA_name>(USAGE_ATTR_CPU);
   added_ua.set<UA_value>(1.00);
   const auto added_ua_2 = ep->emplace_back_in<SC_usage_weight_list, UA_name>(USAGE_ATTR_MEM);
   added_ua_2.set<UA_value>(0.0);
   const auto added_ua_3 = ep->emplace_back_in<SC_usage_weight_list, UA_name>(USAGE_ATTR_IO);
   added_ua_3.set<UA_value>(0.0);

   ep->set<SC_compensation_factor>(5);
   ep->set<SC_weight_user>(0.25);
   ep->set<SC_weight_project>(0.25);
   ep->set<SC_weight_department>(0.25);
   ep->set<SC_weight_job>(0.25);
   ep->set<SC_weight_tickets_functional>(0);
   ep->set<SC_weight_tickets_share>(0);

   ep->set<SC_share_override_tickets>(true);
   ep->set<SC_share_functional_shares>(true);
   ep->set<SC_max_functional_jobs_to_schedule>(200);
   ep->set<SC_report_pjob_tickets>(true);
   ep->set<SC_max_pending_tasks_per_job>(50);
   ep->set<SC_halflife_decay_list>("none");
   ep->set<SC_policy_hierarchy>(policy_hierarchy_chars );

   ep->set<SC_weight_ticket>(0.5);
   ep->set<SC_weight_waiting_time>(0.278);
   ep->set<SC_weight_deadline>(3600000 );
   ep->set<SC_weight_urgency>(0.5 );
   ep->set<SC_max_reservation>(0);
   ep->set<SC_weight_priority>(0.0 );
   ep->set<SC_default_duration>(DEFAULT_DURATION);

   DRETURN(ep);
}

/**
 * @brief Does the scheduler configuration refer to a complex entry?
 *
 * Checks both `job_load_adjustments` and `load_formula`. Callers use it to
 * refuse deleting a complex entry that the scheduler still needs.
 *
 * @param centry the complex entry to look for (CE)
 *
 * @return true when either attribute refers to it
 *
 * @note MT-NOTE:  is MT safe, uses LOCK_SCHED_CONF(read)
 */
bool sconf_is_centry_referenced(const ocs::tom::ConstElement<ocs::tom::CE> centry) {
   DENTER(TOP_LAYER);

   bool ret = false;

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      const char *name = centry.get<CE_name>();
      const auto centry_list = sc_ep.get<SC_job_load_adjustments>();
      const auto centry_ref = centry_list.find_first<CE_name>(name);

      ret = centry_ref ? true : false;

      if (!ret) {
         if (load_formula_is_centry_referenced(sc_ep.get<SC_load_formula>(), centry)) {
            ret = true;
         }
      }
   }

   guard.unlock();
   DRETURN(ret);
}

/**
 * @brief The `load_adjustment_decay_time` attribute of the scheduler configuration
 *
 * That is how long a load adjustment keeps decaying.
 *
 * @return the configured value
 *
 * @note MT-NOTE:  is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(read)
 */
static const char *get_load_adjustment_decay_time_str() {
   const auto sc_ep = ocs_sconf_elem();

   if (sc_ep != nullptr) {
      return sc_ep.get<SC_load_adjustment_decay_time>();
   }
   else {
      return DEFAULT_LOAD_ADJUSTMENTS_DECAY_TIME;
   }
}

/**
 * @brief The `load_adjustment_decay_time` attribute of the scheduler configuration
 *
 * That is how long a load adjustment keeps decaying.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_load_adjustment_decay_time() {
   uint32_t uval;
   const char *time = nullptr;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   time = get_load_adjustment_decay_time_str();

   if (!extended_parse_ulong_val(nullptr, &uval, ocs::CEntry::Type::TIME, time, 0, true)) {
      uval = _DEFAULT_LOAD_ADJUSTMENTS_DECAY_TIME;
   }

   return uval;
}

/**
 * @brief The `job_load_adjustments` attribute of the scheduler configuration
 *
 * That is load values a newly dispatched job is assumed to add.
 *
 * @return a copy (CE), owned by the caller; empty if the attribute is not set
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
ocs::tom::ListPtr<ocs::tom::CE> sconf_get_job_load_adjustments() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   auto load_adjustments = get_job_load_adjustments().clone("load_adj_copy");

   guard.unlock();
   DRETURN(load_adjustments);
}

/**
 * @brief The `job_load_adjustments` attribute of the scheduler configuration
 *
 * That is load values a newly dispatched job is assumed to add.
 *
 * @return the configured value (CE), an empty handle if none is set
 *
 * @note MT-NOTE:  is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(read)
 */
static ocs::tom::ConstList<ocs::tom::CE> get_job_load_adjustments() {
   DENTER(BASIS_LAYER);

   ocs::tom::ConstList<ocs::tom::CE> ret;
   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      ret = sc_ep.get<SC_job_load_adjustments>();
   }
   DRETURN(ret);
}


/**
 * @brief The `load_formula` attribute of the scheduler configuration
 *
 * That is the expression the hosts are sorted by.
 *
 * @return a copy of the load formula, std::nullopt if the configuration holds none
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
std::optional<std::string> sconf_get_load_formula() {
   std::optional<std::string> formula;

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const char *value = get_load_formula(); value != nullptr) {
      formula = value;
   }

   guard.unlock();
   return formula;
}

/**
 * @brief The `load_formula` attribute of the scheduler configuration
 *
 * That is the expression the hosts are sorted by.
 *
 * @return the configured value, `DEFAULT_LOAD_FORMULA` if no configuration is set
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(read)
 */
static const char *get_load_formula() {
   const auto sc_ep = ocs_sconf_elem();

   if (sc_ep != nullptr) {
      return sc_ep.get<SC_load_formula>();
   }
   else {
      return DEFAULT_LOAD_FORMULA;
   }
}

/**
 * @brief The `queue_sort_method` attribute of the scheduler configuration
 *
 * That is in which order queues are tried when a job is dispatched.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_queue_sort_method() {
   uint32_t sort_method = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      sort_method = sc_ep.get<SC_queue_sort_method>();
   }

   return sort_method;
}

/**
 * @brief The `maxujobs` attribute of the scheduler configuration
 *
 * That is how many jobs one user may have running at a time; 0 is unlimited.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_maxujobs() {
   uint32_t jobs = MAXUJOBS;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      jobs = sc_ep.get<SC_maxujobs>();
   }

   return jobs;
}

/**
 * @brief The `schedule_interval` attribute of the scheduler configuration
 *
 * That is how often the scheduler runs.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is not MT-safe, the caller needs to hold the LOCK_SCHED_CONF(read)
 */
static const char *get_schedule_interval_str() {
   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      return sc_ep.get<SC_schedule_interval>();
   }
   else {
      return SCHEDULE_TIME;
   }
}

/**
 * @brief The `schedule_interval` attribute of the scheduler configuration
 *
 * That is how often the scheduler runs.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_schedule_interval() {
   uint32_t uval = _SCHEDULE_TIME;
   const char *time = nullptr;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   time = get_schedule_interval_str();
   if (!extended_parse_ulong_val(nullptr, &uval, ocs::CEntry::Type::TIME, time, 0, true) ) {
         uval = _SCHEDULE_TIME;
   }

   return uval;
}


/**
 * @brief The `reprioritize_interval` attribute of the scheduler configuration
 *
 * That is how often running jobs are repriorized.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(read)
 */
static const char *reprioritize_interval_str() {
   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      return sc_ep.get<SC_reprioritize_interval>();
   }
   else {
      return REPRIORITIZE_INTERVAL;
   }
}

/**
 * @brief The `reprioritize_interval` attribute of the scheduler configuration
 *
 * That is how often running jobs are repriorized.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_reprioritize_interval() {
   uint32_t uval = REPRIORITIZE_INTERVAL_I;
   const char *time = nullptr;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   time = reprioritize_interval_str();

   if (!extended_parse_ulong_val(nullptr, &uval, ocs::CEntry::Type::TIME,time, 0, true)) {
      uval = REPRIORITIZE_INTERVAL_I;
   }

   return uval;
}

/**
 * @brief Start collecting scheduler reason messages on this thread
 *
 * The setting is thread local, so one scheduling run can collect messages
 * without changing what any other thread does.
 *
 * @note MT-NOTE: is thread save, uses thread local storage
 */
void sconf_enable_schedd_job_info() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->schedd_job_info = SCHEDD_JOB_INFO_TRUE;
}

/**
 * @brief Stop collecting scheduler reason messages on this thread
 *
 * @note MT-NOTE: is thread save, uses thread local storage
 */
void sconf_disable_schedd_job_info() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->schedd_job_info = SCHEDD_JOB_INFO_FALSE;
}

/**
 * @brief Returns the alg to use for pe-range jobs
 *
 * It checks for the alg. to use. If the user did not set a custom one, it
 * will evaluate the weights and return the most successful one.
 *
 * @return pe-range alg.
 *
 * @note MT-NOTE: sconf_best_pe_alg() is MT safe
 */
schedd_pe_algorithm sconf_best_pe_alg() {
   schedd_pe_algorithm alg;
   {
      const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);
      alg = pe_algorithm;
   }

   if (alg != SCHEDD_PE_AUTO) {
      return alg;
   }
   else {
      GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);

      if ((sc_state->search_alg[SCHEDD_PE_BINARY] >= sc_state->search_alg[SCHEDD_PE_LOW_FIRST]) &&
          (sc_state->search_alg[SCHEDD_PE_BINARY] >= sc_state->search_alg[SCHEDD_PE_HIGH_FIRST])) {
         return SCHEDD_PE_BINARY;
      }
      else if (sc_state->search_alg[SCHEDD_PE_HIGH_FIRST] >= sc_state->search_alg[SCHEDD_PE_LOW_FIRST]){
         return SCHEDD_PE_HIGH_FIRST;
      }
      else {
         return SCHEDD_PE_LOW_FIRST;
      }
   }
}

/**
 * @brief Updates the weights for the different algorithms
 *
 * updates the weights for the different algorithms. Since the alg. with
 * the bigest number is taken, the numbers are negative. It uses the running
 * averages to ensure, that the numbers are not getting to big and that the
 * scheduler can reakt to changes.
 *
 * @param runs number of runs it would have taken with the bin search alg.
 * @param current number of runs it took
 * @param max max runs
 *
 * @note MT-NOTE: sconf_update_pe_alg() is MT safe
 */
void sconf_update_pe_alg(int runs, int current, int max) {
   const int HISTORY = 66;
   const int PRESENT = 34;

   if (max > 1) {
      int low_run = current+1;
      int high_run = max - current+1;
      GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);

      /* we calculate 2 digits behind the commma*/
      runs *= 100;
      low_run *= 100;
      high_run *= 100;

      sc_state->search_alg[SCHEDD_PE_BINARY]     = (sc_state->search_alg[SCHEDD_PE_BINARY]     * HISTORY) / 100;
      sc_state->search_alg[SCHEDD_PE_HIGH_FIRST] = (sc_state->search_alg[SCHEDD_PE_HIGH_FIRST] * HISTORY) / 100;
      sc_state->search_alg[SCHEDD_PE_LOW_FIRST]  = (sc_state->search_alg[SCHEDD_PE_LOW_FIRST]  * HISTORY) / 100;

      sc_state->search_alg[SCHEDD_PE_BINARY]     -= runs     * PRESENT / 100;
      sc_state->search_alg[SCHEDD_PE_LOW_FIRST]  -= low_run  * PRESENT / 100;
      sc_state->search_alg[SCHEDD_PE_HIGH_FIRST] -= high_run * PRESENT / 100;
   }
}

/**
 * @brief Current weighting of one parallel job search algorithm
 *
 * The counter is thread local, so each scheduling thread sees its own.
 *
 * @param alg the algorithm to ask about
 *
 * @return its weight; the scheduler picks the algorithm with the highest one
 */
int sconf_get_pe_alg_value(schedd_pe_algorithm alg) {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   return sc_state->search_alg[alg];
}

/**
 * @brief Count one dispatched sequential job
 *
 * The counter is thread local, so each scheduling thread sees its own.
 */
void sconf_inc_fast_jobs() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->scheduled_fast_jobs++;
}

/**
 * @brief Sequential jobs dispatched in this scheduling run
 *
 * The counter is thread local, so each scheduling thread sees its own.
 *
 * @return the count since the last #sconf_reset_jobs
 */
int sconf_get_fast_jobs() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   return sc_state->scheduled_fast_jobs;
}

/**
 * @brief Count one dispatched parallel job
 *
 * The counter is thread local, so each scheduling thread sees its own.
 */
void sconf_inc_pe_jobs() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->scheduled_pe_jobs++;
}

/**
 * @brief Parallel jobs dispatched in this scheduling run
 *
 * The counter is thread local, so each scheduling thread sees its own.
 *
 * @return the count since the last #sconf_reset_jobs
 */
int sconf_get_pe_jobs() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   return sc_state->scheduled_pe_jobs;
}

/**
 * @brief Start counting dispatched jobs from zero again
 *
 * The counter is thread local, so each scheduling thread sees its own.
 */
void sconf_reset_jobs() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->scheduled_fast_jobs = 0;
   sc_state->scheduled_pe_jobs = 0;
}

/**
 * @brief Whether scheduler reason messages are collected, and for which jobs
 *
 * The configured `schedd_job_info` wins. Only when it is
 * `SCHEDD_JOB_INFO_FALSE` does the thread local setting - what
 * #sconf_enable_schedd_job_info changed - take effect, so a single scheduling
 * run can collect messages even though the cluster has them switched off.
 *
 * @return one of the `SCHEDD_JOB_INFO_*` values
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read) and local storage
 */
uint32_t sconf_get_schedd_job_info() {
   uint32_t info = 0;
   {
      const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);
      info = pos.c_is_schedd_job_info;
   }

   if (info == SCHEDD_JOB_INFO_FALSE) {
      GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
      info = sc_state->schedd_job_info;
   }

   return info;
}

/**
 * @brief Does `schedd_job_info` ask for reason messages for this job?
 *
 * @param job_number the job to ask about
 *
 * @return true when the configured range contains it
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
bool sconf_is_id_in_schedd_job_info_range(uint32_t job_number) {
   bool is_in_range = false;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   // the cached range is a process-lifetime static of RN elements; read per job, so no check
   is_in_range = range_list_is_id_within(ocs::tom::ConstList<ocs::tom::RN>::from_typed(pos.c_schedd_job_info_range),
                                         job_number);

   return is_in_range;
}

/**
 * @brief The `algorithm` attribute of the scheduler configuration
 *
 * @return the configured value, "default" if no configuration is set
 *
 * @note MT-NOTE: is not MT-safe, the caller needs the LOCK_SCHED_CONF(read)
 */
static const char *get_algorithm() {
   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      return sc_ep.get<SC_algorithm>();
   }
   else {
      return "default";
   }
}


/**
 * @brief The `usage_weight_list` attribute of the scheduler configuration
 *
 * That is the weight of each usage attribute in the share tree policy.
 *
 * @return a copy (UA), owned by the caller; empty if the attribute is not set
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
ocs::tom::ListPtr<ocs::tom::UA> sconf_get_usage_weight_list() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   auto weight_list = get_usage_weight_list().clone("copy_weight");

   guard.unlock();
   DRETURN(weight_list);
}


/**
 * @brief The `usage_weight_list` attribute of the scheduler configuration
 *
 * That is the weight of each usage attribute in the share tree policy.
 *
 * @return the configured value (UA), an empty handle if none is set
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(read)
 */
static ocs::tom::ConstList<ocs::tom::UA> get_usage_weight_list() {
   DENTER(BASIS_LAYER);

   ocs::tom::ConstList<ocs::tom::UA> ret;
   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      ret = sc_ep.get<SC_usage_weight_list>();
   }
   DRETURN(ret);
}


/**
 * @brief The `weight_user` attribute of the scheduler configuration
 *
 * That is the weight of the user share in the functional policy.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
double sconf_get_weight_user() {
   double weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_user>();
   }

   return weight;
}

/**
 * @brief The `weight_department` attribute of the scheduler configuration
 *
 * That is weight of the department share in the functional policy.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
double sconf_get_weight_department() {
   double weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_department>();
   }

   return weight;
}

/**
 * @brief The `weight_project` attribute of the scheduler configuration
 *
 * That is weight of the project share in the functional policy.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
double sconf_get_weight_project() {
   double weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_project>();
   }

   return weight;
}

/**
 * @brief The `weight_job` attribute of the scheduler configuration
 *
 * That is weight of the job share in the functional policy.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
double sconf_get_weight_job() {
   double weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_job>();
   }

   return weight;
}

/**
 * @brief The `weight_tickets_share` attribute of the scheduler configuration
 *
 * That is total number of share tree tickets.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_weight_tickets_share() {
   double weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_tickets_share>();
   }

   return weight;
}

/**
 * @brief The `weight_tickets_functional` attribute of the scheduler configuration
 *
 * That is total number of functional tickets.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_weight_tickets_functional() {
   double weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_tickets_functional>();
   }

   return weight;
}

/**
 * @brief The `halftime` attribute of the scheduler configuration
 *
 * That is half life of accumulated usage in the share tree policy, in hours.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_halftime() {
   uint32_t halftime = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      halftime = sc_ep.get<SC_halftime>();
   }

   return halftime;
}


/**
 * @brief Set the `weight_tickets_override` attribute of the scheduler configuration
 *
 * That is total number of override tickets.
 *
 * @param active the number of override tickets
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(write)
 */
void sconf_set_weight_tickets_override(const uint32_t active) {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem_rw(); sc_ep) {
      sc_ep.set<SC_weight_tickets_override>(active);
   }

   guard.unlock();
   DRETURN_VOID;
}

/**
 * @brief The `weight_tickets_override` attribute of the scheduler configuration
 *
 * That is total number of override tickets.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_weight_tickets_override() {
   uint32_t tickets = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      tickets = sc_ep.get<SC_weight_tickets_override>();
   }

   return tickets;
}

/**
 * @brief The `compensation_factor` attribute of the scheduler configuration
 *
 * That is how strongly the share tree policy compensates for past under-use.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
double sconf_get_compensation_factor() {
   double factor = 1;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      factor = sc_ep.get<SC_compensation_factor>();
   }

   return factor;
}

/**
 * @brief The `weight_ticket` attribute of the scheduler configuration
 *
 * That is weight of the ticket term in the job priority.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
double sconf_get_weight_ticket() {
   double  weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_ticket>();
   }

   return weight;
}

/**
 * @brief The three job priority weights, read in one lock
 *
 * Reading them separately would take the lock three times and could mix
 * weights from two configurations.
 *
 * @return the weight of the ticket term, of the urgency term and of the POSIX priority term;
 *         all three are 0.0 when no configuration is set
 *
 * @note MT-NOTE:  is MT safe, uses LOCK_SCHED_CONF(read)
 */
std::tuple<double, double, double> sconf_get_weight_ticket_urgency_priority() {
   double ticket = 0.0;
   double urgency = 0.0;
   double priority = 0.0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      ticket = sc_ep.get<SC_weight_ticket>();
      urgency = sc_ep.get<SC_weight_urgency>();
      priority = sc_ep.get<SC_weight_priority>();
   }

   return {ticket, urgency, priority};
}

/**
 * @brief The `weight_waiting_time` attribute of the scheduler configuration
 *
 * That is weight of the waiting time term in the job priority.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
double sconf_get_weight_waiting_time() {
   double weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_waiting_time>();
   }

   return weight;
}

/**
 * @brief The `weight_deadline` attribute of the scheduler configuration
 *
 * That is weight of the deadline term in the job priority.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
double sconf_get_weight_deadline() {
   double weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_deadline>();
   }

   return weight;
}

/**
 * @brief The `weight_urgency` attribute of the scheduler configuration
 *
 * That is weight of the urgency term in the job priority.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
double sconf_get_weight_urgency() {
   double weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_urgency>();
   }

   return weight;
}

/**
 * @brief Max reservation tuning parameter
 *
 * Tuning parameter.
 * Returns maximum number of reservations that should be done by
 * scheduler. If 0 is returned this no single job shall get a reservation
 * and assignments are to be made for 'now' only.
 *
 * @return Max. number of reservations
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_max_reservations() {
   uint32_t max_res = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      max_res = sc_ep.get<SC_max_reservation>();
   }

   return max_res;
}

/**
 * @brief Return default_duration string
 *
 * Returns default duration string from scheduler configuration.
 *
 * @return the raw attribute text, not the parsed number
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(read)
 */
static const char *get_default_duration_str() {
   const auto sc_ep = ocs_sconf_elem();

   if (sc_ep != nullptr) {
      return sc_ep.get<SC_default_duration>();
   }
   else {
      return DEFAULT_DURATION;
   }
}
/**
 * @brief The `weight_priority` attribute of the scheduler configuration
 *
 * That is weight of the POSIX priority term in the job priority.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
double sconf_get_weight_priority() {
   double weight = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      weight = sc_ep.get<SC_weight_priority>();
   }

   return weight;
}


/**
 * @brief The `share_override_tickets` attribute of the scheduler configuration
 *
 * That is whether override tickets are shared among a job array.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
bool sconf_get_share_override_tickets() {
   bool is_share = false;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      is_share = sc_ep.get<SC_share_override_tickets>() ? true : false;
   }

   return is_share;
}
/**
 * @brief The `share_functional_shares` attribute of the scheduler configuration
 *
 * That is whether functional shares are shared among a job array.
 *
 * @return the configured value
 */
bool sconf_get_share_functional_shares() {
   bool is_share = true;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      is_share = sc_ep.get<SC_share_functional_shares>() ? true : false;
   }

   return is_share;
}

/**
 * @brief The `report_pjob_tickets` attribute of the scheduler configuration
 *
 * That is whether per job ticket values are reported to the master.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
bool sconf_get_report_pjob_tickets() {
   bool is_report = true;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      is_report = sc_ep.get<SC_report_pjob_tickets>() ? true : false;
   }

   return is_report;
}

/**
 * @brief The `flush_submit_sec` attribute of the scheduler configuration
 *
 * That is seconds the scheduler waits after a submit before it runs.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_flush_submit_sec() {
   uint32_t flush_sec = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      flush_sec = sc_ep.get<SC_flush_submit_sec>();
   }

   return flush_sec;
}

/**
 * @brief The `flush_finish_sec` attribute of the scheduler configuration
 *
 * That is seconds the scheduler waits after a job finished before it runs.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_flush_finish_sec() {
   uint32_t flush_sec = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      flush_sec = sc_ep.get<SC_flush_finish_sec>();
   }

   return flush_sec;
}


/**
 * @brief The `max_functional_jobs_to_schedule` attribute of the scheduler configuration
 *
 * That is how many pending jobs the functional policy ranks.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_max_functional_jobs_to_schedule() {
   uint32_t amount = 200;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      amount = sc_ep.get<SC_max_functional_jobs_to_schedule>();
   }

   return amount;
}

/**
 * @brief The `max_pending_tasks_per_job` attribute of the scheduler configuration
 *
 * That is how many tasks of one array job the scheduler considers.
 *
 * @return the configured value
 *
 * @note MT-NOTE:   is MT save, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_max_pending_tasks_per_job() {
   uint32_t max_pending = 50;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      max_pending = sc_ep.get<SC_max_pending_tasks_per_job>();
   }

   return max_pending;
}

/**
 * @brief The `halflife_decay_list` attribute of the scheduler configuration
 *
 * That is per attribute half life overriding `halftime`.
 *
 * @return the configured value
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(read)
 */
static const char *get_halflife_decay_list_str() {
   const auto sc_ep = ocs_sconf_elem();

   if (sc_ep != nullptr) {
      return sc_ep.get<SC_halflife_decay_list>();
   }
   else {
      return "none";
   }
}

/**
 * @brief The `halflife_decay_list` attribute of the scheduler configuration
 *
 * That is a per attribute half life overriding `halftime`.
 *
 * @return a copy of the parsed value (UA), owned by the caller; empty if the attribute is "none"
 *
 * @note MT-NOTE:   is MT save, uses LOCK_SCHED_CONF(read)
 */
ocs::tom::ListPtr<ocs::tom::UA> sconf_get_halflife_decay_list() {
   DENTER(BASIS_LAYER);

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   // the cache is a process-lifetime static, filled with UA elements in sconf_validate_config_()
   auto decay_list =
      ocs::tom::ConstList<ocs::tom::UA>::from_typed(pos.c_halflife_decay_list).clone("copy_decay_list");

   guard.unlock();
   DRETURN(decay_list);
}

/**
 * @brief Checks, if a configuration exists
 *
 * @return true, if a configuration exists
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(read)
 */
static bool is_config_set() {
   return static_cast<bool>(ocs_sconf_elem());
}

/**
 * @brief Checks, if a configuration exists
 *
 * @return true, if a configuration exists
 *
 * @note MT-NOTE:   is MT save, uses LOCK_SCHED_CONF(read)
 */
bool sconf_is() {
   bool is = false;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   is = is_config_set();

   return is;
}


/**
 * @brief A copy of the scheduler configuration list
 *
 * @return a copy of the config list (SC), owned by the caller
 *
 * @note DO NOT USE this method, ONLY when there is NO OTHER way. All config
 *       settings can be accessed via access function. The config can be set
 *       via sconf_set_config(). IMPORTANT: If you modify the configuration by
 *       directly accessing, you have to call sconf_validate_config_()
 *       afterwards to ensure that the caches reflect your changes.
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
ocs::tom::ListPtr<ocs::tom::SC> sconf_get_config_list() {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   // the master list is a process-lifetime global holding SC elements only
   const auto master_list = ocs::DataStore::master_list<SGE_TYPE_SCHEDD_CONF>();
   auto copy_list = master_list.clone("sched_conf_copy");

   guard.unlock();
   DRETURN(copy_list);
}

/**
 * @brief Prints the current configuration to the INFO stream
 *
 * The usage weight list and the job load adjustments are printed in full, they are no longer cut at 1023 bytes
 * (an empty text was printed for a longer list).
 *
 * @return nothing
 */
void sconf_print_config(){
   DENTER(TOP_LAYER);

   uint32_t uval;
   const char *s;
   double dval;

   if (!sconf_is()){
      ERROR(SFNMAX, MSG_SCONF_NO_CONFIG);
      DRETURN_VOID;
   }

   sconf_validate_config_(nullptr);

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   /* --- SC_algorithm */
   s = get_algorithm();
   INFO(MSG_ATTRIB_USINGXASY_SS , s, "algorithm");

   /* --- SC_schedule_interval */
   s = get_schedule_interval_str();
   INFO(MSG_ATTRIB_USINGXFORY_SS , s, "schedule_interval");

   /* --- SC_load_adjustment_decay_time */
   s = get_load_adjustment_decay_time_str();
   INFO(MSG_ATTRIB_USINGXFORY_SS, s, "load_adjustment_decay_time");

   /* --- SC_load_formula */
   INFO(MSG_ATTRIB_USINGXFORY_SS, get_load_formula(), "load_formula");

   /* --- SC_schedd_job_info */
   INFO(MSG_ATTRIB_USINGXFORY_SS, ocs_sconf_elem().get<SC_schedd_job_info>(), "schedd_job_info");

   /* --- SC_params */
   s = ocs_sconf_elem().get<SC_params>();
   INFO(MSG_READ_PARAM_S, s);

   /* --- SC_reprioritize_interval */
   s = reprioritize_interval_str();
   INFO(MSG_ATTRIB_USINGXFORY_SS, s, "reprioritize_interval");

   /* --- SC_usage_weight_list */
   INFO(MSG_ATTRIB_USINGXFORY_SS, ocs_sconf_list_text(get_usage_weight_list(), usage_fields).c_str(),
        "usage_weight_list");

   /* --- SC_halflife_decay_list_str */
   s = get_halflife_decay_list_str();
   INFO(MSG_ATTRIB_USINGXFORY_SS, s, "halflife_decay_list");

   /* --- SC_policy_hierarchy */
   s = ocs_sconf_elem().get<SC_policy_hierarchy>();
   INFO(MSG_ATTRIB_USINGXFORY_SS, s, "policy_hierarchy");

   /* --- SC_job_load_adjustments */
   INFO(MSG_ATTRIB_USINGXFORY_SS, ocs_sconf_list_text(get_job_load_adjustments(), load_adjustment_fields).c_str(),
        "job_load_adjustments");

   guard.unlock();

   /* --- SC_maxujobs */
   uval = sconf_get_maxujobs();
   INFO(MSG_ATTRIB_USINGXFORY_US,  uval, "maxujobs");

   /* --- SC_queue_sort_method (was: SC_sort_seq_no) */
   uval = sconf_get_queue_sort_method();
   INFO(MSG_ATTRIB_USINGXFORY_US,  uval, "queue_sort_method");

   /* --- SC_flush_submit_sec */
   uval = sconf_get_flush_submit_sec();
   INFO(MSG_ATTRIB_USINGXFORY_US, uval, "flush_submit_sec");

   /* --- SC_flush_finish_sec */
   uval = sconf_get_flush_finish_sec();
   INFO(MSG_ATTRIB_USINGXFORY_US,  uval , "flush_finish_sec");

   /* --- SC_halftime */
   uval = sconf_get_halftime();
   INFO(MSG_ATTRIB_USINGXFORY_US ,  uval, "halftime");

   /* --- SC_compensation_factor */
   dval = sconf_get_compensation_factor();
   INFO(MSG_ATTRIB_USINGXFORY_6FS, dval, "compensation_factor");

   /* --- SC_weight_user */
   dval = sconf_get_weight_user();
   INFO(MSG_ATTRIB_USINGXFORY_6FS, dval, "weight_user");

   /* --- SC_weight_project */
   dval = sconf_get_weight_project();
   INFO(MSG_ATTRIB_USINGXFORY_6FS, dval, "weight_project");

   /* --- SC_weight_department */
   dval = sconf_get_weight_department();
   INFO(MSG_ATTRIB_USINGXFORY_6FS, dval, "weight_department");

   /* --- SC_weight_job */
   dval = sconf_get_weight_job();
   INFO(MSG_ATTRIB_USINGXFORY_6FS, dval, "weight_job");

   /* --- SC_weight_tickets_functional */
   uval = sconf_get_weight_tickets_functional();
   INFO(MSG_ATTRIB_USINGXFORY_US,  uval, "weight_tickets_functional");

   /* --- SC_weight_tickets_share */
   uval = sconf_get_weight_tickets_share();
   INFO(MSG_ATTRIB_USINGXFORY_US,  uval, "weight_tickets_share");

   /* --- SC_share_override_tickets */
   uval = sconf_get_share_override_tickets();
   INFO(MSG_ATTRIB_USINGXFORY_US,  uval, "share_override_tickets");

   /* --- SC_share_functional_shares */
   uval = sconf_get_share_functional_shares();
   INFO(MSG_ATTRIB_USINGXFORY_US,  uval, "share_functional_shares");

   /* --- SC_max_functional_jobs_to_schedule */
   uval = sconf_get_max_functional_jobs_to_schedule();
   INFO(MSG_ATTRIB_USINGXFORY_US,  uval, "max_functional_jobs_to_schedule");

   /* --- SC_report_job_tickets */
   uval = sconf_get_report_pjob_tickets();
   INFO(MSG_ATTRIB_USINGXFORY_US,  uval, "report_pjob_tickets");

   /* --- SC_max_pending_tasks_per_job */
   uval = sconf_get_max_pending_tasks_per_job();
   INFO(MSG_ATTRIB_USINGXFORY_US,  uval, "max_pending_tasks_per_job");

   /* --- SC_weight_ticket */
   dval = sconf_get_weight_ticket();
   INFO(MSG_ATTRIB_USINGXFORY_6FS,  dval, "weight_ticket");

   /* --- SC_weight_waiting_time */
   dval = sconf_get_weight_waiting_time();
   INFO(MSG_ATTRIB_USINGXFORY_6FS,  dval, "weight_waiting_time");

   /* --- SC_weight_deadline */
   dval = sconf_get_weight_deadline();
   INFO(MSG_ATTRIB_USINGXFORY_6FS,  dval, "weight_deadline");

   /* --- SC_weight_urgency */
   dval = sconf_get_weight_urgency();
   INFO(MSG_ATTRIB_USINGXFORY_6FS,  dval, "weight_urgency");

   /* --- SC_weight_priority */
   dval = sconf_get_weight_priority();
   INFO(MSG_ATTRIB_USINGXFORY_6FS,  dval, "weight_priority");

   /* --- SC_max_reservation */
   dval = sconf_get_max_reservations();
   INFO(MSG_ATTRIB_USINGXFORY_6FS,  dval, "max_reservation");

   DRETURN_VOID;
}

/**
 * @brief Has the scheduler configuration changed since it was last read?
 *
 * @return true while a new configuration has not been picked up yet
 *
 * @note MT-NOTE: is thread save, uses LOCK_SCHED_CONF(read)
 */
bool sconf_is_new_config() {
   bool is_new_config = false;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   is_new_config = pos.new_config;

   return is_new_config;
}

/**
 * @brief Marks the current scheduler configuration as read
 *
 * After the call, #sconf_is_new_config returns false until the next configuration is validated.
 *
 * @note MT-NOTE: is MT safe, uses LOCK_SCHED_CONF(write)
 */
void sconf_reset_new_config() {
   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   pos.new_config = false;
}

/**
 * @brief Validates the current config
 *
 * validates the current config and updates the caches.
 *
 * The values of halflife_decay_list are parsed strictly since CS-3423: a value with text after the number or out
 * of range makes the whole setting invalid and it is ignored (`%lf` took "1x" as 1).
 *
 * A `params` entry is recognized by its full key since CS-3541; a longer or shorter key is an unknown param (the
 * first 7 characters were compared before).
 *
 * @param answer_list error messages
 *
 * @return false for invalid scheduler configuration
 *
 * @note MT-NOTE:  is MT safe, uses LOCK_SCHED_CONF(read/write)
 */
bool sconf_validate_config_(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   std::string tmp_error; // a std::string since CS-3424
   uint32_t uval;
   const char *s;
   bool ret = true;
   uint32_t max_reservation = 0;

   if (!sconf_is()){
      DPRINTF("sconf_validate: no config to validate\n");
      DRETURN(true);
   }

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);
   ocs_sconf_reset_cache();

   pos.new_config = true;

 /* --- SC_params */
   {
      const char *sparams = ocs_sconf_elem().get<SC_params>();
      // the current entry of SC_params, as a C string for the setParam functions
      std::string param;

      /* the implementation has a problem. If an entry is removed, its setting is not
         changed, but it should be turned off. This means we have to turn everything off,
         before we work on the params */
      schedd_profiling = false;
      current_serf_do_monitoring = false;
      pos.s_duration_offset = DEFAULT_DURATION_OFFSET;
      pe_algorithm = SCHEDD_PE_AUTO;

      if (sparams) {
         if (pos.c_params == nullptr) {
            // the cache is a process-lifetime static and stays a raw pointer
            pos.c_params = ocs::tom::ListPtr<ocs::tom::PARA>::create("params").release();
         }
         // filled with PARA elements only, see above
         const auto c_params = ocs::tom::List<ocs::tom::PARA>::from_typed(pos.c_params);
         for (ocs::uti::Tokenizer tok{sparams, PARAMS_DELIMITER}; const auto token = tok.next();) {
            param.assign(*token);
            const char *const s = param.c_str();
            int i = 0;
            bool added = false;
            for(i=0; params[i].name ;i++ ){
               // the whole key must match, followed by '=' (keys with a value) or the end of the entry (CS-3541);
               // s[key_len] is read only after the comparison has shown that s is at least key_len long
               const size_t key_len = strlen(params[i].name);
               if (strncasecmp(s, params[i].name, key_len) == 0 &&
                   (s[key_len] == '\0' || (s[key_len] == '=' && params[i].setParam != nullptr))) {
                  if (params[i].setParam) {
                     ret &= params[i].setParam(c_params, answer_list, s);
                  }
                  added = true;
               }
            }
            if (!added){
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_UNKNOWN_PARAM_S, s);
               ret = false;
            }
         }
      } else {
         ocs_sconf_elem_rw().set<SC_params>("none");
      }
   }

   guard.unlock();

   max_reservation = sconf_get_max_reservations();

   guard.lock();

   /* --- SC_algorithm */
   s = get_algorithm();
   if ( !s || (strcmp(s, "default") && strcmp(s, "simple_sched") && strncmp(s, "ext_", 4))) {
      if (!s) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_ATTRIB_XNOTDEFINED_S, "algorithm");
      } else {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_ATTRIB_ALGORITHMNOVALIDNAME_S, s);
      }
      ret = false;
   }

   /* --- SC_schedule_interval */
   s = get_schedule_interval_str();
   if (!s || !extended_parse_ulong_val(nullptr, &uval, ocs::CEntry::Type::TIME, s, tmp_error, 0, true)) {
      if (!s) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_ATTRIB_XNOTDEFINED_S, "schedule_interval");
      } else {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_ATTRIB_XISNOTAY_SS, "schedule_interval", tmp_error.c_str());
      }
      ret =  false;
   }

   /* --- SC_load_adjustment_decay_time */
   s = get_load_adjustment_decay_time_str();
   if (!s || !extended_parse_ulong_val(nullptr, &uval, ocs::CEntry::Type::TIME, s, tmp_error, 0, true)) {
      if (!s) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_ATTRIB_XNOTDEFINED_S, "load_adjustment_decay_time");
      } else {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_ATTRIB_XISNOTAY_SS, "load_adjustment_decay_time", tmp_error.c_str());
      }
      ret = false;
   }

  /* --- SC_schedd_job_info */
   {
      int ikey = 0;
      ocs::tom::ListPtr<ocs::tom::RN> rlp;
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const char *schedd_info = ocs_sconf_elem().get<SC_schedd_job_info>();

      if (schedd_info == nullptr){
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 SFNMAX, MSG_ATTRIB_SCHEDDJOBINFONOVALIDPARAM);
         ret = false;
      }
      else {
         ocs::uti::Tokenizer tok{schedd_info, " \t"};
         /* on/off or watch a set of jobs */
         const auto key = tok.next();
         if (key && *key == "true")
            ikey = SCHEDD_JOB_INFO_TRUE;
         else if (key && *key == "false")
            ikey = SCHEDD_JOB_INFO_FALSE;
         else if (key && *key == "job_list")
            ikey = SCHEDD_JOB_INFO_JOB_LIST;
         else {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                    SFNMAX, MSG_ATTRIB_SCHEDDJOBINFONOVALIDPARAM);
            ret = false;
         }
         /* check list of groups */
         if (ikey == SCHEDD_JOB_INFO_JOB_LIST) {
            const std::optional<std::string> job_list = tok.next_string("\n");
            range_list_parse_from_string(rlp, &alp, job_list ? job_list->c_str() : nullptr, false, false,
                                         INF_NOT_ALLOWED);
            if (!rlp) {
               alp.reset();
               answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                       SFNMAX, MSG_ATTRIB_SCHEDDJOBINFONOVALIDJOBLIST);
               ret = false;
            }
            else{
               pos.c_is_schedd_job_info = ikey;
               // the cache is a raw member of the process-wide configuration
               pos.c_schedd_job_info_range = rlp.release();
            }
         }
         else{
            pos.c_is_schedd_job_info = ikey;
         }
      }
   }

   /* --- SC_reprioritize_interval */
   s = reprioritize_interval_str();
   if (s == nullptr || !extended_parse_ulong_val(nullptr, &uval, ocs::CEntry::Type::TIME, s, tmp_error,
                                              0, true)) {
      if (s == nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_ATTRIB_XNOTDEFINED_S, "reprioritize_interval");
      } else {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_ATTRIB_XISNOTAY_SS, "reprioritize_interval", tmp_error.c_str());
      }
      ret = false;
   }

   /* --- SC_halflife_decay_list_str */
   {
      s = get_halflife_decay_list_str();
      if (s && (strcasecmp(s, NONE_STR) != 0)) {
         ocs::tom::ListPtr<ocs::tom::UA> halflife_decay_list;
         double value;
         std::string name;
         bool bad_value = false;
         for (const std::string_view entry : ocs::uti::Tokens(s, ":")) {
            ocs::uti::Tokenizer entry_tok{entry, "="};
            const auto name_token = entry_tok.next();
            // no name means no value: a tokenizer that found nothing stays at the end
            const auto value_token = entry_tok.next();
            if (value_token && !ocs::uti::parse_number(*value_token, value)) {
               bad_value = true;
            } else if (value_token) {
               if (!halflife_decay_list) {
                  halflife_decay_list = ocs::tom::ListPtr<ocs::tom::UA>::create("");
               }
               const auto ep = halflife_decay_list->emplace_back<UA_name>(name.assign(*name_token).c_str());
               ep.set<UA_value>(value);
            }
         }

         if (bad_value) {
            halflife_decay_list.reset();
         }
         if (halflife_decay_list.get().empty()) {
            answer_list_add(answer_list, MSG_GDI_INVALIDHALFLIFE_DECAY, STATUS_ESYNTAX,
                            ANSWER_QUALITY_ERROR);
            ret = false;
         }

         // the cache is a process-lifetime static and stays a raw pointer
         pos.c_halflife_decay_list = halflife_decay_list.release();
      }
   }

   /* --- SC_policy_hierarchy */
   {
      const char *value_string = ocs_sconf_elem().get<SC_policy_hierarchy>();
      if (value_string) {
         if (policy_hierarchy_verify_value(value_string) != 0) {
            answer_list_add(answer_list, MSG_GDI_INVALIDPOLICYSTRING, STATUS_ESYNTAX,
                            ANSWER_QUALITY_ERROR);
            ret = false;
            ocs_sconf_elem_rw().set<SC_policy_hierarchy>(policy_hierarchy_chars);
         }
      }
      else {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_ATTRIB_XNOTDEFINED_S, "policy_hierarchy");
         ret = false;
      }
   }

   /* --- SC_max_reservation and SC_default_duration */
   {
      const char *s = get_default_duration_str();

      if (s == nullptr || !extended_parse_ulong_val(nullptr, &uval, ocs::CEntry::Type::TIME, s, tmp_error,
                                                 1, true) ) {
         if (s == nullptr) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                    MSG_ATTRIB_XNOTDEFINED_S, "default_duration");
         } else {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                    MSG_ATTRIB_XISNOTAY_SS, "default_duration", tmp_error.c_str());
         }
         ret =  false;
      } else {
         /* ensure we get a non-zero/non-infinity duration default in reservation scheduling mode */
         if (max_reservation != 0 && uval == 0) {
            answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                    SFNMAX, MSG_RR_REQUIRES_DEFAULT_DURATION);
            ret = false;
         } else {
            pos.c_default_duration = uval;
         }
      }
   }

   /* --- SC_usage_weight_list */
   if (!ocs_sconf_list_fits(get_usage_weight_list(), usage_fields)) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_SCHEDD_USAGE_WEIGHT_LIST_S,
                              ocs_sconf_list_string(get_usage_weight_list(), usage_fields).c_str());
      ret = false;
   }

   /* --- SC_job_load_adjustments */
   if (!ocs_sconf_list_fits(get_job_load_adjustments(), load_adjustment_fields)) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_SCHEDD_JOB_LOAD_ADJUSTMENTS_S,
                              ocs_sconf_list_string(get_job_load_adjustments(), load_adjustment_fields).c_str());
      ret = false;
   }

   guard.unlock();

   /* --- SC_load_formula */
   {
      // the master list is a process-lifetime global holding CE elements only
      const auto master_centry_list = ocs::DataStore::master_list<SGE_TYPE_CENTRY>();
      if (master_centry_list && !sconf_is_valid_load_formula(answer_list, master_centry_list)) {
         ret = false;
      }
   }

   /* --- max_pending_tasks_per_job */
   if (sconf_get_max_pending_tasks_per_job() == 0) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              MSG_ATTRIB_WRONG_SETTING_SS, "max_pending_tasks_per_job", ">0");
      ret = false;
   }

   DRETURN(ret);
}


/**
 * @brief Validate a given configuration
 *
 * @param answer_list error messages
 * @param config config to validate (SC), may be an empty handle; stays with the caller
 *
 * @return true, if the config is valid SG TODO: needs cleanup!!
 *
 * @note MT-NOTE:  is MT safe, uses LOCK_SCHED_CONF(write)
 */
bool sconf_validate_config(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::tom::List<ocs::tom::SC> config) {
   DENTER(TOP_LAYER);

   bool ret = true;

   if (config) {
      ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);
      // the master list is swapped for the time of the check: the slot borrows the caller's list, and the stored
      // list is kept aside unowned, so neither list is freed here. A throwing check would leave the borrowed list
      // in the slot and the stored one aside, as before; it runs under Sched_Conf_Lock and is fatal anyway
      ocs::tom::ListData *store = ocs::DataStore::replace_master_list<SGE_TYPE_SCHEDD_CONF>(
         ocs::tom::ListPtr<ocs::tom::SC>::from_typed(config.raw())).release();
      guard.unlock();

      ret = sconf_validate_config_(answer_list);

      guard.lock();
      // the caller's list comes back out of the slot and stays with the caller
      static_cast<void>(ocs::DataStore::replace_master_list<SGE_TYPE_SCHEDD_CONF>(
         ocs::tom::ListPtr<ocs::tom::SC>::from_typed(store)).release());
      guard.unlock();

      sconf_validate_config_(nullptr);
   }

   DRETURN(ret);
}

/**
 * @brief Verify a policy string
 *
 * The function tests whether the given policy string (value) is i
 * valid.
 *
 * @param value policy string
 *
 * @return 0 -> OK 1 -> ERROR: one char is at least twice in "value" 2 -> ERROR: invalid char in "value" 3 -> ERROR: value == nullptr
 *
 * @note MT-NOTE:  is MT safe, uses only the given data.
 */
static int policy_hierarchy_verify_value(const char *value) {
   DENTER(TOP_LAYER);

   int ret = 0;

   if (value != nullptr) {
      if (strcmp(value, "") && strcasecmp(value, NONE_STR)) {
         int is_contained[POLICY_VALUES];
         int i;

         for (i = 0; i < POLICY_VALUES; i++) {
            is_contained[i] = 0;
         }

         for (i = 0; i < (int)strlen(value); i++) {
            char c = value[i];
            int index = policy_hierarchy_char2enum(c);

            if (is_contained[index]) {
               DPRINTF("character \'%c\' is contained at least twice\n", c);
               ret = 1;
               break;
            }

            is_contained[index] = 1;

            if (is_contained[INVALID_POLICY]) {
               DPRINTF("Invalid character \'%c\'\n", c);
               ret = 2;
               break;
            }
         }
      }
   }
   else {
      ret = 3;
   }

   DRETURN(ret);
}

/**
 * @brief Fill the policy array
 *
 * Fill the policy "array" according to the characters given by
 * "value".
 * value == "FODS":
 *    policy_hierarchy_t array[4] = {
 *        {FUNCTIONAL_POLICY, 1},
 *        {OVERRIDE_POLICY, 1},
 *        {DEADLINE_POLICY, 1},
 *        {SHARE_TREE_POLICY, 1}
 *    };
 * value == "FS":
 *    policy_hierarchy_t array[4] = {
 *        {FUNCTIONAL_POLICY, 1},
 *        {SHARE_TREE_POLICY, 1},
 *        {OVERRIDE_POLICY, 0},
 *        {DEADLINE_POLICY, 0}
 *    };
 * value == "OFS":
 *    policy_hierarchy_t hierarchy[4] = {
 *        {OVERRIDE_POLICY, 1},
 *        {FUNCTIONAL_POLICY, 1},
 *        {SHARE_TREE_POLICY, 1},
 *        {DEADLINE_POLICY, 0}
 *    };
 * value == "NONE":
 *    policy_hierarchy_t hierarchy[4] = {
 *        {OVERRIDE_POLICY, 0},
 *        {FUNCTIONAL_POLICY, 0},
 *        {SHARE_TREE_POLICY, 0},
 *        {DEADLINE_POLICY, 0}
 *    };
 *
 * @param[out] array receives one entry per policy, in the configured order;
 *                   it must have `POLICY_VALUES` entries
 *
 * @note The hierarchy is read from the `policy_hierarchy` attribute - `"NONE"`
 *       or any combination of the policy names' first letters, e.g. `"OFSD"`.
 *       An earlier version took it as a parameter instead.
 *
 * @note MT-NOTE:  is MT safe, uses LOCK_SCHED_CONF(read)
 */
void sconf_ph_fill_array(policy_hierarchy_t array[]) {
   DENTER(TOP_LAYER);

   int is_contained[POLICY_VALUES];
   int index = 0;
   int i;
   const char *policy_hierarchy_string = nullptr;

   ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   if (const auto sc_ep = ocs_sconf_elem(); sc_ep != nullptr) {
      policy_hierarchy_string = sc_ep.get<SC_policy_hierarchy>();
   }

   for (i = 0; i < POLICY_VALUES; i++) {
      is_contained[i] = 0;
      array[i].policy = INVALID_POLICY;
   }
   if (policy_hierarchy_string != nullptr && strcmp(policy_hierarchy_string, "") &&
       strcasecmp(policy_hierarchy_string, NONE_STR)) {

      for (i = 0; i < (int)strlen(policy_hierarchy_string); i++) {
         char c = policy_hierarchy_string[i];
         policy_type_t enum_value = policy_hierarchy_char2enum(c);

         is_contained[enum_value] = 1;
         array[index].policy = enum_value;
         array[index].dependent = 1;
         index++;
      }
   }

   for (i = INVALID_POLICY + 1; i < LAST_POLICY_VALUE; i++) {
      if (!is_contained[i])  {
         array[index].policy = (policy_type_t)i;
         array[index].dependent = 0;
         index++;
      }
   }

   guard.unlock();
   DRETURN_VOID;
}

/**
 * @brief Return value for a policy char
 *
 * This function returns a enum value for the first letter of a
 * policy name.
 *
 * @param character "O", "F" or "S"
 *
 * @return enum value not thread safe, needs LOCK_SCHED_CONF(read)
 *
 * @note MT-NOTE:
 */
static policy_type_t policy_hierarchy_char2enum(char character) {
   const char *pointer;
   policy_type_t ret;

   pointer = strchr(policy_hierarchy_chars, character);
   if (pointer != nullptr) {
      ret = (policy_type_t)((pointer - policy_hierarchy_chars) + 1);
   } else {
      ret = INVALID_POLICY;
   }
   return ret;
}


/**
 * @brief Print hierarchy array in the debug output
 *
 * @param array the hierarchy to print, as #sconf_ph_fill_array filled it
 */
void sconf_ph_print_array(policy_hierarchy_t array[]) {
   DENTER(TOP_LAYER);

   int i;

   for (i = INVALID_POLICY + 1; i < LAST_POLICY_VALUE; i++) {
      char character = policy_hierarchy_enum2char(array[i-1].policy);

      DPRINTF("policy: %c; dependent: %d\n", character, array[i-1].dependent);
   }

   DRETURN_VOID;
}

/**
 * @brief Return policy char for a value
 *
 * Returns the first letter of a policy name corresponding to the
 * enum "value".
 *
 * @param value enum value
 *
 * @return "O", "F", "S", "D" not thread safe, needs LOCK_SCHED_CONF(read)
 *
 * @note MT-NOTE:
 */
static char policy_hierarchy_enum2char(policy_type_t value) {
   return policy_hierarchy_chars[value - 1];
}

/**
 * @brief Parse the `PROFILE=` entry of the scheduler `params` attribute
 *
 * Accepts `1`/`TRUE` and `0`/`FALSE`, case insensitively and in full (a prefix was enough before CS-3541), and
 * records the result as a `profile` entry in the parsed parameter list. Anything else is rejected.
 *
 * @param[in,out] param_list the parsed parameters, extended by one entry
 * @param[out] answer_list receives the message naming the bad setting
 * @param param the raw `PROFILE=...` text
 *
 * @return true when the setting was understood
 */
static bool sconf_eval_set_profiling(const ocs::tom::List<ocs::tom::PARA> param_list,
                                     ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *param) {
   DENTER(TOP_LAYER);

   bool ret = true;
   ocs::tom::ElementPtr<ocs::tom::PARA> elem;
   schedd_profiling = false;

   if (!strcasecmp(param, "PROFILE=1") || !strcasecmp(param, "PROFILE=TRUE")) {
      schedd_profiling = true;
      elem = ocs::tom::ElementPtr<ocs::tom::PARA>::create();
      elem->set<PARA_name>("profile");
      elem->set<PARA_value>("true");
   }
   else if (!strcasecmp(param, "PROFILE=0") || !strcasecmp(param, "PROFILE=FALSE")) {
      elem = ocs::tom::ElementPtr<ocs::tom::PARA>::create();
      elem->set<PARA_name>("profile");
      elem->set<PARA_value>("false");
   }
   else {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_INVALID_PARAM_SETTING_S, param);
      ret = false;
   }
   if (elem && param_list) {
      param_list.push_back(std::move(elem));
   }

   DRETURN(ret);
}

/**
 * @brief Control SERF on/off via MONITOR param
 *
 * The MONITOR param allows schedule entry recording facility module
 * be switched on/off. Accepts `1`/`TRUE` and `0`/`FALSE`, case insensitively and in full (a prefix was enough
 * before CS-3541).
 *
 * @param param_list the parsed parameters (PARA), extended by one entry
 * @param[out] answer_list receives the message naming the bad setting
 * @param param the raw `MONITOR=...` text
 *
 * @return true when the setting was understood
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(write)
 */
static bool sconf_eval_set_monitoring(const ocs::tom::List<ocs::tom::PARA> param_list,
                                      ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *param) {
   DENTER(TOP_LAYER);

   bool ret = true;
   ocs::tom::ElementPtr<ocs::tom::PARA> elem;
   const char mon_true[] = "MONITOR=TRUE", mon_one[] = "MONITOR=1";
   const char mon_false[] = "MONITOR=FALSE", mon_zero[] = "MONITOR=0";
   bool do_monitoring = false;

   if (!strcasecmp(param, mon_one) || !strcasecmp(param, mon_true)) {
      do_monitoring = true;
      elem = ocs::tom::ElementPtr<ocs::tom::PARA>::create();
      elem->set<PARA_name>("monitor");
      elem->set<PARA_value>("true");
   }
   else if (!strcasecmp(param, mon_zero) || !strcasecmp(param, mon_false)) {
      elem = ocs::tom::ElementPtr<ocs::tom::PARA>::create();
      elem->set<PARA_name>("monitor");
      elem->set<PARA_value>("false");
   }
   else {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_INVALID_PARAM_SETTING_S, param);
      ret = false;
   }
   if (elem && param_list) {
      param_list.push_back(std::move(elem));
   }

   current_serf_do_monitoring = do_monitoring;

   DRETURN(ret);
}

/**
 * @brief Parses the `DURATION_OFFSET=...` entry of the scheduler `params`
 *
 * Caches the offset; an unparsable value sets the default and is reported (silently refused before CS-3541).
 *
 * @param param_list the parsed parameters (PARA); not extended by this entry
 * @param[out] answer_list receives the message naming the bad setting
 * @param param the raw `DURATION_OFFSET=...` text
 *
 * @return true when the setting was understood
 *
 * @note MT-NOTE: is not MT safe, the calling function needs to lock LOCK_SCHED_CONF(write)
 */
static bool sconf_eval_set_duration_offset([[maybe_unused]] const ocs::tom::List<ocs::tom::PARA> param_list,
                                           ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *param) {
   DENTER(TOP_LAYER);

   uint32_t uval;
   const char *const s = strchr(param, '=');

   if (s == nullptr || !extended_parse_ulong_val(nullptr, &uval, ocs::CEntry::Type::TIME, s + 1, 0, true)) {
      pos.s_duration_offset = DEFAULT_DURATION_OFFSET;
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_INVALID_PARAM_SETTING_S, param);
      DRETURN(false);
   }
   pos.s_duration_offset = uval;

   DRETURN(true);
}

/**
 * @brief Parses the `PE_RANGE_ALG=...` entry of the scheduler `params`
 *
 * Accepts `auto`, `least`, `bin` and `highest`, case insensitively and in full (a prefix was enough before
 * CS-3541); anything else is reported.
 *
 * @param param_list the parsed parameters (PARA); not extended by this entry
 * @param[out] answer_list receives the message naming the bad setting
 * @param param the raw `PE_RANGE_ALG=...` text
 *
 * @return true, if successful
 *
 * @note MT-NOTE: sconf_eval_set_pe_range_alg() is not MT safe, caller needs LOCK_SCHED_CONF(write)
 */
static bool sconf_eval_set_pe_range_alg([[maybe_unused]] const ocs::tom::List<ocs::tom::PARA> param_list,
                                        ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *param) {
   DENTER(TOP_LAYER);

   const char *s = strchr(param, '=');

   if (s != nullptr) {
      s++;
      if (strcasecmp(s, "auto") == 0) {
          pe_algorithm = SCHEDD_PE_AUTO;
          DRETURN(true);
      }
      if (strcasecmp(s, "least") == 0) {
          pe_algorithm = SCHEDD_PE_LOW_FIRST;
          DRETURN(true);
      }
      if (strcasecmp(s, "bin") == 0) {
          pe_algorithm = SCHEDD_PE_BINARY;
          DRETURN(true);
      }
      if (strcasecmp(s, "highest") == 0) {
          pe_algorithm = SCHEDD_PE_HIGH_FIRST;
          DRETURN(true);
      }
   }

   answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_INVALID_PARAM_SETTING_S, param);
   DRETURN(false);
}

/*
   QS_STATE_FULL
      All debitations caused by running jobs are in effect.
   QS_STATE_EMPTY
      We ignore all debitations caused by running jobs.
      Ignore all but static load values.
*/
/**
 * @brief Set how the queue state is evaluated during this run
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @param qs_state `QS_STATE_FULL` counts every debitation of running jobs;
 *                 `QS_STATE_EMPTY` ignores them and all but static load values
 */
void sconf_set_qs_state(qs_state_t qs_state) {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->queue_state = qs_state;
}

/**
 * @brief How the queue state is evaluated during this run
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @return the current setting
 */
qs_state_t sconf_get_qs_state() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   return sc_state->queue_state;
}

/**
 * @brief Set how the queue state is evaluated until the object is destroyed
 *
 * @param state see sconf_set_qs_state()
 */
ocs::ScopedQsState::ScopedQsState(const qs_state_t state) : previous_(sconf_get_qs_state()) {
   sconf_set_qs_state(state);
}

/** @brief Set the state found at the start again */
ocs::ScopedQsState::~ScopedQsState() noexcept {
   sconf_set_qs_state(previous_);
}

/**
 * @brief Switch load correction for just started jobs on or off
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @param flag true to apply the correction
 */
void sconf_set_global_load_correction(bool flag) {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->global_load_correction = flag;
}
/**
 * @brief Is load correction for just started jobs applied?
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @return the current setting
 */
bool sconf_get_global_load_correction() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   return sc_state->global_load_correction;
}

/**
 * @brief The cached `default_duration`, in seconds
 *
 * Read from the cache rather than the configuration element, so a dispatch
 * decision does not have to parse the attribute again.
 *
 * @return the duration in seconds
 */
uint32_t sconf_get_default_duration() {
   return pos.c_default_duration;
}

/**
 * @brief Does the host sort order have to be recomputed?
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @return true when it is stale
 */
bool sconf_get_host_order_changed() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   return sc_state->host_order_changed;
}

/**
 * @brief Record whether the host sort order became stale
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @param changed true when it has to be recomputed
 */
void sconf_set_host_order_changed(bool changed) {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->host_order_changed = changed;
}

/**
 * @brief What the previous dispatch was
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @return the recorded type, which lets the next dispatch reuse work
 */
int sconf_get_last_dispatch_type() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   return sc_state->last_dispatch_type;
}

/**
 * @brief Record what this dispatch was
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @param last the type to record
 */
void sconf_set_last_dispatch_type(int last) {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->last_dispatch_type = last;
}

/**
 * @brief Set the share tree decay constant for this run
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @param decay the constant, derived from `halftime`
 */
void sconf_set_decay_constant(double decay) {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->decay_constant = decay;
}
/**
 * @brief The share tree decay constant of this run
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @return the constant
 */
double sconf_get_decay_constant() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   return sc_state->decay_constant;
}

/**
 * @brief Start or stop collecting scheduler reason messages on this thread
 *
 * Switching collection **on** is ignored while the messaging framework is not
 * initialised, i.e. while either message store is still nullptr.
 *
 * @param newval true to collect messages
 */
void sconf_set_mes_schedd_info(bool newval) {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   if (newval) {
      if (sc_state->sme == nullptr || sc_state->tmp_sme == nullptr) {
         /* if one of the values is nullptr the messaging framework is initialized
            in this case just ignore the activate request */
         return;
      }
   }
   sc_state->mes_schedd_info = newval;
}

/**
 * @brief Are scheduler messages being collected?
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @return the current setting
 */
bool sconf_get_mes_schedd_info() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   return sc_state->mes_schedd_info;
}

/**
 * @brief Switch writing scheduler messages to the log file on or off
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @param bval non-zero to log them
 */
void schedd_mes_set_logging(int bval) {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   sc_state->log_schedd_info = bval;
}

/**
 * @brief Are scheduler messages written to the log file?
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @return non-zero when they are
 */
int schedd_mes_get_logging() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   return sc_state->log_schedd_info;
}

/**
 * @brief The store the scheduler reason messages are collected in
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @return the element (SME), an empty handle when messaging is not initialised
 */
ocs::tom::Element<ocs::tom::SME> sconf_get_sme() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   // the thread local store holds SME elements only (sconf_set_sme()); read per job, so no check
   return ocs::tom::Element<ocs::tom::SME>::from_typed(sc_state->sme);
}

/**
 * @brief Set the store the scheduler reason messages are collected in
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * The thread local store takes the element over; an element stored before
 * is not freed, the caller takes it out with sconf_get_sme() first.
 *
 * @param sme the element to use (SME), may be empty
 */
void sconf_set_sme(ocs::tom::ElementPtr<ocs::tom::SME> &&sme) {
   auto taken = std::move(sme);
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   // the thread local store stays a raw pointer
   sc_state->sme = taken.release();
}

/**
 * @brief The message store of the run in progress
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * @return the element (SME), an empty handle when messaging is not initialised
 */
ocs::tom::Element<ocs::tom::SME> sconf_get_tmp_sme() {
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   // the thread local store holds SME elements only (sconf_set_tmp_sme()); read per job, so no check
   return ocs::tom::Element<ocs::tom::SME>::from_typed(sc_state->tmp_sme);
}

/**
 * @brief Set the message store of the run in progress
 *
 * The setting is thread local, so each scheduling thread has its own.
 *
 * The thread local store takes the element over; an element stored before
 * is not freed, the caller takes it out with sconf_get_tmp_sme() first.
 *
 * @param sme the element to use (SME), may be empty
 */
void sconf_set_tmp_sme(ocs::tom::ElementPtr<ocs::tom::SME> &&sme) {
   auto taken = std::move(sme);
   GET_SPECIFIC(sc_state_t, sc_state, sc_state_init, sc_state_key);
   // the thread local store stays a raw pointer
   sc_state->tmp_sme = taken.release();
}

/**
 * @brief The cached `DURATION_OFFSET` from the scheduler `params`
 *
 * Seconds added to a job's duration when the scheduler reserves resources for
 * it, to absorb the time between the decision and the job actually starting.
 *
 * @return the offset in seconds
 *
 * @note MT-NOTE:  is MT safe, uses LOCK_SCHED_CONF(read)
 */
uint32_t sconf_get_duration_offset() {
   uint32_t offset = 0;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   offset = pos.s_duration_offset;

   return offset;
}

/**
 * @brief Retrieve whether SERF is active or not
 *
 * Returns whether SERF is active or not
 *
 * @return true = on false = off
 *
 * @note MT-NOTE: is MT safe, uses LOCK_SCHED_CONF(read)
 *
 * @note Actually belongs to sge_serf.c but this would cause a link dependency
 *       libsgeobj -> libschedd !!
 */
bool serf_get_active() {
   bool is = false;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   is = current_serf_do_monitoring;

   return is;
}

/**
 * @brief Is scheduler profiling switched on?
 *
 * Set through the `PROFILE=` entry of the scheduler `params`.
 *
 * @return true while profiling is on
 *
 * @note MT-NOTE:  is MT safe, uses LOCK_SCHED_CONF(read)
 */
bool sconf_get_profiling() {
   bool profiling = false;

   const ocs::uti::ScopedMutex guard("Sched_Conf_Lock", &pos.mutex);

   profiling = schedd_profiling;

   return profiling;
}
