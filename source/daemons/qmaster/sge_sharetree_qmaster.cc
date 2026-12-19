/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The share tree, and carrying usage across a replacement
 */
/*
   This is the module for handling the SGE sharetree
   We save the sharetree to <spool>/qmaster/sharetree
 */

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_sharetree.h"
#include "sgeobj/ocs_parse_util.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_userprj.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "sgeobj/tom/ocs_tom_UU.h"

#include "sge_persistence_qmaster.h"
#include "sge_sharetree_qmaster.h"
#include "sge_userprj_qmaster.h"

#include "msg_common.h"
#include "msg_qmaster.h"

namespace {
   /**
    * @brief The names of the nodes of the master share tree, for the delete check of users and projects (CS-3517)
    *
    * Deleting many users or projects in one request asked the whole tree once per object. The names are collected
    * once and kept until the tree is replaced or removed (ocs_sharetree_names_invalidate()); the root element and
    * its STN_version are compared as well, so a tree that changed by another way is never answered from old names.
    */
   struct OcsShareTreeNames {
      std::mutex mutex;                                 ///< guards the members below
      bool valid{false};                                ///< the names belong to the tree identified below
      const ocs::tom::ElementData *root{nullptr};       ///< the root element the names were collected from
      uint32_t version{0};                              ///< its STN_version at that time
      std::unordered_set<std::string> names;            ///< the names of all nodes
   };

   /**
    * @brief The one instance of the name cache
    * @return the cache
    */
   OcsShareTreeNames &
   ocs_sharetree_names() {
      static OcsShareTreeNames names;
      return names;
   }

   /**
    * @brief Collect the names of a node and of all nodes below it
    *
    * @param node the node
    * @param[in,out] names receives the names
    */
   void
   ocs_sharetree_names_collect(const ocs::tom::ConstElement<ocs::tom::STN> node,
                               std::unordered_set<std::string> &names) {
      if (const char *name = node.get<STN_name>(); name != nullptr) {
         names.emplace(name);
      }
      for (const auto child : node.get<STN_children>()) {
         ocs_sharetree_names_collect(child, names);
      }
   }

   /**
    * @brief Forget the collected names; called whenever the master share tree is replaced or removed
    */
   void
   ocs_sharetree_names_invalidate() {
      auto &cache = ocs_sharetree_names();
      const std::lock_guard lock(cache.mutex);
      cache.valid = false;
      cache.names.clear();
   }
}

/** @brief Install a share tree
 *
 * Add the sharetree
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param ep the share tree; it goes into the master share tree list of the data store
 * @param alpp receives messages for the caller
 * @param ruser the requesting user
 * @param rhost the requesting host
 * @return STATUS_OK on success
 */
int
sge_add_sharetree(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::Element<ocs::tom::STN> ep,
                  ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *ruser, const char *rhost) {
   DENTER(TOP_LAYER);

   const int ret = sge_mod_sharetree(packet, task, ep, alpp, ruser, rhost);
   DRETURN(ret);
}


/** @brief Replace the share tree as a whole
 *
 * We simply replace the old root element with a copy of the new one. If
 * there is no old one we simply add the new. The master share tree list of
 * the data store is changed; it is created if it does not exist yet.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param ep the new share tree; its version and node ids are set
 * @param alpp receives messages for the caller
 * @param ruser the requesting user
 * @param rhost the requesting host
 * @return STATUS_OK on success
 */
