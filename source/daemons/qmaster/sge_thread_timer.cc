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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2003 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The thread that delivers the timed events
 */

#include <pthread.h>
#include <algorithm>
#include <cstring>
#include <vector>

#include "uti/ocs_ScopedLock.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/sge_lock.h"
#include "uti/sge_mtutil.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_UserProject.h"
#include "sgeobj/ocs_Usage.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/sge_userprj.h"
#include "sgeobj/ocs_Session.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_TE.h"
#include "sgeobj/tom/ocs_tom_UA.h"
#include "sgeobj/tom/ocs_tom_UU.h"

#include "evm/sge_event_master.h"

#include "comm/cl_commlib.h"

#include "uti/sge_profiling.h"
#include "uti/sge_thread_ctrl.h"

#include "gdi/ocs_gdi_Packet.h"

#include <cinttypes>
#include "ocs_SharetreeUsage.h"
#include "ocs_ReportingFileWriter.h"
#include "ocs_security_qmaster.h"
#include "setup_qmaster.h"
#include "sge_calendar_qmaster.h"
#include "sge_persistence_qmaster.h"
#include "sge_qmaster_timed_event.h"
#include "sge_host_qmaster.h"
#include "sge_userprj_qmaster.h"
#include "sge_give_jobs.h"
#include "sge_advance_reservation_qmaster.h"
#include "sge_thread_main.h"
#include "sge_thread_timer.h"
#include "sge_qmaster_heartbeat.h"
#include "sge_job_enforce_limit.h"
#include "sge_qmod_qmaster.h"
#include "reschedule.h"
#include "sge_job_qmaster.h"
#include "sge_log.h"

#include "msg_qmaster.h"

/** @brief Release the monitoring state when the timer thread ends
 *
 * @param monitor for monitoring qmaster threads
 */
static void
sge_timer_cleanup_monitor(monitoring_t *monitor) {
   DENTER(TOP_LAYER);
   sge_monitor_free(monitor);
   DRETURN_VOID;
}

/**
 * @brief Drain the per-finish user/project dirty FIFOs to the spool backend (CS-1239)
 *
 * Self-rescheduling one-shot event: pulls up to a 100ms work budget from the
 * FIFOs under LOCK_GLOBAL (read), then re-arms itself at +1s while the queue
 * is still non-empty (resume-drain cadence), or at +STREE_SPOOL_INTERVAL when
 * caught up (idle cadence). The cadence knob lives in qmaster_params
 * (mconf_get_spool_time, default 240s).
 *
 * @param anEvent the timed event, not used
 * @param monitor monitoring handle the waiting time for LOCK_GLOBAL is booked to
 */
static void
sge_sharetree_spool_handler(te_event_t /* anEvent */, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   ocs::uti::ScopedLock global_lock(LOCK_GLOBAL, LOCK_READ, monitor);
   const int remaining = ocs::SharetreeUsage::spool_budget(100, ocs::SessionManager::GDI_SESSION_NONE);
   global_lock.unlock();

   const uint32_t next_in_s = (remaining > 0) ? 1u : static_cast<uint32_t>(mconf_get_spool_time());
   te_event_t ev = te_new_event(sge_get_gmt64() + sge_gmt32_to_gmt64(next_in_s),
                                TYPE_SHARETREE_SPOOL_EVENT, ONE_TIME_EVENT,
                                0, 0, "sharetree-spool");
   te_add_event(ev);
   te_free_event(&ev);

   DRETURN_VOID;
}

