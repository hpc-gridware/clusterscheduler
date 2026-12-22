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
 * @brief Resolving a `qconf` read operation and fetching what it asks for
 */

#include "uti/ocs_parse_number.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_hgroup.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/ocs_cqueue_attributes.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_qref.h"
#include "sgeobj/sge_sharetree.h"
#include "sgeobj/ocs_ShareTreeNameIndex.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_href.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_eval_expression.h"
#include "uti/ocs_Pattern.h"
#include "sgeobj/config.h"
#include "sgeobj/sge_attr.h"
#include "sgeobj/sge_userset.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_ACELIST.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_EV.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_QR.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_HL.h"
#include "sgeobj/tom/ocs_tom_HR.h"
#include "sgeobj/tom/ocs_tom_HS.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "uti/sge.h"
#include <array>
#include <cstring>
#include <fnmatch.h>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "ocs_QConfModelBase.h"

#include "msg_common.h"
/* MSG_CQUEUE_NOQMATCHING_S lives in the clients' shared catalogue, and
 * libs/sgeobj/sge_cqueue.cc and sge_qref.cc already reach for it from the
 * library side for the same reason - the message is about queue references,
 * not about a client */
#include "msg_clients_common.h"
#include "msg_qconf.h"


/** @brief The names the arguments of an operation hold, in one list for all of them
 *
 * A name given twice is skipped across the arguments, as lString2List() skips it
 * within one - lString2List() into one list did both before.
 *
 * @tparam F the string field the names go into
 * @param op the operation, carrying the arguments
 * @param list_name the name of the list
 * @return the names, an empty list when there are none
 */
template <auto F>
static ocs::tom::ListPtr<typename ocs::tom::FieldTraits<F>::Type>
ocs_qconf_arg_names(const qconf_op &op, const char *list_name) {
   DENTER(TOP_LAYER);
   using T = typename ocs::tom::FieldTraits<F>::Type;
   auto names = ocs::tom::ListPtr<T>::create(list_name);
   for (size_t i = 0; i < op.arg_count(); i++) {
      const auto part = ocs::tom::ListPtr<T>::template from_string<F>(op.arg(i), ", ");
      for (const auto elem : *part) {
         const char *name = elem.template get<F>();
         if (!names->template find_first<F>(name)) {
            names->template emplace_back<F>(name);
         }
      }
   }
   DRETURN(names);
}

/** @brief Which object type each read switch reports on
 *
 * Group B of the option inventory: the name lists. One row per switch, so that
 * the procedure decides what to read from the switch it was given rather than
 * from anything the client sends along.
 *
 */
