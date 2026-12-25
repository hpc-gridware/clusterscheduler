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
 * @brief The `qconf` delete action, see the header
 */

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/ocs_DependencyOrder.h"
#include "sgeobj/sge_answer.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"

#include "procedure/qconf/msg_qconf.h"
#include "procedure/qconf/ocs_QConfObject.h"

#include "msg_common.h"
#include "msg_qmaster.h"
#include "ocs_QConfDeleteQmaster.h"
#include "ocs_QConfOrderQmaster.h"
#include "sge_c_gdi.h"

namespace {
   /** @brief The object types the delete action serves, in the order a target is looked up
    *
    * The reserved lists AH, SH, MGR and OP share the target of the host groups
    * and the access lists; they come after their owners here, so a target never
    * resolves to them - and they are not deleted by name anyway.
    */
   constexpr QConfObj deletable_types[] = {
      QConfObj::CAL, QConfObj::CK, QConfObj::CE, QConfObj::EH, QConfObj::HGRP, QConfObj::PE, QConfObj::PR,
      QConfObj::CQ, QConfObj::RL, QConfObj::RQS, QConfObj::US, QConfObj::UU, QConfObj::STN, QConfObj::CONF
   };

   /** @brief The object type a delete request is addressed to
    *
    * @param target the target of the request
    * @param type receives the object type
    * @return false when no type the action serves is stored in that list
    */
   bool
   delete_type_of(const ocs::gdi::Target target, QConfObj &type) {
      for (const QConfObj o : deletable_types) {
         if (qconf_desc(o).target == target) {
            type = o;
            return true;
         }
      }
      return false;
   }

   /** @brief Split an argument at QConfActionParameter::LINE_SEPARATOR
    *
    * @param text the argument
    * @return its lines; none for an empty argument
    */
   std::vector<std::string>
   split_lines(const std::string &text) {
      std::vector<std::string> lines;
      if (text.empty()) {
         return lines;
      }
      std::string::size_type begin = 0;
      while (true) {
         const std::string::size_type end = text.find(ocs::QConfActionParameter::LINE_SEPARATOR, begin);
         lines.emplace_back(text.substr(begin, end == std::string::npos ? std::string::npos : end - begin));
         if (end == std::string::npos) {
            break;
         }
         begin = end + 1;
      }
      return lines;
   }

   /** @brief Whether an object of a type is stored under a name
    *
    * The share tree is one object without a name; it exists when it has a root.
    *
    * @param o the object type
    * @param name the name; ignored for the share tree
    * @return true when the object exists
    */
   bool
   object_exists(const QConfObj o, const char *name) {
      DENTER(TOP_LAYER);
      const bool exists = ocs_with_qconf_object(o, [name](const auto &entry) {
         using E = ocs_qconf_object_entry_t<decltype(entry)>;
         // the entry names the master list holding objects of its type
         const auto list =
            ocs::tom::ConstList<typename E::type>::from_typed(ocs::DataStore::master_list_raw(entry.master_list));
         if constexpr (E::has_key) {
            return ocs_qconf_name_in_list<E>(list, name);
         } else {
            return !list.empty();
         }
      });
      DRETURN(exists);
   }

   /** @brief Build the element a GDI delete of one named object carries
    *
    * @tparam E the entry type of the object type
    * @param name the name
    * @return the element
    */
   template <typename E>
   ocs::tom::ElementPtr<typename E::type>
   delete_element(const char *name) {
      DENTER(TOP_LAYER);
      auto ep = ocs::tom::ElementPtr<typename E::type>::create();
      ocs_qconf_set_name<E>(*ep, name);
      DRETURN(ep);
   }

