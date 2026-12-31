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
 * @brief Declarations for the scheduler configuration
 *
 * @see sge_schedd_conf.cc
 */

#include <optional>
#include <string>
#include <tuple>

#include "tom/ocs_Types.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_RN.h"
#include "sgeobj/tom/ocs_tom_SC.h"
#include "sgeobj/tom/ocs_tom_SME.h"
#include "sgeobj/tom/ocs_tom_UA.h"

#include "sgeobj/tom/ocs_tom_PARA.h"
#include "sgeobj/sge_answer.h"

/// Valid values for `SC_queue_sort_method`
enum {
   QSM_LOAD = 0,   ///< try the least loaded queue first
   QSM_SEQNUM = 1  ///< try queues in the order of their sequence number
};

/**
 * @brief What the previous dispatch was
 *
 * Recorded so the next dispatch can reuse work the previous one did.
 */
enum {
    DISPATCH_TYPE_NONE = 0,      ///< did not dispatch a job
    DISPATCH_TYPE_FAST,          ///< dispatched a sequential job
    DISPATCH_TYPE_FAST_SOFT_REQ, ///< dispatched a sequential job with soft requests
    DISPATCH_TYPE_PE,            ///< dispatched a pe job
    DISPATCH_TYPE_PE_SOFT_REQ    ///< dispatched a pe job with soft requests
};

/// For which jobs the scheduler keeps a reason message
enum schedd_job_info_key {
   SCHEDD_JOB_INFO_FALSE=0,    ///< for none
   SCHEDD_JOB_INFO_TRUE,       ///< for every pending job
   SCHEDD_JOB_INFO_JOB_LIST,   ///< only for the jobs in the configured range
   SCHEDD_JOB_INFO_UNDEF       ///< the attribute could not be interpreted
};

/**
 * @brief How the slot count of a parallel job's range is searched
 *
 * A parallel job may ask for a range of slots. Which end of the range to try
 * first decides how many attempts the scheduler needs, and the best choice
 * depends on how full the cluster is - hence #SCHEDD_PE_AUTO, which lets the
 * scheduler weigh the alternatives itself.
 */
typedef enum {
   SCHEDD_PE_AUTO=-1,      ///< automatic, the scheduler will decide
   SCHEDD_PE_LOW_FIRST=0,  ///< least slot first
   SCHEDD_PE_HIGH_FIRST,   ///< highest slot first
   SCHEDD_PE_BINARY,       ///< binary search
   SCHEDD_PE_ALG_MAX       ///< number of algorithms; not an algorithm itself
} schedd_pe_algorithm;

/**
 * @brief The ticket policies, in the order `policy_hierarchy` names them
 *
 * @todo Should `LAST_POLICY_VALUE` equal `SHARE_TREE_POLICY`? `POLICY_VALUES`
 *       is 4 and should probably be 3.
 */
typedef enum {
   FIRST_POLICY_VALUE,                 ///< lowest valid value, for iteration
   INVALID_POLICY = FIRST_POLICY_VALUE, ///< not a policy; an unparsable letter yields this

   OVERRIDE_POLICY,                    ///< override tickets, set by an administrator
   FUNCTIONAL_POLICY,                  ///< functional tickets, from the configured shares
   SHARE_TREE_POLICY,                  ///< share tree tickets, from past usage

   LAST_POLICY_VALUE,                  ///< not a policy; one past the last one
   POLICY_VALUES = (LAST_POLICY_VALUE - FIRST_POLICY_VALUE) ///< how many entries a hierarchy array needs
} policy_type_t;

/// One step of the configured policy hierarchy
struct policy_hierarchy_t {
   policy_type_t policy; ///< which policy this step applies
   int dependent;        ///< non-zero when this policy's result feeds the next one
};

void sconf_ph_fill_array(policy_hierarchy_t array[]);

void sconf_ph_print_array(policy_hierarchy_t array[]);

void sconf_print_config();

ocs::tom::ElementPtr<ocs::tom::SC> sconf_create_default();

bool sconf_set_config(ocs::tom::ListPtr<ocs::tom::SC> &config, ocs::tom::ListPtr<ocs::tom::AN> *answer_list);

bool sconf_verify_job_load_adjustments(ocs::tom::ConstList<ocs::tom::CE> adjustments,
                                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                       ocs::tom::ConstList<ocs::tom::CE> master_centry_list);

bool sconf_is_valid_load_formula(ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                                 ocs::tom::ConstList<ocs::tom::CE> cmplx_list);

bool
sconf_is_centry_referenced(ocs::tom::ConstElement<ocs::tom::CE> centry);

bool sconf_validate_config(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::List<ocs::tom::SC> config);

bool sconf_validate_config_(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);