static const ocs::qconf_read_entry qconf_read_table[] = {
   /* group B: the name lists */
   {"-scall",  QConfObj::CAL,  ocs::QConfReadKind::NAME_LIST},
   {"-sckptl", QConfObj::CK,   ocs::QConfReadKind::NAME_LIST},
   {"-scel",   QConfObj::CE,   ocs::QConfReadKind::NAME_LIST},
   {"-sel",    QConfObj::EH,   ocs::QConfReadKind::NAME_LIST},
   {"-shgrpl", QConfObj::HGRP, ocs::QConfReadKind::NAME_LIST},
   {"-spl",    QConfObj::PE,   ocs::QConfReadKind::NAME_LIST},
   {"-sprjl",  QConfObj::PR,   ocs::QConfReadKind::NAME_LIST},
   {"-sql",    QConfObj::CQ,   ocs::QConfReadKind::NAME_LIST},
   {"-srolel", QConfObj::RL,   ocs::QConfReadKind::NAME_LIST},
   {"-srqsl",  QConfObj::RQS,  ocs::QConfReadKind::NAME_LIST},
   {"-sul",    QConfObj::US,   ocs::QConfReadKind::NAME_LIST},
   {"-suserl", QConfObj::UU,   ocs::QConfReadKind::NAME_LIST},
   {"-sconfl", QConfObj::CONF, ocs::QConfReadKind::NAME_LIST},
   {"-sss",    QConfObj::EV,   ocs::QConfReadKind::NAME_LIST},

   /* group A: one named object, rendered in full */
   {"-scal",   QConfObj::CAL,  ocs::QConfReadKind::SINGLE_OBJECT},
   {"-sckpt",  QConfObj::CK,   ocs::QConfReadKind::SINGLE_OBJECT},
   {"-se",     QConfObj::EH,   ocs::QConfReadKind::SINGLE_OBJECT},
   {"-srole",  QConfObj::RL,   ocs::QConfReadKind::SINGLE_OBJECT},
   {"-sp",     QConfObj::PE,   ocs::QConfReadKind::SINGLE_OBJECT},
   {"-suser",  QConfObj::UU,   ocs::QConfReadKind::SINGLE_OBJECT},
   {"-sprj",   QConfObj::PR,   ocs::QConfReadKind::SINGLE_OBJECT},
   {"-sce",    QConfObj::CE,   ocs::QConfReadKind::SINGLE_OBJECT},
   /* the configuration is keyed by host name and prefixes its object with a
    * "#<host>:" comment, see read.name_header (CS-2820) */
   {"-sconf",  QConfObj::CONF, ocs::QConfReadKind::SINGLE_OBJECT},

   /* group A, read by a modify switch (CS-2823). These three types read one
    * object for the editor like every other one, but they have no show switch
    * that does: "-shgrp" and "-sq" are sub-procedures with several output
    * shapes each, and "-su" renders a list of named objects. The row says what
    * the modify switch reads, which is what this table is for, rather than
    * teaching qconf_show_object() a fallback. */
   {"-mhgrp",  QConfObj::HGRP, ocs::QConfReadKind::SINGLE_OBJECT},
   {"-mq",     QConfObj::CQ,   ocs::QConfReadKind::SINGLE_OBJECT},
   {"-mu",     QConfObj::US,   ocs::QConfReadKind::SINGLE_OBJECT},

   /* group N: several named objects, or every one of them when no name is given.
    * -su demands at least one name, -srqs takes none and then shows all, and the
    * option table is what enforces the difference (CS-2819). */
   {"-srqs",   QConfObj::RQS,  ocs::QConfReadKind::OBJECT_LIST},
   {"-su",     QConfObj::US,   ocs::QConfReadKind::OBJECT_LIST},

   /* group N: the one key that is a number. A row of its own rather than a
    * SINGLE_OBJECT with a numeric field, because the filter has to compare as a
    * number - a string compare on CT_id would not match anything (CS-2819). */
   {"-scat",   QConfObj::CAT,  ocs::QConfReadKind::SINGLE_OBJECT_BY_ID},

   /* group J: the four reserved member lists. The switch reports the sublist of
    * one named object, not the objects of a type, so the source differs from a
    * name list while the output does not (CS-2820). */
   {"-sh",     QConfObj::AH,   ocs::QConfReadKind::MEMBER_LIST},
   {"-ss",     QConfObj::SH,   ocs::QConfReadKind::MEMBER_LIST},
   {"-sm",     QConfObj::MGR,  ocs::QConfReadKind::MEMBER_LIST},
   {"-so",     QConfObj::OP,   ocs::QConfReadKind::MEMBER_LIST},

   /* group S: the exports (CS-2826). One row per "-S<obj>" switch, so that the
    * export reads through the same table every other read goes through - the
    * fetch is qmaster's now, and the switch is what says which type it fetches.
    *
    * OBJECT_LIST for all of them, because that is the one kind that means both
    * halves of an export: the names that were given, or every object of the type
    * when none was. So "qconf -Scal dir/" and "qconf -Scal mycal" are one read
    * with and without an argument, which is also why the single export of an
    * object the bulk run leaves out still works - the exclusion applies to the
    * run over everything, see the export exclusion below.
    *
    * The export form itself is not in this table: it is a flag on the request
    * (QConfParameter::get_for_export()), because it changes how the objects are
    * rendered and not which ones are read.
    */
   {"-Scal",   QConfObj::CAL,  ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Sckpt",  QConfObj::CK,   ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Sce",    QConfObj::CE,   ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Se",     QConfObj::EH,   ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Shgrp",  QConfObj::HGRP, ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Sp",     QConfObj::PE,   ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Sprj",   QConfObj::PR,   ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Sq",     QConfObj::CQ,   ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Srole",  QConfObj::RL,   ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Srqs",   QConfObj::RQS,  ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Su",     QConfObj::US,   ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Suser",  QConfObj::UU,   ocs::QConfReadKind::OBJECT_LIST, true},
   {"-Sconf",  QConfObj::CONF, ocs::QConfReadKind::OBJECT_LIST, true},

   /* The two singletons export the one object they have, so they read it the way
    * "-sstree" and "-ssconf" do. A directory argument is refused in the client,
    * where the file system is. */
   {"-Sstree", QConfObj::STN,  ocs::QConfReadKind::SINGLETON, true},
   {"-Ssconf", QConfObj::SC,   ocs::QConfReadKind::SINGLETON, true},

   /* group A: the singletons. A separate kind rather than a SINGLE_OBJECT row
    * with name_nm == NoName: that would work - ocs_qconf_object_where() returns
    * an empty handle for NoName and arg(0) is null-safe - but a row whose switch takes
    * no name would be a trap for the next reader, and the empty case needs a
    * message that takes no argument (CS-2808). */
   {"-ssconf", QConfObj::SC,   ocs::QConfReadKind::SINGLETON},
   {"-sstree", QConfObj::STN,  ocs::QConfReadKind::SINGLETON},
};

static constexpr size_t qconf_read_table_size =
   sizeof(qconf_read_table) / sizeof(qconf_read_table[0]);

/**
 * @brief Find what a read switch reports on
 *
 * @param switch_name the switch as it was typed
 * @return its row, or nullptr when this procedure does not serve that switch
 */
const ocs::qconf_read_entry *
ocs::QConfModelBase::resolve(const char *switch_name) {
   if (switch_name == nullptr) {
      return nullptr;
   }
   for (size_t i = 0; i < qconf_read_table_size; i++) {
      if (strcmp(qconf_read_table[i].switch_name, switch_name) == 0) {
         return &qconf_read_table[i];
      }
   }
   return nullptr;
}

/**
 * @brief The switch that reads one object type in one way
 *
 * The reverse of resolve(), for the call sites that know the object type rather
 * than the switch - the option blocks of group A, which still decide for
 * themselves what a failure means and therefore call into the procedure by
 * type.
 *
 * @param object the object type
 * @param kind   a name list or one object
 * @return the switch, or nullptr when this procedure does not serve that pair
 */
const char *
ocs::QConfModelBase::switch_for(QConfObj object, QConfReadKind kind) {
   for (size_t i = 0; i < qconf_read_table_size; i++) {
      if (qconf_read_table[i].object == object && qconf_read_table[i].kind == kind) {
         return qconf_read_table[i].switch_name;
      }
   }
   return nullptr;
}

/**
 * @brief Which fields a name list needs
 *
 * Only the key. A name list has no business transporting whole objects, and
 * under output reduction it is also the one field there is nothing to hide in.
 *
 * @tparam E the entry of the object type, see ocs_with_qconf_object(); every row that reads a name list has a key
 * @return the selection
 */
template <typename E>
static ocs::tom::What<typename E::type>
ocs_qconf_name_what() {
   if constexpr (E::has_key) {
      return ocs::tom::what<E::key>();
   } else {
      // no row reads a name list of a type without a key
      return ocs::tom::what_all<typename E::type>();
   }
}

/**
 * @brief Which elements a name list leaves out
 *
 * The pseudo entries that are not objects a user created: the template and
 * global execution hosts, the global configuration, and every event client
 * that is not the scheduler.
 *
 * @tparam E the entry of the object type, see ocs_with_qconf_object()
 * @return the condition, or an empty handle when everything is listed
 */
template <typename E>
static ocs::tom::Where<typename E::type>
ocs_qconf_name_where() {
   using T = typename E::type;
   if constexpr (std::is_same_v<T, ocs::tom::EH>) {
      return !(ocs::tom::field<EH_name>().equals_nocase(SGE_TEMPLATE_NAME) ||
               ocs::tom::field<EH_name>().equals_nocase(SGE_GLOBAL_NAME));
   } else if constexpr (std::is_same_v<T, ocs::tom::CONF>) {
      return !ocs::tom::field<CONF_name>().equals_nocase(SGE_GLOBAL_NAME);
   } else if constexpr (std::is_same_v<T, ocs::tom::EV>) {
      return ocs::tom::field<EV_id>() == static_cast<uint32_t>(EV_ID_SCHEDD);
   } else {
      return {};
   }
}

/**
 * @brief Which element a single-object show asks for
 *
 * A type without a name field holds exactly one object, so there is nothing to
 * filter on. A host name is matched with the host comparison, which folds the
 * domain away - `qconf -se host` finds `host.example.com`.
 *
 * @tparam E the entry of the object type, see ocs_with_qconf_object()
 * @param name the name that was asked for
 * @return the condition, or an empty handle for a type that is not addressed by name
 */
template <typename E>
static ocs::tom::Where<typename E::type>
ocs_qconf_object_where([[maybe_unused]] const char *name) {
   if constexpr (!E::has_name_key) {
      // a singleton; the category, whose key is a number, is read by SINGLE_OBJECT_BY_ID and never by name
      return {};
   } else if constexpr (ocs::tom::FieldTraits<E::key>::type == ocs::tom::FieldType::Host) {
      return ocs::tom::field<E::key>().same_host(name);
   } else {
      return ocs::tom::field<E::key>() == name;
   }
}

/** @brief The filter for a read that names several objects (CS-2819)
 *
 * `-su a,b c` and `-srqs a,b` mean the same thing, so the arguments are split on
 * commas and spaces and joined with OR. No argument at all means every object of
 * the type, which is a null filter - `-srqs` uses that, `-su` cannot, because its
 * option table entry demands a name.
 *
 * @tparam E the entry of the object type, see ocs_with_qconf_object()
 * @param op the operation, carrying the arguments
 * @return the condition, or an empty handle for "everything"
 */
template <typename E>
static ocs::tom::Where<typename E::type>
ocs_qconf_names_where([[maybe_unused]] const qconf_op &op) {
   DENTER(TOP_LAYER);

   ocs::tom::Where<typename E::type> where;
   if constexpr (E::has_name_key) {
      if (op.arg_count() == 0) {
         DRETURN(where);
      }

      /* one list for all arguments, so that a name given twice is skipped across
       * them as lString2List() skips it within one */
      const auto name_list = ocs_qconf_arg_names<ST_name>(op, "");

      for (const auto name_elem : *name_list) {
         where |= ocs_qconf_object_where<E>(name_elem.get<ST_name>());
      }
   }

   DRETURN(where);
}

/**
 * @brief Drop from an export over everything what a restore cannot create
 *
 * Two kinds of object are in a type's list and have no business being a file in
 * a backup: the entries that are not objects - the exec host list's `template`
 * and `global`, which carry defaults rather than a host (CS-2826) - and the ones
 * the product refuses to have written: `@exec_hosts`, which no GDI write may touch
 * at all, and `@@<queue>`, whose add is refused and whose member list the queue's
 * own export file already carries (CS-2906).
 *
 * Which ones those are is the object table's to say, and it says it with a
 * predicate rather than with names: what `@@` means belongs to
 * hgroup_is_queue_group() and is not to be spelled out a second time here.
 *
 * The filter runs after the fetch and not as a condition on it, because that is
 * the only place a predicate can be asked. The list it works on is this read's
 * own copy either way - in qmaster lSelect() has already copied the master list.
 *
 * @param list   the fetched objects of type @p object, filtered in place; the
 *               model holds them untyped because its type is the read's
 * @param object the object type
 * @return none
 */
static void
drop_from_export(const ocs::tom::RawList list, const QConfObj object) {
   DENTER(TOP_LAYER);
   ocs_with_qconf_object(object, [list](const auto &entry) {
      using E = ocs_qconf_object_entry_t<decltype(entry)>;
      if constexpr (E::has_name_key) {
         if (entry.desc.export_exclude == nullptr) {
            return;
         }
         // the list was fetched with the descriptor of the read's object type
         const auto objects = ocs::tom::List<typename E::type>::from_typed(list.raw());
         auto ep = objects.front();
         while (ep != nullptr) {
            const auto next = ep.next();
            if (entry.desc.export_exclude(ocs_qconf_key_of<E>(ep))) {
               objects.erase(ep);
            }
            ep = next;
         }
      }
   });
   DRETURN_VOID;
}

/** @brief Whether the read's object type has a template for an edit read (CS-2823)
 *
 * See ocs_qconf_hooks::create_template.
 *
 * @return true when the type is created from a name
 */
bool
ocs::QConfModelBase::has_template() const {
   DENTER(TOP_LAYER);
   const bool has = ocs_with_qconf_object(object_, [](const auto &entry) {
      return entry.hooks.create_template != nullptr;
   });
   DRETURN(has);
}

/** @brief Answer an edit read with the template of the read's object type (CS-2823)
 *
 * The template is appended to the fetched objects, which are created as an
 * empty list when the read found none. Called only when has_template() says
 * there is a constructor.
 *
 * @param answer_list receives the reason when the constructor refuses the name
 * @param name the name the template carries, nullptr for a singleton
 * @return true when the template was appended; false when the constructor
 *         refused the name, with the reason in @p answer_list
 */
bool
ocs::QConfModelBase::append_template(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *name) {
   DENTER(TOP_LAYER);
   const bool appended = ocs_with_qconf_object(object_, [this, answer_list, name](const auto &entry) {
      using T = typename ocs_qconf_object_entry_t<decltype(entry)>::type;
      if (entry.hooks.create_template == nullptr) {
         return false;   // has_template() is asked first, so this is unreachable
      }
      auto tmpl = entry.hooks.create_template(answer_list, name);
      if (tmpl == nullptr) {
         return false;
      }
      if (!object_list_) {
         // the model holds the objects untyped, because their type is the read's
         object_list_ = ocs::tom::RawListPtr(ocs::tom::ListPtr<T>::create(""));
      }
      // object_list_ was fetched or created with the descriptor of the read's object type
      ocs::tom::List<T>::from_typed(object_list_.get().raw()).push_back(std::move(tmpl));
      return true;
   });
   DRETURN(appended);
}

/** @brief Whether the read's object type is fixed up before it is rendered as JSON
 *
 * See ocs_qconf_hooks::show_prepare.
 *
 * @return true when the type has such a fixup
 */
bool
ocs::QConfModelBase::has_show_prepare() const {
   DENTER(TOP_LAYER);
   const bool has = ocs_with_qconf_object(object_, [](const auto &entry) {
      return entry.hooks.show_prepare != nullptr;
   });
   DRETURN(has);
}

/** @brief Fix up the first fetched object before it is rendered as JSON (CS-2313a)
 *
 * Runs the type's ocs_qconf_hooks::show_prepare with the complex entries,
 * which the caller has fetched. Only the first object, because that is what a
 * single-object read renders.
 *
 * @return none
 */
void
ocs::QConfModelBase::show_prepare() {
   DENTER(TOP_LAYER);
   ocs_with_qconf_object(object_, [this](const auto &entry) {
      using T = typename ocs_qconf_object_entry_t<decltype(entry)>::type;
      if (entry.hooks.show_prepare != nullptr) {
         // object_list_ was fetched with the descriptor of the read's object type
         entry.hooks.show_prepare(ocs::tom::List<T>::from_typed(object_list_.get().raw()).front(), *centry_list_);
      }
   });
   DRETURN_VOID;
}

/**
 * @brief How many objects the read holds
 *
 * The list is of the read's object type, or of the member type once a member list read has replaced the owner by
 * its members.
 *
 * @return the number of objects, 0 for no list
 */
std::size_t
ocs::QConfModelBase::object_count() const {
   DENTER(TOP_LAYER);
   const std::size_t count = ocs_with_qconf_object(object_, [this](const auto &entry) -> std::size_t {
      using T = typename ocs_qconf_object_entry_t<decltype(entry)>::type;
      if constexpr (ocs_qconf_member_of<T>::has_member) {
         if (kind_ == QConfReadKind::MEMBER_LIST) {
            using M = typename ocs_qconf_member_of<T>::type;
            return ocs::tom::ConstList<M>::from_typed(object_list_.get().raw()).size();
         }
      }
      // the list was fetched or created with the descriptor of the read's object type
      return ocs::tom::ConstList<T>::from_typed(object_list_.get().raw()).size();
   });
   DRETURN(count);
}

/**
 * @brief Sort a name list by its names, ascending
 *
 * The list is of the read's object type and sorted by its key, or of the member type once a member list read has
 * replaced the owner by its members, and sorted by the member's name.
 */
void
ocs::QConfModelBase::sort_names() {
   DENTER(TOP_LAYER);
   ocs_with_qconf_object(object_, [this](const auto &entry) {
      using E = ocs_qconf_object_entry_t<decltype(entry)>;
      using T = typename E::type;
      if constexpr (ocs_qconf_member_of<T>::has_member) {
         if (kind_ == QConfReadKind::MEMBER_LIST) {
            using Member = ocs_qconf_member_of<T>;
            const auto members = ocs::tom::List<typename Member::type>::from_typed(object_list_.get().raw());
            members.template sort<ocs::tom::asc<Member::key>>();
            return;
         }
      }
      if constexpr (E::has_key) {
         // the list was fetched with the descriptor of the read's object type
         ocs::tom::List<T>::from_typed(object_list_.get().raw()).template sort<ocs::tom::asc<E::key>>();
      }
   });
   DRETURN_VOID;
}

/**
 * @brief Give the read an empty list of its object type, where it holds none
 *
 * object_list_ stays untyped, its type is the read's: the typed list is handed to the raw owner.
 */
void
ocs::QConfModelBase::create_empty_object_list() {
   DENTER(TOP_LAYER);
   object_list_ = ocs_with_qconf_object(object_, [](const auto &entry) {
      using T = typename ocs_qconf_object_entry_t<decltype(entry)>::type;
      return ocs::tom::RawListPtr(ocs::tom::ListPtr<T>::create(""));
   });
   DRETURN_VOID;
}

/**
 * @brief Fetch every object of one type, for a view that needs the whole list
 *
 * The bespoke views are not "one object by name": the host group views resolve
 * references through the graph, and `-sc` aligns its columns across all complex
 * entries before it renders the first one. Both want the list, so both take this
 * snapshot.
 *
 * The kind is set to NAME_LIST because that is what was fetched. It does not say
 * how it is rendered - the sub-procedure's own controller decides that, which is
 * the whole point of having one.
 *
 * @param answer_list for error reporting
 * @param object      the object type
 * @return true when the list was fetched
 */
bool
ocs::QConfModelBase::make_list_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfObj object) {
   DENTER(TOP_LAYER);

   object_ = object;
   kind_ = QConfReadKind::NAME_LIST;
   desc_ = &qconf_desc(object_);
   key_nm_ = desc_->name_nm;

   const bool ok = ocs_with_qconf_object(object_, [this, answer_list](const auto &entry) {
      using T = typename ocs_qconf_object_entry_t<decltype(entry)>::type;
      return fetch(answer_list, desc_->target, ocs::tom::Where<T>(), ocs::tom::what_all<T>());
   });

   /* An empty result has to be an empty list, not no list at all. lSelect() hands
    * back nullptr when nothing matched, while the same read over GDI produces an
    * empty list - and the flatfile writer tells the two apart: it writes the table
    * header for an empty list and nothing at all for nullptr. `qconf -scatl` on a
    * cluster without categories printed that header before the read moved, so the
    * two execution contexts disagreed until this line (CS-2819). */
   if (ok && !object_list_) {
      create_empty_object_list();
   }

   DRETURN(ok);
}

