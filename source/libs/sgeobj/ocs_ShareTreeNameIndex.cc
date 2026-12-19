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
 * @brief Index of a share tree from a node name to the nodes of that name, for the path search (CS-3517)
 *
 * The position of a node is the list of its positions in the children lists from the root down (the root has the
 * empty list). Compared lexicographically these lists give the pre-order, and the nodes of a subtree are exactly
 * the nodes whose list starts with the list of the subtree's root. A leaf appended to a children list gets a
 * position behind every position given out in that list before, so neither appending nor removing a leaf changes
 * the order of the other nodes.
 */

#include <algorithm>

#include "uti/sge_rmon_macros.h"

#include "ocs_ShareTreeNameIndex.h"

/**
 * @brief Create the index of a share tree; it is built on its first use
 *
 * @param root the root of the share tree, may be an empty handle
 */
ocs::ShareTreeNameIndex::ShareTreeNameIndex(const ocs::tom::Element<ocs::tom::STN> root) : root_(root) {
}

/**
 * @brief (Re)build the index from the current tree
 */
void
ocs::ShareTreeNameIndex::build() {
   DENTER(BASIS_LAYER);

   nodes_.clear();
   by_name_.clear();
   if (root_) {
      record(root_, nullptr, 0);
   }
   built_ = true;

   DRETURN_VOID;
}

/**
 * @brief Record a node and its subtree
 *
 * @param node the node
 * @param parent what the index knows about the parent of the node, nullptr for the root
 * @param position the position of the node in the children list of its parent; ignored for the root
 */
void
ocs::ShareTreeNameIndex::record(const ocs::tom::Element<ocs::tom::STN> node, const NodeInfo *parent,
                                const uint32_t position) {
   // references to the elements of an unordered_map stay valid when it grows
   NodeInfo &info = nodes_[node.raw()];
   info.node = node;
   info.parent = parent;
   const char *name = node.get<STN_name>();
   info.name = name != nullptr ? name : "";
   info.key.clear();
   if (parent != nullptr) {
      info.key = parent->key;
      info.key.push_back(position);
   }
   info.next_child = 0;

   // a node without a name matches no path component
   if (name != nullptr) {
      auto &nodes = by_name_[info.name];
      const auto pos = std::upper_bound(nodes.begin(), nodes.end(), &info,
                                        [](const NodeInfo *a, const NodeInfo *b) { return a->key < b->key; });
      nodes.insert(pos, &info);
   }

   for (const auto child : node.get<STN_children>()) {
      record(child, &info, info.next_child++);
   }
}

/**
 * @brief Whether a node is a node of the indexed tree
 *
 * @param node the node
 * @return true when the index knows the node
 */
bool
ocs::ShareTreeNameIndex::knows(const ocs::tom::Element<ocs::tom::STN> node) {
   if (!built_) {
      build();
   }
   return node && nodes_.contains(node.raw());
}

/**
 * @brief Hand out the candidates of a "." path step, in the order the linear search tries them
 *
 * The candidates are the nodes named @p name below @p below (not @p below itself) that have no other node of
 * that name between them and @p below - the linear search does not descend into a node it matched.
 *
 * @param below the node the previous path component matched; must be known to the index (knows())
 * @param name the path component
 * @param visit called per candidate, in pre-order, until it returns true
 * @return true when @p visit returned true
 */
bool
ocs::ShareTreeNameIndex::for_each_below(const ocs::tom::Element<ocs::tom::STN> below, const char *name,
                                        const Visitor &visit) {
   if (!built_) {
      build();
   }
   const auto bit = nodes_.find(below.raw());
   const auto nit = by_name_.find(name != nullptr ? name : "");
   if (bit == nodes_.end() || nit == by_name_.end() || name == nullptr) {
      return false;
   }
   const NodeInfo *binfo = &bit->second;
   const auto &nodes = nit->second;
   const auto &bkey = binfo->key;

   auto it = std::lower_bound(nodes.begin(), nodes.end(), bkey,
                              [](const NodeInfo *a, const std::vector<uint32_t> &k) { return a->key < k; });
   for (; it != nodes.end(); ++it) {
      const NodeInfo *info = *it;
      // the nodes of the subtree of below are the ones whose position starts with the position of below
      if (info->key.size() < bkey.size() || !std::equal(bkey.begin(), bkey.end(), info->key.begin())) {
         break;
      }
      if (info == binfo) {
         continue;
      }
      bool nested = false;
      for (const NodeInfo *p = info->parent; p != nullptr && p != binfo; p = p->parent) {
         if (p->name == info->name) {
            nested = true;
            break;
         }
      }
      if (!nested && visit(info->node)) {
         return true;
      }
   }
   return false;
}

/**
 * @brief Append the nodes between two nodes to a chain
 *
 * @param below a node known to the index
 * @param node a node of the subtree of @p below
 * @param[in,out] chain receives the nodes below @p below down to @p node, @p node included, top down
 */
void
ocs::ShareTreeNameIndex::path_between(const ocs::tom::Element<ocs::tom::STN> below,
                                      const ocs::tom::Element<ocs::tom::STN> node,
                                      std::vector<ocs::tom::Element<ocs::tom::STN>> &chain) const {
   const auto start = chain.size();
   const auto nit = nodes_.find(node.raw());
   for (const NodeInfo *p = nit != nodes_.end() ? &nit->second : nullptr; p != nullptr && p->node != below;
        p = p->parent) {
      chain.push_back(p->node);
   }
   std::reverse(chain.begin() + static_cast<std::ptrdiff_t>(start), chain.end());
}

/**
 * @brief Record a leaf that was appended to the children list of a node
 *
 * @param parent the node the leaf was appended to
 * @param leaf the leaf, the last element of the children list of @p parent
 */
void
ocs::ShareTreeNameIndex::add_leaf(const ocs::tom::Element<ocs::tom::STN> parent,
                                  const ocs::tom::Element<ocs::tom::STN> leaf) {
   if (!built_) {
      // the first use builds the index from the tree that has the leaf already
      return;
   }
   const auto pit = nodes_.find(parent.raw());
   if (pit == nodes_.end()) {
      // not a node of the indexed tree: give up the index, the next use builds it again
      built_ = false;
      return;
   }
   record(leaf, &pit->second, pit->second.next_child++);
}

/**
 * @brief Forget a leaf before it is removed from the tree
 *
 * @param leaf the leaf
 */
void
ocs::ShareTreeNameIndex::remove_leaf(const ocs::tom::Element<ocs::tom::STN> leaf) {
   if (!built_) {
      return;
   }
   const auto it = nodes_.find(leaf.raw());
   if (it == nodes_.end()) {
      return;
   }
   if (leaf.get<STN_children>()) {
      // not a leaf: the index would keep its subtree, the next use builds it again
      built_ = false;
      return;
   }
   if (const auto nit = by_name_.find(it->second.name); nit != by_name_.end()) {
      std::erase(nit->second, &it->second);
   }
   nodes_.erase(it);
}