ocs::tom::ListPtr<ocs::tom::SC> sconf_get_config_list();

bool sconf_is_new_config();
void sconf_reset_new_config();

bool sconf_is();

uint32_t sconf_get_load_adjustment_decay_time();

ocs::tom::ListPtr<ocs::tom::CE> sconf_get_job_load_adjustments();

std::optional<std::string> sconf_get_load_formula();

uint32_t sconf_get_queue_sort_method();

uint32_t sconf_get_maxujobs();

uint32_t sconf_get_schedule_interval();

uint32_t sconf_get_reprioritize_interval();

uint32_t sconf_get_weight_tickets_share();


bool sconf_is_id_in_schedd_job_info_range(uint32_t job_number);

ocs::tom::ListPtr<ocs::tom::UA> sconf_get_usage_weight_list();

double sconf_get_weight_user();

double sconf_get_weight_department();

double sconf_get_weight_project();

double sconf_get_weight_job();

uint32_t sconf_get_weight_tickets_share();

uint32_t sconf_get_weight_tickets_functional();

uint32_t sconf_get_halftime();

void sconf_set_weight_tickets_override(uint32_t active);

uint32_t sconf_get_weight_tickets_override();

double sconf_get_compensation_factor();

bool sconf_get_share_override_tickets();

bool sconf_get_share_functional_shares();

bool sconf_get_report_pjob_tickets();

uint32_t sconf_get_flush_submit_sec();

uint32_t sconf_get_flush_finish_sec();

uint32_t sconf_get_max_functional_jobs_to_schedule();

uint32_t sconf_get_max_pending_tasks_per_job();

ocs::tom::ListPtr<ocs::tom::UA> sconf_get_halflife_decay_list();

double sconf_get_weight_ticket();
double sconf_get_weight_waiting_time();
double sconf_get_weight_deadline();
double sconf_get_weight_urgency();

uint32_t sconf_get_max_reservations();

double sconf_get_weight_priority();
bool sconf_get_profiling();

uint32_t sconf_get_default_duration();

/// How thoroughly the queue state is evaluated during a scheduling run
typedef enum {
   QS_STATE_EMPTY, ///< ignore all debitations of running jobs, and all but static load values
   QS_STATE_FULL   ///< every debitation caused by a running job is in effect
} qs_state_t;

uint32_t sconf_get_schedd_job_info();
void sconf_disable_schedd_job_info();
void sconf_enable_schedd_job_info();

void sconf_set_qs_state(qs_state_t state);
qs_state_t sconf_get_qs_state();

namespace ocs {
   /**
    * @brief Evaluates the queue state differently for the lifetime of the object
    *
    * Replaces a `sconf_set_qs_state(QS_STATE_EMPTY)` ... `sconf_set_qs_state(QS_STATE_FULL)` pair. The state found
    * at the start is set again on every way out, an exception included: the setting belongs to the thread, which
    * would otherwise treat the cluster as empty in the requests that follow (CS-3790).
    */
   class ScopedQsState {
      qs_state_t previous_;   ///< the state to set again

   public:
      explicit ScopedQsState(qs_state_t state);
      ~ScopedQsState() noexcept;

      ScopedQsState(const ScopedQsState &) = delete;
      ScopedQsState &operator=(const ScopedQsState &) = delete;
   };
} // namespace ocs

void sconf_set_global_load_correction(bool flag);
bool sconf_get_global_load_correction();

bool sconf_get_host_order_changed();
void sconf_set_host_order_changed(bool changed);

int  sconf_get_last_dispatch_type();
void sconf_set_last_dispatch_type(int changed);

uint32_t  sconf_get_duration_offset();

bool serf_get_active();

schedd_pe_algorithm sconf_best_pe_alg();
void sconf_update_pe_alg(int runs, int current, int max);
int  sconf_get_pe_alg_value(schedd_pe_algorithm alg);

void sconf_inc_fast_jobs();
int sconf_get_fast_jobs();

void sconf_inc_pe_jobs();
int sconf_get_pe_jobs();

void sconf_set_decay_constant(double decay);
double sconf_get_decay_constant();

void sconf_set_mes_schedd_info(bool newval);
bool sconf_get_mes_schedd_info();

void schedd_mes_set_logging(int bval);
int schedd_mes_get_logging();

ocs::tom::Element<ocs::tom::SME> sconf_get_sme();
void sconf_set_sme(ocs::tom::ElementPtr<ocs::tom::SME> &&sme);

ocs::tom::Element<ocs::tom::SME> sconf_get_tmp_sme();
void sconf_set_tmp_sme(ocs::tom::ElementPtr<ocs::tom::SME> &&sme);

void sconf_reset_jobs();

std::tuple<double, double, double> sconf_get_weight_ticket_urgency_priority();