/** @brief Periodic share tree tick: decay UU_/PR_/UPP_, then emit the batched sgeE_USER_MOD / sgeE_PROJECT_MOD
 *
 * Inside the tick (under LOCK_GLOBAL write):
 *   1. Refresh the default decay constant (formerly in sge_calc_tickets).
 *   2. Decay every master user / project via decay_userprj_usage. The master
 *      is the sole owner of usage decay - scheduler PASS 0 and sge_share_mon
 *      read UU_/PR_usage of their mirror at face value with no local
 *      catch-up - so the decayed values have to reach the mirrors by
 *      sgeE_USER_MOD / sgeE_PROJECT_MOD. Decaying here saves the scheduler
 *      the orders a worker would have to apply under the write lock (CS-1239).
 *   3. Mark an object event-dirty because of decay only when the mirrors
 *      would otherwise lag behind by more than ocs::Usage::decay_event_threshold
 *      (0.1 %, CS-3512). All objects decay in lockstep, so the threshold is a
 *      time since the last MOD event of the object, computed from the shortest
 *      decaying half life (ocs::Usage::get_decay_event_interval(); about
 *      14.6 min for the default halftime of 168 h). Objects without decaying
 *      usage get no decay-driven event at all. Booked usage, qconf -clearusage
 *      and any other event-dirty mark are sent with the next tick as before,
 *      and every sent MOD event restarts the interval of its object.
 *   4. If any user or project is event-dirty, open a commit-required
 *      transaction, emit sgeE_USER_MOD / sgeE_PROJECT_MOD for each of them
 *      and commit, so the events ship as one package.
 *   5. Self-reschedule at +mconf_get_sharetree_tick_interval().
 *
 * The tick neither computes the node fields of the master share tree nor
 * sends sgeE_NEW_SHARETREE (CS-3513). Up to CS-3513 it counted the active
 * array tasks per leaf, computed the job counts, the long and short term
 * target shares and the combined usage in the master tree and sent the whole
 * tree to every event client. Nobody needs that: the scheduler resets these
 * fields in its copy and computes them itself in every run, because it also
 * needs the pending jobs, and the share tree reports (sge_share_mon, sharelog)
 * compute them on their copy (ocs_sharetree_snapshot()). A change of the tree
 * itself (qconf -Mstree, -astnode, ...) sends its own sgeE_NEW_SHARETREE.
 *
 * Seqno: handler keeps its own monotonic counter so we never collide with
 * the scheduler thread's sge_scheduling_run namespace and never get skipped
 * by the "seqno already processed" idempotency guard in
 * decay_userprj_usage.
 *
 * Cadence: mconf_get_sharetree_tick_interval() returns the STREE_TICK_INTERVAL
 * qmaster_param value (default 5 s, clamped to [1, 300]). Runtime changes
 * take effect on the next tick; configuration_qmaster.cc also calls
 * sge_reschedule_sharetree_tick() to apply tighter intervals faster.
 *
 * @param anEvent the timed event that fired (unused)
 * @param monitor for monitoring qmaster threads
 * @return nothing
 */
