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
 * @brief The startup write list: objects repaired or created while sge_qmaster loads its spool (CS-3623)
 *
 * While sge_qmaster reads its spooled data it has not yet verified that it may start: a sge_shadowd may have
 * taken over a qmaster that hung while loading. Such a qmaster must not write to the spool before it has checked
 * that `act_qmaster` still names its own host, or it would overwrite what the new master has written meanwhile
 * with its stale state.
 *
 * So the startup is staged:
 *
 * 1. ocs::spool::startup_block_writes() marks the spooling context. From then on spool_write_object() and
 *    spool_delete_object() refuse every call, so that a write path that is not converted cannot slip in unnoticed.
 * 2. The load changes only memory. Every object that has to be written is recorded with
 *    ocs::spool::startup_record(); an object recorded twice is written once.
 * 3. After the check of `act_qmaster`, ocs::spool::startup_commit() lifts the block, runs the deferred removals
 *    and writes every recorded object once.
 *
 * Writes that do not go through spool_write_object() and spool_delete_object() are deferred as well: the classic
 * job reader hands the removal of the files of a broken job to ocs::spool::startup_defer(), and
 * spool_transaction() does nothing while the writes are blocked. A qmaster that loses act_qmaster before its
 * commit calls ocs::spool::startup_discard() and has written nothing.
 *
 * Opening the spooling method (the spool directories of classic spooling, the environment recovery of
 * berkeleydb) is done before the load and is not covered: the load needs it.
 *
 * The list is used by the main thread of sge_qmaster only, before any other thread that reads or writes objects
 * runs. It is not thread safe.
 *
 * The classic job reader runs inside the dynamically loaded spooling library, which has its own copy of these
 * functions. It reaches the state of sge_qmaster only because the executable exports its symbols (`-rdynamic` on
 * Linux, where the spooling is loaded dynamically) and the library's calls bind to them, as its accesses to the
 * master lists do; FreeBSD and macOS link the classic spooling statically.
 */

#include <cstddef>
#include <functional>
#include <string>

#include "tom/ocs_Element.h"
#include "tom/ocs_Raw.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_object.h"

namespace ocs::spool {
   void startup_block_writes(ocs::tom::ElementData *context);

   bool writes_blocked(const ocs::tom::ElementData *context);

   void startup_record(ocs::tom::ConstRawElement object, sge_object_type type, const std::string &key);

   std::size_t startup_record_count();

   bool startup_defer(std::function<void()> action);

   std::size_t startup_deferred_count();

   bool startup_commit(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::tom::ElementData *context,
                       std::size_t *written);

   void startup_discard();
} // namespace ocs::spool