/**
 * @brief Fetch the whole host group list for one of the bespoke views (CS-2816)
 *
 * `-shgrp_tree`, `-shgrp_resolved` and `-shgrp_why` resolve references through
 * the host group graph, so they need every group even when the switch names one.
 * `-shgrp` could be served with a single object, and the hand written code did
 * exactly that - but taking the same snapshot for all four keeps one fetch
 * instead of two, and inside qmaster it is an lSelect() over the master list
 * either way. Host groups are a handful; the client's extra bytes are cheaper
 * than a second code path.
 *
 * The group the caller asked about is kept in requested_name_; whether it exists
 * is the view's business, because the four switches word that differently.
 *
 * @param answer_list for error reporting
 * @param parameter   the invocation, whose operation carries the name
 * @return true when the list was fetched
 */
bool
ocs::QConfModelBase::make_hgroup_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfParameter &parameter) {
   DENTER(TOP_LAYER);

   requested_name_ = parameter.get_operation().arg(0);
   if (!make_list_snapshot(answer_list, QConfObj::HGRP)) {
      DRETURN(false);
   }

   /* The controller is handed no answer list, so a missing group is reported
    * here - the same place the table-driven read reports read.not_found_msg. */
   const auto hgroup = (requested_name_ != nullptr)
                       ? ocs::tom::ConstList<ocs::tom::HGRP>(object_list_.get().raw())
                            .find_first<HGRP_name>(ocs::tom::Host(requested_name_))
                       : ocs::tom::ConstElement<ocs::tom::HGRP>();
   if (requested_name_ != nullptr && hgroup == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                              MSG_HGROUP_NOTEXIST_S, requested_name_);
      DRETURN(false);
   }

   if (parameter.get_sub_procedure_name() == QConfParameter::HGROUP_WHY) {
      /* The host is resolved the way every other host argument of this client is,
       * so that a short name and the name the group stores compare equal. A name
       * that does not resolve is not an error: the question is answerable for it,
       * and the answer is that it is not a member.
       *
       * The resolution now happens wherever the procedure runs. In qmaster that
       * is the daemon's resolver, which is the authority for host names in this
       * product - but it is a change, and the -ectx comparison of a short name
       * is what shows whether the two agree. */
      auto probe = ocs::tom::ElementPtr<ocs::tom::HR>::create();
      probe->set<HR_name>(ocs::tom::Host(parameter.get_operation().arg(1)));
      ocs_resolve_host<HR_name>(*probe);

      // "no group to report" and "no matcher" are emptiness
      hgroup_why_.found_in.clear();
      hgroup_why_.matcher.clear();
      hgroup_why_.route = ocs_hgroup_why(hgroup, probe->get<HR_name>(),
                                         ocs::tom::ConstList<ocs::tom::HGRP>(object_list_.get().raw()),
                                         hgroup_why_.found_in, hgroup_why_.matcher);
      hgroup_why_.host = static_cast<const char *>(probe->get<HR_name>());
      probe.reset();

      if (hgroup_why_.route == Matcher::Route::NOT_A_MEMBER) {
         /* A host that is no member has always set the exit status while the
          * message went to stdout, not stderr. show_answer() returns non-zero
          * for any status other than STATUS_OK and prints the last element only
          * when its quality is not ANSWER_QUALITY_END - so an END-quality answer
          * carries the exit status across the procedure boundary and prints
          * nothing, which is exactly the old behaviour. */
         answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_END, "%s", "");
      }
   }

   DRETURN(true);
}

/** @brief Resolve the types of a cluster queue's complex overrides for JSON
 *
 * `complex_values`, `load_thresholds` and `suspend_thresholds` may be overridden
 * per host or host group. Each override's value is a `CE` list, and
 * resolving its types from the complex entries lets the JSON writer emit typed
 * numbers - `np_load_avg` as a double rather than as a string.
 *
 * The complex entries are passed in. In the client this function fetched them
 * itself, once per object shown, which CS-2799 had already taken out of the
 * other consumer of them; inside qmaster there is nothing to fetch.
 *
 * Mutates only the copy about to be written.
 *
 * @param cqueue      the queue about to be shown, may be an empty handle
 * @param centry_list the complex entries, may be an empty handle
 * @return none
 */
static void
cqueue_json_type_complex_overrides(const ocs::tom::Element<ocs::tom::CQ> cqueue,
                                   const ocs::tom::ConstList<ocs::tom::CE> centry_list) {
   DENTER(TOP_LAYER);

   if (cqueue == nullptr || centry_list == nullptr) {
      DRETURN_VOID;
   }
   for (const auto override_list : {cqueue.get<CQ_consumable_config_list>(),
                                    cqueue.get<CQ_load_thresholds>(),
                                    cqueue.get<CQ_suspend_thresholds>()}) {
      for (const auto entry : override_list) {
         const auto ce_list = entry.get<ACELIST_value>();
         if (!ce_list.empty()) {
            ocs::tom::ListPtr<ocs::tom::AN> fill_alp;
            centry_list_fill_request(ce_list, &fill_alp, centry_list, true, true, true);
            fill_alp.reset();
         }
      }
   }

   DRETURN_VOID;
}

/** @brief The rendered value of a list attribute, or `NONE` when it is empty
 *
 * Every list valued attribute of `-sobjl` is matched against its rendered form,
 * and an empty list renders as the literal `NONE` rather than as nothing - which
 * is why `-sobjl exechost user_lists '*'` answers for every host although none of
 * them has a user list.
 *
 * @param value the text the caller filled; set to `NONE` when nothing was written
 * @param written whether the caller wrote anything into @p value, also an empty text: a list holding one empty
 *                name gives "" and not `NONE`
 * @return its contents, owned by @p value
 */
static const char *
sobjl_value_or_none(std::string &value, const bool written) {
   if (!written) {
      value = NONE_STR;
   }
   return value.c_str();
}

/** @brief Name the execution hosts `-sobjl exechost` matched (CS-2819)
 *
 * Seven attributes, in a fixed order, and a host is named at most once: the first
 * attribute whose name matches the pattern and whose value matches decides, and
 * the remaining ones are not looked at. An attribute outside this set matches
 * nothing at all, which is why `-sobjl exechost projects '*'` answers nothing
 * although `qconf -se` prints a projects line - the set is the switch's own, not
 * the object's.
 *
 * @param answer_list used to return error messages
 * @param attr the attribute name pattern
 * @param val the value pattern
 * @return true on success; false with @p answer_list filled when the hosts could not be read
 */
bool
ocs::QConfModelBase::collect_exechost_matches(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *attr,
                                              const char *val) {
   DENTER(TOP_LAYER);

   object_ = QConfObj::EH;
   desc_ = &qconf_desc(object_);
   key_nm_ = desc_->name_nm;
   kind_ = QConfReadKind::NAME_LIST;

   const bool ok = fetch(answer_list, desc_->target, ocs::tom::Where<ocs::tom::EH>(),
                         ocs::tom::what_all<ocs::tom::EH>());
   if (!ok) {
      DRETURN(false);
   }

   for (const auto elem : ocs::tom::ConstList<ocs::tom::EH>(object_list_.get().raw())) {
      const char *hostname = elem.get<EH_name>();
      bool already_handled = false;

      if (fnmatch(attr, SGE_ATTR_HOSTNAME, 0) == 0 && fnmatch(val, hostname, 0) == 0) {
         filtered_names_.emplace_back(hostname);
         already_handled = true;
      }

      if (!already_handled && fnmatch(attr, SGE_ATTR_LOAD_SCALING, 0) == 0) {
         std::string value;
         auto written = false;
         for (const auto ep : elem.get<EH_scaling_list>()) {
            written = true;
            ocs::uti::sprintf_append(value, "%s=%.10g", ep.get<HS_name>(), ep.get<HS_value>());
            if (ep.next() != nullptr) {
               value.push_back(',');
            }
         }
         if (fnmatch(val, sobjl_value_or_none(value, written), 0) == 0) {
            filtered_names_.emplace_back(hostname);
            already_handled = true;
         }
      }

      if (!already_handled && fnmatch(attr, SGE_ATTR_COMPLEX_VALUES, 0) == 0) {
         std::string value;
         auto written = false;
         for (const auto ep : elem.get<EH_consumable_config_list>()) {
            written = true;
            ocs::uti::sprintf_append(value, "%s=", ep.get<CE_name>());
            if (const char *stringval = ep.get<CE_stringval>(); stringval != nullptr) {
               value.append(stringval);
            } else {
               /* the hand written switch read this double field with lGetString
                * and printed it as %f, which is a type error and undefined
                * behaviour; the branch is only reached when a complex value has
                * no string form, which is why it survived (CS-2819) */
               ocs::uti::sprintf_append(value, "%f", ep.get<CE_doubleval>());
            }
            if (ep.next() != nullptr) {
               value.push_back(',');
            }
         }
         if (fnmatch(val, sobjl_value_or_none(value, written), 0) == 0) {
            filtered_names_.emplace_back(hostname);
            already_handled = true;
         }
      }

      if (!already_handled && fnmatch(attr, SGE_ATTR_LOAD_VALUES, 0) == 0) {
         std::string value;
         auto written = false;
         for (const auto ep : elem.get<EH_load_list>()) {
            written = true;
            ocs::uti::sprintf_append(value, "%s=%s", ep.get<HL_name>(), ep.get<HL_value>());
            if (ep.next() != nullptr) {
               value.push_back(',');
            }
         }
         if (fnmatch(val, sobjl_value_or_none(value, written), 0) == 0) {
            filtered_names_.emplace_back(hostname);
            already_handled = true;
         }
      }

      if (!already_handled && fnmatch(attr, SGE_ATTR_PROCESSORS, 0) == 0) {
         std::string value;
         ocs::uti::append_number(value, static_cast<int>(elem.get<EH_processors>()));
         if (fnmatch(val, value.c_str(), 0) == 0) {
            filtered_names_.emplace_back(hostname);
            already_handled = true;
         }
      }

      for (const auto &[attr_name, user_lists] : {std::pair{SGE_ATTR_USER_LISTS, elem.get<EH_acl>()},
                                                  std::pair{SGE_ATTR_XUSER_LISTS, elem.get<EH_xacl>()}}) {
         if (already_handled || fnmatch(attr, attr_name, 0) != 0) {
            continue;
         }
         std::string value;
         auto written = false;
         for (const auto ep : user_lists) {
            // a missing name adds nothing
            if (const char *list_name = ep.get<US_name>(); list_name != nullptr) {
               value.append(list_name);
               written = true;
            }
            if (ep.next() != nullptr) {
               value.push_back(' ');
               written = true;
            }
         }
         if (fnmatch(val, sobjl_value_or_none(value, written), 0) == 0) {
            filtered_names_.emplace_back(hostname);
            already_handled = true;
         }
      }
   }

   DRETURN(true);
}