static void
sge_sharetree_tick_handler(te_event_t /* anEvent */, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   static u_long tet_decay_run = 0;
   ++tet_decay_run;
   // how long the last tick took from reading the time to its end, see the due rule below (CS-3512)
   static uint64_t last_tick_span = 0;

   const uint64_t curr_time = sge_get_gmt64();
   const auto decay_list = ocs::Usage::get_decay_list();

   ocs::uti::ScopedLock global_lock(LOCK_GLOBAL, LOCK_WRITE, monitor);

   /* CS-1239: short-circuit when no master share tree is configured. The
    * decay walk and its MOD events would have no consumer. Self-reschedule
    * so a later qconf -Astree is picked up on the next tick. This restores
    * the pre-CS-1239 implicit gate ("no UU/PR objects -> no work"; see
    * calc_usage.md) by checking the direct indicator. Matching gate is in
    * sge_book_finished_job_usage. */
   if (!ocs::DataStore::master_list<SGE_TYPE_SHARETREE>().front()) {
      global_lock.unlock();

      const uint32_t next_in_s = static_cast<uint32_t>(mconf_get_sharetree_tick_interval());
      te_event_t ev = te_new_event(sge_get_gmt64() + sge_gmt32_to_gmt64(next_in_s),
                                   TYPE_SHARETREE_TICK_EVENT, ONE_TIME_EVENT,
                                   0, 0, "sharetree-tick");
      te_add_event(ev);
      te_free_event(&ev);

      DRETURN_VOID;
   }

   /* 1+2: decay all users / projects on the master GLOBAL store (sole decay
    *      site since CS-1239). Refresh the default decay constant in case
    *      halftime changed.
    * 3:   mark an object event-dirty only if it holds decaying usage and its
    *      last MOD event is old enough that the mirrors would lag behind by
    *      more than the threshold before the next tick (CS-3512). The next
    *      tick reads its time one interval after the end of this one, so the
    *      margin is the interval plus the span of a tick, estimated by the
    *      last one. The interval follows a runtime change of halftime or
    *      halflife_decay_list with this tick. Spool-dirty stays worker-only:
    *      the spool snapshot doesn't need to reflect every decay tick (the
    *      load-time stamp lets the recovery-side catch-up resolve it). */
   ocs::Usage::calculate_default_decay_constant(sconf_get_halftime());
   const double default_decay_constant = sconf_get_decay_constant();
   const uint64_t event_interval = ocs::Usage::get_decay_event_interval(*decay_list, default_decay_constant);
   const uint64_t tick_interval =
      sge_gmt32_to_gmt64(static_cast<uint32_t>(mconf_get_sharetree_tick_interval())) + last_tick_span;

   for (const auto user : ocs::DataStore::master_list_rw<SGE_TYPE_USER>()) {
      ocs::UserProject::decay_userprj_usage(user, *decay_list, tet_decay_run, curr_time);
      const char *name = user.get<UU_name>();
      if (ocs::UserProject::has_decaying_usage(user, *decay_list, default_decay_constant) &&
          ocs::SharetreeUsage::is_user_decay_event_due(name, curr_time, event_interval, tick_interval)) {
         ocs::SharetreeUsage::mark_user_event_dirty(name);
      }
   }
   for (const auto project : ocs::DataStore::master_list_rw<SGE_TYPE_PROJECT>()) {
      ocs::UserProject::decay_userprj_usage(project, *decay_list, tet_decay_run, curr_time);
      const char *name = project.get<PR_name>();
      if (ocs::UserProject::has_decaying_usage(project, *decay_list, default_decay_constant) &&
          ocs::SharetreeUsage::is_project_decay_event_due(name, curr_time, event_interval, tick_interval)) {
         ocs::SharetreeUsage::mark_project_event_dirty(name);
      }
   }
   ocs::SharetreeUsage::prune_event_times();

   /* 4: if anything is dirty, open a transaction and ship the batched
    *    USER_MOD / PROJECT_MOD as one event package. No share tree
    *    computation and no sgeE_NEW_SHARETREE here (CS-3513). The sent usage
    *    was decayed to curr_time, which is therefore the time of the events
    *    for the due rule (CS-3512). */
   if (ocs::SharetreeUsage::has_event_dirty()) {
      sge_set_commit_required();

      ocs::SharetreeUsage::emit_dirty_user_events(ocs::SessionManager::GDI_SESSION_NONE, curr_time);
      ocs::SharetreeUsage::emit_dirty_project_events(ocs::SessionManager::GDI_SESSION_NONE, curr_time);

      sge_commit(ocs::SessionManager::GDI_SESSION_NONE);
   }

   global_lock.unlock();

   const uint64_t tick_end = sge_get_gmt64();
   last_tick_span = tick_end > curr_time ? tick_end - curr_time : 0;
   const uint32_t next_in_s = static_cast<uint32_t>(mconf_get_sharetree_tick_interval());
   te_event_t ev = te_new_event(tick_end + sge_gmt32_to_gmt64(next_in_s),
                                TYPE_SHARETREE_TICK_EVENT, ONE_TIME_EVENT,
                                0, 0, "sharetree-tick");
   te_add_event(ev);
   te_free_event(&ev);

   DRETURN_VOID;
}

/**
 * @brief CS-1908 retention sweep handler.
 *
 * Periodically walks master_job_list, identifies finished ja_tasks eligible for
 * pruning by time (JAT_end_time + finished_jobs_keep_time < now) or by count
 * (JAT falls outside the newest finished_jobs_max globally) — whichever bites
 * first, per-tick-bounded by finished_jobs_sweep_batch (R18). Eligible JATs
 * are pruned via sge_bury_ja_task, which owns its own BDB transaction per
 * KTD6 (no outer wrap; the sweep loops one JAT at a time).
 *
 * Runs under LOCK_GLOBAL write, matching the sge_sharetree_tick_handler
 * pattern.
 *
 * The event carries a "sweep_all" flag in aKey1: when 0 (normal), the tick
 * respects retention gates and short-circuits if both are 0 (feature off);
 * when 1, the tick drains every JFINISHED ja_task on master_job_list
 * regardless of retention state (still capped by sweep_batch per tick). The
 * sweep_all=1 mode is activated by sge_reschedule_finished_jobs_sweep() when
 * retention has just been turned off via qconf -mconf, and by the bootstrap
 * tick after qmaster start (in case retained ja_tasks were reloaded from
 * spool for a cluster whose retention was disabled between shutdowns).
 * The handler keeps rescheduling with sweep_all=1 until the drain is complete
 * (finished.size() <= sweep_batch), then transitions to the normal cadence.
 */
/** @brief Prune retained finished tasks that have outlived the retention window
 *
 * @param anEvent the timed event that fired
 * @param monitor for monitoring qmaster threads
 */
