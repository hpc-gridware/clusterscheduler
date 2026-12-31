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
 * @brief The writing half of the qconf write procedure, see the header
 */

#include <cstring>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_DependencyOrder.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_hgroup.h"
#include "sgeobj/sge_resource_quota.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_VA.h"
#include "tom/ocs_Element.h"
#include "spool/flatfile/sge_flatfile.h"
#include "uti/sge_log.h"
#include "uti/sge_string.h"
#include "uti/sge_rmon_macros.h"

#include "msg_common.h"
#include "msg_qmaster.h"
#include "procedure/qconf/msg_qconf.h"
#include "procedure/qconf/ocs_QConfObject.h"
#include "ocs_QConfOrderQmaster.h"
#include "ocs_QConfWriteQmaster.h"
#include "configuration_qmaster.h"
#include "sched_conf_qmaster.h"
#include "sge_c_gdi.h"
#include "sge_centry_qmaster.h"
#include "sge_cqueue_qmaster.h"
#include "sge_hgroup_qmaster.h"
#include "sge_host_qmaster.h"
#include "sge_pe_qmaster.h"
#include "sge_role_qmaster.h"
#include "sge_userprj_qmaster.h"
#include "sge_userset_qmaster.h"
#include "sge_sharetree_qmaster.h"

/** @brief Whether a replacing write can delete objects of this target (CS-2823)
 *
 * There is no generic delete to drive. `sge_c_gdi_del()` is a switch over the
 * target and every type has its own function with its own preconditions - a
 * queue checks for jobs, a host for queues, a complex for references - so a
 * replace can only offer the targets qconf_delete_one() below actually knows.
 * Asked before anything is applied, so a type without a delete is refused
 * rather than half written.
 *
 * @param target the GDI target of the type being written
 * @return true when qconf_delete_one() can delete one of its objects
 */
static bool
qconf_can_delete(const ocs::gdi::Target target) {
   return target == ocs::gdi::Target::CE_LIST;
}

/** @brief Delete one object a replacing write found missing from the text
 *
 * The same function the GDI delete handler calls for this target, with an
 * element carrying nothing but the name - which is all a delete is given there
 * either, because "qconf -dce x" sends exactly that.
 *
 * The type's own refusals therefore still apply and still produce their own
 * messages: a complex that a queue or a rule set references is not deleted, and
 * a built-in is not deleted at all. The replace keeps the second one from being
 * asked for in the first place (qconf_ce_retain_builtin), the first one is a
 * real conflict and has to be reported.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param target the GDI target of the type being written
 * @param name the object to delete
 * @param answer_list receives the reason when the delete was refused
 * @return true when the object is gone
 */
static bool
qconf_delete_one(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::gdi::Target target,
                 const char *name, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   ocs::tom::ElementPtr<ocs::tom::CE> ep = nullptr;
   int ret = STATUS_EUNKNOWN;

   switch (target) {
      case ocs::gdi::Target::CE_LIST:
         ep = ocs::tom::ElementPtr<ocs::tom::CE>::create();
         ep->set<CE_name>(name);
         ret = sge_del_centry(packet, task, *ep, answer_list, packet->user, packet->host);
         ep.reset();
         break;
      default:
         // qconf_can_delete() is asked first, so this is unreachable
         answer_list_add(answer_list, MSG_UNKNOWN_OBJECT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         break;
   }

   DRETURN(ret == STATUS_OK);
}

/** @brief A master list of the object type of a table entry
 *
 * The data store hands out its lists untyped; the list of @p list_type holds
 * the objects of the entry's type, see qconf_master_list_type().
 *
 * @tparam E the entry type of the object type
 * @param list_type the master list of the entry
 * @return the list, an empty handle when there is none
 */
template <typename E>
static ocs::tom::ConstList<typename E::type>
qconf_master_list_of(const sge_object_type list_type) {
   // the entry names the master list holding objects of its type
   return ocs::tom::ConstList<typename E::type>::from_typed(ocs::DataStore::master_list_raw(list_type));
}

/** @brief Whether storing this object would change nothing (CS-2823)
 *
 * A replacing write hands the qmaster the whole table, so most of what it holds
 * is already stored. The client used to drop those elements before it sent
 * anything - object_has_differences() in centry_list_add_del_mod_via_gdi() freed
 * an element equal to the stored one and put only the rest into the modify list -
 * and the generic path has no such step, so every entry of the text was modified:
 * a "qconf -Mc" over an unchanged complex reported 52 modifications, spooled 52
 * objects and sent 52 sgeE_CENTRY_MOD events where the predecessor did nothing at
 * all. That the audit trail then claims changes nobody made is the part which
 * makes this more than a cost.
 *
 * Only the complex is filtered, because only the complex lost a filter. The other
 * replacing writes never had one: the "file unchanged" refusal of "-mq" and
 * "-mhgrp" belongs to the editor flow, not to a write from a file, and it is
 * still in place. Widening this to every type would also stop a write the caller
 * may want for its effect - a configuration written unchanged still raises
 * sgeE_CONFIG_MOD and so still makes the execution daemons reread it - and that
 * is a decision of its own, not a regression to undo.
 *
 * @tparam E the entry type of the object type being written
 * @param master_list the list the type is stored in
 * @param name the object's name, nullptr for a singleton
 * @param ep the object as the text holds it
 * @return true when an object of that name is stored and equal to @p ep
 */
template <typename E>
static bool
qconf_write_is_unchanged([[maybe_unused]] const ocs::tom::ConstList<typename E::type> master_list,
                         [[maybe_unused]] const char *name,
                         [[maybe_unused]] const ocs::tom::ConstElement<typename E::type> ep) {
   DENTER(TOP_LAYER);
   if constexpr (std::is_same_v<typename E::type, ocs::tom::CE>) {
      if (name == nullptr) {
         DRETURN(false);
      }

      const auto stored = centry_list_locate(master_list, name);
      if (!stored) {
         DRETURN(false);
      }

      /* Argument order as the client had it: the element from the text first, the
       * stored one second. The answer list stays out of it, because a difference is
       * not a problem to report - it is the normal case. object_has_differences()
       * compares any two elements of one type and has no typed form.
       * The stored element carries the parsed default request, which no text holds (CS-459):
       * the comparison takes a copy of the text's element with it filled in the same way. */
      auto filled = ep.clone();
      ocs_centry_fill_default(*filled);
      DRETURN(!object_has_differences(*filled, nullptr, stored));
   } else {
      DRETURN(false);
   }
}

/** @brief Hand one parsed object to the function that applies its type (CS-2823)
 *
 * Most types are applied by ocs_gdi_add_mod() with their typed hooks, and for
 * them this is a pass-through. The three types that kept their own editor to
 * the end are exactly the ones without a generic add and modify:
 * `sge_c_gdi_mod()` special-cases them above the generic branch, they have no
 * hooks, and their key and list type are empty in their `gdi_object_t` row.
 * Any other type without hooks (event clients, categories) is refused as the
 * generic path refuses it. So the special cases are repeated
 * here rather than invented: one call each, the same function the GDI MOD of
 * that target performs.
 *
 * It is a choice on the object type here and not a hook on the descriptor for
 * the reason qconf_delete_one() is: these are qmaster functions and the
 * descriptor lives in a library, which cannot link against them. The object
 * type decides what the target did before: each of the three targets belongs to
 * exactly one entry of the table.
 *
 * The share tree needs no separate add. sge_add_sharetree() is a one-line
 * forwarder to sge_mod_sharetree(), which creates the master list when it is
 * missing, so for a tree "add" and "modify" are the same call - which is why
 * @p exists only reaches the generic path.
 *
 * The generic path's `on_success` hook may need to say something about the
 * object it just stored that only the caller can act on - the complex entry
 * says "this consumable has to be debited anew" - and it says it by noting it in
 * @p post. Dropping that note is how CS-2823 broke the re-debit after a
 * complex change: `lAddElemStr()` returns on a null pointer after a `DPRINTF`,
 * so the note was lost without a trace. The notes are therefore threaded through
 * to qconf_write_from_procedure(), which runs the post-processing once the whole
 * batch is applied, exactly as `sge_c_gdi_mod()` does for a GDI MOD.
 *
 * @tparam E the entry type of the object type being written
 * @param packet the client request
 * @param task the GDI task being answered
 * @param monitor for monitoring qmaster threads
 * @param desc the object type's descriptor
 * @param object the type's gdi_object_t row, for the generic path
 * @param ep the parsed object
 * @param exists whether an object of that name is already stored
 * @param answer_list receives the reason on failure
 * @param post collects what the type's `on_success` hook needs post-processed
 * @return STATUS_OK when the object was applied
 */
template <typename E>
static int
qconf_apply_one(ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor,
                const qconf_object_desc &desc, gdi_object_t *object, const ocs::tom::Element<typename E::type> ep,
                const bool exists, ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs_gdi_post_processing *post) {
   DENTER(TOP_LAYER);
   using T = typename E::type;

   if constexpr (std::is_same_v<T, ocs::tom::CONF>) {
      /* Upserts by itself, which is why "-aconf" and "-mconf" are one
       * operation in the client (CS-2311) and why the add/modify decision
       * above does not reach it. */
      DRETURN(sge_mod_configuration(ep, answer_list, packet->user, packet->host, packet->gdi_session));
   } else if constexpr (std::is_same_v<T, ocs::tom::SC>) {
      DRETURN(sge_mod_sched_configuration(packet, task, ep, answer_list, packet->user, packet->host));
   } else if constexpr (std::is_same_v<T, ocs::tom::STN>) {
      DRETURN(sge_mod_sharetree(packet, task, ep, answer_list, packet->user, packet->host));
   } else if constexpr (OcsGdiGenericType<T>) {
      /* add == 0 modifies and fails when the object is gone, add == 1 adds
       * and fails when it is already there - ocs_gdi_add_mod()
       * enforces both against the list it is about to change. */
      DRETURN(ocs_gdi_add_mod<T>(packet, task, answer_list, ep, exists ? 0 : 1,
                                 object, packet->user, packet->host,
                                 ocs::gdi::Command::MOD_PROCEDURE, desc.sub_cmd,
                                 post, monitor));
   } else {
      /* a type without a generic add and modify, refused as the generic path
       * refuses a table entry without one */
      DRETURN(ocs_gdi_add_mod_unsupported(answer_list, object));
   }
}

/** @brief What a batch write carries from one phase to the next, whatever the object type
 *
 * The parts of qconf_write_entry() that do not need the object type work on
 * this, so they are compiled once instead of once per object type.
 */
struct OcsQConfWriteState {
   bool all_ok = true;                          ///< whether every item and object went in
   std::vector<std::string> parsed_names;       ///< what the texts held, for the leftover handling
   size_t stored_objects = 0;                   ///< objects written or deleted, for the summary
   size_t left_objects = 0;                     ///< objects the store already held as asked
   ocs::tom::ListPtr<ocs::tom::ST> to_delete;   ///< leftovers a replace deletes, created with the first
   std::string kept;                            ///< leftovers a replace keeps, for its message
   int num_kept = 0;                            ///< how many names @ref kept holds
};

/** @brief Refuse a write request that cannot be carried out, before anything is read
 *
 * Every check here looks at the request and the object type's row only, so
 * nothing has been parsed or written when one of them refuses.
 *
 * @param task the GDI task being answered
 * @param desc the object type's row
 * @param list_type the master list of the object type, from its entry
 * @param parameter the items and the batch policy
 * @param answer_list receives the reason of a refusal
 * @return the type's gdi_object_t row, nullptr when the request was refused
 */
static gdi_object_t *
ocs_qconf_write_check_request(const ocs::gdi::Task *task, const qconf_object_desc &desc,
                              const sge_object_type list_type, const ocs::QConfWriteParameter &parameter,
                              ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   /* The dispatch entry declares the target and sge_c_gdi_procedure() refuses a
    * request that is addressed elsewhere, so the target reaching us is the one
    * the entry named. What that check cannot see is whether the entry's target
    * and the object type it hands us are the same thing: they are written in two
    * places, the table of procedures and the traits of the handler. Compared
    * here, where both are in hand, because a mismatch would have the permission
    * checked against one object list and the write performed on another - the
    * one failure the whole command/target binding of CS-2822 exists to stop. */
   if (task->target != desc.target) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_QCONF_WRITEWRONGTARGET_SS,
                              ocs::gdi::to_string(task->target).c_str(),
                              ocs::gdi::to_string(desc.target).c_str());
      DRETURN(nullptr);
   }

   gdi_object_t *object = get_gdi_object(desc.target);
   if (object == nullptr) {
      answer_list_add(answer_list, MSG_UNKNOWN_OBJECT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(nullptr);
   }

   /* A name on the request gives what the text holds its identity, for the one
    * type whose text does not carry it (see QConfWriteParameter::set_name). A
    * text holding a list would have every object in it renamed to that one name,
    * so the pair is a request error rather than something to interpret. */
   if (!parameter.get_name().empty() && parameter.is_list()) {
      answer_list_add(answer_list, MSG_QCONF_WRITENAMEWITHLIST, STATUS_EUNKNOWN,
                      ANSWER_QUALITY_ERROR);
      DRETURN(nullptr);
   }

   /* The key field and the master list come from the entry, not from the
    * gdi_object_t row. That row carries both for the types whose modify is a
    * hook on it, and empties - key 0, SGE_TYPE_NONE - for the three whose
    * modify is a special case in sge_c_gdi_mod() instead: CONF, SC and STN. So
    * it knows these two facts for every type that never needed them. Taken from
    * the entry, a key of 0 cannot silently turn the existence check, the
    * name collection and the leftover report into no-ops (CS-2823). */
   if (list_type == SGE_TYPE_NONE) {
      /* A guard, not a reachable path: the one type without a master list is
       * the event clients, and they are read only. It exists so that a new
       * singleton reaches this as an error rather than writing into list zero.
       * Reported like the dispatch's other internal errors, without a
       * catalogue entry. The function named is the one the check lived in
       * before it moved here, so the message is unchanged. */
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              "no master list for the object type in " SFQ, "qconf_write_entry");
      DRETURN(nullptr);
   }

   /* A replace needs a text that is the whole truth about the type, and only a
    * list text is that: for a single object "everything the text does not hold"
    * would be the rest of the type (CS-2823). */
   if (parameter.is_replace() && !parameter.is_list()) {
      answer_list_add(answer_list, MSG_QCONF_WRITEREPLACENOTLIST, STATUS_EUNKNOWN,
                      ANSWER_QUALITY_ERROR);
      DRETURN(nullptr);
   }

   /* And it needs a delete. There is no generic one: sge_c_gdi_del() switches on
    * the target and every type has its own, so the replace can only offer what
    * qconf_delete_one() knows. Refused rather than silently applying the
    * additions and keeping everything else, which would be a replace in name. */
   /* A selection says "only these objects", a replace says "the text is all
    * there is". Together they would delete every object the selection left out,
    * which no caller can mean. No switch produces the pair; refused so that
    * none ever does by accident. */
   if (parameter.is_replace() && !parameter.get_select().empty()) {
      answer_list_add(answer_list, MSG_QCONF_WRITEREPLACEWITHSELECT, STATUS_EUNKNOWN,
                      ANSWER_QUALITY_ERROR);
      DRETURN(nullptr);
   }

   if (parameter.is_replace() && !qconf_can_delete(desc.target)) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_QCONF_WRITENOREPLACE_S,
                              ocs::gdi::to_string(desc.target).c_str());
      DRETURN(nullptr);
   }

   DRETURN(object);
}

