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
 * @brief The `qconf -clearusage` action, see the header
 */

#include <cstddef>

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_UU.h"
#include "tom/ocs_Element.h"
#include "uti/sge_rmon_macros.h"

#include "ocs_QConfUsageQmaster.h"
#include "ocs_SharetreeUsage.h"

namespace {
   /** @brief Clear the usage of every object of one list that has some, in memory
    *
    * Empties the two usage lists of every object that carries usage, bumps its
    * version once per list as a modify of both lists did, and leaves the rest
    * to the deferred usage spooling of CS-1239: the object is marked event-
    * and spool-dirty in ocs::SharetreeUsage, the next share tree tick (up to
    * STREE_TICK_INTERVAL later) sends the MOD event and sge_sharetree_spool_handler() writes it to the spool in
    * slices under a read lock. Spooling and announcing each object here, under
    * the write lock, made the request take 38 s for 10,000 users and time out
    * the client beyond that (CS-3502).
    *
    * An object without usage is not touched: clearing it would change nothing
    * but its version, its spool file and the event stream.
    *
    * The clearing is as durable as booked usage: if qmaster dies before the
    * spool handler wrote an object, the object comes back with its old usage
    * from the spool. A regular shutdown writes all of them.
    *
    * @tparam V the master list, SGE_TYPE_USER or SGE_TYPE_PROJECT
    * @tparam KeyF the field holding the object's name
    * @tparam UsageF the usage list field
    * @tparam ProjectF the per project usage field
    * @tparam VersionF the version field, the change marker of the object
    * @tparam MarkEvent ocs::SharetreeUsage::mark_user_event_dirty or the project one
    * @tparam MarkSpool ocs::SharetreeUsage::mark_user_spool_dirty or the project one
    * @return the number of objects whose usage was cleared
    */
   template <sge_object_type V, auto KeyF, auto UsageF, auto ProjectF, auto VersionF,
             void (*MarkEvent)(const char *), void (*MarkSpool)(const char *)>
   size_t
   clear_usage_of() {
      DENTER(TOP_LAYER);

      size_t cleared = 0;
      for (const auto ep : ocs::DataStore::master_list_rw<V>()) {
         if (ep.template get<UsageF>().empty() && ep.template get<ProjectF>().empty()) {
            continue;
         }
         ep.template set<UsageF>({});
         ep.template set<ProjectF>({});
         ep.template add<VersionF>(2);   // one for each list, as the modify of both lists counted

         const char *name = ep.template get<KeyF>();
         MarkEvent(name);
         MarkSpool(name);
         ++cleared;
      }

      DRETURN(cleared);
   }
}

/** @brief Clear the share tree usage of every user and every project, see the header
 *
 * Until CS-2963 the client read the names of all users and all projects and sent
 * one modify per list, with every name and the two emptied fields. That was no
 * longer a read-modify-write of whole objects - CS-2825 had cut the read to the
 * names - but it still raced: an object created between the read and the write
 * kept its usage, and one deleted in between failed the write. Under the lock
 * the set of objects is the set that is stored.
 *
 * Since CS-3502 the usage is cleared in memory only, and the MOD events and the
 * spooling are deferred as for booked usage (see clear_usage_of()). The request
 * stays one change under one lock. Without a share tree the tick handler does
 * not run its publish step, so the events are sent here instead: they are cheap,
 * it is the spooling that is not.
 *
 * @param packet the client request, for the session the events belong to
 * @param task the GDI task being answered
 * @param monitor for monitoring qmaster threads
 * @param parameter the action; it takes no arguments
 * @param answer_list receives the reason of a failure; clearing in memory cannot fail
 * @return true, the usage of every user and project was cleared
 */
bool
qconf_usage_clear_from_procedure(ocs::gdi::Packet *packet, [[maybe_unused]] ocs::gdi::Task *task,
                                 [[maybe_unused]] monitoring_t *monitor,
                                 [[maybe_unused]] const ocs::QConfActionParameter &parameter,
                                 [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   const size_t users = clear_usage_of<SGE_TYPE_USER, UU_name, UU_usage, UU_project, UU_version,
                                       ocs::SharetreeUsage::mark_user_event_dirty,
                                       ocs::SharetreeUsage::mark_user_spool_dirty>();
   const size_t projects = clear_usage_of<SGE_TYPE_PROJECT, PR_name, PR_usage, PR_project, PR_version,
                                          ocs::SharetreeUsage::mark_project_event_dirty,
                                          ocs::SharetreeUsage::mark_project_spool_dirty>();
   DPRINTF("cleared the usage of %zu users and %zu projects\n", users, projects);

   if (users + projects > 0) {
      ocs::SharetreeUsage::mark_share_tree_dirty();
      if (!ocs::DataStore::master_list<SGE_TYPE_SHARETREE>().front()) {
         ocs::SharetreeUsage::emit_events_all(packet->gdi_session);
      }
   }

   DRETURN(true);
}
