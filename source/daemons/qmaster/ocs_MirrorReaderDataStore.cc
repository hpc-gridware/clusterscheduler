/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024-2026 HPC-Gridware GmbH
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
 * @brief The read-only data store the reader threads answer from
 */

#include "mir/sge_mirror.h"

#include <sgeobj/ocs_Session.h>

#include "ocs_MirrorReaderDataStore.h"

#include "gdi/ocs_gdi_Packet.h"

/**
 * @brief Subscribe all object types, the reader threads may be asked for any of them
 * @return true on success, false if the subscription failed (CS-3380)
 */
bool ocs::MirrorReaderDataStore::subscribe_events() {
   const bool ret = sge_mirror_subscribe(evc, SGE_TYPE_ALL, nullptr, nullptr, nullptr, nullptr, nullptr) == SGE_EM_OK;
   evc->ec_set_flush(evc, sgeE_ALL_EVENTS, true, 0);
   evc->ec_set_edtime(evc, 1);
   return ret;
}

/**
 * @brief Note the last event and release the waiting read requests whose session is up to date now
 *
 * Moves the packets of ReaderWaitingRequestQueue whose session the reader data store has caught up with to
 * ReaderRequestQueue; the move wakes the reader threads.
 *
 * @param unique_id the unique id of the last event the reader data store has processed
 * @return nothing
 */
void ocs::MirrorReaderDataStore::update_sessions_and_move_requests(const uint64_t unique_id){
   DENTER(TOP_LAYER);

   // Update the session with the unique ID of the last event
   SessionManager::set_process_unique_id(unique_id);

   // Move waiting reader requests that can now be handled to the reader request queue
   const size_t moved_elements = ReaderWaitingRequestQueue.move_to_if(ReaderRequestQueue,
                                                                     [](const ocs::uti::Task &task) {
      // Find the packet stored in the task
      const auto *packet = static_cast<const ocs::gdi::Packet *>(task.data);

      // Move the packet if its session is up-to-date
      const uint64_t session_id = SessionManager::get_session_id(packet->user);
      return SessionManager::is_uptodate(session_id);
   });
   if (moved_elements > 0) {
      DPRINTF("Moved %zu elements so that they can now be handled by reader threads\n", moved_elements);
   }
   DRETURN_VOID;
}
