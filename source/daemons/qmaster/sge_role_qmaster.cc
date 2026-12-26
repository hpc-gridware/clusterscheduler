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
 * @brief RBAC roles
 */

#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_Role.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/ocs_DataStore.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_RL.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_US.h"

#include "spool/sge_spooling.h"

#include "evm/sge_event_master.h"

#include "sge_role_qmaster.h"
#include "sge_utility_qmaster.h"
#include "sge_persistence_qmaster.h"
#include "msg_common.h"
#include "msg_qmaster.h"

/** @brief Check the references of a role to other objects
 *
 * The access lists named in `user_list` must exist, and every parent role in `parent_role_list` must exist and
 * differ from the role itself. A cycle through the parents is not checked here. role_mod() calls it for a request
 * with the stored roles, and phase 1 of the qconf write procedure for a role read from a file with the roles as the
 * request leaves them, before anything of the batch is written (CS-2916).
 *
 * @param role the role or the request, RL
 * @param role_name the name of the role
 * @param alpp receives the reason of a failure
 * @param master_userset_list the access lists, US
 * @param role_exists tells whether a role of a name exists
 * @return true when every reference exists
 */
bool
role_verify_references(const ocs::tom::ConstElement<ocs::tom::RL> role, const char *role_name,
                       ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::ConstList<ocs::tom::US> master_userset_list,
                       const std::function<bool(const char *)> &role_exists) {
   DENTER(TOP_LAYER);
   if (role.has<RL_user_list>() &&
       userset_list_validate_acl_list(role.get<RL_user_list>(), alpp, master_userset_list) != STATUS_OK) {
      DRETURN(false);
   }
   if (role.has<RL_parent_role_list>()) {
      for (const ocs::tom::ConstElement<ocs::tom::ST> parent_ep : role.get<RL_parent_role_list>()) {
         const char *parent_name = parent_ep.get<ST_name>();
         if (role_name != nullptr && strcmp(parent_name, role_name) == 0) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_ROLE_SELF_REFERENCE_S, role_name);
            DRETURN(false);
         }
         if (!role_exists(parent_name)) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_ROLE_PARENT_DOESNOTEXIST_SS, parent_name, role_name);
            DRETURN(false);
         }
      }
   }
   DRETURN(true);
}

/** @brief Apply one attribute change to a RBAC role
 *
 * The modifier of RBAC roles, bound in ocs_gdi_hooks<ocs::tom::RL>; see ocs_gdi_add_mod() in
 * sge_c_gdi.cc for the sequence it is called from.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param alpp receives messages for the caller
 * @param new_ep the role as it is to become
 * @param ep the reduced element the client sent; its lists are normalized and consumed
 * @param add 1 for add, 0 for modify
 * @param ruser the requesting user
 * @param rhost the requesting host
 * @param object the table entry for this object type
 * @param cmd the command being executed
 * @param sub_command what kind of modification this is
 * @param monitor for monitoring qmaster threads
 * @return 0 on success
 */
int
role_mod(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
         const ocs::tom::Element<ocs::tom::RL> new_ep, const ocs::tom::Element<ocs::tom::RL> ep, int add,
         const char *ruser, const char *rhost, gdi_object_t *object, ocs::gdi::Command cmd,
         ocs::gdi::SubCommand sub_command, monitoring_t *monitor) {
   DENTER(TOP_LAYER);


   // ---- RL_name: copy and validate the role name on add
   if (add) {
      // a nullptr name is refused by verify_obj_name() below
      new_ep.copy_if_present<RL_name>(ep);
   }
   const char *role_name = new_ep.get<RL_name>();

   if (add && verify_obj_name(alpp, role_name, MAX_VERIFY_STRING, MSG_OBJ_ROLE) != STATUS_OK) {
      // answer list already filled by verify_obj_name()
      DRETURN(STATUS_EUNKNOWN);
   }

   // ---- RL_enabled
   new_ep.copy_if_present<RL_enabled>(ep);

   const auto master_role_list = ocs::DataStore::master_list<SGE_TYPE_RL>();

   // ---- RL_user_list, RL_parent_role_list: the references exist (also checked in phase 1 of a qconf write)
   if (!role_verify_references(ep, role_name, alpp, ocs::DataStore::master_list<SGE_TYPE_USERSET>(),
                               [master_role_list](const char *name) {
                                  return master_role_list.find_first<RL_name>(name) != nullptr;
                               })) {
      DRETURN(STATUS_EUNKNOWN);
   }

   // ---- RL_user_list: apply
   if (ep.has<RL_user_list>()) {
      normalize_sublist<RL_user_list>(ep);
      if (!attr_mod_sub_list<RL_user_list, US_name>(alpp, new_ep, ep, sub_command, SGE_ATTR_USER_LISTS,
                                                    SGE_OBJ_ROLE).ok) {
         DRETURN(STATUS_EUNKNOWN);
      }
   }

   // ---- RL_parent_role_list: reject a cycle, then apply
   if (ep.has<RL_parent_role_list>()) {
      normalize_sublist<RL_parent_role_list>(ep);
      for (const ocs::tom::ConstElement<ocs::tom::ST> parent_ep : ep.get<RL_parent_role_list>()) {
         const char *parent_name = parent_ep.get<ST_name>();
         if (ocs::Role::would_create_cycle(role_name, parent_name, master_role_list)) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_ROLE_PARENT_CYCLE_SS, parent_name, role_name);
            DRETURN(STATUS_EUNKNOWN);
         }
      }
      if (!attr_mod_sub_list<RL_parent_role_list, ST_name>(alpp, new_ep, ep, sub_command, "parent_role_list",
                                                           SGE_OBJ_ROLE).ok) {
         DRETURN(STATUS_EUNKNOWN);
      }
   }

   // ---- RL_perm_list: validate syntax before applying
   if (ep.has<RL_perm_list>()) {
      const char *perm_str = ep.get<RL_perm_list>();
      if (perm_str != nullptr && strcasecmp(perm_str, NONE_STR) != 0) {
         if (ocs::Role::PermRuleList rules; !ocs::Role::parse_perm_list(perm_str, rules, alpp)) {
            // answer list already filled by parse_perm_list()
            DRETURN(STATUS_EUNKNOWN);
         }
      }
   }
   new_ep.copy_if_present<RL_perm_list>(ep);

   DRETURN(0);
}