static void
sge_finished_jobs_sweep_handler(te_event_t anEvent, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   const uint32_t keep_time = mconf_get_finished_jobs_keep_time();
   const uint32_t max_finished = mconf_get_finished_jobs_max();
   const uint32_t sweep_interval = static_cast<uint32_t>(mconf_get_finished_jobs_sweep_interval());
   const bool sweep_all = (te_get_first_numeric_key(anEvent) != 0);

   /* Feature off AND no drain requested: skip the walk entirely, still
    * self-reschedule at the normal cadence so a runtime qconf -mconf enable
    * is picked up on the next tick. */
   if (!sweep_all && keep_time == 0 && max_finished == 0) {
      te_event_t ev = te_new_event(sge_get_gmt64() + sge_gmt32_to_gmt64(sweep_interval),
                                   TYPE_FINISHED_JOBS_SWEEP_EVENT, ONE_TIME_EVENT,
                                   0, 0, "finished-jobs-sweep");
      te_add_event(ev);
      te_free_event(&ev);
      DRETURN_VOID;
   }

   ocs::uti::ScopedLock global_lock(LOCK_GLOBAL, LOCK_WRITE, monitor);

   struct PruneCandidate {
      ocs::tom::Element<ocs::tom::JB> job;
      ocs::tom::Element<ocs::tom::JAT> ja_task;
      uint64_t end_time;
   };

   /* Phase 1: enumerate all finished ja_tasks with their end_time. Store raw
    * pointers into master_job_list -- we hold LOCK_GLOBAL write for the whole
    * tick, so nothing else can mutate the list, the JBs, or their JAT
    * sublists. Phase 3 uses the stored pointers directly, avoiding a per-JAT
    * ID relookup. sge_bury_ja_task on entry i removes only that JAT (and
    * possibly its whole JB if entry i was the last JAT on it), which cannot
    * invalidate any other entry's pointers: each JAT appears at most once,
    * and if a JB is whole-removed at entry i then no other entry references
    * it (that would contradict the "last remaining JAT" precondition). */
   std::vector<PruneCandidate> finished;
   const auto master_job_list = ocs::DataStore::master_list_rw<SGE_TYPE_JOB>();
   for (const auto job : master_job_list) {
      for (const auto ja_task : job.get<JB_ja_tasks>()) {
         if (ja_task.get<JAT_status>() == JFINISHED) {
            finished.push_back({job, ja_task, ja_task.get<JAT_end_time>()});
         }
      }
   }

   /* Phase 2: compute eligibility. Sort by end_time ascending so oldest come
    * first — lets us mark the count-eligible prefix trivially and gives us
    * predictable time-based eviction order. */
   std::sort(finished.begin(), finished.end(),
             [](const PruneCandidate &a, const PruneCandidate &b) {
                return a.end_time < b.end_time;
             });

   const size_t count_overflow = (max_finished > 0 && finished.size() > max_finished)
                                    ? finished.size() - max_finished
                                    : 0;
   const uint64_t curr_time = sge_get_gmt64();
   const uint64_t keep_time_delta = (keep_time > 0) ? sge_gmt32_to_gmt64(keep_time) : 0;
   const uint32_t sweep_batch = static_cast<uint32_t>(mconf_get_finished_jobs_sweep_batch());

   std::vector<PruneCandidate> eligible;
   for (size_t i = 0; i < finished.size() && eligible.size() < sweep_batch; ++i) {
      if (sweep_all) {
         /* Drain mode: every finished ja_task is eligible until sweep_batch
          * bites. Ignores keep_time / max — used when retention has just
          * been turned off (via qconf -mconf) or on qmaster start-up with
          * retained ja_tasks reloaded from spool. */
         eligible.push_back(finished[i]);
         continue;
      }
      const bool count_eligible = (i < count_overflow);
      const bool time_eligible = (keep_time > 0 && finished[i].end_time > 0 &&
                                  finished[i].end_time + keep_time_delta < curr_time);
      if (count_eligible || time_eligible) {
         eligible.push_back(finished[i]);
      }
   }

   /* Phase 3: prune. Pointers stored in phase 1 remain valid under the
    * still-held LOCK_GLOBAL write (see PruneCandidate comment above). */
   const char *sge_root = bootstrap_get_sge_root();
   for (const PruneCandidate &c : eligible) {
      sge_bury_ja_task(sge_root, c.job, c.job.get<JB_job_number>(),
                       c.ja_task, 1 /* spool_job */, 0 /* no_events */,
                       ocs::SessionManager::GDI_SESSION_NONE);
   }

   global_lock.unlock();

   /* Self-reschedule at +sweep_interval. Runtime tunable changes take effect
    * on the next tick; sge_reschedule_finished_jobs_sweep() (called from
    * configuration_qmaster.cc after qconf -mconf) drops the pending event and
    * re-queues at +5 s for a tighter response to interval shortening.
    *
    * Carry sweep_all=1 forward when we were in drain mode AND there are still
    * finished ja_tasks beyond this tick's sweep_batch to clear -- the next
    * tick continues the drain. Otherwise the drain is complete (or this was
    * a normal tick) and the next tick uses sweep_all=0. */
   const uint32_t next_sweep_all = (sweep_all && finished.size() > sweep_batch) ? 1u : 0u;
   te_event_t ev = te_new_event(sge_get_gmt64() + sge_gmt32_to_gmt64(sweep_interval),
                                TYPE_FINISHED_JOBS_SWEEP_EVENT, ONE_TIME_EVENT,
                                next_sweep_all, 0, "finished-jobs-sweep");
   te_add_event(ev);
   te_free_event(&ev);

   DRETURN_VOID;
}

