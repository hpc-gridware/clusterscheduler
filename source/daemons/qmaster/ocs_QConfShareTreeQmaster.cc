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
 * @brief The share tree node action, see the header
 */

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "uti/ocs_parse_number.h"
#include "uti/ocs_string_format.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_sharetree.h"
#include "sgeobj/ocs_ShareTreeNameIndex.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"

#include "procedure/qconf/msg_qconf.h"
#include "ocs_QConfShareTreeQmaster.h"
#include "sge_sharetree_qmaster.h"

namespace {
   /** @brief The lines the client prints, in order, until it is known whether they are errors
    *
    * A path that cannot be found used to be printed and to fail the command only
    * when nothing else was changed. Whether something was is known after the
    * last node, so the lines are collected and their status decided then.
    */
   struct NodeReport {
      std::vector<std::pair<std::string, bool>> lines; ///< the text, and whether it reports a problem

      /// @param text a line that reports a change
      void info(const char *text) { lines.emplace_back(text, false); }

      /// @param text a line that reports a node that could not be changed
      void problem(const char *text) { lines.emplace_back(text, true); }

      /** @brief Hand the lines over as answers
       * @param answer_list where they go
       * @param failed true when the command failed, which makes every problem an error
       */
      void flush(ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const bool failed) const {
         for (const auto &[text, is_problem] : lines) {
            if (!is_problem) {
               answer_list_add(answer_list, text.c_str(), STATUS_OK, ANSWER_QUALITY_INFO);
            } else if (failed) {
               answer_list_add(answer_list, text.c_str(), STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
            } else {
               answer_list_add(answer_list, text.c_str(), STATUS_OK, ANSWER_QUALITY_WARNING);
            }
         }
      }
   };

   /** @brief The path of a node as the ancestors spell it, "/a/b"
    *
    * The root has no ancestors and is spelled "/", the way "-sstnode /" prints
    * it (CS-573).
    *
    * @param ancestors the result of search_named_node_path()
    * @param buffer receives the path
    * @return the path, owned by @p buffer
    */
   const char *
   ancestors_path(const ancestors_t &ancestors, std::string &buffer) {
      buffer.clear();
      for (int i = 0; i < ancestors.depth; i++) {
         ocs::uti::sprintf_append(buffer, "/%s", ancestors.nodes[i].get<STN_name>());
      }
      if (ancestors.depth <= 0) {
         buffer = "/";
      }
      return buffer.c_str();
   }

   /** @brief Read one "path=shares" argument
    *
    * The shares are parsed strictly since CS-3423: "a=10x" or a value out of range is no "path=shares" argument
    * (`%d` took the 10). qconf_action_stnode_failed() decides the same way.
    *
    * @param arg the argument
    * @param path receives the path
    * @param shares receives the shares
    * @return true when the argument has that form
    */
   bool
   parse_node_shares(const char *arg, std::string &path, int &shares) {
      const char *eq = (arg != nullptr) ? strchr(arg, '=') : nullptr;
      if (eq == nullptr || eq == arg) {
         return false;
      }
      path.assign(arg, eq - arg);
      return ocs::uti::parse_number(eq + 1, shares);
   }