/** @brief The format the texts of a write are parsed in
 *
 * The text is in the form a read rendered it, which is what the caller's
 * -fmt asked for - so the same value decides how it is parsed back.
 *
 * @param parameter the items and the batch policy
 * @return the flatfile format matching the request's output format
 */
static spool_flatfile_format
ocs_qconf_write_format(const ocs::QConfWriteParameter &parameter) {
   DENTER(TOP_LAYER);
   spool_flatfile_format format = SP_FORM_ASCII;
   switch (parameter.get_output_format()) {
      case ocs::ProcedureParameter::OutputFormat::XML:
         format = SP_FORM_XML;
         break;
      case ocs::ProcedureParameter::OutputFormat::JSON:
         format = SP_FORM_JSON;
         break;
      case ocs::ProcedureParameter::OutputFormat::PLAIN:
      default:
         format = SP_FORM_ASCII;
         break;
   }
   DRETURN(format);
}

/** @brief Report an item that arrived without a text
 *
 * The label is the file name for a file, and nothing for the interactive round
 * trip, which has no file. Without a label the message must not start with the
 * colon that introduces one.
 *
 * @param label what the caller called the item, nullptr when it has no name
 * @param answer_list receives the message
 * @return none
 */
static void
ocs_qconf_write_empty_text(const char *label, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   if (label != nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_QCONF_WRITEEMPTYTEXT_S, label);
   } else {
      answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              SFNMAX, MSG_QCONF_WRITEEMPTYTEXT);
   }
   DRETURN_VOID;
}

/** @brief Report a selected name that the text of an item does not hold
 *
 * @param name the selected name, nullptr is reported as an empty name
 * @param label what the caller called the item, nullptr is reported as an empty label
 * @param answer_list receives the message
 * @return none
 */
static void
ocs_qconf_write_not_in_file(const char *name, const char *label, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                           MSG_RQS_NOTFOUNDINFILE_SS,
                           name != nullptr ? name : "",
                           label != nullptr ? label : "");
   DRETURN_VOID;
}

/** @brief Account for one parsed object before it is applied
 *
 * Notes the object's name for the leftover handling, and settles every object
 * that is not applied at all: the dry run says what applying would do, and an
 * object already stored as the text asks for is left alone, see
 * qconf_write_is_unchanged(). Both still count as applied - the item was
 * understood and the store holds, or would hold, what was asked for.
 *
 * @param desc the object type's row
 * @param parameter the items and the batch policy
 * @param name the object's name, nullptr for a type not addressed by name
 * @param exists whether an object of that name is already stored
 * @param unchanged whether the stored object equals the parsed one
 * @param state the batch state, receives the name and the counts
 * @param answer_list receives what the dry run would do
 * @param result receives the object count
 * @return true when the object still has to be applied
 */
static bool
ocs_qconf_write_settle(const qconf_object_desc &desc, const ocs::QConfWriteParameter &parameter,
                       const char *name, const bool exists, const bool unchanged, OcsQConfWriteState *state,
                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::QConfWriteResult *result) {
   DENTER(TOP_LAYER);

   if (name != nullptr) {
      state->parsed_names.emplace_back(name);
   }

   if (parameter.is_dry()) {
      answer_list_add_sprintf(answer_list, STATUS_OK, ANSWER_QUALITY_INFO,
                              unchanged ? MSG_QCONF_WRITEWOULDLEAVE_S
                                        : (exists ? MSG_QCONF_WRITEWOULDMODIFY_S
                                                  : MSG_QCONF_WRITEWOULDADD_S),
                              qconf_object_label(desc, name));
      result->elements++;
      DRETURN(false);
   }
   if (unchanged) {
      result->elements++;
      state->left_objects++;
      DRETURN(false);
   }
   DRETURN(true);
}

/** @brief Account for the outcome of applying one object
 *
 * @param ret what the type's apply function returned
 * @param state the batch state, receives the store count or the failure
 * @param result receives the object count
 * @return true when the object was applied
 */
static bool
ocs_qconf_write_tally(const int ret, OcsQConfWriteState *state, ocs::QConfWriteResult *result) {
   DENTER(TOP_LAYER);
   if (ret == STATUS_OK) {
      result->elements++;
      state->stored_objects++;
      DRETURN(true);
   }
   state->all_ok = false;
   DRETURN(false);
}