   /** @brief The order in which the named objects of one type are deleted (CS-3702)
    *
    * An object still referred to by another one of its type is refused, so an
    * object of the request goes after every object of the request that refers to
    * it directly. Only direct references decide: an object referred to by one
    * outside the request is refused anyway, with the message it always had, and
    * the walk of ocs::dependency_order() stops at every name the request does not
    * hold. The references are those of the stored objects, which no delete adds
    * to.
    *
    * Without references the order of the request is kept. Objects referring to
    * each other - cluster queues may subordinate each other - stay in the order
    * they came and are refused, each still referred to by the other.
    *
    * @tparam E the entry type of the object type
    * @param master_list the master list holding the objects of the type
    * @param names the names of the request, in the order they came
    * @return the indices into @p names, in the order to delete them
    */
   template <typename E>
   std::vector<size_t>
   delete_order([[maybe_unused]] const sge_object_type master_list, const std::vector<std::string> &names) {
      DENTER(TOP_LAYER);
      using T = typename E::type;
      std::vector<size_t> order;
      if constexpr (ocs_qconf_refers_to_own_type<T>) {
         if (names.size() < 2) {
            // nothing to order
            for (size_t i = 0; i < names.size(); ++i) {
               order.push_back(i);
            }
            DRETURN(order);
         }
         std::vector<std::string> keys;
         std::unordered_set<std::string> requested;
         for (const auto &name : names) {
            keys.push_back(ocs_qconf_order_key<T>(name.c_str()));
            requested.insert(keys.back());
         }

         // name -> the stored objects referring to it directly
         std::unordered_map<std::string, std::vector<std::string>> referrers;
         const auto list = ocs::tom::ConstList<T>::from_typed(ocs::DataStore::master_list_raw(master_list));
         for (const auto ep : list) {
            const std::string referrer = ocs_qconf_order_key<T>(ocs_qconf_key_of<E>(ep));
            for (const char *ref : ocs_qconf_own_type_references<T>(ep)) {
               referrers[ocs_qconf_order_key<T>(ref)].push_back(referrer);
            }
         }

         // Only a name of the request has referrers here, so a referrer reaches no
         // further than one step: X waits only for the request objects naming X
         // directly, and a referrer outside the request is left to the delete itself.
         order = ocs::dependency_order(keys, [&](const std::string &name) {
            const auto it = referrers.find(name);
            if (it == referrers.end() || requested.count(name) == 0) {
               return std::vector<std::string>{};
            }
            return it->second;
         });
      } else {
         for (size_t i = 0; i < names.size(); ++i) {
            order.push_back(i);
         }
      }
      DRETURN(order);
   }

   /** @brief What a missing object is called in a dry run of a name list
    *
    * @param d the object type
    * @return the noun of "denied: <noun> "x" does not exist"
    */
   const char *
   missing_noun(const qconf_object_desc &d) {
      if (d.read.not_found_noun != nullptr) {
         return d.read.not_found_noun;
      }
      return d.read.list_name != nullptr ? d.read.list_name : MSG_UNKNOWN_OBJECT;
   }
}

/** @brief Delete the named objects of the list the request is addressed to, see the header
 *
 * Until CS-2983 the client sent a GDI delete, and for "-D<obj>" it first asked,
 * name by name, whether each object existed, so that a missing one could be
 * skipped as a warning. That was a request per name, a race between the check
 * and the delete, and under RBAC an object the caller may not see would have
 * looked exactly like one that does not exist. Here both happen under the lock,
 * after qmaster has checked the permission for the list.
 *
 * Each object is deleted on its own through ocs_gdi_del_object(), the
 * function a GDI delete uses, so the checks and messages are the same: an
 * object qmaster refuses - one that is still referenced, say - stays, the
 * others of the request are deleted, and the action fails. A request is not a
 * transaction, as the GDI delete was not.
 *
 * Host groups, roles and cluster queues are deleted in the order their
 * references need, see delete_order(), so that one object of the request no
 * longer blocks another; the answers follow that order (CS-3702).
 *
 * A dry run checks what can be checked without deleting: whether each object
 * exists, after the permission check that let the request through. Whether a
 * delete would be refused for another reason is only found out by deleting.
 *
 * @param packet the client request, for the user and host the change is logged under
 * @param task the GDI task being answered; its target is the object list
 * @param monitor for monitoring qmaster threads
 * @param parameter the names, their files, and whether a missing name is skipped and whether it is a dry run
 * @param answer_list receives what each delete has to say
 * @return true when no delete failed
 */
