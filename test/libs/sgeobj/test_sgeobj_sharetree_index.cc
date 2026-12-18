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
 * @brief Unit tests for the share tree index (user, project) -> node in `libs/sgeobj` (CS-3453)
 *
 * The index has to give exactly what ocs::ShareTree::search_user_project_node() gives for the root. The tests
 * compare both on many random trees, built from small name pools so that names repeat: users named like projects
 * or groups, project nodes with and without children, "default" leaves and inner nodes, a root named like a user
 * or a project.
 */

#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "basis_types.h"
#include "sgeobj/ocs_ShareTree.h"
#include "sgeobj/ocs_ShareTreeIndex.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_FieldException.h"
#include "tom/ocs_List.h"

#include "ocs_module_test.h"

namespace {
   const std::vector<std::string> USERS = {"u0", "u1", "u2", "u3", "u4", "u5"};
   const std::vector<std::string> PROJECTS = {"p0", "p1", "p2"};
   const std::vector<std::string> GROUPS = {"g0", "g1", "g2"};

   /// the names a node of a random tree gets; users and "default" more often, to make leaves of them
   const std::vector<std::string> NODE_NAMES = {"u0", "u1", "u2", "u3", "u4", "u5", "u0", "u1", "u2", "u3",
                                                "p0", "p1", "p2", "g0", "g1", "g2", "default", "default"};

   /// the user names asked for: the pool, a user named like a project (a project node is never a hit for it),
   /// "default", an unknown user and nullptr (empty string here)
   const std::vector<std::string> ASKED_USERS = {"u0", "u1", "u2", "u3", "u4", "u5", "p1", "default", "nobody", ""};

   /// the project names asked for: the projects, groups (no project nodes), an unknown name and nullptr (empty)
   const std::vector<std::string> ASKED_PROJECTS = {"p0", "p1", "p2", "g0", "g1", "u1", "default", "none", ""};

   /**
    * @brief Text of a node for a message: its name, or "-" for an empty handle
    * @param node the node
    * @return the text
    */
   std::string
   text(const ocs::tom::Element<ocs::tom::STN> node) {
      if (!node) {
         return "-";
      }
      const char *name = node.get<STN_name>();
      return name != nullptr ? name : "(null)";
   }

   /**
    * @brief Is a name already used by a child of a node?
    * @param node the node
    * @param name the name
    * @return true if a child has that name
    */
   bool
   has_child(const ocs::tom::Element<ocs::tom::STN> node, const std::string &name) {
      for (const auto child : node.get<STN_children>()) {
         if (name == child.get<STN_name>()) {
            return true;
         }
      }
      return false;
   }

   /**
    * @brief Add random children below a node, siblings with distinct names as a valid share tree has them
    *
    * @param node the node
    * @param depth the depth of the node
    * @param rng the generator
    */
   void
   add_children(const ocs::tom::Element<ocs::tom::STN> node, const int depth, std::mt19937 &rng) {
      if (depth >= 4) {
         return;
      }
      const int children = std::uniform_int_distribution<int>(0, depth == 0 ? 6 : 4)(rng);
      if (children == 0) {
         // sometimes a children list that exists and is empty: a candidate with it is no leaf for the search
         if (std::uniform_int_distribution<int>(0, 5)(rng) == 0) {
            [[maybe_unused]] const auto empty = node.get_or_create<STN_children>();
         }
         return;
      }
      for (int i = 0; i < children; i++) {
         const auto &name = NODE_NAMES[std::uniform_int_distribution<size_t>(0, NODE_NAMES.size() - 1)(rng)];
         if (has_child(node, name)) {
            continue;
         }
         const auto child = node.emplace_back_in<STN_children, STN_name>(name.c_str());
         if (std::uniform_int_distribution<int>(0, 2)(rng) != 0) {
            add_children(child, depth + 1, rng);
         }
      }
   }

   /**
    * @brief Build a random share tree with the project flags set
    *
    * @param rng the generator
    * @param projects the project list the flags come from
    * @return the root
    */
   ocs::tom::ElementPtr<ocs::tom::STN>
   random_tree(std::mt19937 &rng, const ocs::tom::ConstList<ocs::tom::PR> projects) {
      auto root = ocs::tom::ElementPtr<ocs::tom::STN>::create();
      // mostly "Root", now and then the name of a user, a project or "default"
      const int pick = std::uniform_int_distribution<int>(0, 9)(rng);
      root->set<STN_name>(pick < 7 ? "Root" : pick == 7 ? "u1" : pick == 8 ? "p1" : "default");
      add_children(*root, 0, rng);
      ocs::ShareTree::set_node_project_flag(*root, projects);
      return root;
   }