int
sge_mod_sharetree(ocs::gdi::Packet *packet, ocs::gdi::Task *task, const ocs::tom::Element<ocs::tom::STN> ep,
                  ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *ruser, const char *rhost) {
   DENTER(TOP_LAYER);

   int prev_version;
   int adding;
   const auto master_user_list = ocs::DataStore::master_list<SGE_TYPE_USER>();
   const auto master_project_list = ocs::DataStore::master_list<SGE_TYPE_PROJECT>();

   /* do some checks */
   if (!ep || !ruser || !rhost) {
      CRITICAL_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      DRETURN(STATUS_EUNKNOWN);
   }

   int ret;
   {
      ocs::tom::ListPtr<ocs::tom::STN> found;
      ret = check_sharetree(alpp, ep, master_user_list, master_project_list, nullptr, found);
   }
   if (ret) {
      /* alpp gets filled by check_sharetree() */
      DRETURN(STATUS_EUNKNOWN);
   }

   /* check for presence of sharetree list and create if neccesary */
   auto tree = ocs::DataStore::master_list_rw<SGE_TYPE_SHARETREE>();
   if (!tree) {
      prev_version = 0;
      tree = ocs::DataStore::master_list_create<SGE_TYPE_SHARETREE>("sharetree list");
      adding = 1;
   } else if (tree.empty()) {
      prev_version = 0;
      adding = 1;
   } else {
      const auto first = tree.front();
      /* real action: change user or project
         We simply replace the old element with the new one. If there is no
         old we simle add the new. */

      prev_version = first.get<STN_version>();
      tree.erase(first);
      adding = 0;
   }
   ocs_sharetree_names_invalidate();

   ep.set<STN_version>(prev_version + 1);

   id_sharetree(alpp, ep, 0);

   /* now insert new element */
   tree.push_back(ep.clone());

   /* write sharetree to file */
   if (!sge_event_spool(alpp, 0, sgeE_NEW_SHARETREE, 0, 0, nullptr, nullptr, nullptr, ep, nullptr, nullptr, true, true,
                        packet->gdi_session)) {

      /* answer list gets filled in sge_event_spool() */
      DRETURN(ret);
   }

   if (adding) {
      INFO_ANSWER(alpp, STATUS_OK, MSG_STREE_ADDSTREE_SSII, ruser, rhost, ep.count_nodes<STN_children>(),
                  ep.count_leaves<STN_children>());
   } else {
      INFO_ANSWER(alpp, STATUS_OK, MSG_STREE_MODSTREE_SSII, ruser, rhost, ep.count_nodes<STN_children>(),
                  ep.count_leaves<STN_children>());
   }

   DRETURN(STATUS_OK);
}


/** @brief Remove the share tree
 *
 * Delete the sharetree: the master share tree list of the data store is freed,
 * its slot holds nullptr afterwards.
 *
 * @param packet the client request
 * @param task the GDI task being answered
 * @param alpp receives messages for the caller
 * @param ruser the requesting user
 * @param rhost the requesting host
 * @return STATUS_OK on success
 */
int
sge_del_sharetree(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                  char *ruser, char *rhost) {
   DENTER(TOP_LAYER);

   if (ocs::DataStore::master_list_rw<SGE_TYPE_SHARETREE>().empty()) {
      ERROR_ANSWER(alpp, STATUS_EEXIST, MSG_SGETEXT_DOESNOTEXIST_S, MSG_OBJ_SHARETREE);
      DRETURN(STATUS_EEXIST);
   }

   sge_event_spool(alpp, 0, sgeE_NEW_SHARETREE, 0, 0, nullptr, nullptr, nullptr,
                   nullptr, nullptr, nullptr, true, true, packet->gdi_session);

   // take the list out of the data store and free it; the slot holds nullptr afterwards
   ocs::DataStore::replace_master_list<SGE_TYPE_SHARETREE>(ocs::tom::ListPtr<ocs::tom::STN>()).reset();
   ocs_sharetree_names_invalidate();

   INFO_ANSWER(alpp, STATUS_OK, MSG_SGETEXT_REMOVEDLIST_SSS, ruser, rhost, MSG_OBJ_SHARETREE);

   DRETURN(STATUS_OK);
}

/** @brief Verify a share tree node and everything below it
 *
 * ensure
 * - all nodes have a unique path in share tree
 * - a project is not referenced more than once in share tree
 * - a user appears only once in a project sub-tree
 * - a user appears only once outside of a project sub-tree
 * - a user does not appear as a non-leaf node
 * - all leaf nodes in a project sub-tree reference a known
 * user object or the reserved name "default"
 * - there are no sub-projects within a project sub-tree
 * - all leaf nodes not in a project sub-tree reference a known
 * user or project object
 * - all user leaf nodes in a project sub-tree have access
 * to the project
 *
 * @param alpp receives messages for the caller
 * @param node the node to check; a leaf naming a project gets STN_type STT_PROJECT
 * @param user_list the known users
 * @param project_list the known projects
 * @param project the project this subtree belongs to, or an empty handle at the root
 * @param found tmp list that contains one entry for each found u/p, created when needed
 * @return 0 when the subtree is valid, -1 otherwise
 */