/* sge_reschedule_finished_jobs_sweep() lives in ocs_FinishedJobs.cc so it can
 * be linked into consumers (e.g. lightweight test binaries) that do not pull
 * in this whole translation unit. See ocs_FinishedJobs.h. */

/**
 * @brief Register event handlers
 *
 * registers event handlers
 */
/** @brief Register the handler for every timed event type
 */
void
sge_timer_register_event_handler() {
   DENTER(TOP_LAYER);

   /*
    * recurring events
    */

   te_register_event_handler(sge_store_job_number, TYPE_JOB_NUMBER_EVENT);

   te_register_event_handler(sge_store_ar_id, TYPE_AR_ID_EVENT);

   te_register_event_handler(sge_load_value_cleanup_handler, TYPE_LOAD_VALUE_CLEANUP_EVENT);

   te_register_event_handler(sge_automatic_user_cleanup_handler, TYPE_AUTOMATIC_USER_CLEANUP_EVENT);

   te_register_event_handler(sge_automatic_host_cleanup_handler, TYPE_AUTOMATIC_HOST_CLEANUP_EVENT);

   te_register_event_handler(ocs::SessionManager::session_cleanup_handler, TYPE_SESSION_CLEANUP_EVENT);

   te_register_event_handler(sge_sharetree_spool_handler, TYPE_SHARETREE_SPOOL_EVENT);

   te_register_event_handler(sge_sharetree_tick_handler, TYPE_SHARETREE_TICK_EVENT);

   te_register_event_handler(sge_finished_jobs_sweep_handler, TYPE_FINISHED_JOBS_SWEEP_EVENT);

   /*
    * one time events
    */

   te_register_event_handler(sge_job_resend_event_handler, TYPE_JOB_RESEND_EVENT);

   te_register_event_handler(sge_job_enfoce_limit_handler, TYPE_ENFORCE_LIMIT_EVENT);

   te_register_event_handler(sge_calendar_event_handler, TYPE_CALENDAR_EVENT);

   te_register_event_handler(resend_signal_event, TYPE_SIGNAL_RESEND_EVENT);

   te_register_event_handler(reschedule_unknown_event, TYPE_RESCHEDULE_UNKNOWN_EVENT);

   te_register_event_handler(sge_ar_event_handler, TYPE_AR_EVENT);

   DRETURN_VOID;
}

/**
 * @brief Start periodic qmaster tasks
 *
 * Arms the recurring events qmaster needs. Periodic tasks are implemented as
 * recurring events or as one-time events that reschedule themselves.
 *
 * @return nothing
 */