bool
qconf_delete_from_procedure(ocs::gdi::Packet *packet, ocs::gdi::Task *task, monitoring_t *monitor,
                            const ocs::QConfActionParameter &parameter, ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   QConfObj type;
   if (!delete_type_of(task->target, type)) {
      answer_list_add(answer_list, MSG_UNKNOWN_OBJECT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(false);
   }
   const qconf_object_desc &d = qconf_desc(type);
   const bool dry = parameter.get_arg(ocs::QConfActionParameter::ARG_DRY) == ocs::QConfActionParameter::ARG_TRUE;
   const bool skip_missing =
      parameter.get_arg(ocs::QConfActionParameter::ARG_SKIP_MISSING) == ocs::QConfActionParameter::ARG_TRUE;

   /* the share tree is deleted as a whole, by a request that names nothing */
   if (d.name_nm == NoName) {
      if (dry) {
         if (!object_exists(type, nullptr)) {
            answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                                    MSG_SGETEXT_DOESNOTEXIST_S, MSG_OBJ_SHARETREE);
            DRETURN(false);
         }
         answer_list_add_sprintf(answer_list, STATUS_OK, ANSWER_QUALITY_INFO,
                                 MSG_QCONF_DRYRUNWOULDDELETE_S, MSG_OBJ_SHARETREE);
         DRETURN(true);
      }
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      ocs_gdi_del_list(packet, task, task->target, &alp);
      const bool ok = !answer_list_has_error(&alp);
      answer_list_append_list(answer_list, &alp);
      DRETURN(ok);
   }

   const std::vector<std::string> names = split_lines(parameter.get_arg(ocs::QConfActionParameter::ARG_NAMES));
   const std::vector<std::string> sources = split_lines(parameter.get_arg(ocs::QConfActionParameter::ARG_SOURCES));

   /* The order of deleting is the order the references need, not the order of the
    * names, for the types whose objects refer to their own type (CS-3702). */
   std::vector<size_t> order;
   ocs_with_qconf_object(type, [&](const auto &entry) {
      using E = ocs_qconf_object_entry_t<decltype(entry)>;
      order = delete_order<E>(entry.master_list, names);
   });

   bool ok = true;
   for (const size_t i : order) {
      const char *name = names[i].c_str();
      const bool exists = object_exists(type, name);

      /* "-D<obj>" is idempotent: an object that is gone already is reported and skipped */
      if (!exists && skip_missing) {
         const char *source = i < sources.size() ? sources[i].c_str() : "";
         answer_list_add_sprintf(answer_list, STATUS_OK, ANSWER_QUALITY_WARNING,
                                 MSG_QCONF_DELSKIPPEDNOTEXIST_SS, name, source);
         continue;
      }

      if (dry) {
         if (exists) {
            answer_list_add_sprintf(answer_list, STATUS_OK, ANSWER_QUALITY_INFO, MSG_QCONF_DRYRUNWOULDDELETE_S, name);
         } else {
            answer_list_add_sprintf(answer_list, STATUS_EEXIST, ANSWER_QUALITY_ERROR,
                                    MSG_SGETEXT_DOESNOTEXIST_SS, missing_noun(d), name);
            ok = false;
         }
         continue;
      }

      /* a missing object of a name list is left to the delete, which words the refusal per type */
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      ocs_with_qconf_object(type, [&](const auto &entry) {
         using E = ocs_qconf_object_entry_t<decltype(entry)>;
         if constexpr (OcsGdiDeletableType<typename E::type>) {
            const auto ep = delete_element<E>(name);
            ocs_gdi_del_object<typename E::type>(packet, task, *ep, &alp, monitor);
         } else {
            // not reached: deletable_types holds deletable types only, the share tree is deleted as a whole above
            ocs_gdi_del_unsupported(&alp);
         }
      });
      if (answer_list_has_error(&alp)) {
         ok = false;
      }
      answer_list_append_list(answer_list, &alp);
   }

   DRETURN(ok);
}
