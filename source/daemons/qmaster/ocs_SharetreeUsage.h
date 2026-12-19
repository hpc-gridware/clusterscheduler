#pragma once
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

#include <cstdint>

namespace ocs {
   /** Dirty-set of user and project objects awaiting work (event emission and/or
    *  spool to the persistent store), introduced by CS-1239.
    *
    *  Two independent dirty axes, both backed by FIFO + dedup:
    *
    *    - SPOOL dirty: worker threads call mark_user_spool_dirty /
    *      mark_project_spool_dirty after summing a finished job's usage into
    *      the in-memory user/project objects. The TET share-tree spool
    *      handler calls spool_budget once per tick to spool a budget-bounded
    *      slice. Shutdown calls spool_all to drain whatever is left before
    *      the spool backend is torn down.
    *
    *    - EVENT dirty: worker threads and the TET decay handler call
    *      mark_user_event_dirty / mark_project_event_dirty for each user /
    *      project whose UU_/PR_/UPP_ usage just changed. The TET share-tree
    *      tick handler drains both FIFOs inside one event-master transaction
    *      (sge_set_commit_required / sge_commit), so mirror clients see the
    *      resulting sgeE_USER_MOD / sgeE_PROJECT_MOD events as one package.
    *      The tick sends no sgeE_NEW_SHARETREE (CS-3513): the node fields of
    *      the share tree are computed by the scheduler and by the share tree
    *      reports on their copies. Without a share tree the tick does
    *      nothing, so qconf -clearusage sends its events with emit_events_all.
    *
    *  The time of the last MOD event per user and project is kept in memory
    *  only (never spooled, CS-3512): the tick marks an object event-dirty
    *  because of decay only when is_user_decay_event_due() /
    *  is_project_decay_event_due() says the mirrors would otherwise lag
    *  behind by more than ocs::Usage::decay_event_threshold. Only the MOD
    *  events sent from the event FIFOs set the time; a MOD event of the
    *  generic modify path (qconf -muser, -mprj) does not, which costs at
    *  most one decay-driven event earlier than needed.
    *
    *  All methods must be called under LOCK_GLOBAL. The FIFOs are
    *  implicitly serialised through that lock; no second-level mutex.
    */
   class SharetreeUsage {
   public:
      static void mark_user_spool_dirty(const char *name);

      static void mark_project_spool_dirty(const char *name);

      static int spool_budget(int budget_ms, uint64_t gdi_session);

      static void spool_all(uint64_t gdi_session);

      static void mark_user_event_dirty(const char *name);

      static void mark_project_event_dirty(const char *name);

      static bool has_event_dirty();

      static bool is_user_decay_event_due(const char *name, uint64_t curr_time, uint64_t event_interval,
                                          uint64_t tick_interval);

      static bool is_project_decay_event_due(const char *name, uint64_t curr_time, uint64_t event_interval,
                                             uint64_t tick_interval);

      static void prune_event_times();

      static void emit_dirty_user_events(uint64_t gdi_session, uint64_t event_time);

      static void emit_dirty_project_events(uint64_t gdi_session, uint64_t event_time);

      static void emit_events_all(uint64_t gdi_session);

   };
}

void
sge_reschedule_sharetree_tick();

void
sge_reschedule_sharetree_spool();