void sge_timer_start_periodic_tasks() {
   DENTER(TOP_LAYER);

   te_event_t ev = nullptr;

   /* recurring events */
   ev = te_new_event(sge_gmt32_to_gmt64(15), TYPE_JOB_NUMBER_EVENT, RECURRING_EVENT, 0, 0, "job_number_changed");
   te_add_event(ev);
   te_free_event(&ev);

   ev = te_new_event(sge_gmt32_to_gmt64(15), TYPE_AR_ID_EVENT, RECURRING_EVENT, 0, 0, "ar_id_changed");
   te_add_event(ev);
   te_free_event(&ev);

   ev = te_new_event(sge_gmt32_to_gmt64(15), TYPE_LOAD_VALUE_CLEANUP_EVENT, RECURRING_EVENT, 0, 0, "load-value-cleanup");
   te_add_event(ev);
   te_free_event(&ev);

   ev = te_new_event(sge_gmt32_to_gmt64(60), TYPE_AUTOMATIC_USER_CLEANUP_EVENT, RECURRING_EVENT, 0, 0, "automatic-user-cleanup");
   te_add_event(ev);
   te_free_event(&ev);

   ev = te_new_event(sge_gmt32_to_gmt64(60), TYPE_AUTOMATIC_HOST_CLEANUP_EVENT, RECURRING_EVENT, 0, 0, "automatic-host-cleanup");
   te_add_event(ev);
   te_free_event(&ev);

   ev = te_new_event(sge_gmt32_to_gmt64(120), TYPE_SESSION_CLEANUP_EVENT, RECURRING_EVENT, 0, 0, "session-cleanup");
   te_add_event(ev);
   te_free_event(&ev);

   /* CS-1239: bootstrap the share-tree spool event at +5 s so a freshly
    * started qmaster drains the per-finish dirty FIFOs within seconds
    * rather than waiting up to STREE_SPOOL_INTERVAL (240 s default). The
    * handler self-reschedules (ONE_TIME_EVENT, not RECURRING_EVENT) so the
    * next due time can depend on how much work is left after each tick.
    * Same caveat as for the decay event: a runtime change to
    * STREE_SPOOL_INTERVAL takes effect only on the *next* tick, so
    * configuration_qmaster.cc::do_mod_config also calls
    * sge_reschedule_sharetree_spool() to drop the pending event and
    * re-queue at +5 s. */
   ev = te_new_event(sge_get_gmt64() + sge_gmt32_to_gmt64(5),
                     TYPE_SHARETREE_SPOOL_EVENT, ONE_TIME_EVENT, 0, 0, "sharetree-spool");
   te_add_event(ev);
   te_free_event(&ev);

   /* CS-1239: bootstrap the periodic share-tree tick (decay + batched
    * USER_MOD/PROJECT_MOD publish) at +5 s so a freshly started qmaster
    * decays the usage within seconds. After the first tick the handler
    * self-reschedules at +STREE_TICK_INTERVAL. ONE_TIME_EVENT +
    * handler-side reschedule means a runtime change to STREE_TICK_INTERVAL
    * takes effect on the next tick. Config changes that need to take effect
    * *sooner* go through sge_reschedule_sharetree_tick() from
    * configuration_qmaster.cc. */
   ev = te_new_event(sge_get_gmt64() + sge_gmt32_to_gmt64(5),
                     TYPE_SHARETREE_TICK_EVENT, ONE_TIME_EVENT, 0, 0, "sharetree-tick");
   te_add_event(ev);
   te_free_event(&ev);

   /* CS-1908: bootstrap the finished-job retention sweep at +5 s.
    *
    * The bootstrap arms sweep_all=1 ONLY when the effective retention
    * config is OFF (both tunables 0) so any retained ja_tasks that
    * reloaded from spool are drained cleanly — this covers the case
    * where the operator disabled retention between shutdowns. When
    * retention is currently ON we arm sweep_all=0: the reloaded
    * retained ja_tasks are legitimately kept and the normal cadence
    * (age/count bounds only) governs their prune schedule. Passing
    * sweep_all=1 unconditionally would drain the retained set at
    * every restart, which is exactly what R3/R4 forbid.
    *
    * The handler self-reschedules at +finished_jobs_sweep_interval.
    * Config changes that need to take effect sooner go through
    * sge_reschedule_finished_jobs_sweep() from configuration_qmaster.cc. */
   const uint32_t boot_sweep_all =
      (mconf_get_finished_jobs_keep_time() == 0 && mconf_get_finished_jobs_max() == 0) ? 1u : 0u;
   ev = te_new_event(sge_get_gmt64() + sge_gmt32_to_gmt64(5),
                     TYPE_FINISHED_JOBS_SWEEP_EVENT, ONE_TIME_EVENT,
                     boot_sweep_all, 0, "finished-jobs-sweep");
   te_add_event(ev);
   te_free_event(&ev);

   DRETURN_VOID;
}

/** @brief Start the timer thread pool
 *
 * @param monitor for monitoring qmaster threads
 * @return nothing
 */
