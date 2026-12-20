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
 * @brief The startup write list: objects repaired or created while sge_qmaster loads its spool (CS-3623)
 */

#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "uti/ocs_startup_progress.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/tom/ocs_tom_SPC.h"

#include "spool/msg_spoollib.h"
#include "spool/sge_spooling.h"
#include "spool/ocs_spool_startup.h"

namespace {
   /// one object recorded for the commit
   struct StartupEntry {
      const ocs::tom::ElementData *object; ///< the object, owned by its master list
      sge_object_type type;                ///< its object type
      std::string key;                     ///< the key it is spooled with
   };

   /// the objects recorded since the spool was blocked, in the order of their first record; main thread only
   std::vector<StartupEntry> recorded;

   /// type and key of every recorded object to its index in #recorded, so that a second record finds the first
   std::unordered_map<std::string, std::size_t> recorded_index;

   /// true between startup_block_writes() and startup_commit() or startup_discard(); main thread only
   bool blocking = false;

   /// the removals deferred since the spool was blocked, in the order they were deferred; main thread only
   std::vector<std::function<void()>> deferred;
} // namespace

namespace ocs::spool {
   /**
    * @brief Make spool_write_object() and spool_delete_object() refuse every call on a context
    *
    * Called by sge_qmaster before it reads its spooled data. The block is lifted by startup_commit().
    *
    * @param context the spooling context (SPC); nothing is done for nullptr
    */
   void
   startup_block_writes(ocs::tom::ElementData *context) {
      DENTER(TOP_LAYER);
      blocking = true;
      if (context != nullptr) {
         ocs::tom::Element<ocs::tom::SPC>::from_typed(context).set<SPC_write_blocked>(true);
      }
      DRETURN_VOID;
   }

   /**
    * @brief Are writes refused on a spooling context
    *
    * Without DENTER: called for every write and delete of the qmaster.
    *
    * @param context the spooling context (SPC), may be nullptr
    * @return true between startup_block_writes() and startup_commit()
    */
   bool
   writes_blocked(const ocs::tom::ElementData *context) {
      return context != nullptr && ocs::tom::ConstElement<ocs::tom::SPC>::from_typed(context).get<SPC_write_blocked>();
   }

   /**
    * @brief Record an object to be written by startup_commit()
    *
    * An object recorded again under the same type and key is written once. The last handle recorded wins, so
    * an object that was replaced in its master list is written in the version that is there now.
    *
    * @param object the object; it must stay in its master list until the commit
    * @param type its object type
    * @param key the key it is spooled with
    */
   void
   startup_record(const ocs::tom::ConstRawElement object, const sge_object_type type, const std::string &key) {
      DENTER(TOP_LAYER);
      const ocs::tom::ElementData *data = object;
      std::string index_key = std::to_string(static_cast<int>(type));
      index_key += '/';
      index_key += key;
      if (const auto [it, inserted] = recorded_index.try_emplace(std::move(index_key), recorded.size()); !inserted) {
         recorded[it->second].object = data;
      } else {
         recorded.push_back({data, type, key});
      }
      DRETURN_VOID;
   }

   /**
    * @brief The number of objects recorded and not yet written
    * @return the number of distinct objects startup_commit() would write
    */
   std::size_t
   startup_record_count() {
      return recorded.size();
   }

   /**
    * @brief Defer a write to the spool that does not go through spool_write_object() or spool_delete_object()
    *
    * While the writes are blocked, the action is kept and run by startup_commit(), after sge_qmaster has verified
    * that it may start, or dropped by startup_discard(). Outside the blocked startup, e.g. in sge_execd or in a
    * tool, nothing is deferred and the caller does the write itself.
    *
    * @param action the write, e.g. the removal of the files of a job the classic job reader cannot use; it must
    *        not depend on objects that are freed before the commit
    * @return true if the action was deferred, false if the writes are not blocked and the caller has to do it now
    */
   bool
   startup_defer(std::function<void()> action) {
      DENTER(TOP_LAYER);
      if (!blocking) {
         DRETURN(false);
      }
      deferred.push_back(std::move(action));
      DRETURN(true);
   }

   /**
    * @brief The number of deferred writes not yet run
    * @return the number of actions startup_commit() would run
    */
   std::size_t
   startup_deferred_count() {
      return deferred.size();
   }

   /**
    * @brief Lift the block on a spooling context, run the deferred writes and write every recorded object once
    *
    * The deferred writes run first, in the order they were deferred: they remove what the load found unusable.
    * Every object is tried, also after a failure, so that the answer list names all objects that could not be
    * written. Both lists are empty afterwards in either case.
    *
    * @param answer_list receives the messages of the spooling method
    * @param context the spooling context (SPC)
    * @param written receives the number of objects written; may be nullptr
    * @return true if every recorded object was written
    */
   bool
   startup_commit(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ElementData *context,
                  std::size_t *written) {
      DENTER(TOP_LAYER);
      bool ret = true;
      std::size_t count = 0;

      blocking = false;
      if (context != nullptr) {
         ocs::tom::Element<ocs::tom::SPC>::from_typed(context).set<SPC_write_blocked>(false);
      }
      for (const std::function<void()> &action : deferred) {
         ocs_startup_progress_tick();
         action();
      }
      deferred.clear();
      for (const StartupEntry &entry : recorded) {
         // the startup progress of sge_qmaster counts every object written (CS-3623)
         ocs_startup_progress_tick();
         if (spool_write_object(answer_list, context, entry.object, entry.key.c_str(), entry.type)) {
            count++;
         } else {
            ret = false;
         }
      }
      recorded.clear();
      recorded_index.clear();

      if (written != nullptr) {
         *written = count;
      }
      DRETURN(ret);
   }

   /**
    * @brief Forget the recorded objects and the deferred writes without running them
    *
    * For a qmaster that ends before its commit, and for the module test. The writes stay blocked on the context;
    * the qmaster ends.
    */
   void
   startup_discard() {
      DENTER(TOP_LAYER);
      blocking = false;
      deferred.clear();
      recorded.clear();
      recorded_index.clear();
      DRETURN_VOID;
   }
} // namespace ocs::spool