   /** @brief Set the shares of the named nodes, adding missing ones for "-astnode"
    *
    * The loop of the old client path, on the copy of the stored tree.
    *
    * @param root the copy of the tree
    * @param nodes the arguments (`STN`, the text in `STN_name`)
    * @param add true for "-astnode": a missing node is added below its parent
    * @param typed the node list as typed, for the "not a valid argument" message
    * @param report receives the lines to print
    * @param refused set when the request has to be refused as a whole
    * @return how many nodes were changed
    */
   int
   set_node_shares(const ocs::tom::Element<ocs::tom::STN> root, const ocs::tom::ConstList<ocs::tom::STN> nodes,
                   const bool add, const char *typed, NodeReport &report, bool &refused) {
      DENTER(TOP_LAYER);

      int modified = 0;
      std::string buffer;
      // one name index for all paths of the request (CS-3517), kept in step with the nodes added below
      ocs::ShareTreeNameIndex index(root);
      for (const auto arg : nodes) {
         std::string path;
         int shares = 0;
         if (!parse_node_shares(arg.get<STN_name>(), path, shares)) {
            buffer.clear();
            report.problem(ocs::uti::sprintf_append(buffer, MSG_ANSWER_XISNOTVALIDSEENODESHARESLIST_S, typed).c_str());
            continue;
         }

         ancestors_t ancestors;
         memset(&ancestors, 0, sizeof(ancestors));
         auto node = search_named_node_path(root, path.c_str(), &ancestors, &index);
         if (!node && add) {
            // the basename of the path, after the last '/' or '.'
            const std::string::size_type last = path.find_last_of("/.");
            if (last != std::string::npos && last + 1 < path.size()) {
               ocs::tom::Element<ocs::tom::STN> parent;
               if (last == 0 && path[0] == '/') {
                  parent = root;
               } else {
                  ancestors_t parent_ancestors;
                  memset(&parent_ancestors, 0, sizeof(parent_ancestors));
                  parent = search_named_node_path(root, path.substr(0, last).c_str(), &parent_ancestors, &index);
                  free_ancestors(&parent_ancestors);
               }
               if (parent) {
                  // a parent without children gets the list with its first child, as the untyped emplace_back()
                  // created it
                  auto children = parent.get<STN_children>();
                  ocs::tom::ListPtr<ocs::tom::STN> new_children;
                  if (!children) {
                     new_children = ocs::tom::ListPtr<ocs::tom::STN>::create("");
                     children = *new_children;
                  }
                  const auto added = children.emplace_back<STN_name>(path.substr(last + 1).c_str());
                  if (new_children) {
                     parent.set<STN_children>(std::move(new_children));
                  }
                  index.add_leaf(parent, added);
                  free_ancestors(&ancestors);
                  memset(&ancestors, 0, sizeof(ancestors));
                  node = search_named_node_path(root, path.c_str(), &ancestors, &index);
                  if (node != added) {
                     buffer.clear();
                     report.problem(
                        ocs::uti::sprintf_append(buffer, MSG_TREE_CANTADDNODEXISNONUNIQUE_S, path.c_str()).c_str());
                     free_ancestors(&ancestors);
                     refused = true;
                     break;
                  }
               }
            }
         }

         if (node) {
            modified++;
            node.set<STN_shares>(shares);
            report.info(MSG_TREE_SETTING);
            std::string line = ancestors_path(ancestors, buffer);
            line += "=" + std::to_string(shares);
            report.info(line.c_str());
         } else {
            buffer.clear();
            report.problem(
               ocs::uti::sprintf_append(buffer, MSG_TREE_UNABLETOLACATEXINSHARETREE_S, path.c_str()).c_str());
         }
         free_ancestors(&ancestors);
      }

      DRETURN(modified);
   }

