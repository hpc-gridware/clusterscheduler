/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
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

/** @file
 * @brief Deferred spooling and event emission for share tree usage
 */

#include <string>
#include <unordered_map>

#include "evm/sge_event_master.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_Usage.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_userprj.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_UU.h"

#include "tom/ocs_List.h"

#include "uti/ocs_UniqueFifo.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

#include "ocs_SharetreeUsage.h"
#include "sge_persistence_qmaster.h"
#include "sge_qmaster_timed_event.h"

namespace {
   /* Spool FIFOs - drained by the TET share-tree spool handler, no event
    * traffic, just disk writes. */
   ocs::UniqueFifo<std::string> dirty_users_spool;
   ocs::UniqueFifo<std::string> dirty_projects_spool;

   /* Event FIFOs - drained by the TET share-tree tick handler inside one
    * event-master transaction. */
   ocs::UniqueFifo<std::string> dirty_users_event;
   ocs::UniqueFifo<std::string> dirty_projects_event;

   /* Time of the last sgeE_USER_MOD / sgeE_PROJECT_MOD sent from the event
    * FIFOs per name (CS-3512), in memory only. A missing name counts as never
    * sent. Names of deleted objects are dropped by prune_event_times(). */
   std::unordered_map<std::string, uint64_t> user_event_times;
   std::unordered_map<std::string, uint64_t> project_event_times;

   /**
    * @brief Spool one user by name
    *
    * Skips silently if the user has been removed between
    * mark_user_spool_dirty and the flush (qconf -duser race).
    *
    * @param name the user
    * @param gdi_session the session the change belongs to
    */
   void spool_one_user(const std::string &name, uint64_t gdi_session) {
      DENTER(TOP_LAYER);
      const auto master_user_list = ocs::DataStore::master_list_rw<SGE_TYPE_USER>();
      const auto u = master_user_list.find_first<UU_name>(name.c_str());
      if (!u) {
         DRETURN_VOID;
      }
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      sge_event_spool(&answer_list, 0, sgeE_USER_MOD, 0, 0, name.c_str(),
                      nullptr, nullptr, u, nullptr, nullptr, false, true, gdi_session);
      answer_list_output(&answer_list);
      DRETURN_VOID;
   }

   /**
    * @brief Spool one project by name
    *
    * Skips silently if the project has been removed in the meantime.
    *
    * @param name the project
    * @param gdi_session the session the change belongs to
    */
   void spool_one_project(const std::string &name, uint64_t gdi_session) {
      DENTER(TOP_LAYER);
      const auto master_project_list = ocs::DataStore::master_list_rw<SGE_TYPE_PROJECT>();
      const auto p = master_project_list.find_first<PR_name>(name.c_str());
      if (!p) {
         DRETURN_VOID;
      }
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      sge_event_spool(&answer_list, 0, sgeE_PROJECT_MOD, 0, 0, name.c_str(),
                      nullptr, nullptr, p, nullptr, nullptr, false, true, gdi_session);
      answer_list_output(&answer_list);
      DRETURN_VOID;
   }

   /**
    * @brief Emit sgeE_USER_MOD for one user
    *
    * The caller owns the event-master transaction. Skips silently if the
    * user was removed since the mark.
    *
    * @param name the user
    * @param gdi_session the session the event belongs to
    * @return true if the event was added, false if the user does not exist
    */
   bool emit_one_user_event(const std::string &name, uint64_t gdi_session) {
      DENTER(TOP_LAYER);
      const auto master_user_list = ocs::DataStore::master_list_rw<SGE_TYPE_USER>();
      const auto u = master_user_list.find_first<UU_name>(name.c_str());
      if (!u) {
         DRETURN(false);
      }
      sge_add_event(0, sgeE_USER_MOD, 0, 0, name.c_str(), nullptr, nullptr, u, gdi_session);
      DRETURN(true);
   }

