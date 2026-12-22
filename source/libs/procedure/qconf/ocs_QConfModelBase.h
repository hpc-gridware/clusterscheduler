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
 * @brief The data one `qconf` read operation needs
 */

#include <cstdint>

#include "tom/ocs_Types.h"

#include "gdi/ocs_gdi_Target.h"

#include <string>

#include "sgeobj/ocs_DetachedSetting.h"
#include "sgeobj/ocs_Matcher.h"

#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Raw.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_QR.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_STN.h"

#include <vector>

#include "ocs_QConfObject.h"
#include "ocs_QConfParameter.h"
#include "sgeobj/sge_answer.h"

namespace ocs {
   /** @brief What a read switch produces */
   enum class QConfReadKind {
      NAME_LIST,     ///< group B: every name of the type, one per line
      SINGLE_OBJECT, ///< group A: one named object, rendered in full
      SINGLETON,     ///< group A: the one object of its type, no name given
      OBJECT_LIST,   ///< group N: several named objects, or all of them (CS-2819)
      SINGLE_OBJECT_BY_ID,  ///< group N: one object whose key is a number, not a name (CS-2819)
      MEMBER_LIST    ///< group J: the names in one reserved object's sublist (CS-2820)
   };

   /** @brief What a `qconf` read operation is about, resolved from its switch
    *
    * The switch alone says everything: `-sql` is "the names of every cluster
    * queue". Resolving it here rather than taking the object type from the
    * client keeps the procedure in charge of what it reads, which is what
    * matters once RBAC decides what a caller may see.
    */
   struct qconf_read_entry {
      const char *switch_name;   ///< the switch, e.g. `-sql`
      QConfObj object;           ///< the object type it reports on
      QConfReadKind kind;        ///< a name list or one object
      /** @brief the row answers an export only, never a read that prints
       *
       * The generic read interception in the client claims every switch this
       * table resolves, so a row added for the export would silently turn
       * "-Sq" into a synonym of "-sq" - the text would be printed instead of
       * written. A row marked here is skipped there and is reached through the
       * export path alone, while the procedure in qmaster resolves it as any
       * other row (CS-2826).
       */
      bool export_only = false;
   };

   /** @brief The objects one `qconf` read operation asked for
    *
    * Fetching is the only thing that differs between the two execution
    * contexts: the client asks qmaster over GDI, qmaster reads its own master
    * lists. Everything above that - resolving the switch, building the filter,
    * sorting - is the same, and lives here.
    *
    * @ingroup libprocedure
    */
   class QConfModelBase {
#pragma region Data

   protected:
      ocs::tom::RawListPtr object_list_;         ///< what the operation asked for; its type is the read's
      ocs::tom::ListPtr<ocs::tom::CE> centry_list_;         ///< the complex entries, fetched for JSON only
      ocs::tom::ListPtr<ocs::tom::HGRP> hgroup_list_;       ///< the host groups, for the cluster queue read (CS-2818)
      ocs::tom::ListPtr<ocs::tom::QR> qref_pattern_list_;   ///< the queue references asked for (CS-2818)
      const qconf_object_desc *desc_ = nullptr;  ///< the row of the object type
      QConfObj object_ = QConfObj::CAL;          ///< which object type, valid once resolved
      QConfReadKind kind_ = QConfReadKind::NAME_LIST;   ///< what the switch produces
      int key_nm_ = NoName;                      ///< the field holding the name
      const char *requested_name_ = nullptr;     ///< what a sub-procedure was asked about (CS-2816)
      uint32_t requested_id_ = 0;                ///< the numeric key of a SINGLE_OBJECT_BY_ID read (CS-2819)
      bool answered_with_template_ = false;      ///< the object was built, not found (CS-2823)

   public:
      /** @brief The objects that were fetched
       * @return a read-only handle on them, sorted by name; empty if nothing was fetched
       */
      [[nodiscard]] ocs::tom::ConstRawList get_object_list() const { return object_list_.get(); }

      /** @brief The field holding the name
       * @return its field number
       */
      [[nodiscard]] int get_key_nm() const { return key_nm_; }

      /** @brief Whether the answer is a template rather than a stored object
       *
       * An edit read of a name that does not exist answers with the type's
       * template, so that `-m<obj>` offers one and `-a<obj>` is the same
       * operation (CS-2823). The object was built for this answer and carries
       * nobody's data, which the caller has to know for one reason: there is
       * nothing RBAC could have removed from it, so the response must not report
       * a reduction. If it did, the client would refuse to open the editor for
       * an object that cannot have anything masked - see
       * QConfParameter::get_for_edit() for the refusal.
       *
       * @return true when the object list holds a template
       */
      [[nodiscard]] bool answered_with_template() const { return answered_with_template_; }