/**
 * @brief Match the entries of one attribute list of a cluster queue for `-sobjl queue*` (CS-2819)
 *
 * Each entry's value is appended to one text for the whole attribute and the text is matched after each entry,
 * see collect_cqueue_matches() for why (CS-2832). The value is rendered as the plain value the default entry of
 * an attribute renders as, without the `[<host>=...]` brackets.
 *
 * @tparam A the attribute type of the list
 * @param attribute_list the attribute list, may be an empty handle
 * @param val the value pattern
 * @param cqueue_name the cluster queue's name
 * @param handle_cqueue name the queue for a match of its default entry
 * @param handle_domain name `queue@@group` for a match of a host group entry
 * @param handle_qinstance name `queue@host` for a match of a host entry
 * @param[out] filtered_names receives the name of the match, if its kind was asked for
 * @return true if an entry matched, whether or not its kind was asked for
 */
template <OcsHostAttr A>
static bool
sobjl_match_cqueue_attr(const ocs::tom::ConstList<A> attribute_list, const char *val, const char *cqueue_name,
                        const bool handle_cqueue, const bool handle_domain, const bool handle_qinstance,
                        std::vector<std::string> &filtered_names) {
   DENTER(TOP_LAYER);

   bool matched = false;
   /* one string for the whole attribute, not one per entry - the
    * accumulation this produces is the behaviour of CS-2832 */
   std::string value;

   for (const auto attribute : attribute_list) {
      const char *host_hgroup = attribute.template get<ocs_attr_traits<A>::href>();
      const bool is_cqueue = strcmp(host_hgroup, HOSTREF_DEFAULT) == 0;
      const bool is_domain = !is_cqueue && ocs::is_hgroup_name(host_hgroup);
      const bool is_qinstance = !is_domain && !is_cqueue;

      /* the value alone, as a default entry renders */
      ocs_object_append_field<ocs_attr_traits<A>::value>(value, attribute);

      if (fnmatch(val, value.c_str(), 0) == 0) {
         if (handle_cqueue && is_cqueue) {
            filtered_names.emplace_back(cqueue_name);
         } else if ((handle_domain && is_domain) || (handle_qinstance && is_qinstance)) {
            filtered_names.emplace_back(std::string{cqueue_name} + "@" + host_hgroup);
         }
         /* set even when nothing was written, see collect_cqueue_matches() */
         matched = true;
         break;
      }
   }
   DRETURN(matched);
}

/** @brief Name the queues, domains or instances `-sobjl queue*` matched (CS-2819)
 *
 * The three queue specifications share one pass over the cluster queues and differ
 * only in which of the three kinds of an attribute entry is named: the queue wide
 * value (`queue`), a value overridden for a host group (`queue_domain`) or one
 * overridden for a single host (`queue_instance`).
 *
 * Two details of the hand written switch are kept deliberately, see CS-2832:
 * an entry that matches ends the queue even when its kind is not the requested
 * one - so `-sobjl queue_instance slots '*'` answers nothing, the queue wide
 * value having matched first - and the rendered value accumulates over the
 * entries instead of being rebuilt per entry, so the second entry of a queue is
 * matched against the concatenation of both.
 *
 * @param answer_list used to return error messages
 * @param spec `queue`, `queue_domain` or `queue_instance`
 * @param attr the attribute name pattern
 * @param val the value pattern
 * @return true on success; false with @p answer_list filled when the queues could not be read
 */
bool
ocs::QConfModelBase::collect_cqueue_matches(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *spec,
                                            const char *attr, const char *val) {
   DENTER(TOP_LAYER);

   const bool handle_cqueue = strcmp(spec, "queue") == 0;
   const bool handle_domain = strcmp(spec, "queue_domain") == 0;
   const bool handle_qinstance = strcmp(spec, "queue_instance") == 0;

   object_ = QConfObj::CQ;
   desc_ = &qconf_desc(object_);
   key_nm_ = desc_->name_nm;
   kind_ = QConfReadKind::NAME_LIST;

   if (!fetch_hgroups(answer_list)) {
      DRETURN(false);
   }

   const bool ok = fetch(answer_list, desc_->target, ocs::tom::Where<ocs::tom::CQ>(),
                         ocs::tom::what_all<ocs::tom::CQ>());
   if (!ok) {
      DRETURN(false);
   }

   /* CS-2677: the host list lives in the queue's own "@@<queue>" group since then,
    * so it has to be joined back on before "hostlist" can be matched against what
    * qconf -sq would print */
   cqueue_list_fill_hostlist(ocs::tom::List<ocs::tom::CQ>(object_list_.get().raw()), *hgroup_list_);

   for (const auto cqueue : ocs::tom::ConstList<ocs::tom::CQ>(object_list_.get().raw())) {
      const char *cqueue_name = cqueue.get<CQ_name>();
      bool already_handled = false;

      if (fnmatch(attr, SGE_ATTR_QNAME, 0) == 0 && handle_cqueue &&
          fnmatch(val, cqueue_name, 0) == 0) {
         filtered_names_.emplace_back(cqueue_name);
         already_handled = true;
      }

      if (!already_handled && fnmatch(attr, SGE_ATTR_HOST_LIST, 0) == 0) {
         std::string value;
         if (const auto hostref_list = cqueue.get<CQ_hostlist>(); hostref_list != nullptr) {
            // a list without entries gives the empty text, which used to reach fnmatch() as nullptr
            ocs_href_list_append(value, hostref_list);
         } else {
            value = NONE_STR;
         }
         if (handle_cqueue && fnmatch(val, value.c_str(), 0) == 0) {
            filtered_names_.emplace_back(cqueue_name);
            already_handled = true;
         }
      }

      if (!already_handled) {
         ocs_for_each_cqueue_attr_while([&](const auto &entry) {
            if (fnmatch(attr, entry.name, 0) == 0) {
               already_handled = sobjl_match_cqueue_attr(
                  cqueue.get<ocs_cqueue_attr_t<decltype(entry)>::cqueue_field>(), val, cqueue_name,
                  handle_cqueue, handle_domain, handle_qinstance, filtered_names_);
            }
            return !already_handled;
         });
      }
   }

   DRETURN(true);
}

/** @brief Answer `qconf -sobjl <spec> <attr_pattern> <value_pattern>` (CS-2819)
 *
 * The switch names every object of one kind that has an attribute whose *name*
 * matches the first pattern and whose *value* matches the second. Four kinds,
 * and the last two are about overrides rather than about the object itself:
 *
 * - `queue`          the cluster queues, matched against their own values
 * - `exechost`       the execution hosts, including `global` and `template`
 * - `queue_instance` a queue whose attribute is overridden for a host
 * - `queue_domain`   a queue whose attribute is overridden for a host group
 *
 * What comes back are names, not objects, which is why the result is a vector of
 * strings rather than a list: a queue instance is named `queue@host` and a
 * domain `queue@@group`, neither of which is the name of anything the daemon
 * holds.
 *
 * @param answer_list used to return error messages
 * @param parameter the operation, whose three arguments are spec, attribute and value
 * @return true unless the objects could not be read or the specification is unknown
 */
bool
ocs::QConfModelBase::make_sobjl_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfParameter &parameter) {
   DENTER(TOP_LAYER);

   const char *spec = parameter.get_operation().arg(0);
   const char *attr = parameter.get_operation().arg(1);
   const char *val = parameter.get_operation().arg(2);
   if (spec == nullptr || attr == nullptr || val == nullptr) {
      /* unreachable from qconf, whose option table demands exactly three
       * arguments - a guard against a procedure call built elsewhere */
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              "%s", MSG_PARSE_NOOPTIONARGUMENT);
      DRETURN(false);
   }

   if (strcmp(spec, "exechost") == 0) {
      DRETURN(collect_exechost_matches(answer_list, attr, val));
   }
   if (strcmp(spec, "queue") == 0 || strcmp(spec, "queue_domain") == 0 ||
       strcmp(spec, "queue_instance") == 0) {
      DRETURN(collect_cqueue_matches(answer_list, spec, attr, val));
   }

   /* An unknown specification is not an error: none of the four handlers matches,
    * so the hand written switch wrote nothing and exited zero, and so does this.
    * The same goes for an unknown attribute and for a value matching nothing -
    * every answer of this switch that finds nothing is simply empty. */
   DRETURN(true);
}

/** @brief Fetch the qmaster thread pools for `qconf -stl` (CS-2820)
 *
 * The only read of this model whose data is not a configuration object: the
 * pools are the running daemon's own state. Both contexts therefore go through
 * fetch_thread_pools() rather than through fetch(), which reads the data store.
 *
 * An empty answer is left as an empty list and not reported: the hand written
 * switch printed nothing at all in that case, header included, and said nothing
 * about it.
 *
 * @param answer_list used to return error messages
 * @return true on success
 */