   /**
    * @brief Emit sgeE_PROJECT_MOD for one project
    *
    * Same contract as the user helper above.
    *
    * @param name the project
    * @param gdi_session the session the event belongs to
    * @return true if the event was added, false if the project does not exist
    */
   bool emit_one_project_event(const std::string &name, uint64_t gdi_session) {
      DENTER(TOP_LAYER);
      const auto master_project_list = ocs::DataStore::master_list_rw<SGE_TYPE_PROJECT>();
      const auto p = master_project_list.find_first<PR_name>(name.c_str());
      if (!p) {
         DRETURN(false);
      }
      sge_add_event(0, sgeE_PROJECT_MOD, 0, 0, name.c_str(), nullptr, nullptr, p, gdi_session);
      DRETURN(true);
   }

   /**
    * @brief Whether an object has to be sent again because of decay, looked up by name
    * @param event_times the time of the last MOD event per name
    * @param name the user or project
    * @param curr_time the current time in microseconds
    * @param event_interval the interval from ocs::Usage::get_decay_event_interval() in microseconds
    * @param tick_interval the time until the next share tree tick in microseconds
    * @return true if a MOD event has to be sent in this tick
    */
   bool is_decay_event_due(const std::unordered_map<std::string, uint64_t> &event_times, const char *name,
                           const uint64_t curr_time, const uint64_t event_interval, const uint64_t tick_interval) {
      if (name == nullptr) {
         return false;
      }
      const auto it = event_times.find(name);
      const uint64_t last_event_time = it == event_times.end() ? 0 : it->second;
      return ocs::Usage::is_decay_event_due(last_event_time, curr_time, event_interval, tick_interval);
   }

   /**
    * @brief Drop the event times of objects that no longer exist
    *
    * Only walks the map when it holds more names than the master list has
    * objects, which happens only after a delete.
    *
    * @tparam NAME the name field of the object
    * @tparam List the master list handle type
    * @param event_times the time of the last MOD event per name
    * @param master_list the master list of the objects
    * @return nothing
    */
   template <auto NAME, typename List>
   void prune_event_times(std::unordered_map<std::string, uint64_t> &event_times, const List master_list) {
      if (event_times.size() <= master_list.size()) {
         return;
      }
      std::erase_if(event_times, [&master_list](const auto &entry) {
         return !master_list.template find_first<NAME>(entry.first.c_str());
      });
   }
}

/** Mark a user object dirty for spooling. Names are de-duplicated: a
 *  second call with the same name while the first is still queued is
 *  a no-op.
 *
 *  @param name the user
 */
void
ocs::SharetreeUsage::mark_user_spool_dirty(const char *name) {
   if (name == nullptr) {
      return;
   }
   dirty_users_spool.push(name);
}

/** Mark a project object dirty for spooling. De-duplicated.
 *  @param name the project
 */
void
ocs::SharetreeUsage::mark_project_spool_dirty(const char *name) {
   if (name == nullptr) {
      return;
   }
   dirty_projects_spool.push(name);
}

/** Mark a user object dirty for event emission. De-duplicated. The
 *  next share-tree tick will emit sgeE_USER_MOD for this user inside
 *  the publish transaction.
 *
 *  @param name the user
 */
void
ocs::SharetreeUsage::mark_user_event_dirty(const char *name) {
   if (name == nullptr) {
      return;
   }
   dirty_users_event.push(name);
}

/** Mark a project object dirty for event emission. De-duplicated.
 *  @param name the project
 */
void
ocs::SharetreeUsage::mark_project_event_dirty(const char *name) {
   if (name == nullptr) {
      return;
   }
   dirty_projects_event.push(name);
}

/** Returns true if either event FIFO has at least one entry. The
 *  share-tree tick handler uses this to decide whether to open an
 *  event-master transaction at all.
 *
 *  @return true when either FIFO has an entry
 */
bool
ocs::SharetreeUsage::has_event_dirty() {
   return !dirty_users_event.empty() || !dirty_projects_event.empty();
}

/** @brief Whether a user has to be sent again because of the decay of its usage (CS-3512)
 *
 *  Looks up the time of the last sgeE_USER_MOD sent for the user and applies
 *  ocs::Usage::is_decay_event_due(). The caller checks beforehand that the
 *  user holds decaying usage at all.
 *
 *  @param name the user
 *  @param curr_time the current time in microseconds
 *  @param event_interval the interval from ocs::Usage::get_decay_event_interval() in microseconds
 *  @param tick_interval the time until the next share tree tick in microseconds
 *  @return true if the user has to be marked event-dirty in this tick
 */