/** @brief Run what the whole batch needs done once it is stored
 *
 * The step sge_c_gdi_mod() performs after its own element loop (CS-2823). It
 * runs once and not per object because a replacing write modifies the whole
 * table: a complex file may change several entries, and the re-debit walks
 * every queue and host once, not once per entry.
 *
 * Only an entry whose `consumable` flag or default request actually changed
 * reaches `post.redebit_centries` - centry_success() decides that - so an
 * untouched table costs nothing, and a failed object contributes nothing
 * because its `on_success` hook never ran. A failure elsewhere in the batch
 * does not cancel it either: what was stored is stored, and the bookings have
 * to match it. Nothing collects in a dry run, which never applies anything.
 *
 * It is spelled out here and not a hook on the descriptor for the reason
 * qconf_apply_one() is a choice on the type: these are qmaster functions and
 * the descriptor lives in a library that cannot link against them.
 *
 * @param packet the client request
 * @param post what the applied objects need post-processed, emptied here
 * @return none
 */
static void
ocs_qconf_write_post_process(ocs::gdi::Packet *packet, ocs_gdi_post_processing *post) {
   DENTER(TOP_LAYER);
   if (!post->redebit_centries->empty()) {
      /* Rebuilds the consumable debitation of every queue and host against
       * the new definition, bumps the queue version, and dumps the
       * queue_consumable/host_consumable reporting records - all three of
       * which were silently skipped while the list was dropped. */
      centry_redebit_consumables(post->redebit_centries.get(), packet->gdi_session);
   }
   post->redebit_centries.reset();
   DRETURN_VOID;
}

/** @brief Whether one of the texts of the batch held a name
 *
 * @param state the batch state holding the parsed names
 * @param name the name to look for
 * @return true when a text held an object of that name
 */
static bool
ocs_qconf_write_is_parsed(const OcsQConfWriteState &state, const char *name) {
   DENTER(TOP_LAYER);
   for (const auto &parsed_name: state.parsed_names) {
      if (parsed_name == name) {
         DRETURN(true);
      }
   }
   DRETURN(false);
}

/** @brief Note a stored object that a replacing write found missing from the texts
 *
 * @param state the batch state, receives the name for the delete or the kept list
 * @param name the object's name
 * @param retain whether the type's `retain_on_replace` hook keeps the object
 * @return none
 */
static void
ocs_qconf_write_note_leftover(OcsQConfWriteState *state, const char *name, const bool retain) {
   DENTER(TOP_LAYER);
   if (retain) {
      if (state->num_kept > 0) {
         state->kept += ", ";
      }
      if (name != nullptr) {
         state->kept += name;
      }
      state->num_kept++;
      DRETURN_VOID;
   }
   if (!state->to_delete) {
      // created with the first name, as the untyped emplace_back() created it
      state->to_delete = ocs::tom::ListPtr<ocs::tom::ST>::create("");
   }
   state->to_delete->emplace_back<ST_name>(name);
   DRETURN_VOID;
}

/** @brief Report the kept leftovers of a replacing write and delete the others
 *
 * Says what was kept first: staying silent would hide an edit that was not
 * carried out - whoever removed the row had an intent, and it is not being
 * fulfilled (CS-2523). Then deletes what ocs_qconf_write_note_leftover()
 * collected, or says in a dry run that it would.
 *
 * Deletes are not counted in result->elements: that count is what a caller
 * prints as "N objects written", and an object that is gone was not written.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param desc the object type's row
 * @param parameter the items and the batch policy
 * @param state the batch state holding the leftovers; receives the store count or the failure
 * @param answer_list receives the messages
 * @return none
 */
static void
ocs_qconf_write_delete_leftovers(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const qconf_object_desc &desc,
                                 const ocs::QConfWriteParameter &parameter, OcsQConfWriteState *state,
                                 ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   if (state->num_kept > 0 && desc.write.retain_msg != nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_OK, ANSWER_QUALITY_INFO,
                              desc.write.retain_msg, state->kept.c_str());
   }

   for (const auto name_elem : *state->to_delete) {
      const char *name = name_elem.get<ST_name>();
      if (parameter.is_dry()) {
         answer_list_add_sprintf(answer_list, STATUS_OK, ANSWER_QUALITY_INFO,
                                 MSG_QCONF_WRITEWOULDDELETE_S, name);
      } else if (qconf_delete_one(packet, task, desc.target, name, answer_list)) {
         state->stored_objects++;
      } else {
         state->all_ok = false;
      }
   }
   state->to_delete.reset();

   DRETURN_VOID;
}

/** @brief The names of every stored object of a type
 *
 * A nameless object adds nothing, as the untyped emplace_back() did not; the
 * list comes with the first name.
 *
 * @tparam E the entry type of the object type
 * @param list_type the master list of the object type
 * @return the names, an empty handle when no stored object has one
 */
template <typename E>
static ocs::tom::ListPtr<ocs::tom::ST>
ocs_qconf_stored_names(const sge_object_type list_type) {
   DENTER(TOP_LAYER);
   ocs::tom::ListPtr<ocs::tom::ST> names;
   for (const auto ep : qconf_master_list_of<E>(list_type)) {
      const char *key = ocs_qconf_key_of<E>(ep);
      if (key != nullptr) {
         if (!names) {
            names = ocs::tom::ListPtr<ocs::tom::ST>::create("");
         }
         names->emplace_back<ST_name>(key);
      }
   }
   DRETURN(names);
}

/** @brief Whether an object of a name is stored
 *
 * @tparam E the entry type of the object type
 * @param list_type the master list of the object type
 * @param name the name to look for
 * @return true when the master list holds an object of that name
 */
template <typename E>
static bool
ocs_qconf_name_stored(const sge_object_type list_type, const char *name) {
   DENTER(TOP_LAYER);
   DRETURN(ocs_qconf_name_in_list<E>(qconf_master_list_of<E>(list_type), name));
}

/** @brief Report what a round trip's text left out and is still stored (CS-2823)
 *
 * What the round trip's text left out is still there, and the administrator
 * who deleted it in the editor has to be told - silently ignoring the deletion
 * would leave them believing it happened, and applying it would make an editor
 * a delete command. The scope is what the read was asked for: the names the
 * caller selected, or every object of the type when it asked for all of them.
 * Only a list type can lose an object this way; a single object round trip has
 * nothing to leave out. After a text that did not parse there is nothing to
 * say either: nothing was written, so every object would be "still there" and
 * the list would bury the parse error. A replacing write is excluded because
 * phase 3 already acted on the same comparison: there is nothing left over to
 * report, it was deleted.
 *
 * The two typed questions - every stored name, and whether a name is stored -
 * are asked through the functions the caller passes for its object type.
 *
 * @param parameter the items and the batch policy
 * @param result the counts so far, for the parse failures
 * @param state the batch state holding the parsed names
 * @param list_type the master list of the object type
 * @param stored_names gives the names of every stored object of the type
 * @param name_stored tells whether an object of a name is stored
 * @param answer_list receives one message per object left out
 * @return none
 */
static void
ocs_qconf_write_report_leftovers(const ocs::QConfWriteParameter &parameter, const ocs::QConfWriteResult &result,
                                 const OcsQConfWriteState &state, const sge_object_type list_type,
                                 ocs::tom::ListPtr<ocs::tom::ST> (*stored_names)(sge_object_type),
                                 bool (*name_stored)(sge_object_type, const char *),
                                 ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   if (!parameter.is_list() || parameter.is_replace() || !parameter.is_round_trip() ||
       parameter.is_dry() || result.parse_failed != 0) {
      DRETURN_VOID;
   }

   ocs::tom::ListPtr<ocs::tom::ST> in_scope;
   if (parameter.get_select().empty()) {
      in_scope = stored_names(list_type);
   } else {
      in_scope = ocs::tom::ListPtr<ocs::tom::ST>::from_string<ST_name>(parameter.get_select().c_str(), ", ");
   }

   for (const auto name_elem : *in_scope) {
      const char *name = name_elem.get<ST_name>();
      if (name == nullptr) {
         continue;
      }
      if (!ocs_qconf_write_is_parsed(state, name) && name_stored(list_type, name)) {
         answer_list_add_sprintf(answer_list, STATUS_OK, ANSWER_QUALITY_INFO,
                                 MSG_QCONF_WRITENOTREMOVED_S, name);
      }
   }
   in_scope.reset();

   DRETURN_VOID;
}

/** @brief Close a batch write: say so when it changed nothing (CS-2823)
 *
 * Every object of the text was already stored as the text describes it, so
 * nothing was written and nothing was deleted either - and without a word here
 * the command would answer an empty output with exit code 0, which is exactly
 * what a silently broken write looks like. The predecessor had the same rule
 * for the one type that filtered: when its answer list stayed empty it added
 * "Complex attribute configuration has not been changed", and the testsuite
 * reads that message as a success.
 *
 * It is a summary and not a line per object, because the quiet case is the
 * common one: re-applying an unchanged complex would otherwise print more
 * lines than a real modification does. A write that changed some of its
 * objects already reports each of them and gets no summary - there is nothing
 * left unsaid then. The dry run is excluded because it reports per object what
 * it would do, including what it would leave alone.
 *
 * @param parameter the items and the batch policy
 * @param state the batch state
 * @param answer_list receives the summary
 * @return true when the batch was applied as the policy demands
 */
static bool
ocs_qconf_write_summarize(const ocs::QConfWriteParameter &parameter, const OcsQConfWriteState &state,
                          ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);
   if (!parameter.is_dry() && state.all_ok && state.stored_objects == 0 && state.left_objects > 0) {
      answer_list_add_sprintf(answer_list, STATUS_OK, ANSWER_QUALITY_INFO, SFNMAX,
                              MSG_QCONF_WRITENOCHANGE);
   }
   DRETURN(state.all_ok);
}

/** @brief The objects of one type as a write leaves them (CS-3701)
 *
 * The stored objects, with the version a write request carries in place of the
 * stored one: what the references of the objects will look like once the request
 * is applied. Built before phase 2 changes anything, it is the graph the order of
 * phase 2 is taken from, see qconf_write_dependency_edges().
 *
 * It holds handles only. The stored objects belong to the master list, the
 * request's to the parsed items, and both outlive the view, which is dropped
 * before phase 2 applies or frees anything.
 *
 * @tparam E the entry type of the object type
 */