bool
ocs::QConfModelBase::make_threadpool_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   /* there is no descriptor row for the thread pools, and nothing downstream
    * consults these on a sub-procedure path - they are set so that no field is
    * left over from a previous call, the way make_eventclient_snapshot() does */
   object_ = QConfObj::EV;
   kind_ = QConfReadKind::NAME_LIST;
   desc_ = &qconf_desc(object_);
   key_nm_ = desc_->name_nm;

   if (!fetch_thread_pools(answer_list)) {
      DRETURN(false);
   }
   if (!object_list_) {
      object_list_ = ocs::tom::RawListPtr(ocs::tom::ListPtr<ocs::tom::ST>::create(""));
   }

   DRETURN(true);
}

/** @brief Fetch the share tree, and check the node paths that were asked for (CS-2820)
 *
 * Serves `-sst`, `-bonsai`, `-sstnode` and `-rsstnode`. The tree is a singleton,
 * so the whole object is read and the root is its first element.
 *
 * For the two node path switches the comma separated argument is split here and
 * every path is checked against the tree, because a path that names no node has
 * to be reported and the view is handed no answer list. The report is an ERROR
 * answer and the function still returns **true**: the paths that do exist have
 * to be rendered all the same, which is what the hand written switch did. Only a
 * read that failed outright returns false.
 *
 * A cluster without a share tree keeps its old answer: the "no share tree"
 * message and nothing else.
 *
 * @param answer_list used to return error messages
 * @param parameter the invocation, consulted for the node paths
 * @return true unless the share tree could not be read
 */
bool
ocs::QConfModelBase::make_sharetree_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfParameter &parameter) {
   DENTER(TOP_LAYER);

   object_ = QConfObj::STN;
   /* not consulted on a sub-procedure path, set for the reason given in
    * make_eventclient_snapshot() */
   kind_ = QConfReadKind::SINGLE_OBJECT;
   desc_ = &qconf_desc(object_);
   key_nm_ = desc_->name_nm;

   const bool ok = fetch(answer_list, desc_->target, ocs::tom::Where<ocs::tom::STN>(),
                         ocs::tom::what_all<ocs::tom::STN>());
   if (!ok) {
      DRETURN(false);
   }

   // the read fetched the share tree, so the list is of nodes; the checked handle says so
   const auto root = ocs::tom::List<ocs::tom::STN>(object_list_.get().raw()).front();
   if (root == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                              "%s", MSG_TREE_NOSHARETREE);
      DRETURN(false);
   }

   if (parameter.get_sub_procedure_name() != QConfParameter::SHARETREE_NODES) {
      DRETURN(true);
   }

   const char *paths = parameter.get_operation().arg(0);
   if (paths == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                              "%s", MSG_PARSE_NOOPTIONARGUMENT);
      DRETURN(false);
   }

   /* the same split the hand written switch used, so an empty element between two
    * commas is skipped rather than reported as a missing node */
   const auto path_list = ocs::tom::ListPtr<ocs::tom::STN>::from_string<STN_name>(paths, ", ");
   // one name index for all paths (CS-3517)
   ocs::ShareTreeNameIndex index(root);
   for (const auto path_elem : *path_list) {
      const char *path = path_elem.get<STN_name>();
      if (path == nullptr) {
         continue;
      }
      sharetree_paths_.emplace_back(path);

      /* the same two spellings of the root the renderer accepts */
      const bool is_root = (strcmp(path, "/") == 0) || (strcasecmp(path, "Root") == 0);
      if (!is_root) {
         ancestors_t ancestors{};
         if (search_named_node_path(root, path, &ancestors, &index) == nullptr) {
            answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                                    MSG_TREE_UNABLETOLACATEXINSHARETREE_S, path);
         }
         free_ancestors(&ancestors);
      }
   }

   DRETURN(true);
}

/** @brief Fetch the execution hosts `qconf -sep` reports on (CS-2820)
 *
 * The same reduced field set and the same filter the hand written switch used:
 * only the name, the processor count and the load values are needed, and the
 * pseudo hosts `global` and `template` are left out - they have no processors and
 * the SUM row would be wrong if they were counted.
 *
 * An empty cluster is an error rather than an empty table, because that is what
 * the switch did: it wrote the diagnostic to stderr and no table at all. Since
 * CS-3679 the error is reported and the read returns normally, the rule
 * make_eventclient_snapshot() follows (CS-2929): the plain view still writes
 * nothing for an empty list, the JSON view writes its envelope with an empty
 * array, and the exit code is the same in both.
 *
 * @param answer_list used to return error messages
 * @return true when the hosts were fetched, also when there are none (@p answer_list then
 *         carries the error); false with @p answer_list filled when nothing could be read
 */
bool
ocs::QConfModelBase::make_processor_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   object_ = QConfObj::EH;
   /* not consulted on a sub-procedure path, set for the reason given in
    * make_eventclient_snapshot() */
   kind_ = QConfReadKind::NAME_LIST;
   desc_ = &qconf_desc(object_);
   key_nm_ = desc_->name_nm;

   auto what = ocs::tom::what<EH_name, EH_processors, EH_load_list>();
   auto where = !(ocs::tom::field<EH_name>().equals_nocase(SGE_TEMPLATE_NAME) ||
                  ocs::tom::field<EH_name>().equals_nocase(SGE_GLOBAL_NAME));
   const bool ok = fetch(answer_list, desc_->target, std::move(where), std::move(what));
   if (!ok) {
      DRETURN(false);
   }

   /* an empty result has to be an empty list, not no list at all - see the note
    * in make_list_snapshot() */
   if (!object_list_) {
      object_list_ = ocs::tom::RawListPtr(ocs::tom::ListPtr<ocs::tom::EH>::create(""));
   }
   const ocs::tom::List<ocs::tom::EH> hosts(object_list_.get().raw());
   hosts.sort<ocs::tom::asc<EH_name>>();

   /* reported, not failed - see the note on the same rule in make_snapshot() */
   if (hosts.empty()) {
      answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                              "%s", MSG_QCONF_NOEXECUTIONHOSTSDEFINED);
   }

   DRETURN(true);
}

/** @brief The snapshot of `qconf -secl` (CS-2820)
 *
 * Fetches the registered event clients with the three fields the switch shows
 * and sorts them by id, which is the order the hand written switch produced.
 *
 * The reduced enumeration is deliberate and safe here, unlike the one that
 * aborted in CS-2818: the only reader of these elements is
 * QConfEventClientView, and it touches exactly these three fields. In server
 * context the read does not go through lSelect() at all - QConfModelServer
 * answers an EV read from the event master, which builds the list on demand.
 *
 * An empty list is an error - the rule every migrated read follows, and the one
 * behaviour this move changed on purpose: the hand written switch wrote the
 * message to stderr and still exited 0, so a cluster without event clients was
 * indistinguishable from a successful read. Since CS-2929 the rule no longer
 * reads the output format: the error is reported and the read returns normally,
 * so the empty output is rendered in whatever form was asked for and the exit
 * code says the same thing in both.
 *
 * @param answer_list carries the reason when the read fails
 * @return true when the clients were fetched
 */
bool
ocs::QConfModelBase::make_eventclient_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   object_ = QConfObj::EV;
   /* the kind is not consulted on a sub-procedure path - this controller renders
    * rather than QConfController - but it is set so that nothing downstream sees
    * an unset field, the way make_sick_snapshot() does */
   kind_ = QConfReadKind::NAME_LIST;
   desc_ = &qconf_desc(object_);
   key_nm_ = desc_->name_nm;

   const bool ok = fetch(answer_list, desc_->target, ocs::tom::Where<ocs::tom::EV>(),
                         ocs::tom::what<EV_id, EV_name, EV_host>());
   if (!ok) {
      DRETURN(false);
   }

   /* an empty result has to be an empty list, not no list at all - see the note
    * in make_list_snapshot() */
   if (!object_list_) {
      object_list_ = ocs::tom::RawListPtr(ocs::tom::ListPtr<ocs::tom::EV>::create(""));
   }
   const ocs::tom::List<ocs::tom::EV> clients(object_list_.get().raw());
   clients.sort<ocs::tom::asc<EV_id>>();

   /* reported, not failed - see the note on the same rule in make_snapshot() */
   if (clients.empty()) {
      answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                              "%s", MSG_QCONF_NOEVENTCLIENTSREGISTERED);
   }

   DRETURN(true);
}

/** @brief Run every detached settings checker (CS-2819, CS-3680)
 *
 * `qconf -sds` reports settings the qmaster accepts but that can never take
 * effect - most often an attribute overridden for a host or host group the queue
 * does not actually contain, so the override reads as if it applied.
 *
 * The findings are collected as records by a list of checkers, each appending to
 * the same list; the view renders them in the requested format. Only the cluster
 * queue checker exists so far; a checker for another object type is one more
 * entry in the list.
 *
 * The report is built here rather than in the view for the same reason the
 * cluster queue references are resolved here: this is where the answer list is,
 * and a report that is not empty has always set a non-zero exit status as well as
 * being printed. That status travels in an ANSWER_QUALITY_END answer, which
 * show_answer() counts without printing - the mechanism -shgrp_why introduced in
 * CS-2816. Output and a status together is exactly what this switch means, unlike
 * a reference that matched nothing, which is an error and prints nothing. The
 * status does not depend on the output format.
 *
 * @param answer_list used to return error messages
 * @return true unless an object a checker needs could not be read
 */
bool
ocs::QConfModelBase::make_sick_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   object_ = QConfObj::CQ;
   kind_ = QConfReadKind::NAME_LIST;
   desc_ = &qconf_desc(object_);
   key_nm_ = desc_->name_nm;

   using DetachedSettingsChecker = bool (QConfModelBase::*)(ocs::tom::ListPtr<ocs::tom::AN> *);
   static constexpr DetachedSettingsChecker checkers[] = {
      &QConfModelBase::append_cqueue_detached_settings,
   };

   detached_settings_.clear();
   for (const auto checker : checkers) {
      if (!(this->*checker)(answer_list)) {
         DRETURN(false);
      }
   }

   if (!detached_settings_.empty()) {
      answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_END, "%s", "");
   }

   DRETURN(true);
}

/** @brief The detached settings checker of the cluster queues (CS-3680)
 *
 * Reads the host groups and every cluster queue and appends the findings of
 * ocs_cqueue_sick_append() for each queue to the report.
 *
 * @param answer_list used to return error messages
 * @return true unless the host groups or the queues could not be read
 */