bool
ocs::SharetreeUsage::is_user_decay_event_due(const char *name, const uint64_t curr_time,
                                             const uint64_t event_interval, const uint64_t tick_interval) {
   return is_decay_event_due(user_event_times, name, curr_time, event_interval, tick_interval);
}

/** @brief Whether a project has to be sent again because of the decay of its usage (CS-3512)
 *
 *  Same contract as is_user_decay_event_due().
 *
 *  @param name the project
 *  @param curr_time the current time in microseconds
 *  @param event_interval the interval from ocs::Usage::get_decay_event_interval() in microseconds
 *  @param tick_interval the time until the next share tree tick in microseconds
 *  @return true if the project has to be marked event-dirty in this tick
 */
bool
ocs::SharetreeUsage::is_project_decay_event_due(const char *name, const uint64_t curr_time,
                                                const uint64_t event_interval, const uint64_t tick_interval) {
   return is_decay_event_due(project_event_times, name, curr_time, event_interval, tick_interval);
}

/** @brief Drop the event times of deleted users and projects (CS-3512)
 *
 *  Called by the share tree tick. Cheap when nothing was deleted.
 *
 *  @return nothing
 */
void
ocs::SharetreeUsage::prune_event_times() {
   ::prune_event_times<UU_name>(user_event_times, ocs::DataStore::master_list<SGE_TYPE_USER>());
   ::prune_event_times<PR_name>(project_event_times, ocs::DataStore::master_list<SGE_TYPE_PROJECT>());
}

/** @brief Drain the user event FIFO, emitting sgeE_USER_MOD for each entry
 *
 *  The events are added via sge_add_event. Must be called inside an open
 *  event-master transaction (sge_set_commit_required ... sge_commit) so the
 *  events ship as one package with the project events. event_time is kept
 *  per user for the decay rule of the share tree tick (CS-3512); it has to be
 *  the time the sent usage was decayed to, not a later one, or the rule
 *  underestimates how far the mirrors lag behind.
 *
 *  @param gdi_session the session the events belong to
 *  @param event_time the time the usage of the users was decayed to, in microseconds
 *  @return nothing
 */
void
ocs::SharetreeUsage::emit_dirty_user_events(const uint64_t gdi_session, const uint64_t event_time) {
   while (!dirty_users_event.empty()) {
      auto name = dirty_users_event.pop_front();
      if (emit_one_user_event(name, gdi_session)) {
         user_event_times.insert_or_assign(std::move(name), event_time);
      }
   }
}

/** @brief Drain the project event FIFO, emitting sgeE_PROJECT_MOD for each entry
 *
 *  Same contract as emit_dirty_user_events.
 *
 *  @param gdi_session the session the events belong to
 *  @param event_time the time the usage of the projects was decayed to, in microseconds
 *  @return nothing
 */
void
ocs::SharetreeUsage::emit_dirty_project_events(const uint64_t gdi_session, const uint64_t event_time) {
   while (!dirty_projects_event.empty()) {
      auto name = dirty_projects_event.pop_front();
      if (emit_one_project_event(name, gdi_session)) {
         project_event_times.insert_or_assign(std::move(name), event_time);
      }
   }
}

/** @brief Drain both event FIFOs entirely, emitting the queued MOD events
 *
 *  Called by qconf -clearusage when no share tree is configured: the tick,
 *  which sends the events otherwise, does nothing then. Caller is responsible
 *  for the surrounding transaction. The cleared usage does not decay, so
 *  the current time is a safe event time for the decay rule (CS-3512).
 *
 *  @param gdi_session the session the events belong to
 *  @return nothing
 */
void
ocs::SharetreeUsage::emit_events_all(uint64_t gdi_session) {
   const uint64_t now = sge_get_gmt64();
   emit_dirty_user_events(gdi_session, now);
   emit_dirty_project_events(gdi_session, now);
}