      /** @brief One group of objects `qconf -sq` is to print (CS-2818)
       *
       * One per queue reference given, in the order they were given, because the
       * output is grouped that way. A reference either names queues, and then
       * their configurations are printed, or it names a host or a queue domain,
       * and then the matching queue instances are printed as one group - JSON
       * writes them as a single array.
       *
       * Resolving which is which happens in the model and not in the view: a
       * reference that matches nothing is an error, and ProcedureController's
       * process_request() is handed no answer list to report it in.
       */
      struct CQueueOutput {
         ocs::tom::ListPtr<ocs::tom::CQ> cqueues;      ///< the queues to print, or an empty handle
         ocs::tom::ListPtr<ocs::tom::QU> qinstances;   ///< the instances to print, or an empty handle
      };

      /** @brief What `qconf -sq` is to print, grouped by queue reference
       * @return the groups, in the order the references were given
       */
      [[nodiscard]] const std::vector<CQueueOutput> &get_cqueue_output() const { return cqueue_output_; }

      /** @brief What `-sds` found (CS-2819, CS-3680)
       *
       * The findings as records, built while taking the snapshot because that is
       * where the answer list is: a report that is not empty also sets a non-zero
       * exit status, and the status travels in an ANSWER_QUALITY_END answer, which
       * show_answer() counts without printing. The view renders the records in the
       * requested format. Empty when no setting is detached.
       *
       * @return the findings, in the order the checkers found them
       */
      [[nodiscard]] const DetachedSettingList &get_detached_settings() const { return detached_settings_; }

      /** @brief The object names `-sobjl` matched (CS-2819)
       *
       * Names rather than objects: the switch answers with what matched, one per
       * line, and a queue instance or domain is named `queue@host` respectively
       * `queue@@group`. Built while taking the snapshot, because deciding what
       * matches is not rendering.
       *
       * @return them, in the order the objects were examined
       */
      [[nodiscard]] const std::vector<std::string> &get_filtered_names() const { return filtered_names_; }

      /** @brief The node paths `-sstnode` and `-rsstnode` were asked for (CS-2820)
       *
       * Split from the comma separated argument and checked against the tree in
       * the model, because a path that names no node has to be reported and only
       * the model has an answer list. The view renders whatever is in here; a
       * path that was not found renders nothing.
       *
       * @return the paths, in the order they were given
       */
      [[nodiscard]] const std::vector<std::string> &get_sharetree_paths() const { return sharetree_paths_; }

      /** @brief The root of the fetched share tree, mutable (CS-2820)
       *
       * `show_sharetree_path()` takes a non const node, because the search it
       * uses is not const correct. Exposing just the root rather than the whole
       * list keeps that need where it belongs instead of widening the model.
       *
       * @return the root node, or an empty handle when no tree was fetched
       */
      [[nodiscard]] ocs::tom::Element<ocs::tom::STN> get_sharetree_root() const {
         return ocs::tom::List<ocs::tom::STN>(object_list_.get().raw()).front();
      }

      /** @brief The descriptor of the object type
       * @return its row, or nullptr before make_snapshot()
       */
      [[nodiscard]] const qconf_object_desc *get_desc() const { return desc_; }

      /** @brief Which object type the operation reports on
       * @return it; only meaningful once make_snapshot() has resolved the switch
       */
      [[nodiscard]] QConfObj get_object() const { return object_; }

      /** @brief Whether the operation produces a name list or one object
       * @return the kind
       */
      [[nodiscard]] QConfReadKind get_kind() const { return kind_; }

      /** @brief The object the bespoke views were asked about (CS-2816)
       *
       * A sub-procedure names one object but is handed the whole list, because
       * the host group views resolve references and need the graph. The name is
       * kept here so that a view need not reach back into the parameter.
       *
       * @return the name, or nullptr for a table-driven read
       */
      [[nodiscard]] const char *get_requested_name() const { return requested_name_; }

      /** @brief What `-shgrp_why` found out (CS-2816)
       *
       * The route is decided here rather than in the view, for two reasons: the
       * host has to be resolved and the graph walked, which is deciding *what*
       * rather than *how*, and the answer list only exists at this point - a
       * host that is no member has always set the exit status, and that has to
       * travel back from qmaster somehow.
       */
      struct HGroupWhy {
         Matcher::Route route = Matcher::Route::NOT_A_MEMBER;   ///< how the host got in, if it did
         std::string host;       ///< the host as resolved, which is what the message names
         std::string found_in;   ///< the group the route led through, empty when there was none
         std::string matcher;    ///< the matcher that admitted it, empty unless route is MATCHER
      };