template <typename E>
class OcsQConfOverlay {
   using T = typename E::type;
   std::unordered_map<std::string, ocs::tom::ConstElement<T>> by_name_;  ///< order key -> object in the final state
   ocs::tom::ConstList<T> master_list_;                                 ///< the stored objects

public:
   /** @brief Lay the objects of a request over the stored ones
    *
    * @param master_list the stored objects of the type
    * @param request the objects of the request; a later one of the same name wins
    */
   OcsQConfOverlay(const ocs::tom::ConstList<T> master_list, const std::vector<ocs::tom::ConstElement<T>> &request)
      : master_list_(master_list) {
      for (const auto ep : master_list) {
         if (const char *name = ocs_qconf_key_of<E>(ep); name != nullptr) {
            by_name_.insert_or_assign(ocs_qconf_order_key<T>(name), ep);
         }
      }
      for (const auto ep : request) {
         if (const char *name = ocs_qconf_key_of<E>(ep); name != nullptr) {
            by_name_.insert_or_assign(ocs_qconf_order_key<T>(name), ep);
         }
      }
   }

   /** @brief The object of a name in the final state
    *
    * @param name the name, as ocs_qconf_order_key() gives it
    * @return the request's version, else the stored one, else an empty handle
    */
   ocs::tom::ConstElement<T> find(const std::string &name) const {
      const auto it = by_name_.find(name);
      return it != by_name_.end() ? it->second : ocs::tom::ConstElement<T>{};
   }

   /** @brief Whether an object of a name is stored, before the request
    *
    * @param name the name
    * @return true when the master list holds it
    */
   bool stored(const char *name) const {
      return ocs_qconf_name_in_list<E>(master_list_, name);
   }

   /** @brief Visit every object of the final state, in no particular order
    *
    * @tparam F callable taking an ocs::tom::ConstElement<T>
    * @param f called once per name, with the request's version where there is one
    */
   template <typename F>
   void for_each(F &&f) const {
      for (const auto &[name, ep] : by_name_) {
         f(ep);
      }
   }
};

/** @brief The references of one object that decide the order of a write (CS-3701)
 *
 * The rule of ocs::dependency_order() on the final state:
 *
 *  - a host group refers to the host groups among its members: it can neither
 *    name one that does not exist yet nor one whose stored members would close a
 *    cycle the final state does not have;
 *  - a role refers to its parent roles, for the same two reasons;
 *  - for a cluster queue only existence matters, the subordinate cycle is no
 *    refusal: it refers to the subordinate queues that are not stored yet, and
 *    only to them, so no path runs through a stored queue.
 *
 * Every other type has no references to its own type, see
 * object_type_refers_to_own_type().
 *
 * @tparam E the entry type of the object type
 * @param view the final state
 * @param name the object whose references are asked for, as ocs_qconf_order_key() gives it
 * @return the names it refers to, as ocs_qconf_order_key() gives them; empty when no
 *         object of that name exists
 */
template <typename E>
static std::vector<std::string>
qconf_write_dependency_edges(const OcsQConfOverlay<E> &view, const std::string &name) {
   DENTER(TOP_LAYER);
   using T = typename E::type;
   std::vector<std::string> edges;
   const auto ep = view.find(name);
   if (ep == nullptr) {
      DRETURN(edges);
   }
   for (const char *ref : ocs_qconf_own_type_references<T>(ep)) {
      // a cluster queue waits only for subordinates that do not exist yet, see above
      if constexpr (std::is_same_v<T, ocs::tom::CQ>) {
         if (view.stored(ref)) {
            continue;
         }
      }
      edges.emplace_back(ocs_qconf_order_key<T>(ref));
   }
   DRETURN(edges);
}

/** @brief Put the items of a write into the order their references need (CS-3701)
 *
 * Phase 2 applies the items one after another, each through the type's own
 * modifier, which checks the item's references against what is stored at that
 * moment. Applied in the order of the texts, a host group naming a group whose
 * file sorts after its own was refused although both were in the request, and a
 * change that removes a cycle on one group and adds an edge on another failed
 * when the edge came first. ocs::dependency_order() gives an order in which every
 * item finds what it refers to and meets no cycle the final state does not hold.
 * A real cycle of the final state never gets here: phase 1 refuses every object on
 * it before the order is computed (CS-2916, qconf_write_cycle_reference()).
 *
 * Nothing is refused here. A reference to an object that exists neither stored nor
 * in the request has no place in the order, and the modifier refuses the item
 * referring to it as before, with the message that the object does not exist. Items
 * referring to each other would be applied as one piece where the first of them
 * stands, before every item depending on them; since phase 1 removes the objects of
 * a cycle, an item depending on one of them is refused by the modifier as referring
 * to an object that does not exist.
 *
 * Only for the types referring to their own type, and only when each item holds
 * one object - which is every write of them, their texts are no lists. The
 * answers follow the order of applying: a message stands next to the ones of the
 * objects applied before it, which is what explains it.
 *
 * @tparam E the entry type of the object type being written
 * @tparam Item the parsed item, with the objects in `elements`
 * @param master_list the stored objects of the type
 * @param parsed the items, reordered in place
 * @return none
 */
template <typename E, typename Item>
static void
qconf_write_dependency_order(const ocs::tom::ConstList<typename E::type> master_list, std::vector<Item> &parsed) {
   DENTER(TOP_LAYER);
   using T = typename E::type;
   if constexpr (ocs_qconf_refers_to_own_type<T>) {
      if (parsed.size() < 2) {
         DRETURN_VOID;
      }
      std::vector<std::string> names;
      std::vector<ocs::tom::ConstElement<T>> request;
      for (const auto &item : parsed) {
         if (item.elements.size() != 1) {
            DRETURN_VOID;
         }
         names.emplace_back(ocs_qconf_order_key<T>(ocs_qconf_key_of<E>(*item.elements.front())));
         request.push_back(*item.elements.front());
      }

      std::vector<size_t> order;
      {
         const OcsQConfOverlay<E> view(master_list, request);
         order = ocs::dependency_order(names, [&view](const std::string &name) {
            return qconf_write_dependency_edges<E>(view, name);
         });
      }

      std::vector<Item> reordered;
      reordered.reserve(parsed.size());
      for (const size_t i : order) {
         reordered.push_back(std::move(parsed[i]));
      }
      parsed = std::move(reordered);
   }
   DRETURN_VOID;
}

/** @brief The reference of an object that closes a cycle in the final state (CS-2916)
 *
 * Follows the references of the type to its own type (the member groups of a host group, the parent roles of a
 * role) through the objects as the request leaves them. The modifier sees a cycle only against what is stored
 * when it applies an object, so a cycle closed by the request was refused in phase 2 at whichever of its
 * objects came last, after the others had been written. Here every object on the cycle is found before anything
 * is applied, also when the cycle runs through stored objects.
 *
 * @tparam E the entry type of the object type, one that refers to its own type
 * @param view the final state
 * @param ep the object, one of the request
 * @return the first of its references from which the object is reached again, nullptr when it is on no cycle
 */
template <typename E>
static const char *
qconf_write_cycle_reference(const OcsQConfOverlay<E> &view, const ocs::tom::ConstElement<typename E::type> ep) {
   DENTER(TOP_LAYER);
   using T = typename E::type;
   const std::string self = ocs_qconf_order_key<T>(ocs_qconf_key_of<E>(ep));
   for (const char *ref : ocs_qconf_own_type_references<T>(ep)) {
      std::unordered_set<std::string> visited;
      std::vector<std::string> pending{ocs_qconf_order_key<T>(ref)};
      while (!pending.empty()) {
         const std::string name = std::move(pending.back());
         pending.pop_back();
         if (name == self) {
            DRETURN(ref);
         }
         if (!visited.insert(name).second) {
            continue;
         }
         for (auto &next : qconf_write_dependency_edges<E>(view, name)) {
            pending.push_back(std::move(next));
         }
      }
   }
   DRETURN(nullptr);
}

/** @brief The cross-object check of a type in phase 1 of a write (CS-2916)
 *
 * Phase 1 used to validate an object only with the client flavour of the library validators, without the master
 * lists, so a reference to an object that does not exist was found in phase 2 only, after the earlier objects of
 * the batch had been written, and -strict could not reject the batch over it. A type with an entry here is also
 * checked against the master lists and the request in phase 1. This primary template is the type without a
 * check.
 *
 * An entry is a specialization with `present` true and two functions
 *
 *     template <typename E>
 *     static Context prepare(const OcsQConfOverlay<E> &view);
 *     template <typename E>
 *     static bool check(ocs::tom::ConstElement<T> ep, const OcsQConfOverlay<E> &view, const Context &context,
 *                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
 *
 * prepare() runs once per batch and builds what every check of the batch needs (any type, `Context` is the
 * entry's choice). check() reads the object, the objects of its own type as the request leaves them (@p view)
 * and the master lists of the other types, changes none of them, and on a failure adds the reason to
 * @p answer_list and returns false. The messages are the ones the type's modifier gives for the same failure in
 * phase 2.
 *
 * @tparam T the object type
 */
template <typename T>
struct OcsQConfWriteCheck {
   static constexpr bool present = false;   ///< the type has no check in phase 1
};

/** @brief Phase 1 check of a cluster queue: the references a queue file makes (CS-2916)
 *
 * The checks cqueue_mod() makes in phase 2, on a copy of the queue read: the queue's own host group is not
 * left over from an earlier queue (add only), the host list (cqueue_verify_hostlist()), and every attribute
 * with the master lists (cqueue_verify_attributes() as qmaster calls it). A file holds the whole queue, so the
 * queue read is the queue phase 2 verifies after the merge.
 */
template <>
struct OcsQConfWriteCheck<ocs::tom::CQ> {
   static constexpr bool present = true;   ///< the type has a check in phase 1

   /** @brief The cluster queues of the final state, by name only
    *
    * cqueue_verify_attributes() looks the subordinate queues up by name in a CQ list. Names suffice, and a
    * copy of the queues with their qinstances would not be cheap.
    *
    * @tparam E the entry type of the cluster queue
    * @param view the cluster queues as the request leaves them
    * @return a CQ list with one element per queue, only CQ_name set
    */
   template <typename E>
   static ocs::tom::ListPtr<ocs::tom::CQ> prepare(const OcsQConfOverlay<E> &view) {
      auto names = ocs::tom::ListPtr<ocs::tom::CQ>::create("");
      view.for_each([&names](const ocs::tom::ConstElement<ocs::tom::CQ> ep) {
         names->emplace_back<CQ_name>(ep.get<CQ_name>());
      });
      return names;
   }