void
sge_timer_initialize(monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   ocs::comm::Thread *dummy_thread_p = nullptr;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   te_init();
   DPRINTF("timed event module has been initialized\n");
   heartbeat_initialize();
   DPRINTF("heartbeat module initialized\n");
   ar_initialize_timer(&answer_list, monitor, ocs::SessionManager::GDI_SESSION_NONE);
   answer_list_output(&answer_list);
   DPRINTF("ar and corresponding timers are initialized\n");
   calendar_initalize_timer(monitor);
   DPRINTF("queue states and corresponding timers are initialized due to calendar settings\n");
   host_initalitze_timer();
   DPRINTF("reschedule unknown timer have been initialized\n");
   sge_timer_register_event_handler();
   DPRINTF("timer are registered at timed event module\n");
   sge_timer_start_periodic_tasks();
   DPRINTF("periodic tasks are registered at timed event module\n");
   sge_initialize_persistance_timer();
   DPRINTF("persistence timer initialized at timed event module\n");
   sge_setup_job_resend();
   DPRINTF("job resend functionality initialized\n");
   sge_add_check_limit_trigger();
   DPRINTF("added timer event to check load reports and possibly to enforce limits\n");
#if defined(OCS_WITH_OPENSSL)
   ocs::qmaster::cert_renewal_initialize();
   DPRINTF("added timer event to check certificate renewal\n");
#endif

   DPRINTF(SFN " related initialisation has been done\n", to_cstr(TIMER_THREAD));

   Main_Control.timer_thread_pool = new ocs::comm::ThreadList();
   Main_Control.timer_thread_pool->create_thread(&dummy_thread_p, to_cstr(TIMER_THREAD), 0,
                                                 sge_timer_main, nullptr, nullptr, ocs::comm::ThreadType::TIMER);
   DRETURN_VOID;
}

/** @brief Stop the timer threads and wait for them
 * @return nothing
 */
void
sge_timer_terminate() {
   DENTER(TOP_LAYER);

   for (ocs::comm::Thread *pool_thread : Main_Control.timer_thread_pool->threads()) {
      cl_thread_shutdown(pool_thread);
   }

   // wake up the timer thread(s)
   ocs::uti::ScopedMutex event_lock("event_control_mutex", &Event_Control.mutex);
   pthread_cond_broadcast(&Event_Control.cond_var);
   event_lock.unlock();

   ocs::comm::Thread *thread = Main_Control.timer_thread_pool->first();
   while (thread != nullptr) {
      DPRINTF("getting canceled\n");
      Main_Control.timer_thread_pool->delete_thread(thread);

      thread = Main_Control.timer_thread_pool->first();
   }
   DPRINTF("all " SFN " threads terminated\n", to_cstr(TIMER_THREAD));
   te_shutdown();

   DPRINTF(SFN " related cleanup has been done\n", to_cstr(TIMER_THREAD));
   INFO(MSG_THREAD_XTERMINATED_S, to_cstr(TIMER_THREAD));

   DRETURN_VOID;
}

/**
 * @brief Deliver timed events due
 *
 * Check whether system clock has been put back. If so, adjust event due
 * times. Check if event list does contain events. If so, fetch first event
 * and check whether it is due. If there is a due event, search event handler
 * table for a matching event handler and invoke it.
 * After event delivery an event with event mode 'ONE_TIME_EVENT' will be
 * removed. An event with event mode 'RECURRING_EVENT' will be delivered
 * repeatedly.
 * The event list MUST be sorted in ascending event due time order.
 *
 * @param arg not used
 *
 * @return does not return
 *
 * @note MT-NOTE: 'sge_timer_main()' is a thread function. Do NOT use this
 *       MT-NOTE: function in any other way!
 *       MT-NOTE:
 *       MT-NOTE: If the event list is empty, 'sge_timer_main()' will wait until
 *       MT-NOTE: an event has been added.
 *       MT-NOTE:
 *       MT-NOTE: If no event is due, i.e. the due date of the next event does lie
 *       MT-NOTE: ahead, 'sge_timer_main()' does wait until the next event does
 *       MT-NOTE: become due, or an event which is due earlier has been added. If
 *       MT-NOTE: an event has been deleted while waiting ('Event_Control.deleted'
 *       MT-NOTE: equals 'true'), skip the current event and start over. The
 *       MT-NOTE: deleted event maybe the event 'sge_timer_main()' has been
 *       MT-NOTE: waiting for.
 *       MT-NOTE:
 *       MT-NOTE: Before 'te_scan_table_and_deliver()' is invoked,
 *       MT-NOTE: 'Event_Control.mutex' MUST be unlocked. Otherwise, a deadlock
 *       MT-NOTE: may occur due to recursive mutex locking.
 */