bool
ocs::QConfModelBase::append_cqueue_detached_settings(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   if (!fetch_hgroups(answer_list)) {
      DRETURN(false);
   }

   /* every attribute, for the reason spelled out in make_cqueue_snapshot(): a
    * reduced descriptor and lSelect() do not go together */
   const bool ok = fetch(answer_list, qconf_desc(QConfObj::CQ).target, ocs::tom::Where<ocs::tom::CQ>(),
                         ocs::tom::what_all<ocs::tom::CQ>());
   if (!ok) {
      DRETURN(false);
   }

   /* CS-2677: join the host lists back on, from the groups fetched above. Without
    * it every queue's host list is empty - since CS-2677 it lives in the queue's
    * own "@@<queue>" host group - and ocs_cqueue_sick_append() then reports every attribute
    * overridden for a host as unused, which is the whole of its output. */
   const auto cqueues = ocs::tom::List<ocs::tom::CQ>(object_list_.get().raw());
   cqueue_list_fill_hostlist(cqueues, *hgroup_list_);

   for (const auto cqueue : cqueues) {
      ocs_cqueue_sick_append(detached_settings_, cqueue, answer_list, *hgroup_list_);
   }

   DRETURN(true);
}

/** @brief Take the snapshot the cluster queue read needs (CS-2818)
 *
 * Three things beyond a plain list read. The queue references are parsed here
 * because the filter is built from them and because the view iterates the same
 * list afterwards. The enumeration is reduced the way the client always reduced
 * it - a pattern naming a host or a domain needs the queue instances, one naming
 * only a queue does not - so that moving the read into the daemon does not turn
 * every `qconf -sq` into a copy of every queue instance in the cluster. And the
 * host groups are fetched next to the queues, because since CS-2677 a queue's
 * host list is the member list of its own `@@<queue>` group and the queue cannot
 * be rendered without them.
 *
 * Fetching the groups first and the queues second is deliberate: in the client
 * both went into one multi request so that the two could not disagree, and the
 * order here keeps the groups the older of the two, which is the safe direction
 * - a group that has just appeared leaves a queue unresolved, a group that has
 * just gone would leave a queue pointing at nothing.
 *
 * @param answer_list used to return error messages
 * @param parameter the operation, whose arguments are the queue references
 * @return true when there is something to render - also when a reference
 *         matched nothing and is reported in @p answer_list (CS-2957); false
 *         with @p answer_list filled when nothing matched at all or a
 *         reference could not be read
 */
bool
ocs::QConfModelBase::make_cqueue_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfParameter &parameter) {
   DENTER(TOP_LAYER);

   object_ = QConfObj::CQ;
   kind_ = QConfReadKind::NAME_LIST;
   desc_ = &qconf_desc(object_);
   key_nm_ = desc_->name_nm;

   /* CS-2799 took the complex entries out of the render loop once already, for
    * ocs_qconf_json_fill_complex(). The queue rendering has a second consumer of
    * them, the typed complex overrides, which fetched them itself per object -
    * so they are fetched once here, and only for JSON, which is the only format
    * either of the two does anything for. */
   if (parameter.get_output_format() == ProcedureParameter::OutputFormat::JSON) {
      if (!fetch_centries(answer_list)) {
         DRETURN(false);
      }
   }

   /* one list for all arguments, so that a reference given twice is skipped
    * across them as lString2List() skips it within one */
   qref_pattern_list_ = ocs_qconf_arg_names<QR_name>(parameter.get_operation(), "qref_pattern_list");

   /* "-sq" without an argument prints a queue template, not every queue, so
    * there is nothing to fetch and nothing to filter. The template is built
    * here rather than in the view because it is an object, and producing the
    * objects is what this side does. An empty pattern list is what tells the
    * view which of the two it got, the same test the client made on a null
    * pattern list. */
   if (qref_pattern_list_->empty()) {
      auto created = cqueue_create(answer_list, "template");
      if (created == nullptr || !cqueue_set_template_attributes(*created, answer_list)) {
         DRETURN(false);
      }
      auto cqueue_list = ocs::tom::ListPtr<ocs::tom::CQ>::create("cqueue_list");
      const auto tmpl = cqueue_list->push_back(std::move(created));
      object_list_ = ocs::tom::RawListPtr(std::move(cqueue_list));
      cqueue_json_type_complex_overrides(tmpl, *centry_list_);

      CQueueOutput group;
      group.cqueues = ocs::tom::ListPtr<ocs::tom::CQ>::create("cqueue_list");
      group.cqueues->push_back(tmpl.clone());
      cqueue_output_.push_back(std::move(group));
      DRETURN(true);
   }

   ocs::tom::Where<ocs::tom::CQ> cqueue_where;
   for (const auto qref_pattern : *qref_pattern_list_) {
      std::string cqueue_name;
      std::string host_domain;
      bool has_hostname;
      bool has_domain;
      const char *name = qref_pattern.get<QR_name>();

      if (!ocs_cqueue_name_split(name, cqueue_name, host_domain, &has_hostname, &has_domain)) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_CQUEUE_NOQMATCHING_S, name);
         DRETURN(false);
      }
      // the fresh sge_dstring buffer stayed nullptr when the name had no cluster queue part (`@host`), or was nullptr
      if (cqueue_name.empty()) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR,
                                 MSG_CQUEUE_NAMENOTCORRECT_SS, name, name);
         DRETURN(false);
      }
      cqueue_where |= ocs::tom::field<CQ_name>().like(cqueue_name.c_str());
   }

   if (!fetch_hgroups(answer_list)) {
      DRETURN(false);
   }

   /* Every attribute, not the reduced selection the client used to ask GDI for.
    * That selection exists to keep a queue's instances off the wire, and over GDI
    * the full descriptor is rebuilt when the answer is unpacked. lSelect() has no
    * such step: it hands back elements carrying exactly the reduced descriptor,
    * and the spooling field list then asks for a field that is not in them, which
    * the list library answers by aborting the daemon ("ASTRLIST_href not found in element",
    * CS-2818). Inside qmaster the copy never leaves the process, so the selection
    * saved nothing here anyway. */
   const bool ok = fetch(answer_list, desc_->target, std::move(cqueue_where), ocs::tom::what_all<ocs::tom::CQ>());
   if (!ok) {
      DRETURN(false);
   }

   // the read fetched cluster queues, so the list is of them; the checked handle says so
   const auto cqueues = ocs::tom::List<ocs::tom::CQ>(object_list_.get().raw());

   /* CS-2677: join the host lists back on, from the groups fetched above */
   cqueue_list_fill_hostlist(cqueues, *hgroup_list_);

   /* The typed JSON values are resolved here rather than in the view, which is
    * where the descriptor table's prepare hook resolves them too, and it saves
    * the view a const_cast on the model's list. Nothing to do for plain output,
    * where centry_list_ was never fetched. */
   for (const auto cqueue : cqueues) {
      cqueue_json_type_complex_overrides(cqueue, *centry_list_);
   }

   /* Resolve each reference into the group of objects it stands for. A reference
    * matching nothing fails the whole call: the framework hands the caller either
    * a rendering or an error, never both, and reporting one reference while
    * printing the others would be the odd case rather than the clear one. This is
    * a deliberate change - the hand written code printed what the other references
    * matched and still exited non-zero. Every unmatched reference is still added
    * to the answer list, so show_answer() reports the last of them exactly as
    * before. */
   bool matched_all = true;
   for (const auto qref_pattern : *qref_pattern_list_) {
      std::string cqueue_name;
      std::string host_domain;
      bool has_hostname;
      bool has_domain;
      const char *name = qref_pattern.get<QR_name>();

      /* split again rather than remember: the filter loop above threw the parts
       * away, and splitting is pure string work on a handful of references */
      static_cast<void>(ocs_cqueue_name_split(name, cqueue_name, host_domain, &has_hostname, &has_domain));

      // the first loop refused a reference without a cluster queue part, so it is not empty here
      const auto qref_list = cqueue_list_find_all_matching_references(cqueues, nullptr, cqueue_name.c_str());

      CQueueOutput group;
      if (has_domain || has_hostname) {
         group.qinstances = ocs::tom::ListPtr<ocs::tom::QU>::create("qinstance_list");
      } else {
         group.cqueues = ocs::tom::ListPtr<ocs::tom::CQ>::create("cqueue_list");
      }

      if (has_domain) {
         ocs::tom::ListPtr<ocs::tom::HR> href_list;
         hgroup_list_find_matching_and_resolve(*hgroup_list_, nullptr,
                                               host_domain.c_str(), &href_list);
         for (const auto qref : *qref_list) {
            const auto cqueue = cqueues.find_first<CQ_name>(qref.get<QR_name>());
            if (cqueue == nullptr) {
               continue;
            }
            const auto qinstance_list = cqueue.get<CQ_qinstances>();
            for (const auto href : *href_list) {
               const auto qinstance =
                  qinstance_list.find_first<QU_qhostname>(href.get<HR_name>());
               if (qinstance != nullptr) {
                  auto qi_copy = qinstance.clone();
                  ocs_qconf_json_fill_complex<ocs::tom::QU, QU_consumable_config_list, QU_load_thresholds,
                                              QU_suspend_thresholds>(*qi_copy, *centry_list_);
                  group.qinstances->push_back(std::move(qi_copy));
               }
            }
         }
      } else if (has_hostname) {
         const char *h_pattern = host_domain.c_str();
         const bool is_expr = is_expression(h_pattern);
         for (const auto qref : *qref_list) {
            const auto cqueue = cqueues.find_first<CQ_name>(qref.get<QR_name>());
            if (cqueue == nullptr) {
               continue;
            }
            for (const auto qinstance : cqueue.get<CQ_qinstances>()) {
               /* sge_eval_expression() returns 0 on a match, as strcmp does */
               if (sge_eval_expression(CEntry::Type::HOST, h_pattern,
                                       qinstance.get<QU_qhostname>(), nullptr,
                                       true, is_expr) == 0) {
                  auto qi_copy = qinstance.clone();
                  ocs_qconf_json_fill_complex<ocs::tom::QU, QU_consumable_config_list, QU_load_thresholds,
                                              QU_suspend_thresholds>(*qi_copy, *centry_list_);
                  group.qinstances->push_back(std::move(qi_copy));
               }
            }
         }
      } else {
         for (const auto qref : *qref_list) {
            const auto cqueue = cqueues.find_first<CQ_name>(qref.get<QR_name>());
            if (cqueue != nullptr) {
               group.cqueues->push_back(cqueue.clone());
            }
         }
      }

      if (group.cqueues->empty() && group.qinstances->empty()) {
         answer_list_add_sprintf(answer_list, STATUS_ERROR1, ANSWER_QUALITY_ERROR,
                                 MSG_CQUEUE_NOQMATCHING_S, name);
         matched_all = false;
      }
      cqueue_output_.push_back(std::move(group));

   }

   /* CS-2957: a reference that matched nothing is reported, and what the others
    * matched is still shown - "-sq nosuch all.q" prints all.q and fails, as it
    * did in 9.1. The answer list carries the failure, and the client keeps the
    * text that comes with it (CS-2820). Only when nothing matched at all is
    * there nothing to render. */
   if (!matched_all) {
      bool matched_any = false;
      for (const auto &g : cqueue_output_) {
         if (!g.cqueues->empty() || !g.qinstances->empty()) {
            matched_any = true;
            break;
         }
      }
      DRETURN(matched_any);
   }
   DRETURN(true);
}