      /** @brief The answer `-shgrp_why` arrived at
       * @return it; meaningful only for that sub-procedure
       */
      [[nodiscard]] const HGroupWhy &get_hgroup_why() const { return hgroup_why_; }
#pragma endregion

#pragma region Data Retrieval

   protected:
      HGroupWhy hgroup_why_;   ///< filled by the -shgrp_why sub-procedure only
      std::vector<CQueueOutput> cqueue_output_;   ///< filled by the cluster queue sub-procedure only
      DetachedSettingList detached_settings_;    ///< filled by the -sds sub-procedure only
      std::vector<std::string> filtered_names_;  ///< filled by the -sobjl sub-procedure only
      std::vector<std::string> sharetree_paths_; ///< filled by the -sstnode/-rsstnode sub-procedure only

   public:
      static const qconf_read_entry *resolve(const char *switch_name);
      static const char *switch_for(QConfObj object, QConfReadKind kind);

   protected:
      /** @brief Fetch the qmaster thread pools (CS-2820)
       *
       * Its own fetch because the thread pools are not a data store object: they
       * are the running daemon's own state, produced by `get_active_thread_list()`
       * in `daemons/qmaster`. A library cannot call into a daemon, so the server
       * side reaches it through a provider the daemon registers at startup,
       * while the client side asks over GDI as it always has.
       *
       * @param answer_list used to return error messages
       * @return true on success
       */
      virtual bool fetch_thread_pools(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) = 0;

      virtual bool fetch_centries(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) = 0;

      virtual bool fetch_hgroups(ocs::tom::ListPtr<ocs::tom::AN> *answer_list) = 0;

      /**
       * @brief Read the objects of the target into object_list_
       *
       * Takes over @p where and @p what: the model builds them for an object type
       * chosen at run time, the client side hands them at once to owning typed
       * handles of that type, the server side does so too or frees them after
       * reading the event clients. Nothing is borrowed, so an exception in between
       * cannot free them twice.
       *
       * @param answer_list for error reporting
       * @param target the master list to read
       * @param where which elements, an empty owner for all; taken over
       * @param what which fields; taken over
       * @return true on success
       */
      virtual bool fetch(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, gdi::Target target,
                         ocs::tom::RawWherePtr where, ocs::tom::RawWhatPtr what) = 0;

      /**
       * @brief Read the objects of the target into object_list_, for a read whose object type is known at compile
       *        time
       *
       * The per-type snapshots build their condition and selection as owning
       * typed handles; they are handed over here, in one place, to the read
       * above, whose object type is a run-time parameter.
       *
       * @tparam T the object type of the target
       * @param answer_list for error reporting
       * @param target the master list to read
       * @param where which elements, an empty handle for all; taken over
       * @param what which fields; taken over
       * @return true on success
       */
      template <ocs::tom::ObjectType T>
      bool fetch(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const gdi::Target target, ocs::tom::Where<T> &&where,
                 ocs::tom::What<T> &&what) {
         return fetch(answer_list, target, ocs::tom::RawWherePtr(where.release()),
                      ocs::tom::RawWhatPtr(what.release()));
      }

   protected:
      bool make_list_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfObj object);
      bool make_hgroup_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfParameter &parameter);
      bool make_cqueue_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfParameter &parameter);
      bool make_sick_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
      bool append_cqueue_detached_settings(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
      bool make_sobjl_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfParameter &parameter);
      bool make_eventclient_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
      bool make_processor_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
      bool make_sharetree_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfParameter &parameter);
      bool make_threadpool_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list);
      bool collect_exechost_matches(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *attr, const char *val);
      bool collect_cqueue_matches(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *spec, const char *attr,
                                  const char *val);
      [[nodiscard]] bool has_template() const;
      bool append_template(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *name);
      [[nodiscard]] bool has_show_prepare() const;
      void show_prepare();
      [[nodiscard]] std::size_t object_count() const;
      void create_empty_object_list();
      void sort_names();

   public:
      virtual bool make_snapshot(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, QConfParameter &parameter);
#pragma endregion

#pragma region Constructors/Destructors

   public:
      QConfModelBase() = default;
      virtual ~QConfModelBase() = default;
#pragma endregion
   };
}