[[noreturn]] void *
sge_timer_main(void *arg) {
   DENTER(TOP_LAYER);

   auto *thread_config = static_cast<ocs::comm::Thread*>(arg);
   monitoring_t monitor;
   monitoring_t *p_monitor = &monitor;

   ocs::tom::Element<ocs::tom::TE> le;
   te_event_t te = nullptr;
   uint64_t next_prof_output = 0;

   DPRINTF("started\n");

   // set the thread name and id used by logging and others
   const char *thread_name = thread_config->thread_name.c_str();
   int thread_id = thread_config->thread_id;
   component_set_thread_name(thread_name);
   component_set_thread_id(thread_id);
   DPRINTF(SFN "(%d) started\n", thread_name, thread_id);

   // init monitoring
   cl_thread_func_startup(thread_config);
   sge_monitor_init(p_monitor, thread_config->thread_name.c_str(), TET_EXT, TET_WARNING, TET_ERROR,
                    ocs::ReportingFileWriter::create_monitoring_records);
   sge_qmaster_thread_init(QMASTER, TIMER_THREAD, true);

   /* register at profiling module */
   set_thread_name(pthread_self(), "TEvent Thread");
   conf_update_thread_profiling("TEvent Thread");

   while (true) {
      // Set when the wait below was interrupted because the event list changed.
      // From that moment on `le` points into the list as it was BEFORE the wait,
      // and the mutex has already been given up, so the element must not be
      // unchained any more - see the fall-through below.
      bool list_changed = false;

      thread_start_stop_profiling();

      ocs::uti::ScopedMutex event_lock("event_control_mutex", &Event_Control.mutex);

      te_check_time(sge_get_gmt64());

      Event_Control.last = sge_get_gmt64();

      MONITOR_IDLE_TIME(te_wait_empty(), p_monitor, mconf_get_monitoring_options());
      MONITOR_MESSAGES(p_monitor);

      MONITOR_TET_COUNT(p_monitor);
      // Event_Control.list is the process-lifetime TE list created in te_init()
      const auto event_list = ocs::tom::List<ocs::tom::TE>::from_typed(Event_Control.list);
      MONITOR_TET_EVENT(p_monitor, static_cast<uint32_t>(event_list.size()));

      le = event_list.front();
      te = te_event_from_list_elem(le);

      if (const uint64_t now = Event_Control.next = sge_get_gmt64(); te->when > now) {
         Event_Control.next = te->when;
         Event_Control.deleted = false;
         MONITOR_IDLE_TIME(te_wait_next(te, now), p_monitor, mconf_get_monitoring_options());

         if ((Event_Control.next < te->when) || Event_Control.deleted) {
            DPRINTF("%s: event list changed - next:" sge_u64 " --> start over\n", __func__, Event_Control.next);

            event_lock.unlock();

            if (!sge_thread_has_shutdown_started()) {
               te_free_event(&te);
               sge_monitor_output(p_monitor);
               continue;
            }

            // During shutdown we deliberately do NOT continue: the thread ends at
            // the cancellation point at the bottom of this loop, and continue would
            // skip it. Fall through to reach it - but remember that the list is not
            // the one `le` came from any more.
            //
            // CS-2558: without this the fall-through unchained `le` from a list that
            // te_delete_*() had meanwhile rebuilt with lSplit(), which recreates
            // Event_Control.list outright when it empties. lDechainElem() then saw
            // element and list carrying different descriptors, reported "Dechaining
            // element from other list" and aborted the whole qmaster. It did so
            // without the mutex, which had been given up just above, and the unlock
            // further down released it a second time.
            list_changed = true;
         }
      }

      MONITOR_TET_EXEC(p_monitor);

      if (!list_changed) {
         event_list.erase(le);

         event_lock.unlock();
      }

      if (!sge_thread_has_shutdown_started()) {
         te_scan_table_and_deliver(te, p_monitor);
      }
      te_free_event(&te);

      sge_monitor_output(p_monitor);
      thread_output_profiling("timed event thread profiling summary:", &next_prof_output);

      /* pthread cancellation point */
      do {
         int execute = 0;

         pthread_cleanup_push(reinterpret_cast<void (*)(void*)>(sge_timer_cleanup_monitor), (void *) p_monitor);
         cl_thread_func_testcancel(thread_config);
         pthread_cleanup_pop(execute);

         sge_thread_usleep_during_shutdown();
      } while (sge_thread_has_shutdown_started());
   }

   // Don't add cleanup code here. It will never be executed. Instead, register a cleanup function with
   // pthread_cleanup_push()/pthread_cleanup_pop() before and after the call of cl_thread_func_testcancel()
}