int
check_sharetree(ocs::tom::ListPtr<ocs::tom::AN> *alpp, const ocs::tom::Element<ocs::tom::STN> node,
                const ocs::tom::ConstList<ocs::tom::UU> user_list, const ocs::tom::ConstList<ocs::tom::PR> project_list,
                ocs::tom::ConstElement<ocs::tom::PR> project, ocs::tom::ListPtr<ocs::tom::STN> &found) {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<ocs::tom::STN> save_found;
   const char *name = node.get<STN_name>();

   /* Check for dangling or circular references. */
   if (name == nullptr) {
      ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_STREE_NOVALIDNODEREF_U, node.get<STN_id>());
      DRETURN(-1);
   }

   if (const auto children = node.get<STN_children>(); children) {

      /* not a leaf node */

      /* check if this is a project node */
      if (const auto pep = project_list.find_first<PR_name>(name); pep) {

         /* check for sub-projects (not allowed) */
         if (project) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_STREE_PRJINPTJSUBTREE_SS, name, project.get<PR_name>());
            DRETURN(-1);
         }

         /* check for projects appearing more than once */
         if (found.get().find_first<STN_name>(name)) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_STREE_PRJTWICE_S, name);
            DRETURN(-1);
         }

         /* register that this project was found */
         if (!found) {
            found = ocs::tom::ListPtr<ocs::tom::STN>::create("");
         }
         found->emplace_back<STN_name>(name);

         /* set up for project sub-tree recursion */
         project = pep;
         save_found = std::move(found);

         /* check for user appearing as non-leaf node */
      } else if (user_list.find_first<UU_name>(name)) {
         ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_STREE_USERNONLEAF_S, name);
         DRETURN(-1);
      }

      /* ensure pathes are identically inside share tree: per child the next sibling after it that has no name
       * or the same name decides, as comparing the child with every later sibling did - found here in one pass
       * from the end instead of for every pair (CS-3517) */
      std::vector<ocs::tom::Element<ocs::tom::STN>> siblings;
      for (const auto child : children) {
         siblings.push_back(child);
      }
      const size_t none = siblings.size();
      std::vector<size_t> next_conflict(siblings.size(), none);
      {
         std::unordered_map<std::string_view, size_t> next_of_name;
         size_t next_nameless = none;
         for (size_t i = siblings.size(); i-- > 0;) {
            const char *cn = siblings[i].get<STN_name>();
            if (cn == nullptr) {
               // a child without a name conflicts with any later sibling
               next_conflict[i] = (i + 1 < siblings.size()) ? i + 1 : none;
               next_nameless = i;
               continue;
            }
            const auto it = next_of_name.find(cn);
            const size_t same = (it != next_of_name.end()) ? it->second : none;
            next_conflict[i] = std::min(same, next_nameless);
            next_of_name[cn] = i;
         }
      }

      for (size_t i = 0; i < siblings.size(); i++) {
         const auto child = siblings[i];
         if (const size_t j = next_conflict[i]; j != none) {
            const char *cn = child.get<STN_name>();
            const char *rn = siblings[j].get<STN_name>();
            if (cn == nullptr || rn == nullptr) {
               ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_GDI_KEYSTR_NULL_S, "STN_name");
            } else {
               ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_FOUND_UP_TWICE_SS, cn, node.get<STN_name>());
            }
            /* restore old found list */
            if (save_found) {
               found = std::move(save_found);
            }
            DRETURN(-1);
         }

         if (check_sharetree(alpp, child, user_list, project_list, project, found)) {
            /* restore old found list */
            if (save_found) {
               found = std::move(save_found);
            }
            DRETURN(-1);
         }
      }

      /* restore old found list */
      if (save_found) {
         found = std::move(save_found);
      }
   } else {
      /* a leaf node */

      /* check if this is a project node */
      if (project_list.find_first<PR_name>(name)) {
         node.set<STN_type>(STT_PROJECT);
      }

      if (project) {

         /* project set means this is a project sub-tree */

         /* check for sub-projects */
         if (project_list.find_first<PR_name>(name)) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_STREE_PRJINPTJSUBTREE_SS, name, project.get<PR_name>());
            DRETURN(-1);
         }

         /* leaf nodes of project sub-trees must be users */
         if (!user_list.find_first<UU_name>(name) &&
             strcmp(name, "default")) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_UNKNOWN_SHARE_TREE_REF_TO_SS, MSG_OBJ_USER, name);
            DRETURN(-1);
         }

         /* make sure this user is in the project sub-tree once */
         if (found.get().find_first<STN_name>(name)) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_STREE_USERTWICEINPRJSUBTREE_SS, name, project.get<PR_name>());
            DRETURN(-1);
         }
      } else {
         const char *objname = MSG_OBJ_USER;

         /* non project sub-tree leaf nodes must be a user or a project */
         if (!user_list.find_first<UU_name>(name) &&
             strcmp(name, "default") != 0) {

            objname = MSG_JOB_PROJECT;

            if (!project_list.find_first<PR_name>(name)) {
               ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_SGETEXT_UNKNOWN_SHARE_TREE_REF_TO_SS, MSG_OBJ_USERPRJ, name);
               DRETURN(-1);
            }
         }

         /* make sure this user or project is in the non-project sub-tree 
            portion of the share tree only once */
         if (found.get().find_first<STN_name>(name)) {
            ERROR_ANSWER(alpp, STATUS_EUNKNOWN, MSG_STREE_USERPRJTWICE_SS, objname, name);
            DRETURN(-1);
         }

      }

      /* register that this was found */
      if (!found) {
         found = ocs::tom::ListPtr<ocs::tom::STN>::create("");
      }
      found->emplace_back<STN_name>(name);
   }

   DRETURN(0);
}