   /** @brief Check one cluster queue read from a file
    *
    * @tparam E the entry type of the cluster queue
    * @param ep the queue read; not changed, the checks run on a copy (they resolve host names in place)
    * @param view the cluster queues as the request leaves them
    * @param cqueue_names prepare()'s list, for the subordinate queues
    * @param answer_list receives the reason of a failure
    * @return true when every reference exists
    */
   template <typename E>
   static bool check(const ocs::tom::ConstElement<ocs::tom::CQ> ep, const OcsQConfOverlay<E> &view,
                     const ocs::tom::ListPtr<ocs::tom::CQ> &cqueue_names,
                     ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
      DENTER(TOP_LAYER);
      const auto master_hgroup_list = ocs::DataStore::master_list<SGE_TYPE_HGROUP>();
      const char *name = ep.get<CQ_name>();
      bool ret = true;

      if (name != nullptr && !view.stored(name)) {
         const std::string group = ocs_hgroup_queue_group_name(name);
         if (master_hgroup_list.find_first<HGRP_name>(ocs::tom::Host(group.c_str())) != nullptr) {
            ERROR_ANSWER(answer_list, STATUS_EEXIST, MSG_SGETEXT_ALREADYEXISTS_SS, "host group", group.c_str());
            ret = false;
         }
      }

      auto cqueue = ep.clone();
      if (ret) {
         auto hostlist = cqueue->get<CQ_hostlist>().clone("");
         if (hostlist == nullptr) {
            hostlist = ocs::tom::ListPtr<ocs::tom::HR>::create("");
         }
         ret = cqueue_verify_hostlist(answer_list, hostlist.get(), ocs::gdi::SubCommand::SET_ALL);
      }
      if (ret) {
         ret = cqueue_verify_attributes(cqueue.get(), answer_list, cqueue.get(), true,
                                        ocs::DataStore::master_list<SGE_TYPE_CALENDAR>(),
                                        ocs::DataStore::master_list<SGE_TYPE_CKPT>(),
                                        ocs::DataStore::master_list<SGE_TYPE_PE>(),
                                        ocs::DataStore::master_list<SGE_TYPE_USERSET>(),
                                        ocs::DataStore::master_list<SGE_TYPE_PROJECT>(),
                                        ocs::DataStore::master_list<SGE_TYPE_CENTRY>(),
                                        cqueue_names.get(), master_hgroup_list);
      }
      DRETURN(ret);
   }
};

/** @brief Phase 1 check of a resource quota set: the complexes its limits name (CS-2916)
 *
 * rqs_verify_attributes() as qmaster calls it in phase 2, on a copy (it fills in the rules' levels).
 */
template <>
struct OcsQConfWriteCheck<ocs::tom::RQS> {
   static constexpr bool present = true;   ///< the type has a check in phase 1

   /** @brief Nothing to prepare for a resource quota set
    *
    * @tparam E the entry type of the resource quota set
    * @param view not used
    * @return an empty context
    */
   template <typename E>
   static int prepare([[maybe_unused]] const OcsQConfOverlay<E> &view) {
      return 0;
   }

   /** @brief Check one resource quota set read from a file
    *
    * @tparam E the entry type of the resource quota set
    * @param ep the set read; not changed, the check runs on a copy
    * @param view not used, a set refers to no other set
    * @param context not used
    * @param answer_list receives the reason of a failure
    * @return true when every limit names an existing complex with a fitting value
    */
   template <typename E>
   static bool check(const ocs::tom::ConstElement<ocs::tom::RQS> ep, [[maybe_unused]] const OcsQConfOverlay<E> &view,
                     [[maybe_unused]] const int &context, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
      DENTER(TOP_LAYER);
      auto rqs = ep.clone();
      DRETURN(rqs_verify_attributes(rqs.get(), answer_list, true, ocs::DataStore::master_list<SGE_TYPE_CENTRY>()));
   }
};

/** @brief An entry of OcsQConfWriteCheck for a check of the object alone (CS-2916)
 *
 * For a type whose references point to objects of other types only: the check needs neither the objects of its
 * own type nor anything prepared per batch, and reads the master lists itself.
 *
 * @tparam T the object type
 * @tparam Check the check, with the arguments of a modifier's extracted check: the object and the answer list
 */
template <typename T, bool (*Check)(ocs::tom::ConstElement<T>, ocs::tom::ListPtr<ocs::tom::AN> *)>
struct OcsQConfWriteCheckAlone {
   static constexpr bool present = true;   ///< the type has a check in phase 1

   /** @brief Nothing to prepare
    *
    * @tparam E the entry type of the object type
    * @param view not used
    * @return an empty context
    */
   template <typename E>
   static int prepare([[maybe_unused]] const OcsQConfOverlay<E> &view) {
      return 0;
   }

   /** @brief Check one object read from a file
    *
    * @tparam E the entry type of the object type
    * @param ep the object read
    * @param view not used
    * @param context not used
    * @param answer_list receives the reason of a failure
    * @return the result of @p Check
    */
   template <typename E>
   static bool check(const ocs::tom::ConstElement<T> ep, [[maybe_unused]] const OcsQConfOverlay<E> &view,
                     [[maybe_unused]] const int &context, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
      return Check(ep, answer_list);
   }
};

/** @brief Phase 1 check of a parallel environment: the access lists it names exist (CS-2916)
 *
 * @param ep the parallel environment read
 * @param answer_list receives the reason of a failure
 * @return true when every access list named exists
 */
static bool
qconf_write_check_pe(const ocs::tom::ConstElement<ocs::tom::PE> ep, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   return pe_verify_references(ep, answer_list, ocs::DataStore::master_list<SGE_TYPE_USERSET>());
}

/** @brief Phase 1 check of a project: the access lists it names exist (CS-2916)
 *
 * @param ep the project read
 * @param answer_list receives the reason of a failure
 * @return true when every access list named exists
 */
static bool
qconf_write_check_project(const ocs::tom::ConstElement<ocs::tom::PR> ep, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   return project_verify_references(ep, answer_list, ocs::DataStore::master_list<SGE_TYPE_USERSET>());
}

/** @brief Phase 1 check of a user: the default project exists (CS-2916)
 *
 * @param ep the user read
 * @param answer_list receives the reason of a failure
 * @return true when the default project exists or none is named
 */
static bool
qconf_write_check_user(const ocs::tom::ConstElement<ocs::tom::UU> ep, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   return user_verify_references(ep, answer_list, ocs::DataStore::master_list<SGE_TYPE_PROJECT>());
}

/** @brief Phase 1 check of an execution host: the access lists, projects and complex attributes it names exist
 * (CS-2916)
 *
 * @param ep the host read
 * @param answer_list receives the reason of a failure
 * @return true when every name exists
 */
static bool
qconf_write_check_host(const ocs::tom::ConstElement<ocs::tom::EH> ep, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   const gdi_object_t *object = get_gdi_object(ocs::gdi::Target::EH_LIST);
   return host_verify_references(ep, answer_list, ocs::gdi::SubCommand::NONE,
                                 object != nullptr ? object->object_name : nullptr,
                                 ocs::DataStore::master_list<SGE_TYPE_USERSET>(),
                                 ocs::DataStore::master_list<SGE_TYPE_PROJECT>(),
                                 ocs::DataStore::master_list<SGE_TYPE_CENTRY>());
}

/** @brief Phase 1 check of a configuration: the access lists and projects it names exist (CS-2916)
 *
 * @param ep the configuration read
 * @param answer_list receives the reason of a failure
 * @return true when every name exists
 */
static bool
qconf_write_check_conf(const ocs::tom::ConstElement<ocs::tom::CONF> ep, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   return config_verify_references(ep, answer_list);
}

/** @brief Phase 1 check of the scheduler configuration: load formula and job load adjustments (CS-2916)
 *
 * The load formula: the check sconf_validate_config_() makes on the stored configuration in phase 2, on the text
 * read, with blanks stripped as the reader stores it. The job load adjustments: the check
 * sge_mod_sched_configuration() makes. Both are skipped while no complex attribute is defined, as there.
 *
 * @param ep the scheduler configuration read
 * @param answer_list receives the reason of a failure
 * @return true when the load formula and the job load adjustments are usable
 */
static bool
qconf_write_check_sconf(const ocs::tom::ConstElement<ocs::tom::SC> ep, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   const auto master_centry_list = ocs::DataStore::master_list<SGE_TYPE_CENTRY>();
   if (!master_centry_list) {
      return true;
   }
   if (!sconf_verify_job_load_adjustments(ep.get<SC_job_load_adjustments>(), answer_list, master_centry_list)) {
      return false;
   }
   const char *load_formula = ep.get<SC_load_formula>();
   if (load_formula == nullptr) {
      return true;
   }
   std::string copy{load_formula};
   sge_strip_blanks(copy.data());   // the text ends at the first '\0' then, so only c_str() is used
   return validate_load_formula(copy.c_str(), answer_list, master_centry_list, SGE_ATTR_LOAD_FORMULA);
}

/** @brief Phase 1 check of the share tree: its nodes and the users and projects they name (CS-2916)
 *
 * check_sharetree() as sge_mod_sharetree() calls it in phase 2, on a copy: it sets the type of the nodes.
 *
 * @param ep the share tree read
 * @param answer_list receives the reason of a failure
 * @return true when the tree is valid
 */
static bool
qconf_write_check_sharetree(const ocs::tom::ConstElement<ocs::tom::STN> ep,
                            ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   auto tree = ep.clone();
   ocs::tom::ListPtr<ocs::tom::STN> found;
   return check_sharetree(answer_list, tree.get(), ocs::DataStore::master_list<SGE_TYPE_USER>(),
                          ocs::DataStore::master_list<SGE_TYPE_PROJECT>(), nullptr, found) == 0;
}