   /**
    * @brief Compare the index with the search for one pair
    *
    * @param index the index
    * @param root the root of the tree
    * @param user the user, empty for nullptr
    * @param project the project, empty for nullptr
    * @param tree the number of the tree, for the message
    * @param[in,out] mismatches counts the pairs where the index differs; the first ten are printed
    * @return the result of the search
    */
   ocs::ShareTreeIndex::Found
   compare(ocs::ShareTreeIndex &index, const ocs::tom::Element<ocs::tom::STN> root, const std::string &user,
           const std::string &project, const int tree, int &mismatches) {
      const char *u = user.empty() ? nullptr : user.c_str();
      const char *p = project.empty() ? nullptr : project.c_str();
      const auto expected = ocs::ShareTree::search_user_project_node(root, u, p, root);
      const auto got = index.search(u, p);
      if (expected.first != got.first || expected.second != got.second) {
         if (mismatches++ < 10) {
            printf("tree %d, user %s, project %s: search %s/%s, index %s/%s\n", tree, u ? u : "(nullptr)",
                   p ? p : "(nullptr)", text(expected.first).c_str(), text(expected.second).c_str(),
                   text(got.first).c_str(), text(got.second).c_str());
         }
      }
      return expected;
   }

   /**
    * @brief The project list the project flags are set from
    * @param with_default true to add a project named "default": its nodes are project nodes then, and so are the
    *        temporary copies of them
    * @return the list
    */
   ocs::tom::ListPtr<ocs::tom::PR>
   project_list(const bool with_default = false) {
      auto projects = ocs::tom::ListPtr<ocs::tom::PR>::create("projects");
      for (const auto &name : PROJECTS) {
         projects->emplace_back<PR_name>(name.c_str());
      }
      if (with_default) {
         projects->emplace_back<PR_name>("default");
      }
      return projects;
   }
}

/**
 * @brief On random trees the index gives for every pair what the search gives (the share tree tick)
 * @return nothing; CHECK records the results
 */
static void
test_static_trees() {
   const auto projects = project_list();
   std::mt19937 rng(3453);
   int mismatches = 0;
   int found = 0;
   int via_default = 0;
   for (int tree = 0; tree < 3000; tree++) {
      const auto root = random_tree(rng, *projects);
      ocs::ShareTreeIndex index(*root);
      for (const auto &user : ASKED_USERS) {
         for (const auto &project : ASKED_PROJECTS) {
            const auto result = compare(index, *root, user, project, tree, mismatches);
            if (result.first) {
               found++;
               if (strcmp(result.first.get<STN_name>(), "default") == 0) {
                  via_default++;
               }
            }
         }
      }
   }
   printf("static trees: %d pairs found, %d of them on default, %d mismatches\n", found, via_default, mismatches);
   CHECK(1, "the index gives the node and the parent the search gives, for every pair of every tree", mismatches == 0);
   CHECK(2, "the trees exercise found nodes and the fallback to default", found > 10000 && via_default > 1000);
}

/**
 * @brief The index stays equal to the search while temporary copies of "default" are appended (the scheduler)
 *
 * Every pair is looked up in random order. Where the result is a "default" node with a parent and a user is
 * given, a copy of it named after the user and without children is appended to the parent, as
 * sge_set_job_refs() does, and made known to the index. As there, the copy is appended also where the parent
 * has a project node of that name (a user named like a project); only a debug build refuses the duplicate key,
 * and the scheduler would fail there as well, so the pair is left out then. Every fourth tree has a project
 * named "default", so that copies of project nodes occur.
 *
 * @return nothing; CHECK records the results
 */
