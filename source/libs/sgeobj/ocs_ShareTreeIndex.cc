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
 * @brief Index of a share tree from (user, project) to the node a job of that pair is accounted on (CS-3453)
 *
 * What the index has to reproduce, read off ocs::ShareTree::search_user_project_node(root, user, project, root):
 * - Without a project the search returns the first node in pre-order named like the user. It does not descend
 *   into project nodes (STN_project set) other than the root and does not compare their names. If there is none,
 *   the same search is done for "default".
 * - With a project it walks the same way, but also compares the names of project nodes, and stops at every node
 *   named like the project (a candidate) without descending into it. A candidate without a children list is the
 *   result. Below any other candidate the search for the user is done as above, with the candidate as root; if it
 *   finds nothing, the walk goes on after the candidate's subtree. There is no fallback to "default" at the root.
 * - The second element of the result is always the parent of the node found, empty for the root.
 */

#include <algorithm>
#include <cstring>
#include <limits>

#include "uti/sge_rmon_macros.h"

#include "ocs_ShareTreeIndex.h"

namespace {
   constexpr auto DEFAULT_NODE_NAME = "default";
}

/**
 * @brief Build the index of a share tree
 *
 * @param root the root of the share tree, may be an empty handle; the STN_project flags must be set
 */
ocs::ShareTreeIndex::ShareTreeIndex(const ocs::tom::Element<ocs::tom::STN> root) : root_(root) {
   DENTER(BASIS_LAYER);
   build();
   DRETURN_VOID;
}

/**
 * @brief (Re)build all maps from the current tree
 */
void
ocs::ShareTreeIndex::build() {
   DENTER(BASIS_LAYER);

   nodes_.clear();
   top_users_.clear();
   candidates_.clear();
   project_users_.clear();
   seq_ = 0;
   stale_ = false;

   if (root_) {
      uint32_t pre = 0;
      number_nodes(root_, nullptr, 0, pre);
      collect_top(root_);
   }

   DRETURN_VOID;
}

/**
 * @brief Record parent, pre-order position, end of subtree and depth of a node and its subtree
 *
 * @param node the node
 * @param parent the parent of the node, empty for the root
 * @param depth the depth of the node
 * @param[in,out] pre the next free pre-order number
 */
void
ocs::ShareTreeIndex::number_nodes(const ocs::tom::Element<ocs::tom::STN> node,
                                  const ocs::tom::Element<ocs::tom::STN> parent, const uint32_t depth, uint32_t &pre) {
   const Key key{pre++, 0, 0};
   for (const auto child : node.get<STN_children>()) {
      number_nodes(child, node, depth + 1, pre);
   }
   // the end lies behind every leaf appended to this node or to a node of its subtree, see add_leaf()
   const Key end{pre - 1, std::numeric_limits<uint32_t>::max() - depth, std::numeric_limits<uint64_t>::max()};
   nodes_[node.raw()] = NodeInfo{parent, key, end, depth, true};
}

/**
 * @brief Record the nodes a search from the root compares: users and candidates for projects
 *
 * The root and nodes that are no project nodes are descended into; a project node is a candidate only.
 *
 * @param node the node to record
 */
void
ocs::ShareTreeIndex::collect_top(const ocs::tom::Element<ocs::tom::STN> node) {
   const bool descend = node == root_ || !node.get<STN_project>();
   if (const char *name = node.get<STN_name>(); name != nullptr) {
      candidates_[name].push_back(node);
      if (descend) {
         top_users_.try_emplace(name, node);
      }
   }
   if (descend) {
      for (const auto child : node.get<STN_children>()) {
         collect_top(child);
      }
   }
}

/**
 * @brief Record the user nodes of a subtree in pre-order, without descending into project nodes
 *
 * @param node the root of the subtree, recorded even if it is a project node
 * @param[in,out] users receives each name the first time it is seen
 */
void
ocs::ShareTreeIndex::collect_users(const ocs::tom::Element<ocs::tom::STN> node, Users &users) {
   if (const char *name = node.get<STN_name>(); name != nullptr) {
      users.try_emplace(name, node);
   }
   for (const auto child : node.get<STN_children>()) {
      if (!child.get<STN_project>()) {
         collect_users(child, users);
      }
   }
}

/**
 * @brief The users a search for a user sees from a node, built on first use
 *
 * @param node the root or a candidate of a project search
 * @return the users seen from the node
 */
ocs::ShareTreeIndex::Users &
ocs::ShareTreeIndex::users_below(const ocs::tom::Element<ocs::tom::STN> node) {
   if (node == root_) {
      return top_users_;
   }
   auto [it, inserted] = project_users_.try_emplace(node.raw());
   if (inserted) {
      collect_users(node, it->second);
   }
   return it->second;
}

