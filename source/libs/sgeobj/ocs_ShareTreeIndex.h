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
 * @brief Index of a share tree from (user, project) to the node a job of that pair is accounted on (CS-3453)
 */

#include <compare>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_STN.h"

namespace ocs {
   /**
    * @brief Answers ocs::ShareTree::search_user_project_node() for a whole tree from hash maps
    *
    * The linear search walks the share tree once per job, which makes the job references of a scheduling run and
    * the share tree tick O(jobs × nodes). The index walks the tree once and then answers each (user, project) pair
    * in constant time, with the very result the search gives for the root: the same node, the same parent, the same
    * fallback to the node "default", also for unusual trees (names that occur more than once, project nodes named
    * like users, a root named like a project).
    *
    * The STN_project flags have to be set (ocs::ShareTree::set_node_project_flag()) before the index is built. The
    * tree must not change while the index is used, except for leaves appended through add_leaf().
    */
   class ShareTreeIndex {
   public:
      /// a node and its parent, as ocs::ShareTree::search_user_project_node() returns them
      using Found = std::pair<ocs::tom::Element<ocs::tom::STN>, ocs::tom::Element<ocs::tom::STN>>;

      explicit ShareTreeIndex(ocs::tom::Element<ocs::tom::STN> root);

      [[nodiscard]] Found
      search(const char *username, const char *project_name);

      void
      add_leaf(ocs::tom::Element<ocs::tom::STN> parent, ocs::tom::Element<ocs::tom::STN> leaf);

   private:
      /// position of a node in the pre-order of the tree; appended leaves sort between the original nodes
      struct Key {
         uint32_t base;  ///< pre-order number of the node, for an appended leaf the last one below its parent
         uint32_t tier;  ///< 0 for an original node; for an appended leaf higher the closer its parent is to the root
         uint64_t seq;   ///< order of appending among leaves with equal base and tier
         auto operator<=>(const Key &) const = default;
      };

      /// what the index knows about one node of the tree
      struct NodeInfo {
         ocs::tom::Element<ocs::tom::STN> parent;  ///< empty for the root
         Key key;                                  ///< position of the node
         Key end;                                  ///< position of the last node of its subtree, appended ones included
         uint32_t depth;                           ///< 0 for the root
         bool original;                            ///< false for a leaf appended through add_leaf()
      };

      /// the user nodes one search for a user sees: below its root, without descending into project nodes
      using Users = std::unordered_map<std::string_view, ocs::tom::Element<ocs::tom::STN>>;

      void
      build();

      void
      number_nodes(ocs::tom::Element<ocs::tom::STN> node, ocs::tom::Element<ocs::tom::STN> parent, uint32_t depth,
                   uint32_t &pre);

      void
      collect_top(ocs::tom::Element<ocs::tom::STN> node);

      void
      collect_users(ocs::tom::Element<ocs::tom::STN> node, Users &users);

      Users &
      users_below(ocs::tom::Element<ocs::tom::STN> node);

      Found
      search_users(const Users &users, const char *username) const;

      void
      record_user(Users &users, ocs::tom::Element<ocs::tom::STN> node);

      ocs::tom::Element<ocs::tom::STN> root_;
      std::unordered_map<const ocs::tom::ElementData *, NodeInfo> nodes_;
      /// users seen from the root
      Users top_users_;
      /// per name, in pre-order, the nodes a search for a project of that name compares
      std::unordered_map<std::string_view, std::vector<ocs::tom::Element<ocs::tom::STN>>> candidates_;
      /// users seen from a node matching a project, built when first asked for
      std::unordered_map<const ocs::tom::ElementData *, Users> project_users_;
      uint64_t seq_{0};
      bool stale_{false};
   };
}