/** @brief Write a RBAC role to the spool
 *
 * The writer of RBAC roles, bound in ocs_gdi_hooks<ocs::tom::RL> (sge_c_gdi.cc).
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param alpp receives messages for the caller
 * @param ep the object
 * @param object the table entry for this object type
 * @return 0 on success
 */
int
role_spool(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
           const ocs::tom::ConstElement<ocs::tom::RL> ep, gdi_object_t *object) {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   const bool dbret = spool_write_object(&answer_list, spool_get_default_context(), ep,
                                   ep.get<RL_name>(), SGE_TYPE_RL);
   answer_list_output(&answer_list);

   if (!dbret) {
      answer_list_add_sprintf(alpp, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR,
                              MSG_PERSISTENCE_WRITE_FAILED_S, ep.get<RL_name>());
   }

   DRETURN(dbret ? 0 : 1);
}

/** @brief Announce a RBAC role change once it is safely spooled
 *
 * The on_success of RBAC roles, bound in ocs_gdi_hooks<ocs::tom::RL> (sge_c_gdi.cc).
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param ep the object
 * @param old_ep the object as it was, or an empty handle on add
 * @param object the table entry for this object type
 * @param post what is left for after the last object of the request, unused
 * @param monitor for monitoring qmaster threads
 * @return 0 on success
 */
int
role_success(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::Element<ocs::tom::RL> ep,
             const ocs::tom::ConstElement<ocs::tom::RL> old_ep, gdi_object_t *object,
             [[maybe_unused]] ocs_gdi_post_processing *post, monitoring_t *monitor) {
   DENTER(TOP_LAYER);

   const char *role_name = ep.get<RL_name>();
   sge_add_event(0, old_ep ? sgeE_RL_MOD : sgeE_RL_ADD, 0, 0, role_name, nullptr, nullptr, ep, packet->gdi_session);

   DRETURN(0);
}

/** @brief Delete a role from the master role list
 *
 * @param packet the GDI packet holding the request
 * @param task the GDI task within that packet
 * @param ep an element carrying at least the `RL_name` of the role to delete
 * @param alpp used to return error messages
 * @param ruser the user who requested the deletion
 * @param rhost the host the request came from
 * @return `STATUS_OK`, or one of `STATUS_EUNKNOWN` / `STATUS_EEXIST` with
 *         `alpp` filled
 */
int
sge_del_role(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::ConstElement<ocs::tom::RL> ep,
             ocs::tom::ListPtr<ocs::tom::AN> *alpp, char *ruser, char *rhost) {
   DENTER(TOP_LAYER);

   const auto role_list = ocs::DataStore::master_list_rw<SGE_TYPE_RL>();

   if (!ep || !ruser || !rhost) {
      CRITICAL_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      DRETURN(STATUS_EUNKNOWN);
   }

   if (!ep.has<RL_name>()) {
      CRITICAL_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_MISSINGFIELD_SS, ocs::tom::FieldTraits<RL_name>::info.name,
                      __func__);
      DRETURN(STATUS_EUNKNOWN);
   }

   const char *role_name = ep.get<RL_name>();
   if (!role_list.find_first<RL_name>(role_name)) {
      ERROR_ANSWER(alpp, STATUS_EEXIST, MSG_SGETEXT_DOESNOTEXIST_SS, MSG_OBJ_ROLE, role_name);
      DRETURN(STATUS_EEXIST);
   }

   // refuse deletion if this role is still a parent of another role
   for (const auto other_role : role_list) {
      if (other_role.find_first_in<RL_parent_role_list, ST_name>(role_name)) {
         ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_ROLE_STILL_REFERENCED_INPARENT_SS, role_name,
                      other_role.get<RL_name>());
         DRETURN(STATUS_EUNKNOWN);
      }
   }

   sge_event_spool(alpp, 0, sgeE_RL_DEL, 0, 0, role_name, nullptr, nullptr,
                   nullptr, nullptr, nullptr, true, true, packet->gdi_session);
   role_list.erase<RL_name>(role_name);
   // the master role list is freed when its last role goes, as the free erase() did
   if (role_list.empty()) {
      ocs::DataStore::replace_master_list<SGE_TYPE_RL>(nullptr);
   }

   INFO_ANSWER(alpp, STATUS_OK, MSG_SGETEXT_REMOVEDFROMLIST_SSSS, ruser, rhost, role_name, MSG_OBJ_ROLE);
   DRETURN(STATUS_OK);
}

