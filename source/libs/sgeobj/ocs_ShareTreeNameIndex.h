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
 * @brief Index of a share tree from a node name to the nodes of that name, for the path search (CS-3517)
 */

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_STN.h"

namespace ocs {
   /**
    * @brief Answers the "." step of a share tree path ("any depth below") without walking the subtree
    *
    * A path component after "." may name a node at any depth below the node the previous component matched. The
    * linear search walks that subtree in pre-order, stops at every node of the name (a candidate) without
    * descending into it, and tries the rest of the path from each candidate in turn. The index keeps, per name, the
    * nodes of that name sorted in pre-order and hands out exactly these candidates in exactly that order, so the
    * result of a path search does not depend on whether it uses the index.
    *
    * The index is built on its first use. The tree must not change while the index is used, except for leaves
    * appended at the end of a children list (add_leaf()) and leaves removed (remove_leaf()).
    */
   class ShareTreeNameIndex {
   public:
      /// called per candidate; returns true to stop
      using Visitor = std::function<bool(ocs::tom::Element<ocs::tom::STN>)>;

      explicit ShareTreeNameIndex(ocs::tom::Element<ocs::tom::STN> root);

      [[nodiscard]] bool
      knows(ocs::tom::Element<ocs::tom::STN> node);

      bool
      for_each_below(ocs::tom::Element<ocs::tom::STN> below, const char *name, const Visitor &visit);

      void
      path_between(ocs::tom::Element<ocs::tom::STN> below, ocs::tom::Element<ocs::tom::STN> node,
                   std::vector<ocs::tom::Element<ocs::tom::STN>> &chain) const;

      void
      add_leaf(ocs::tom::Element<ocs::tom::STN> parent, ocs::tom::Element<ocs::tom::STN> leaf);

      void
      remove_leaf(ocs::tom::Element<ocs::tom::STN> leaf);

   private:
      /// what the index knows about one node of the tree
      struct NodeInfo {
         ocs::tom::Element<ocs::tom::STN> node;  ///< the node
         const NodeInfo *parent;                 ///< nullptr for the root
         std::string name;                       ///< the node's name, empty for a node without one
         std::vector<uint32_t> key;              ///< the positions in the children lists from the root down, pre-order
         uint32_t next_child;                    ///< the position the next appended child gets
      };

      void
      build();

      void
      record(ocs::tom::Element<ocs::tom::STN> node, const NodeInfo *parent, uint32_t position);

      ocs::tom::Element<ocs::tom::STN> root_;
      bool built_{false};
      /// every node, by its element
      std::unordered_map<const ocs::tom::ElementData *, NodeInfo> nodes_;
      /// per name the nodes of that name, sorted by NodeInfo::key
      std::unordered_map<std::string, std::vector<const NodeInfo *>> by_name_;
   };
}