   /** @brief Delete the named leaf nodes
    *
    * The loop of the old client path, on the copy of the stored tree: the root
    * and a node with children are not deleted.
    *
    * @param root the copy of the tree
    * @param nodes the paths (`STN`, the text in `STN_name`)
    * @param report receives the lines to print
    * @return how many nodes were deleted
    */
   int
   delete_nodes(const ocs::tom::Element<ocs::tom::STN> root, const ocs::tom::ConstList<ocs::tom::STN> nodes,
                NodeReport &report) {
      DENTER(TOP_LAYER);

      int modified = 0;
      std::string buffer;
      // one name index for all paths of the request (CS-3517), kept in step with the nodes deleted below
      ocs::ShareTreeNameIndex index(root);
      for (const auto arg : nodes) {
         const char *path = arg.get<STN_name>();
         if (path == nullptr) {
            continue;
         }
         ancestors_t ancestors;
         memset(&ancestors, 0, sizeof(ancestors));
         const auto node = search_named_node_path(root, path, &ancestors, &index);
         if (!node) {
            buffer.clear();
            report.problem(ocs::uti::sprintf_append(buffer, MSG_TREE_UNABLETOLACATEXINSHARETREE_S, path).c_str());
         } else if (node.get<STN_children>()) {
            report.problem(MSG_TREE_CANTDELNODESWITHCHILD);
         } else if (ancestors.depth <= 0) {
            report.problem(MSG_TREE_CANTDELROOTNODE);
         } else {
            modified++;
            // the ancestors are nodes of the tree (STN), held untyped by ancestors_t
            const auto parent =
                    (ancestors.depth == 1)
                    ? root : ocs::tom::Element<ocs::tom::STN>::from_typed(ancestors.nodes[ancestors.depth - 2]);
            report.info(MSG_TREE_REMOVING);
            report.info(ancestors_path(ancestors, buffer));
            const auto siblings = parent.get<STN_children>();
            index.remove_leaf(node);
            siblings.erase(node);
            if (siblings.empty()) {
               parent.set<STN_children>(nullptr);
            }
         }
         free_ancestors(&ancestors);
      }

      DRETURN(modified);
   }
}

/** @brief Add, modify or delete share tree nodes, see the header
 *
 * What the client did with the tree it had fetched - the same path search, the
 * same rules, the same lines - done to a copy of the stored tree under the lock
 * and written through sge_mod_sharetree(), as "-Mstree" writes. A change made
 * by someone else between a read and a write can no longer be reverted, and
 * there is no client read RBAC could reduce.
 *
 * Two things fail now that used to exit 0: a write that qmaster refused, and
 * "-mstnode" or "-dstnode" on a cluster without a tree. A negative share value
 * refuses the whole request before anything is changed.
 *
 * @param packet the client request, for the user and host the change is logged under
 * @param task the GDI task being answered
 * @param monitor for monitoring qmaster threads
 * @param parameter the arguments ARG_NODES and ARG_OPERATION
 * @param answer_list receives one answer per line the client prints
 * @return true when at least one node was changed and the tree was written
 */
bool
qconf_sharetree_nodes_from_procedure(ocs::gdi::Packet *packet, ocs::gdi::Task *task,
                                     [[maybe_unused]] monitoring_t *monitor,
                                     const ocs::QConfActionParameter &parameter,
                                     ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   DENTER(TOP_LAYER);

   const std::string nodes_arg = parameter.get_arg(ocs::QConfActionParameter::ARG_NODES);
   const std::string operation = parameter.get_arg(ocs::QConfActionParameter::ARG_OPERATION);
   const bool add = (operation == ocs::QConfActionParameter::OP_ADD);
   const bool del = (operation == ocs::QConfActionParameter::OP_DELETE);

   /* the client never sends an incomplete request; this guards the action
    * against a caller that is not qconf */
   if (nodes_arg.empty() || (!add && !del && operation != ocs::QConfActionParameter::OP_MODIFY)) {
      answer_list_add(answer_list, MSG_QCONF_STNODEINCOMPLETE, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
      DRETURN(false);
   }

   auto nodes = ocs::tom::ListPtr<ocs::tom::STN>::from_string<STN_name>(nodes_arg.c_str(), ", ");

   /* a negative share value refuses the request before anything is changed */
   if (!del) {
      for (const auto arg : *nodes) {
         std::string path;
         int shares = 0;
         if (parse_node_shares(arg.get<STN_name>(), path, shares) && shares < 0) {
            answer_list_add(answer_list, MSG_QCONF_POSITIVE_SHARE_VALUE, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
            DRETURN(false);
         }
      }
   }

   // sge_mod_sharetree() replaces the tree in the data store below
   const auto stored = ocs::DataStore::master_list_rw<SGE_TYPE_SHARETREE>().front();
   ocs::tom::ElementPtr<ocs::tom::STN> root;
   if (stored) {
      root = stored.clone();
   } else if (add) {
      /* "-astnode" on a cluster without a tree starts one, as it did */
      root = ocs::tom::ElementPtr<ocs::tom::STN>::create();
      root->set<STN_name>("Root");
      root->set<STN_shares>(1);
   } else {
      answer_list_add(answer_list, MSG_TREE_NOSHARETREE, STATUS_EEXIST, ANSWER_QUALITY_ERROR);
      DRETURN(false);
   }

   NodeReport report;
   bool refused = false;
   const int modified = del ? delete_nodes(*root, *nodes, report)
                            : set_node_shares(*root, *nodes, add, nodes_arg.c_str(), report, refused);
   nodes.reset();

   bool ok = false;
   if (refused) {
      report.flush(answer_list, true);
   } else if (modified == 0) {
      report.flush(answer_list, true);
      answer_list_add(answer_list, MSG_TREE_NOMIDIFIEDSHARETREE, STATUS_ESEMANTIC, ANSWER_QUALITY_ERROR);
   } else {
      report.flush(answer_list, false);
      /* the reason of a refused write is what the client printed; the generic
       * confirmation is replaced by its own line, as before */
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const int ret = sge_mod_sharetree(packet, task, *root, &alp, packet->user, packet->host);
      if (ret == STATUS_OK) {
         answer_list_add(answer_list, MSG_TREE_MODIFIEDSHARETREE, STATUS_OK, ANSWER_QUALITY_INFO);
         ok = true;
      } else {
         bool reported = false;
         for (const auto aep : *alp) {
            if (aep.get<AN_status>() != STATUS_OK) {
               answer_list_add(answer_list, aep.get<AN_text>(), aep.get<AN_status>(),
                               ANSWER_QUALITY_ERROR);
               reported = true;
               break;
            }
         }
         if (!reported) {
            answer_list_add(answer_list, MSG_TREE_NOMIDIFIEDSHARETREE, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         }
      }
      alp.reset();
   }
   root.reset();

   DRETURN(ok);
}