template <>
struct OcsQConfWriteCheck<ocs::tom::PE> : OcsQConfWriteCheckAlone<ocs::tom::PE, qconf_write_check_pe> {};

template <>
struct OcsQConfWriteCheck<ocs::tom::STN> : OcsQConfWriteCheckAlone<ocs::tom::STN, qconf_write_check_sharetree> {};

template <>
struct OcsQConfWriteCheck<ocs::tom::CONF> : OcsQConfWriteCheckAlone<ocs::tom::CONF, qconf_write_check_conf> {};

template <>
struct OcsQConfWriteCheck<ocs::tom::SC> : OcsQConfWriteCheckAlone<ocs::tom::SC, qconf_write_check_sconf> {};

template <>
struct OcsQConfWriteCheck<ocs::tom::EH> : OcsQConfWriteCheckAlone<ocs::tom::EH, qconf_write_check_host> {};

template <>
struct OcsQConfWriteCheck<ocs::tom::PR> : OcsQConfWriteCheckAlone<ocs::tom::PR, qconf_write_check_project> {};

/** @brief Phase 1 check of a userset: the rules it has to follow on its own (CS-3751)
 *
 * Refers to nothing: ocs_userset_verify_rules() is what userset_mod() checks in phase 2, and a file breaks these
 * rules or not whatever the cluster holds.
 */
template <>
struct OcsQConfWriteCheck<ocs::tom::US> : OcsQConfWriteCheckAlone<ocs::tom::US, ocs_userset_verify_rules> {};

template <>
struct OcsQConfWriteCheck<ocs::tom::UU> : OcsQConfWriteCheckAlone<ocs::tom::UU, qconf_write_check_user> {};

/** @brief Phase 1 check of a role: its access lists and parent roles exist (CS-2916)
 *
 * A parent role may be one the same request brings: the parents are looked up in the roles as the request leaves
 * them. A role on a cycle of parents in that state is refused, whether the request closes the cycle alone or
 * together with stored roles.
 */
template <>
struct OcsQConfWriteCheck<ocs::tom::RL> {
   static constexpr bool present = true;   ///< the type has a check in phase 1

   /** @brief Nothing to prepare
    *
    * @tparam E the entry type of the role
    * @param view not used
    * @return an empty context
    */
   template <typename E>
   static int prepare([[maybe_unused]] const OcsQConfOverlay<E> &view) {
      return 0;
   }

   /** @brief Check one role read from a file
    *
    * @tparam E the entry type of the role
    * @param ep the role read
    * @param view the roles as the request leaves them
    * @param context not used
    * @param answer_list receives the reason of a failure
    * @return true when every reference exists and the role is on no cycle
    */
   template <typename E>
   static bool check(const ocs::tom::ConstElement<ocs::tom::RL> ep, const OcsQConfOverlay<E> &view,
                     [[maybe_unused]] const int &context, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
      const char *role_name = ep.get<RL_name>();
      if (!role_verify_references(ep, role_name, answer_list, ocs::DataStore::master_list<SGE_TYPE_USERSET>(),
                                  [&view](const char *name) {
                                     return view.find(ocs_qconf_order_key<ocs::tom::RL>(name)) != nullptr;
                                  })) {
         return false;
      }
      if (const char *parent = qconf_write_cycle_reference<E>(view, ep); parent != nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR, MSG_ROLE_PARENT_CYCLE_SS,
                                 parent, role_name);
         return false;
      }
      return true;
   }
};

/** @brief Phase 1 check of a host group: its members exist and resolve (CS-2916)
 *
 * A member host group may be one the same request brings: the groups are looked up in the host groups as the
 * request leaves them. A host group on a cycle of members in that state is refused, whether the request closes
 * the cycle alone or together with stored groups.
 */
template <>
struct OcsQConfWriteCheck<ocs::tom::HGRP> {
   static constexpr bool present = true;   ///< the type has a check in phase 1

   /** @brief Nothing to prepare
    *
    * @tparam E the entry type of the host group
    * @param view not used
    * @return an empty context
    */
   template <typename E>
   static int prepare([[maybe_unused]] const OcsQConfOverlay<E> &view) {
      return 0;
   }

   /** @brief Check one host group read from a file
    *
    * @tparam E the entry type of the host group
    * @param ep the host group read
    * @param view the host groups as the request leaves them
    * @param context not used
    * @param answer_list receives the reason of a failure
    * @return true when every member is acceptable and the group is on no cycle
    */
   template <typename E>
   static bool check(const ocs::tom::ConstElement<ocs::tom::HGRP> ep, const OcsQConfOverlay<E> &view,
                     [[maybe_unused]] const int &context, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
      const auto stored = ocs::DataStore::master_list<SGE_TYPE_HGROUP>().find_first<HGRP_name>(ep.get<HGRP_name>());
      if (!hgroup_verify_references(ep, stored, answer_list, [&view](const char *name) {
             return view.find(ocs_qconf_order_key<ocs::tom::HGRP>(name)) != nullptr;
          })) {
         return false;
      }
      if (const char *group = qconf_write_cycle_reference<E>(view, ep); group != nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_HGROUP_CYCLEINDEF_SS, group,
                                 ep.get<HGRP_name>().c_str());
         return false;
      }
      return true;
   }
};

/** @brief Phase 1 of a write, after the reading: check the references of the objects read (CS-2916)
 *
 * Runs the check of OcsQConfWriteCheck for every object of every item, with the objects of the type as the
 * request leaves them, so that an object may refer to one the same request brings. An item with an object that
 * fails its check counts as not read: it is removed from @p parsed and counted in `parse_failed`, so that
 * -strict rejects the batch over it, a dry run reports it, and without -strict the other items are applied.
 *
 * The view holds the objects of every item read, including one that fails its own check: an item referring to
 * it passes here and is refused by the modifier in phase 2, when the object it refers to was not applied.
 *
 * Does nothing for a type without a check.
 *
 * @tparam E the entry type of the object type being written
 * @tparam Item the parsed item, with the objects in `elements`
 * @param master_list the stored objects of the type
 * @param parsed the items read; the items that fail are removed
 * @param answer_list receives the reasons of the failures
 * @param result its `parse_failed` is raised by the number of items removed
 * @return none
 */