/**
 * @brief Look a user up in a set of users, falling back to "default"
 *
 * @param users the users seen from the root of the search
 * @param username the user, may be nullptr
 * @return the node and its parent; empty handles if neither the user nor "default" is there
 */
ocs::ShareTreeIndex::Found
ocs::ShareTreeIndex::search_users(const Users &users, const char *username) const {
   if (username == nullptr) {
      return {};
   }
   auto it = users.find(username);
   if (it == users.end() && strcmp(username, DEFAULT_NODE_NAME) != 0) {
      it = users.find(DEFAULT_NODE_NAME);
   }
   if (it == users.end()) {
      return {};
   }
   return {it->second, nodes_.at(it->second.raw()).parent};
}

/**
 * @brief Find the share tree node of a (user, project) pair
 *
 * Called once per job, hence without DENTER.
 *
 * @param username the user, may be nullptr
 * @param project_name the project, may be nullptr
 * @return what ocs::ShareTree::search_user_project_node(root, username, project_name, root) returns: the node,
 *         empty if there is none, and its parent, empty for the root
 */
ocs::ShareTreeIndex::Found
ocs::ShareTreeIndex::search(const char *username, const char *project_name) {
   if (!root_ || (username == nullptr && project_name == nullptr)) {
      return {};
   }
   if (stale_) {
      build();
   }
   if (project_name == nullptr) {
      return search_users(top_users_, username);
   }

   const auto it = candidates_.find(project_name);
   if (it == candidates_.end()) {
      return {};
   }
   // a candidate whose search failed hides the candidates of its subtree: the walk goes on after it
   bool skipping = false;
   Key skip_end{};
   for (const auto candidate : it->second) {
      const NodeInfo &info = nodes_.at(candidate.raw());
      if (skipping && info.key <= skip_end) {
         continue;
      }
      if (!candidate.get<STN_children>()) {
         return {candidate, info.parent};
      }
      if (auto found = search_users(users_below(candidate), username); found.first) {
         return found;
      }
      skipping = true;
      skip_end = info.end;
   }
   return {};
}

/**
 * @brief Record a node in a set of users unless an earlier node of the same name is there
 *
 * @param[in,out] users the users
 * @param node the node, already known to the index
 */
void
ocs::ShareTreeIndex::record_user(Users &users, const ocs::tom::Element<ocs::tom::STN> node) {
   const char *name = node.get<STN_name>();
   if (name == nullptr) {
      return;
   }
   if (auto [it, inserted] = users.try_emplace(name, node);
       !inserted && nodes_.at(node.raw()).key < nodes_.at(it->second.raw()).key) {
      it->second = node;
   }
}

/**
 * @brief Make a leaf known that was appended as the last child of a node
 *
 * The leaf (the temporary copy of "default" the scheduler makes for a user) must have no children. A leaf
 * appended to a node the index does not know as an original node makes the next search rebuild the index.
 *
 * @param parent the node the leaf was appended to
 * @param leaf the leaf
 */
void
ocs::ShareTreeIndex::add_leaf(const ocs::tom::Element<ocs::tom::STN> parent,
                              const ocs::tom::Element<ocs::tom::STN> leaf) {
   DENTER(BASIS_LAYER);

   const auto pit = nodes_.find(parent.raw());
   if (stale_ || pit == nodes_.end() || !pit->second.original || leaf.get<STN_children>()) {
      stale_ = true;
      DRETURN_VOID;
   }
   const NodeInfo &pinfo = pit->second;

   // behind the whole subtree of the parent, behind leaves appended deeper below and to the parent before,
   // ahead of leaves appended to an ancestor whose subtree ends at the same node
   const Key key{pinfo.end.base, std::numeric_limits<uint32_t>::max() - pinfo.depth, ++seq_};
   nodes_[leaf.raw()] = NodeInfo{parent, key, key, pinfo.depth + 1, false};

   // every set of users that sees the parent sees the leaf: walk up until a project node hides the path
   const bool leaf_is_project = leaf.get<STN_project>() != 0;
   for (auto node = parent; node;) {
      if (node == root_) {
         if (!leaf_is_project) {
            record_user(top_users_, leaf);
         }
         if (const char *name = leaf.get<STN_name>(); name != nullptr) {
            auto &list = candidates_[name];
            list.insert(std::ranges::upper_bound(list, key, {},
                                                 [this](const auto n) { return nodes_.at(n.raw()).key; }),
                        leaf);
         }
         break;
      }
      if (const auto uit = project_users_.find(node.raw()); uit != project_users_.end() && !leaf_is_project) {
         record_user(uit->second, leaf);
      }
      if (node.get<STN_project>()) {
         break;
      }
      node = nodes_.at(node.raw()).parent;
   }

   DRETURN_VOID;
}