/** @brief Whether the share tree has a node that refers to a given user or project
 *
 * Users and projects are separate name spaces, so a node with the given name only refers to an object of the
 * requested type. The type follows the rule the share tree itself applies (ocs::ShareTree::set_node_project_flag()):
 * a node refers to a project if a project of its name exists, otherwise it refers to a user. Since that depends on
 * the name alone, the answer is: a node of that name exists, and the name is a project exactly when a project is
 * asked for.
 *
 * Until CS-3517 this was getNode(), which walked the whole tree for every deleted user or project; the names of the
 * tree are collected once now and kept until the tree changes, so deleting many objects in one request no longer
 * costs objects × nodes.
 *
 * @param share_tree the share tree (`STN`), may be an empty handle
 * @param name the user or project name to look for
 * @param node_type `STT_USER` or `STT_PROJECT`, the type of object `name` stands for
 * @param project_list the known projects (`PR`), may be an empty handle
 * @return true when a node of the tree refers to the object
 */
bool
ocs_sharetree_references_object(const ocs::tom::ConstList<ocs::tom::STN> share_tree, const char *name,
                                const int node_type, const ocs::tom::ConstList<ocs::tom::PR> project_list) {
   DENTER(TOP_LAYER);

   const auto root = share_tree.front();
   if (!root || name == nullptr) {
      DRETURN(false);
   }

   bool in_tree;
   {
      auto &cache = ocs_sharetree_names();
      const std::lock_guard lock(cache.mutex);
      const uint32_t version = root.get<STN_version>();
      if (!cache.valid || cache.root != root.raw() || cache.version != version) {
         cache.names.clear();
         for (const auto node : share_tree) {
            ocs_sharetree_names_collect(node, cache.names);
         }
         cache.root = root.raw();
         cache.version = version;
         cache.valid = true;
      }
      in_tree = cache.names.contains(name);
   }

   const bool is_project = static_cast<bool>(project_list.find_first<PR_name>(name));
   DRETURN(in_tree && is_project == (node_type == STT_PROJECT));
}