/** Drain the head of the user and project spool FIFOs to the spool
 *  backend for up to budget_ms milliseconds. Returns the residual queue
 *  size (sum of users + projects still spool-dirty). A non-zero return
 *  means the caller should reschedule sooner; zero means the next idle
 *  gap is fine.
 *
 *  @param budget_ms how long to spend spooling
 *  @param gdi_session the session the change belongs to
 *  @return the residual queue size
 */
int
ocs::SharetreeUsage::spool_budget(int budget_ms, uint64_t gdi_session) {
   const uint64_t budget_end = sge_get_gmt64() + static_cast<uint64_t>(budget_ms) * 1000;
   // @todo We might want to get master_user_list and master_project_list here once and pass it
   //       to spool_one_user() and spool_one_project().

   /* Interleave users and projects so neither side starves the other when a
    * burst hits one of them. */
   while (sge_get_gmt64() < budget_end) {
      bool did_work = false;
      if (!dirty_users_spool.empty()) {
         spool_one_user(dirty_users_spool.pop_front(), gdi_session);
         did_work = true;
      }
      if (!dirty_projects_spool.empty()) {
         spool_one_project(dirty_projects_spool.pop_front(), gdi_session);
         did_work = true;
      }
      if (!did_work) {
         break;
      }
   }

   return static_cast<int>(dirty_users_spool.size() + dirty_projects_spool.size());
}

/** Drain both spool FIFOs entirely, ignoring any time budget. Called
 *  from the qmaster shutdown sequence before the spool backend is torn
 *  down.
 *
 *  @param gdi_session the session the change belongs to
 */
void
ocs::SharetreeUsage::spool_all(uint64_t gdi_session) {
   while (!dirty_users_spool.empty()) {
      spool_one_user(dirty_users_spool.pop_front(), gdi_session);
   }
   while (!dirty_projects_spool.empty()) {
      spool_one_project(dirty_projects_spool.pop_front(), gdi_session);
   }
}

/** CS-1239: re-schedule the periodic share-tree tick event with the *current*
 *  mconf_get_sharetree_tick_interval() value. Drops the pending one-time event
 *  and queues a fresh one at +5 s so a config change to STREE_TICK_INTERVAL
 *  takes effect within seconds rather than after the remaining (up to 300 s)
 *  lifetime of the already-queued event. Called from
 *  configuration_qmaster.cc::do_mod_config after merge_configuration()
 *  re-parses qmaster_params. Safe to call when no tick event is queued
 *  (delete is a no-op in that case); also safe to call from any thread
 *  (te_add_event / te_delete_one_time_event are MT-safe). */
void
sge_reschedule_sharetree_tick() {
   DENTER(TOP_LAYER);

   te_delete_one_time_event(TYPE_SHARETREE_TICK_EVENT, 0, 0, "sharetree-tick");

   te_event_t ev = te_new_event(sge_get_gmt64() + sge_gmt32_to_gmt64(5),
                                TYPE_SHARETREE_TICK_EVENT, ONE_TIME_EVENT,
                                0, 0, "sharetree-tick");
   te_add_event(ev);
   te_free_event(&ev);

   DRETURN_VOID;
}

/** CS-1239: re-schedule the periodic share-tree spool event. Same
 *  rationale as sge_reschedule_sharetree_tick() but for STREE_SPOOL_INTERVAL:
 *  a config change to STREE_SPOOL_INTERVAL would otherwise only take effect
 *  after the already-queued event fires (up to 240 s away on default
 *  configs), which made tests like issue_1385 - which pin the interval and
 *  read the spool file shortly after - flake. Drops the pending event and
 *  re-queues at +5 s. Same thread-safety / no-op-if-not-queued guarantees. */
void
sge_reschedule_sharetree_spool() {
   DENTER(TOP_LAYER);

   te_delete_one_time_event(TYPE_SHARETREE_SPOOL_EVENT, 0, 0, "sharetree-spool");

   te_event_t ev = te_new_event(sge_get_gmt64() + sge_gmt32_to_gmt64(5),
                                TYPE_SHARETREE_SPOOL_EVENT, ONE_TIME_EVENT,
                                0, 0, "sharetree-spool");
   te_add_event(ev);
   te_free_event(&ev);

   DRETURN_VOID;
}