template <typename E, typename Item>
static void
qconf_write_check_references([[maybe_unused]] const ocs::tom::ConstList<typename E::type> master_list,
                             [[maybe_unused]] std::vector<Item> &parsed,
                             [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                             [[maybe_unused]] ocs::QConfWriteResult *result) {
   DENTER(TOP_LAYER);
   using T = typename E::type;
   if constexpr (OcsQConfWriteCheck<T>::present) {
      std::vector<bool> failed(parsed.size(), false);
      size_t failures = 0;
      {
         std::vector<ocs::tom::ConstElement<T>> request;
         for (const auto &item : parsed) {
            for (const auto &ep : item.elements) {
               request.push_back(*ep);
            }
         }
         // the view holds handles on the items' objects and is dropped before an item is removed
         const OcsQConfOverlay<E> view(master_list, request);
         const auto context = OcsQConfWriteCheck<T>::template prepare<E>(view);
         for (size_t i = 0; i < parsed.size(); i++) {
            for (const auto &ep : parsed[i].elements) {
               /* a check of its own answer list: a validator that judges by the list it is given (CS-3724) must
                * not see the messages of the items before */
               ocs::tom::ListPtr<ocs::tom::AN> check_answer_list;
               const bool ok = OcsQConfWriteCheck<T>::template check<E>(*ep, view, context, &check_answer_list);
               answer_list_append_list(answer_list, &check_answer_list);
               if (!ok) {
                  failed[i] = true;
                  failures++;
                  break;
               }
            }
         }
      }
      if (failures > 0) {
         std::vector<Item> kept;
         kept.reserve(parsed.size() - failures);
         for (size_t i = 0; i < parsed.size(); i++) {
            if (!failed[i]) {
               kept.push_back(std::move(parsed[i]));
            }
         }
         parsed = std::move(kept);   // frees the objects of the items removed
         result->parse_failed += static_cast<uint32_t>(failures);
      }
   }
   DRETURN_VOID;
}

/** @brief Phase 1 of a replacing write of the complex list: no entry it removes is still referenced (CS-2916)
 *
 * A replacing write deletes in phase 3 the stored entries its texts do not hold, and sge_del_centry() refuses an
 * entry a queue, a host, a resource quota set, an advance reservation or the scheduler configuration still refers to
 * - after phase 2 has written the rest. The same check runs here, before anything is written: the texts of the
 * complex list are one list, so a referenced entry among the removals fails every item, and -strict, the dry run and
 * the list's own all-or-nothing see it. An entry the type retains on a replace (a built-in) is no removal.
 *
 * Does nothing for another type, for a write that does not replace, and when an item already failed to read
 * (phase 3 does not run then).
 *
 * @tparam E the entry type of the object type being written
 * @tparam Item the parsed item, with the objects in `elements`
 * @param type_entry the type's entry, for its retain hook
 * @param parameter the write's parameters
 * @param master_list the stored objects of the type
 * @param parsed the items read; all of them are removed on a failure
 * @param answer_list receives the reason of the failure
 * @param result its `parse_failed` is raised by the number of items removed
 * @return none
 */
template <typename E, typename Item>
static void
qconf_write_check_removals([[maybe_unused]] const E &type_entry, [[maybe_unused]] const ocs::QConfWriteParameter &parameter,
                           [[maybe_unused]] const ocs::tom::ConstList<typename E::type> master_list,
                           [[maybe_unused]] std::vector<Item> &parsed,
                           [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                           [[maybe_unused]] ocs::QConfWriteResult *result) {
   DENTER(TOP_LAYER);
   using T = typename E::type;
   if constexpr (std::is_same_v<T, ocs::tom::CE>) {
      if (!parameter.is_replace() || result->parse_failed != 0 || parsed.empty()) {
         DRETURN_VOID;
      }
      std::unordered_map<std::string, bool> held;
      for (const auto &item : parsed) {
         for (const auto &ep : item.elements) {
            if (const char *name = ocs_qconf_key_of<E>(*ep); name != nullptr) {
               held.emplace(name, true);
            }
         }
      }
      const auto master_cqueue_list = ocs::DataStore::master_list<SGE_TYPE_CQUEUE>();
      const auto master_ehost_list = ocs::DataStore::master_list<SGE_TYPE_EXECHOST>();
      const auto master_rqs_list = ocs::DataStore::master_list<SGE_TYPE_RQS>();
      const auto master_ar_list = ocs::DataStore::master_list<SGE_TYPE_AR>();
      for (const auto ep : master_list) {
         const char *name = ocs_qconf_key_of<E>(ep);
         if (name == nullptr || held.contains(name) ||
             (type_entry.hooks.retain_on_replace != nullptr && type_entry.hooks.retain_on_replace(ep))) {
            continue;
         }
         ocs::tom::ListPtr<ocs::tom::AN> local_answer_list;
         if (centry_is_referenced(ep, &local_answer_list, master_cqueue_list, master_ehost_list, master_rqs_list,
                                 master_ar_list)) {
            // the message sge_del_centry() gives for it in phase 3
            const auto answer = local_answer_list != nullptr ? local_answer_list->front() : ocs::tom::Element<ocs::tom::AN>();
            ERROR_ANSWER(answer_list, STATUS_EUNKNOWN, "denied: %s", answer != nullptr ? answer.get<AN_text>() : name);
            result->parse_failed += static_cast<uint32_t>(parsed.size());
            parsed.clear();   // frees every object read
            DRETURN_VOID;
         }
      }
   }
   DRETURN_VOID;
}

/** @brief Phase 1 of a write of complex entries: no name or shortcut collides with another entry (CS-2916)
 *
 * centry_mod() validates an entry without the other entries, so a complex entry whose name or shortcut was already
 * the name or shortcut of another one was accepted, and a request naming that word then meant whichever of the two
 * the lookup found first. The texts of one complex list are checked against each other when they are read; this
 * check compares every entry of the request with the entries that stay beside it after the write: the stored ones
 * the request does not hold, and on a replacing write of the list only those the type retains (a built-in), since
 * the others are removed. A request of single entries (a directory for -Ace or -Mce) is also checked against itself:
 * two of its entries must not share a word either. An entry named in two items of a request is one entry, not a
 * collision.
 *
 * A failing entry fails its item; on a write of the complex list, whose texts are one list, it fails every item.
 * Does nothing for another type.
 *
 * @tparam E the entry type of the object type being written
 * @tparam Item the parsed item, with the objects in `elements`
 * @param type_entry the type's entry, for its retain hook
 * @param parameter the write's parameters
 * @param master_list the stored objects of the type
 * @param parsed the items read; the items that fail are removed
 * @param answer_list receives the reasons of the failures
 * @param result its `parse_failed` is raised by the number of items removed
 * @return none
 */
template <typename E, typename Item>
static void
qconf_write_check_centry_names([[maybe_unused]] const E &type_entry,
                               [[maybe_unused]] const ocs::QConfWriteParameter &parameter,
                               [[maybe_unused]] const ocs::tom::ConstList<typename E::type> master_list,
                               [[maybe_unused]] std::vector<Item> &parsed,
                               [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                               [[maybe_unused]] ocs::QConfWriteResult *result) {
   DENTER(TOP_LAYER);
   using T = typename E::type;
   if constexpr (std::is_same_v<T, ocs::tom::CE>) {
      if (parsed.empty()) {
         DRETURN_VOID;
      }
      std::unordered_set<std::string> held;
      for (const auto &item : parsed) {
         for (const auto &ep : item.elements) {
            if (const char *name = ocs_qconf_key_of<E>(*ep); name != nullptr) {
               held.emplace(name);
            }
         }
      }
      // the words in use after the write, name and shortcut, and the names of the entries using each
      std::unordered_map<std::string, std::unordered_set<std::string>> words;
      const auto add_words = [&words](const char *name, const char *shortcut) {
         words[name].emplace(name);
         if (shortcut != nullptr) {
            words[shortcut].emplace(name);
         }
      };
      for (const auto ep : master_list) {
         const char *name = ocs_qconf_key_of<E>(ep);
         if (name == nullptr || held.contains(name)) {
            continue;
         }
         if (parameter.is_replace() &&
             (type_entry.hooks.retain_on_replace == nullptr || !type_entry.hooks.retain_on_replace(ep))) {
            continue;
         }
         add_words(name, ep.template get<CE_shortcut>());
      }
      // the entries of one list text were compared with each other when it was read (verify_list)
      if (!parameter.is_list()) {
         for (const auto &item : parsed) {
            for (const auto &ep : item.elements) {
               if (const char *name = ocs_qconf_key_of<E>(*ep); name != nullptr) {
                  add_words(name, ep->template get<CE_shortcut>());
               }
            }
         }
      }
      // whether another entry than the one named uses the word
      const auto taken = [&words](const char *word, const char *name) {
         if (word == nullptr) {
            return false;
         }
         const auto it = words.find(word);
         if (it == words.end()) {
            return false;
         }
         return it->second.size() > 1 || (name == nullptr || !it->second.contains(name));
      };

      std::vector<Item> kept;
      size_t failures = 0;
      for (auto &item : parsed) {
         bool ok = true;
         for (const auto &ep : item.elements) {
            const char *name = ocs_qconf_key_of<E>(*ep);
            const char *shortcut = ep->template get<CE_shortcut>();
            if (taken(name, name) || taken(shortcut, name)) {
               answer_list_add_sprintf(answer_list, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                                       MSG_ANSWER_COMPLEXXALREADYEXISTS_SS, name != nullptr ? name : "",
                                       shortcut != nullptr ? shortcut : "");
               ok = false;
            }
         }
         if (ok) {
            kept.push_back(std::move(item));
         } else {
            failures++;
         }
      }
      // the items were moved into kept, failing or not, so parsed is always replaced
      parsed = std::move(kept);   // frees the objects of the items removed
      if (failures > 0) {
         if (parameter.is_list()) {
            failures += parsed.size();
            parsed.clear();
         }
         result->parse_failed += static_cast<uint32_t>(failures);
      }
   }
   DRETURN_VOID;
}

/** @brief Apply a set of objects of one type, parsing each one first
 *
 * The body of qconf_write_from_procedure(), compiled per object type: the
 * parsed objects, the master list and the hooks are typed on the entry's type.
 * Only what needs the type stays here - parsing, the selection, the existence
 * and change checks, the apply call and the walks over the master list; the
 * checks, messages and counts are the ocs_qconf_write_*() helpers above.
 *
 * @tparam E the entry type of the object type being written
 * @param packet the client request
 * @param task the GDI task being answered
 * @param monitor for monitoring qmaster threads
 * @param type_entry the entry of the object type in #ocs_qconf_objects
 * @param parameter the items and the batch policy
 * @param answer_list receives one entry per item
 * @param result receives the two counts
 * @return true when the batch was applied as the policy demands
 */
template <typename E>
static bool
qconf_write_entry(ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor, const E &type_entry,
                  const ocs::QConfWriteParameter &parameter, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                  ocs::QConfWriteResult *result) {
   DENTER(TOP_LAYER);
   using T = typename E::type;

   const qconf_object_desc &desc = type_entry.desc;
   const sge_object_type list_type = type_entry.master_list;

   gdi_object_t *object = ocs_qconf_write_check_request(task, desc, list_type, parameter, answer_list);
   if (object == nullptr) {
      DRETURN(false);
   }

   const spool_flatfile_format format = ocs_qconf_write_format(parameter);

   bool fields_owned = false;
   /* the write field list, built without the diagnostic attributes: this is the list the
    * incoming text is parsed with, and an attribute that only a display adds would make a
    * valid text unparseable */
   spooling_field *fields = desc.build_fields(format, false, &fields_owned);

   /* What an item's text holds: one object, or a list of them for the resource
    * quota sets and the complex list. An item is therefore a label and a
    * *vector* of objects - one long for every other type, which is why phase 2
    * below needs no second shape (CS-2823). */
   struct ParsedItem {
      std::string label;                              ///< what the caller called this item
      std::vector<ocs::tom::ElementPtr<T>> elements;  ///< its objects, owned until phase 2 frees them
   };

   /* Phase 1: read every item. Nothing is written yet, not even in the default
    * mode - the two phases are what makes -strict possible at all, and running
    * them for every mode keeps one code path instead of two. */
   std::vector<ParsedItem> parsed;
   for (const auto item : parameter.get_items()) {
      const char *label = item.get<VA_variable>();
      const char *text = item.get<VA_value>();

      if (text == nullptr) {
         /* ocs::tom::get_str() maps an empty string to a null pointer, so this is also
          * what an item with no text at all arrives as */
         ocs_qconf_write_empty_text(label, answer_list);
         result->parse_failed++;
         continue;
      }

      /* The label stands in for the file name the reader would otherwise name in
       * its messages. It is the caller's string and means nothing here, which is
       * exactly why it is the right one: the caller gets back "this item failed,
       * because that", and only the caller knows what it called the item. */
      ParsedItem entry{label != nullptr ? label : "", {}};

      if (parameter.is_list()) {
         /* The layout of a list is not the layout of one object: the complex
          * table has a header line and aligned columns (qconf_ce_list_sfi),
          * where a single complex entry is a block of "name value" lines. A row
          * with a list form is parsed in it; a type whose list is just its
          * objects one after another - the rule sets, in braces - keeps the
          * one instruction it has. */
         const spool_flatfile_instr *list_sfi =
            (desc.read.list_sfi != nullptr) ? desc.read.list_sfi : desc.sfi;
         auto lp = ocs_qconf_parse_list<T>(answer_list, fields, format, label, text, type_entry.hooks.validate,
                                           list_sfi, type_entry.hooks.prepare, desc.parse_values);
         if (!lp) {
            // the reader, the transform or the validator wrote the reason
            result->parse_failed++;
            continue;
         }
         /* The checks that need the whole list in hand, per type and per item:
          * a duplicate name for the rule sets, a duplicate name or shortcut
          * plus the fields nobody else refuses for the complex list. Per item
          * as it always was - a directory never compared across files and still
          * does not. A failure here fails the reading phase, which for a list
          * text is all-or-nothing, so the text is rejected whole. */
         if (type_entry.hooks.verify_list != nullptr &&
             type_entry.hooks.verify_list(*lp, answer_list) != STATUS_OK) {
            lp.reset();
            result->parse_failed++;
            continue;
         }

         /* Only the named objects, when the caller named some: "qconf -Mrqs
          * <file> <names>" changes those and leaves every other rule set alone.
          * The filter used to run in the client over what it had parsed; the
          * client parses nothing any more, so it travels as a parameter and the
          * filter runs where the parse is. A name the text does not hold fails
          * the item, as it failed the command before.
          *
          * A round trip is **not** filtered, although it carries the same
          * names: there they are the scope the read was asked for, used after
          * the writing to report what the text left out. Filtering by them
          * would write nothing at all when the administrator renamed the
          * object in the editor - which is exactly how "-arqs" creates one. */
         if (!parameter.get_select().empty() && !parameter.is_round_trip()) {
            const auto wanted =
                    ocs::tom::ListPtr<ocs::tom::ST>::from_string<ST_name>(parameter.get_select().c_str(), ", ");
            bool all_found = true;
            for (const auto name_elem : *wanted) {
               const char *name = name_elem.get<ST_name>();
               ocs::tom::Element<T> found;
               if constexpr (E::has_name_key) {
                  if (name != nullptr) {
                     found = lp->template find_first<E::key>(ocs_qconf_key_value<E::key>(name));
                  }
               }
               if (found == nullptr) {
                  ocs_qconf_write_not_in_file(name, label, answer_list);
                  all_found = false;
                  break;
               }
               entry.elements.push_back(lp->extract(found));
            }
            lp.reset();          /* what was not named stays untouched */
            if (!all_found) {
               // the objects taken so far are freed with the item
               result->parse_failed++;
               continue;
            }
         } else {
            for (auto ep = lp->front(); ep != nullptr; ep = lp->front()) {
               entry.elements.push_back(lp->extract(ep));
            }
            lp.reset();
         }
      } else {
         auto ep = ocs_qconf_parse_object<T>(answer_list, fields, format, label, text, type_entry.hooks.validate,
                                             desc.sfi, type_entry.hooks.prepare, desc.parse_values);
         if (ep == nullptr) {
            // the reader, the transform or the validator wrote the reason
            result->parse_failed++;
            continue;
         }
         entry.elements.push_back(std::move(ep));
      }

      parsed.push_back(std::move(entry));
   }

   if (fields_owned) {
      spool_free_spooling_fields(fields);
   }

   /* Phase 1 ends with the references of what was read: checked against the master lists and the request, a
    * failure counts like an item that could not be read (CS-2916). */
   const auto master_list = qconf_master_list_of<E>(list_type);
   qconf_write_check_references<E>(master_list, parsed, answer_list, result);
   qconf_write_check_centry_names<E>(type_entry, parameter, master_list, parsed, answer_list, result);
   qconf_write_check_removals<E>(type_entry, parameter, master_list, parsed, answer_list, result);

   /* -strict is a phase 1 gate: an item that could not be read, or whose
    * references failed the checks above, rejects the batch; one that phase 2
    * alone refuses does not. The caller names the path it was given in its own
    * report, so the message is its own; what it gets from here is the count.
    *
    * A type whose text holds a list is strict whether or not it was asked for.
    * That is the behaviour of the path this replaces - "whole-list semantics are
    * inherently strict", as the client's own comment put it: a directory of
    * resource quota files with one unreadable file applied nothing. */
   if (result->parse_failed > 0 && (parameter.is_strict() || parameter.is_list())) {
      parsed.clear();   // frees every object read
      DRETURN(false);
   }

   /* Phase 2: apply what was read, or say what applying would do.
    *
    * **This phase is not atomic, and that is a decision** (CS-2824). Each object
    * goes through the same per-type modifier a single write uses, and those spool
    * as they go, so there is nothing to undo with: rolling back what already went
    * in would need a transaction the data store does not offer. A failure here
    * therefore sets all_ok false and the loop continues, and what the caller is
    * given instead is the typed counts below plus one answer list entry per
    * object - enough to see which ones went in and which did not.
    *
    * What -strict still cannot promise: this phase never increments
    * parse_failed, so a failure only this phase sees does not reject the batch.
    * Since CS-2916 the cross object references - existence of the objects named,
    * cycles of host groups and roles in the final state, complex attributes a
    * replacing complex list removes while still in use - are checked in phase 1
    * against the master lists and the request, see OcsQConfWriteCheck; so are
    * the rules a userset has to follow on its own (CS-3751). What is
    * left here is what needs the object merged into the stored one or the runtime
    * state: advance reservations booked on what the change takes away (slots of a
    * parallel environment, a calendar, an access list), the values of
    * complex_values filled in per host or queue instance, the qmaster host leaving
    * "@admin_hosts", a host name the resolver no longer knows, and spooling. An
    * object refused for one of these is refused after the earlier objects of the
    * batch have been written.
    *
    * Two counters, because an item and an object are not the same thing for a
    * type whose text holds a list: `applied` counts items that went in
    * completely, which is what the caller's "N of M files" arithmetic needs,
    * and `elements` counts the objects, which is what a summary over resource
    * quota sets prints. For every other type each item is one object and the
    * two are equal. */

   /* The order of applying is the order the references need, not the order of
    * the texts, for the types whose objects refer to their own type (CS-3701). */
   qconf_write_dependency_order<E>(master_list, parsed);

   OcsQConfWriteState state;
   state.all_ok = (result->parse_failed == 0);
   ocs_gdi_post_processing post;            ///< what the applied objects need post-processed
   for (auto &item: parsed) {
      size_t applied_here = 0;

      for (auto &ep: item.elements) {
         /* Named by the request, not by the text: the configuration's host is
          * the argument of "-mconf" or the basename of the "-Mconf" file, and
          * its text renders the host as a comment only. Set before the object is
          * read back, so everything below - the existence check, the messages -
          * sees the name the caller gave. */
         if (!parameter.get_name().empty()) {
            ocs_qconf_set_name<E>(*ep, parameter.get_name().c_str());
         }
         const char *name = ocs_qconf_key_of<E>(*ep);
         /* For a type addressed by name the question is whether that name is
          * stored; for a singleton there is no name to ask about and the answer
          * is a property of the store itself - the scheduler configuration and
          * the share tree exist, or the type is empty. Deciding it from the
          * master list here is what the client used to decide from its bulk
          * name GET, and it is now decided where the list actually is. */
         const bool exists = E::has_key ? ocs_qconf_name_in_list<E>(master_list, name) : !master_list.empty();

         /* An object already stored in exactly the state the text asks for is
          * not written at all, see qconf_write_is_unchanged() and
          * ocs_qconf_write_settle(). */
         const bool unchanged = exists && qconf_write_is_unchanged<E>(master_list, name, *ep);

         bool applied = true;
         if (ocs_qconf_write_settle(desc, parameter, name, exists, unchanged, &state, answer_list, result)) {
            applied = ocs_qconf_write_tally(qconf_apply_one<E>(packet, task, monitor, desc, object, *ep, exists,
                                                               answer_list, &post),
                                            &state, result);
         }
         if (applied) {
            applied_here++;
         }

         ep.reset();
      }

      if (applied_here == item.elements.size()) {
         result->applied++;
      } else {
         state.all_ok = false;
      }
   }

   ocs_qconf_write_post_process(packet, &post);

   /* Phase 3: what the text did not hold is deleted, for a replacing write.
    *
    * The mirror image of the round trip report below, and the reason the two
    * are exclusive: both compare the stored objects against the names the texts
    * held, and then one deletes what is left over while the other says it is
    * still there. The complex list is a replace because that is how a complex
    * is removed from a file-managed configuration - there is no "-dc", only a
    * row taken out of the table - and a modify of the rule sets is not, because
    * a shortened text there used to wreck the quota configuration (CS-2823).
    *
    * The names are collected before anything is deleted: a delete changes the
    * very master list this walks.
    *
    * A parse failure stops it. Nothing was written then, so every stored object
    * would count as "not in the text" and the replace would empty the type -
    * which is the one way this could do real damage. */
   if (parameter.is_replace() && result->parse_failed == 0) {
      // asked again: phase 2 may have created or replaced the master list
      for (const auto ep : qconf_master_list_of<E>(list_type)) {
         const char *name = ocs_qconf_key_of<E>(ep);
         if (name == nullptr || ocs_qconf_write_is_parsed(state, name)) {
            continue;
         }
         const bool retain = type_entry.hooks.retain_on_replace != nullptr && type_entry.hooks.retain_on_replace(ep);
         ocs_qconf_write_note_leftover(&state, name, retain);
      }
      ocs_qconf_write_delete_leftovers(packet, task, desc, parameter, &state, answer_list);
   }

   ocs_qconf_write_report_leftovers(parameter, *result, state, list_type, &ocs_qconf_stored_names<E>,
                                    &ocs_qconf_name_stored<E>, answer_list);

   const bool ok = ocs_qconf_write_summarize(parameter, state, answer_list);
   DRETURN(ok);
}

/** @brief Apply a set of objects, parsing each one first, see the header
 *
 * Runs qconf_write_entry() for the entry of @p obj, so that the body works on
 * the object type's handles and hooks.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param monitor for monitoring qmaster threads
 * @param obj which object type is written
 * @param parameter the items and the batch policy
 * @param answer_list receives one entry per item
 * @param result receives the two counts
 * @return true when the batch was applied as the policy demands
 */
bool
qconf_write_from_procedure(ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor,
                           const QConfObj obj, const ocs::QConfWriteParameter &parameter,
                           ocs::tom::ListPtr<ocs::tom::AN> *answer_list, ocs::QConfWriteResult *result) {
   DENTER(TOP_LAYER);
   const bool ok = ocs_with_qconf_object(obj, [&](const auto &type_entry) {
      return qconf_write_entry(packet, task, monitor, type_entry, parameter, answer_list, result);
   });
   DRETURN(ok);
}