/** @brief How many arguments a read needs before any of them may be used (CS-2968)
 *
 * The arguments come from the request, so a client that is not qconf - or a
 * qconf that does not check, as the table dispatchers of CS-2952 to CS-2955 did
 * not (CS-2969) - can leave them out. An argument that is not there reads back
 * as a null pointer, and the reads below hand that on to lWhere() and its kin,
 * which took qmaster down. CS-2840 covered the empty argument; this covers the
 * missing one.
 *
 * Decided per read rather than taken from the option table, because the table
 * describes the command line: the bulk export is sent as "-S<obj>" without a
 * name, although the switch takes a path.
 *
 * @param sub_procedure the sub-procedure, empty for a table read
 * @param kind the read kind of a table read, ignored for a sub-procedure
 * @param for_export whether the read feeds an export, which may name nothing
 * @return the number of arguments the read uses unconditionally
 */
static size_t
qconf_required_args(const std::string &sub_procedure, const ocs::QConfReadKind kind, const bool for_export) {
   if (sub_procedure == ocs::QConfParameter::OBJECT_FILTER) {
      return 3;
   }
   if (sub_procedure == ocs::QConfParameter::HGROUP_WHY) {
      return 2;
   }
   if (sub_procedure == ocs::QConfParameter::HGROUP_SHOW || sub_procedure == ocs::QConfParameter::HGROUP_TREE ||
       sub_procedure == ocs::QConfParameter::HGROUP_RESOLVED ||
       sub_procedure == ocs::QConfParameter::SHARETREE_NODES) {
      return 1;
   }
   if (sub_procedure.empty() && !for_export &&
       (kind == ocs::QConfReadKind::SINGLE_OBJECT || kind == ocs::QConfReadKind::SINGLE_OBJECT_BY_ID)) {
      return 1;
   }
   return 0;
}

/** @brief Refuse a read that lacks an argument it needs (CS-2968)
 * @param answer_list receives the refusal
 * @param parameter the read
 * @param required how many arguments it needs, see qconf_required_args()
 * @return true when the read has to be refused
 */
static bool
qconf_refuse_missing_args(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const ocs::QConfParameter &parameter,
                          const size_t required) {
   const qconf_op &op = parameter.get_operation();
   for (size_t i = 0; i < required; i++) {
      if (op.arg(i) == nullptr) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, MSG_QCONF_MISSINGARGUMENT_S,
                                 op.token.c_str());
         return true;
      }
   }
   return false;
}

/**
 * @brief Fetch what the operation asked for
 *
 * An empty list is an error, and since CS-2929 that no longer depends on the
 * output format: the format decides what reaches stdout, not whether the read
 * succeeded. It is reported without failing the read, so the empty output is
 * still rendered and the answer list is what makes the caller exit non-zero.
 * The message travels back in that answer list rather than going to stderr,
 * because inside qmaster stderr is the daemon's log and not the caller's
 * terminal.
 *
 * @param answer_list for error reporting
 * @param parameter   the operation and how it renders
 * @return true when there is something to show
 */