static void
test_temporary_copies() {
   const auto projects = project_list();
   const auto projects_with_default = project_list(true);
   std::mt19937 rng(1329);
   int mismatches = 0;
   int copies = 0;
   int project_copies = 0;
   int beside_namesake = 0;
   for (int tree = 0; tree < 3000; tree++) {
      const auto root = random_tree(rng, tree % 4 == 3 ? *projects_with_default : *projects);
      ocs::ShareTreeIndex index(*root);
      for (int query = 0; query < 60; query++) {
         const auto &user = ASKED_USERS[std::uniform_int_distribution<size_t>(0, ASKED_USERS.size() - 1)(rng)];
         const auto &project =
               ASKED_PROJECTS[std::uniform_int_distribution<size_t>(0, ASKED_PROJECTS.size() - 1)(rng)];
         const auto [node, parent] = compare(index, *root, user, project, tree, mismatches);
         if (!user.empty() && node && parent && strcmp(node.get<STN_name>(), "default") == 0) {
            const bool namesake = has_child(parent, user);
            auto copy = node.clone();
            copy->set<STN_name>(user.c_str());
            copy->set<STN_children>(nullptr);
            copy->set<STN_temp>(1);
            try {
               const auto leaf = parent.get<STN_children>().push_back(std::move(copy));
               index.add_leaf(parent, leaf);
            } catch (const ocs::tom::FieldException &e) {
               if (e.reason() != ocs::tom::FieldException::Reason::DuplicateKey) {
                  throw;
               }
               continue;
            }
            copies++;
            project_copies += node.get<STN_project>() ? 1 : 0;
            beside_namesake += namesake ? 1 : 0;
         }
      }
      // after the copies every pair once more
      for (const auto &user : ASKED_USERS) {
         for (const auto &project : ASKED_PROJECTS) {
            compare(index, *root, user, project, tree, mismatches);
         }
      }
   }
   printf("temporary copies: %d appended, %d of project nodes, %d beside a node of the same name, %d mismatches\n",
          copies, project_copies, beside_namesake, mismatches);
   CHECK(3, "with temporary copies appended the index gives what the search gives", mismatches == 0);
   CHECK(4, "the trees exercise the temporary copies, also of project nodes", copies > 1000 && project_copies > 10);
}

/**
 * @brief Empty trees and pairs without names
 * @return nothing; CHECK records the results
 */
static void
test_edge_cases() {
   ocs::ShareTreeIndex empty(nullptr);
   const auto none = empty.search("u0", "p0");
   CHECK(5, "an index of no tree finds nothing", !none.first && !none.second);

   auto root = ocs::tom::ElementPtr<ocs::tom::STN>::create();
   root->set<STN_name>("Root");
   const auto def = root->emplace_back_in<STN_children, STN_name>("default");
   ocs::ShareTreeIndex index(*root);
   const auto nothing = index.search(nullptr, nullptr);
   CHECK(6, "a pair without user and project finds nothing", !nothing.first);
   const auto fallback = index.search("u0", nullptr);
   CHECK(7, "an unknown user gets the default node and the root as parent",
         fallback.first == def && fallback.second == *root);

   // a leaf with children makes the index rebuild itself on the next search
   auto copy = def.clone();
   copy->set<STN_name>("u0");
   copy->emplace_back_in<STN_children, STN_name>("u1");
   const auto leaf = root->get<STN_children>().push_back(std::move(copy));
   index.add_leaf(*root, leaf);
   const auto rebuilt = index.search("u1", nullptr);
   CHECK(8, "after a leaf with children the index finds the nodes below it", rebuilt.first && rebuilt.second == leaf);
}

// ---------------------------------------------------------------------------

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"STIDX-01", "the index answers like the search on static trees (CS-3453)",
       "ocs::ShareTreeIndex::search() gives the node and parent ocs::ShareTree::search_user_project_node() gives",
       {"build 3000 random trees with repeating names", "look up every pair of user and project in both ways"},
       "both give the same node and the same parent for every pair",
       {}, {1, 2}, test_static_trees},
      {"STIDX-02", "the index follows the temporary copies of default (CS-3453)",
       "copies of default appended as the scheduler does it are found by the index as by the search",
       {"build 3000 random trees", "look up random pairs, append a copy of default for a user where found",
        "look up every pair once more"},
       "both give the same node and the same parent for every pair",
       {}, {3, 4}, test_temporary_copies},
      {"STIDX-03", "edge cases of the index (CS-3453)",
       "no tree, no names, fallback to default, a leaf with children",
       {"search an index of no tree", "search without names", "search an unknown user",
        "append a leaf with children and search below it"},
       "nothing is found where nothing is there, the fallback and the rebuild work",
       {}, {5, 6, 7, 8}, test_edge_cases},
   });
}