bool
ocs::QConfModelBase::make_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfParameter &parameter) {
   DENTER(TOP_LAYER);

   if (parameter.get_output_format() == ProcedureParameter::OutputFormat::XML) {
      /* qconf has no XML output: -fmt takes plain and json. The traits struct
       * of the server dispatch still needs an XML view, so the request is
       * refused here, where there is an answer list to say it in - by the time
       * a view is chosen there is no way left to report. */
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                              "qconf has no XML output; -fmt takes plain or json");
      DRETURN(false);
   }

   /* CS-2968: a sub-procedure that reads arguments refuses a request without
    * them before it touches one */
   if (!parameter.get_sub_procedure_name().empty() &&
       qconf_refuse_missing_args(answer_list, parameter,
                                 qconf_required_args(parameter.get_sub_procedure_name(), QConfReadKind::NAME_LIST,
                                                     parameter.get_for_export()))) {
      DRETURN(false);
   }

   /* CS-2816: a sub-procedure renders a shape the descriptor table cannot
    * express, so it brings its own snapshot. The empty sub-procedure name is the
    * table-driven read of groups A and B and falls through. */
   if (QConfParameter::is_hgroup_sub_procedure(parameter.get_sub_procedure_name())) {
      DRETURN(make_hgroup_snapshot(answer_list, parameter));
   }
   if (parameter.get_sub_procedure_name() == QConfParameter::CENTRY_LIST) {
      DRETURN(make_list_snapshot(answer_list, QConfObj::CE));
   }
   if (parameter.get_sub_procedure_name() == QConfParameter::CATEGORY_LIST) {
      DRETURN(make_list_snapshot(answer_list, QConfObj::CAT));
   }
   if (parameter.get_sub_procedure_name() == QConfParameter::QUEUE_SICK) {
      DRETURN(make_sick_snapshot(answer_list));
   }
   if (parameter.get_sub_procedure_name() == QConfParameter::THREAD_POOL_LIST) {
      DRETURN(make_threadpool_snapshot(answer_list));
   }
   if (parameter.get_sub_procedure_name() == QConfParameter::SHARETREE_TREE ||
       parameter.get_sub_procedure_name() == QConfParameter::SHARETREE_NODES) {
      DRETURN(make_sharetree_snapshot(answer_list, parameter));
   }
   if (parameter.get_sub_procedure_name() == QConfParameter::PROCESSOR_LIST) {
      DRETURN(make_processor_snapshot(answer_list));
   }
   if (parameter.get_sub_procedure_name() == QConfParameter::EVENT_CLIENT_LIST) {
      DRETURN(make_eventclient_snapshot(answer_list));
   }
   if (parameter.get_sub_procedure_name() == QConfParameter::OBJECT_FILTER) {
      DRETURN(make_sobjl_snapshot(answer_list, parameter));
   }
   if (parameter.get_sub_procedure_name() == QConfParameter::CQUEUE_SHOW) {
      DRETURN(make_cqueue_snapshot(answer_list, parameter));
   }

   const qconf_read_entry *entry = resolve(parameter.get_operation().token.c_str());
   if (entry == nullptr) {
      answer_list_add_sprintf(answer_list, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR,
                              MSG_ANSWER_INVALIDOPTIONARGX_S,
                              parameter.get_operation().token.c_str());
      DRETURN(false);
   }

   object_ = entry->object;
   kind_ = entry->kind;
   desc_ = &qconf_desc(entry->object);
   key_nm_ = desc_->name_nm;

   /* CS-2968: a read of one named object refuses a request that names none */
   if (qconf_refuse_missing_args(answer_list, parameter,
                                 qconf_required_args("", kind_, parameter.get_for_export()))) {
      DRETURN(false);
   }

   /* CS-2677 and CS-2823: a cluster queue read in full needs the host groups,
    * because its host list is the member list of "@@<queue>" and the stored
    * object carries none. Without the join the editor of "-mq" would show an
    * empty host list, and saving that text would empty the real one - the read
    * of a round trip has to render what the write will parse. The name list of
    * "-sql" fetches names only and needs nothing.
    *
    * CS-2906: every read that renders the object, which is the export as well.
    * "qconf -Sq" wrote "hostlist NONE" for every queue and re-applying such a
    * file emptied the host list of all of them, reported success and exited 0 -
    * in the very path a backup takes. Asking for the kind that needs no join
    * rather than listing the two that do is what keeps the next cluster queue
    * read from losing it again in silence. */
   const bool cqueue_in_full = (object_ == QConfObj::CQ && kind_ != QConfReadKind::NAME_LIST);
   if (cqueue_in_full && !fetch_hgroups(answer_list)) {
      DRETURN(false);
   }

   bool bulk_export = false;   /* no name given and the read feeds an export */
   // dispatched once on the read's object type: the condition and the selection are built for it
   const bool ok = ocs_with_qconf_object(object_, [this, answer_list, &parameter, &bulk_export](const auto &entry) {
      using E = ocs_qconf_object_entry_t<decltype(entry)>;
      using T = typename E::type;
      ocs::tom::What<T> what;
      ocs::tom::Where<T> where;
      if (kind_ == QConfReadKind::NAME_LIST) {
         what = ocs_qconf_name_what<E>();
         where = ocs_qconf_name_where<E>();
      } else if (kind_ == QConfReadKind::SINGLE_OBJECT_BY_ID) {
         what = ocs::tom::what_all<T>();
         /* The argument is whatever the user typed, and a value that is not a number becomes 0, which
          * matches no category and is reported as "does not exist" - the wording the hand written
          * switch produced for a bad id too.
          * strict (CS-3464): "12x" and a number beyond 32 bit are no number either, strtoull() made the
          * first 12 and cut the second ("4294967308" to 12). */
         const char *arg = parameter.get_operation().arg(0);
         uint32_t id = 0;
         requested_id_ = (arg != nullptr && ocs::uti::parse_number(arg, id)) ? id : 0;
         // nested: FieldTraits of NoName (an entry without a key) must not be instantiated
         if constexpr (E::has_key) {
            if constexpr (ocs::tom::FieldTraits<E::key>::type == ocs::tom::FieldType::Uint32) {
               where = ocs::tom::field<E::key>() == requested_id_;
            }
         }
      } else if (kind_ == QConfReadKind::OBJECT_LIST) {
         /* The names may be one comma separated argument, several arguments, or
          * none at all - and none means every object of the type. */
         what = ocs::tom::what_all<T>();
         where = ocs_qconf_names_where<E>(parameter.get_operation());
         /* CS-2826: an export over everything leaves out what a restore cannot
          * create, see drop_from_export() - which runs below, once the objects are
          * there, because a predicate cannot be asked inside a condition.
          *
          * Only where no name was given: the user asking for one of those by name
          * gets it, because a name is an instruction and not a sweep. That is also
          * the boundary the refusal of a reduced export needs - a single export is
          * a choice, a bulk export is a backup. */
         bulk_export = (!where && parameter.get_for_export());
      } else if (kind_ == QConfReadKind::MEMBER_LIST) {
         /* One named object and its sublist. The name comes from the descriptor,
          * not from the command line - the switch itself says which reserved
          * object is meant, and the user cannot name another one. */
         if constexpr (ocs_qconf_member_of<T>::has_member && E::has_key) {
            what = ocs::tom::what<E::key, ocs_qconf_member_of<T>::list>();
         } else {
            // no row reads the members of a type without reserved objects
            what = ocs::tom::what_all<T>();
         }
         where = ocs_qconf_object_where<E>(desc_->read.member.owner);
      } else {
         what = ocs::tom::what_all<T>();
         where = ocs_qconf_object_where<E>(parameter.get_operation().arg(0));
      }
      return fetch(answer_list, desc_->target, std::move(where), std::move(what));
   });
   if (!ok) {
      DRETURN(false);
   }

   if (bulk_export) {
      drop_from_export(object_list_.get(), object_);
   }

   if (cqueue_in_full) {
      /* the join itself, see above. A name that matched nothing leaves an empty
       * list here and the template path below builds the object - which owns no
       * group yet, so there is nothing to join on either way. */
      cqueue_list_fill_hostlist(ocs::tom::List<ocs::tom::CQ>(object_list_.get().raw()), *hgroup_list_);
   }

   if (kind_ == QConfReadKind::MEMBER_LIST) {
      /* Replace the fetched owner by its members, so that everything below -
       * the sort, the empty check, the views - works on a name list and knows
       * nothing about where the names came from.
       *
       * The sublist is copied before the owner is freed, and an absent owner
       * becomes an empty list rather than a null one: the reserved groups are
       * seeded at every qmaster startup and cannot be deleted, so not finding
       * one means an empty membership, which then takes the normal empty path.
       */
      ocs_with_qconf_object(object_, [this](const auto &entry) {
         using T = typename ocs_qconf_object_entry_t<decltype(entry)>::type;
         if constexpr (ocs_qconf_member_of<T>::has_member) {
            using Member = ocs_qconf_member_of<T>;
            using M = typename Member::type;
            // the owner was fetched with the descriptor of the read's object type
            auto fetched = ocs::tom::ListPtr<T>::from_typed(object_list_.release());
            const auto owner = fetched->front();
            auto members = owner ? owner.template get<Member::list>().clone("") : ocs::tom::ListPtr<M>();
            fetched.reset();
            if (!members) {
               members = ocs::tom::ListPtr<M>::create("");
            }
            // object_list_ stays untyped, its type is the read's: from here on the member type
            object_list_ = ocs::tom::RawListPtr(std::move(members));
            key_nm_ = static_cast<int>(Member::key);
         }
      });
   }

   if (kind_ == QConfReadKind::NAME_LIST || kind_ == QConfReadKind::MEMBER_LIST) {
      sort_names();

      /* An empty list is an error, whatever the output format. The hand written
       * engine made that an error for plain output only, so "-s<obj>l" exited 1
       * and "-s<obj>l -fmt json" exited 0 on the same cluster - one question,
       * two answers, decided by a rendering flag (CS-2929). The format decides
       * what reaches stdout and nothing else.
       *
       * Reported but *not* failed, which is the whole trick: exec_procedure()
       * skips the view when the snapshot fails, so ending the read here would
       * take the enveloped empty array away from a JSON caller and leave it
       * with no document to parse. Returning normally renders it, and the error
       * in the answer list is what the caller turns into a non-zero exit -
       * ProcedureModel::make_snapshot() keeps the response text precisely for
       * output that comes with a complaint (CS-2820).
       *
       * The message travels back in the answer list rather than going to stderr,
       * because inside qmaster stderr is the daemon's log and not the caller's
       * terminal. */
      if (object_count() == 0) {
         answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                                 MSG_QCONF_NOXDEFINED_S, desc_->read.list_name);
      }
   } else {
      /* A read naming several objects reports per name, when the type says what
       * to call one - that is what -su always did, one line per userset it could
       * not find. A type without a noun, like the resource quota sets, reports the
       * read as a whole instead and never names anything (CS-2819). */
      /* An export says it itself, and in its own words: the client reports the
       * file it could not write, naming the object and not the type's noun, and
       * two complaints for one cause read as two causes (CS-2826). */
      if (kind_ == QConfReadKind::OBJECT_LIST && parameter.get_operation().arg_count() > 0 &&
          !parameter.get_for_export() &&
          (desc_->read.not_found_noun != nullptr || (parameter.get_for_edit() && has_template()))) {
         const auto wanted = ocs_qconf_arg_names<ST_name>(parameter.get_operation(), "");
         bool all_found = true;
         bool template_refused = false;
         for (const auto name_elem : *wanted) {
            const char *name = name_elem.get<ST_name>();
            const bool found = ocs_with_qconf_object(object_, [this, name](const auto &entry) {
               using E = ocs_qconf_object_entry_t<decltype(entry)>;
               // object_list_ was fetched with the descriptor of the read's object type
               const auto objects = ocs::tom::ConstList<typename E::type>::from_typed(object_list_.get().raw());
               return ocs_qconf_name_in_list<E>(objects, name);
            });
            if (found) {
               continue;
            }

            /* CS-2823: a read that feeds an editor answers a name that does not
             * exist with the type's template, for a list exactly as for a single
             * object - one template per name that matched nothing. That is what
             * makes "qconf -arqs a,b" the same operation as "-mrqs a,b", and
             * what the old switch did by building an element per name itself. */
            if (parameter.get_for_edit() && has_template()) {
               if (!append_template(answer_list, name)) {
                  /* the constructor said why - a name it refuses must not reach
                   * the editor as a half built template */
                  all_found = false;
                  template_refused = true;
                  break;
               }
               answered_with_template_ = true;
               continue;
            }

            answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                                    MSG_SGETEXT_DOESNOTEXIST_SS, desc_->read.not_found_noun, name);
            all_found = false;
         }
         /* CS-2957: a name that matched nothing is reported, and the ones that
          * did are still shown - "-su a,nosuch" prints "a" and fails, as "-suser"
          * and every hand written list read did. The answer list carries the
          * failure, and the client keeps the text that comes with it (CS-2820).
          * Only a read that found nothing at all, or an edit read whose template
          * was refused, fails as a whole: there is nothing to render then, and
          * the empty-list message below would report the same names twice. */
         if (!all_found &&
             (template_refused || !object_list_ || object_count() == 0)) {
            DRETURN(false);
         }
      }

      /* CS-2823: a read that feeds an editor answers a name that does not exist
       * with the type's template instead of "x is not a y". That is what makes
       * "-m<obj> <unknown>" offer a template and add it on exit (CS-2299 C2 and
       * its siblings), and what makes "-a<obj>" the same operation as
       * "-m<obj>" - one writer per type, and one reader.
       *
       * It is built here rather than in the client because the text goes
       * straight back through the write: rendering it anywhere else means two
       * renderers for one text format, which is how the exec host came to
       * render attributes its own write cannot parse (see
       * QConfParameter::get_for_edit()). Here the template passes the view, the
       * field list and the format of a stored object of its type.
       *
       * A row without a constructor keeps the report. The exec host is the one
       * such type among the eight: its template is an entry of its own list, so
       * neither "-me" nor "-ae" creates a host from a name. */
      /* CS-2823: a singleton reaches this for the same reason. "qconf -mstree" on
       * a cluster with no share tree opened the editor on the type's template,
       * which is how the first tree was ever written, and the read answers that
       * case now. A singleton has no name to pass to the constructor. Which
       * singletons may legitimately be absent is said by the row: the share tree
       * has a template, the scheduler configuration has none, because a cluster
       * without one is broken rather than new. */
      if ((kind_ == QConfReadKind::SINGLE_OBJECT || kind_ == QConfReadKind::SINGLETON) &&
          parameter.get_for_edit() && has_template() &&
          (!object_list_ || object_count() == 0)) {
         if (!append_template(answer_list, (kind_ == QConfReadKind::SINGLETON)
                                           ? nullptr
                                           : parameter.get_operation().arg(0))) {
            /* the constructor said why - a name it refuses must not reach the
             * editor as a half built template */
            DRETURN(false);
         }
         answered_with_template_ = true;
      }

      /* lGetNumberOfElem() flagged a null list as an error of the list library, so the list
       * itself is checked first - as the hand written engine did. The wording of
       * the "not found" message is per object type, its shape is not. */
      if (!object_list_ || object_count() == 0) {
         /* CS-2823: an edit read of a whole list finds nothing on a cluster that
          * has none, and that is not a failure - the editor opens on an empty
          * text, which is how "qconf -mrqs" let an administrator write the first
          * rule set before the switch came here. A named read still reports,
          * through the template above or the message below. */
         if (kind_ == QConfReadKind::OBJECT_LIST && parameter.get_for_edit() &&
             parameter.get_operation().arg_count() == 0) {
            if (!object_list_) {
               create_empty_object_list();
            }
            DRETURN(true);
         }

         /* CS-2826: and an export finds nothing in two legitimate ways. A bulk
          * run over a type the cluster does not use writes an empty directory
          * and reports zero objects - which is what the client did while it
          * fetched for itself, and what a backup script over all fifteen types
          * depends on. A named one has a message of its own in the client, which
          * names the object the file was to be called after.
          *
          * So the empty result travels back as an empty success either way and
          * the client decides, rather than this read reporting first and the
          * client reporting again. */
         if (parameter.get_for_export()) {
            if (!object_list_) {
               create_empty_object_list();
            }
            DRETURN(true);
         }

         if (kind_ == QConfReadKind::SINGLETON || kind_ == QConfReadKind::OBJECT_LIST) {
            /* no name was given, so the message takes no argument */
            if (desc_->read.empty_msg != nullptr) {
               answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                                       "%s", desc_->read.empty_msg);
            }
         } else if (kind_ == QConfReadKind::SINGLE_OBJECT_BY_ID) {
            /* the message of a numeric key formats a number, not the text that
             * was typed - passing arg(0) would hand a string to a %u (CS-2819) */
            answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                                    desc_->read.not_found_msg, requested_id_);
         } else if (desc_->read.not_found_msg != nullptr) {
            answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                                    desc_->read.not_found_msg,
                                    parameter.get_operation().arg(0));
         }
         DRETURN(false);
      }

      /* The prepare hook fills the typed JSON values, and needs the complex
       * entries to do it. Fetching them is the model's job - the client asks
       * qmaster, qmaster reads its own list - so the hook runs here and the view
       * only renders. For plain output the hook did nothing anyway, which is why
       * nothing is fetched then. */
      /* CS-2826: not for an export. The hook types the values a *display* shows,
       * and for the exec host it rewrites complex_values - which is a field the
       * export writes and "-Ae" reads back, so running it would change what the
       * files hold without anything having verified that the import still parses
       * it. The client's own export never ran it, and the migration of the fetch
       * is not the place to find out. It would also run on the first object
       * only, because that is what a single-object read needs, so a directory of
       * exec hosts would come out typed in one file and untyped in the rest. */
      if (has_show_prepare() && !parameter.get_for_export() &&
          parameter.get_output_format() == ProcedureParameter::OutputFormat::JSON) {
         if (!fetch_centries(answer_list)) {
            DRETURN(false);
         }
         show_prepare();
      }
   }

   DRETURN(true);
}
