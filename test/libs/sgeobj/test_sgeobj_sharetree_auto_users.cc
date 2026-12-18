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
 * @brief Unit tests for ocs::ShareTree::add_all_auto_users() in `libs/sgeobj` (CS-3504)
 *
 * add_all_auto_users() resolves the "default" nodes of the share tree to temporary user nodes before the share
 * tree is printed (sge_share_mon, the sharelog). It used to search the whole tree once per user and project;
 * now it answers the searches from an ocs::ShareTreeIndex. The tests run the former implementation, kept here
 * as the reference, and the library function on copies of many random trees and compare the resulting trees
 * node by node: same nodes, same order, same names, same temp and project flags. The trees are built from small
 * name pools so that names repeat: users named like projects, project nodes with and without children,
 * "default" leaves and inner nodes, a root named like a user or a project, projects with acl and xacl.
 */

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "basis_types.h"
#include "sgeobj/ocs_ShareTree.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "sgeobj/tom/ocs_tom_UE.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_UU.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_FieldException.h"
#include "tom/ocs_List.h"

#include "ocs_module_test.h"

namespace {
   constexpr auto DEFAULT_NODE_NAME = "default";

   /// the names a node of a random tree gets; users and "default" more often, to make leaves of them
   const std::vector<std::string> NODE_NAMES = {"u0", "u1", "u2", "u3", "u4", "u5", "u0", "u1", "u2", "u3",
                                                "p0", "p1", "p2", "g0", "g1", "g2", "default", "default",
                                                "default"};

   /// the user names a user list is drawn from: users, a user named like a project, a group and "default"
   const std::vector<std::string> USER_NAMES = {"u0", "u1", "u2", "u3", "u4", "u5", "u6", "u7", "p1", "g0",
                                                "default"};

   /**
    * @brief The former add_auto_user(): a temporary copy of default for a user, found by the tree search
    *
    * @param node the root of the share tree
    * @param user_name the user
    * @param proj_name the project, nullptr outside of projects
    */
   void
   reference_add_auto_user(const ocs::tom::Element<ocs::tom::STN> node, const char *user_name,
                           const char *proj_name) {
      if (const auto default_node = ocs::ShareTree::search_user_project_node(node, user_name, proj_name, node).first;
          default_node && !strcmp(DEFAULT_NODE_NAME, default_node.get<STN_name>())) {
         auto tmp_node = default_node.clone();
         tmp_node->set<STN_name>(user_name);
         tmp_node->set<STN_children>(nullptr);
         tmp_node->set<STN_temp>(1);
         default_node.get_or_create<STN_children>("display").push_back(std::move(tmp_node));
      }
   }

   /**
    * @brief The former add_all_auto_users(), with a tree search per user and project
    *
    * @param node the root of the share tree
    * @param user_list the users (UU)
    * @param project_list the projects (PR)
    * @param acl_list the usersets (US)
    */
   void
   reference_add_all_auto_users(const ocs::tom::Element<ocs::tom::STN> node,
                                const ocs::tom::ConstList<ocs::tom::UU> user_list,
                                const ocs::tom::ConstList<ocs::tom::PR> project_list,
                                const ocs::tom::ConstList<ocs::tom::US> acl_list) {
      ocs::ShareTree::set_node_project_flag(node, project_list);

      for (const auto project : project_list) {
         if (const char *proj_name = project.get<PR_name>();
             ocs::ShareTree::search_user_project_node(node, DEFAULT_NODE_NAME, proj_name, node).first) {
            const auto xacl = project.get<PR_xacl>();
            const auto acl = project.get<PR_acl>();
            for (const auto user : user_list) {
               if (const char *user_name = user.get<UU_name>();
                   sge_has_access_(user_name, nullptr, nullptr, acl, xacl, acl_list)) {
                  reference_add_auto_user(node, user_name, proj_name);
               }
            }
         }
      }

      if (ocs::ShareTree::search_user_project_node(node, DEFAULT_NODE_NAME, nullptr, node).first) {
         for (const auto user : user_list) {
            reference_add_auto_user(node, user.get<UU_name>(), nullptr);
         }
      }
   }

   /**
    * @brief Text of a subtree: name, temp and project flag and shares of every node, in pre-order
    *
    * @param node the root of the subtree
    * @param[in,out] out the text is appended here
    */
   void
   dump(const ocs::tom::Element<ocs::tom::STN> node, std::string &out) {
      const char *name = node.get<STN_name>();
      out += name != nullptr ? name : "(null)";
      out += '/' + std::to_string(node.get<STN_temp>()) + '/' + std::to_string(node.get<STN_project>()) + '/' +
             std::to_string(node.get<STN_shares>());
      if (const auto children = node.get<STN_children>(); children) {
         out += '(';
         for (const auto child : children) {
            dump(child, out);
            out += ',';
         }
         out += ')';
      }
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
         // sometimes a children list that exists and is empty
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
         child.set<STN_shares>(std::uniform_int_distribution<int>(1, 100)(rng));
         if (std::uniform_int_distribution<int>(0, 2)(rng) != 0) {
            add_children(child, depth + 1, rng);
         }
      }
   }

   /**
    * @brief Build a random share tree
    *
    * @param rng the generator
    * @return the root
    */
   ocs::tom::ElementPtr<ocs::tom::STN>
   random_tree(std::mt19937 &rng) {
      auto root = ocs::tom::ElementPtr<ocs::tom::STN>::create();
      // mostly "Root", now and then the name of a user, a project or "default"
      const int pick = std::uniform_int_distribution<int>(0, 9)(rng);
      root->set<STN_name>(pick < 7 ? "Root" : pick == 7 ? "u1" : pick == 8 ? "p1" : "default");
      add_children(*root, 0, rng);
      return root;
   }

   /**
    * @brief A random user list: a random selection of the pool in random order
    *
    * @param rng the generator
    * @return the list
    */
   ocs::tom::ListPtr<ocs::tom::UU>
   random_users(std::mt19937 &rng) {
      auto names = USER_NAMES;
      std::shuffle(names.begin(), names.end(), rng);
      auto users = ocs::tom::ListPtr<ocs::tom::UU>::create("users");
      for (const auto &name : names) {
         if (std::uniform_int_distribution<int>(0, 3)(rng) != 0) {
            users->emplace_back<UU_name>(name.c_str());
         }
      }
      return users;
   }

   /**
    * @brief The usersets: a0 holds u0, u1, u2 and p1, a1 holds u3, u4 and default
    * @return the list
    */
   ocs::tom::ListPtr<ocs::tom::US>
   usersets() {
      auto list = ocs::tom::ListPtr<ocs::tom::US>::create("usersets");
      const auto a0 = list->emplace_back<US_name>("a0");
      for (const auto *name : {"u0", "u1", "u2", "p1"}) {
         a0.get_or_create<US_entries>().emplace_back<UE_name>(name);
      }
      const auto a1 = list->emplace_back<US_name>("a1");
      for (const auto *name : {"u3", "u4", "default"}) {
         a1.get_or_create<US_entries>().emplace_back<UE_name>(name);
      }
      return list;
   }

   /**
    * @brief A random project list: p0, p1, p2 in random order, each with a random acl and xacl, sometimes
    *        a project named "default"
    *
    * @param rng the generator
    * @return the list
    */
   ocs::tom::ListPtr<ocs::tom::PR>
   random_projects(std::mt19937 &rng) {
      std::vector<std::string> names = {"p0", "p1", "p2"};
      if (std::uniform_int_distribution<int>(0, 4)(rng) == 0) {
         names.emplace_back(DEFAULT_NODE_NAME);
      }
      std::shuffle(names.begin(), names.end(), rng);
      auto projects = ocs::tom::ListPtr<ocs::tom::PR>::create("projects");
      for (const auto &name : names) {
         const auto project = projects->emplace_back<PR_name>(name.c_str());
         if (const int acl = std::uniform_int_distribution<int>(0, 3)(rng); acl < 2) {
            project.get_or_create<PR_acl>().emplace_back<US_name>(acl == 0 ? "a0" : "a1");
         }
         if (const int xacl = std::uniform_int_distribution<int>(0, 3)(rng); xacl < 2) {
            project.get_or_create<PR_xacl>().emplace_back<US_name>(xacl == 0 ? "a0" : "a1");
         }
      }
      return projects;
   }

   /**
    * @brief Run a function and tell whether it failed on a duplicate key
    * @tparam F the type of the callable
    * @param func the function
    * @return true if it threw a FieldException for a duplicate key; other exceptions are passed on
    */
   template <typename F>
   bool
   duplicate_key(const F &func) {
      try {
         func();
      } catch (const ocs::tom::FieldException &e) {
         if (e.reason() != ocs::tom::FieldException::Reason::DuplicateKey) {
            throw;
         }
         return true;
      }
      return false;
   }

   /**
    * @brief Count the temporary nodes of a subtree
    * @param node the root of the subtree
    * @return the number of nodes with STN_temp set
    */
   int
   count_temp(const ocs::tom::Element<ocs::tom::STN> node) {
      int count = node.get<STN_temp>() ? 1 : 0;
      for (const auto child : node.get<STN_children>()) {
         count += count_temp(child);
      }
      return count;
   }
}

/**
 * @brief On random trees the library gives the very tree the former implementation gives
 * @return nothing; CHECK records the results
 */
static void
test_random_trees() {
   const auto acl_list = usersets();
   std::mt19937 rng(3504);
   int mismatches = 0;
   int failed = 0;
   int temp_nodes = 0;
   int trees_with_temp = 0;
   for (int tree = 0; tree < 5000; tree++) {
      const auto original = random_tree(rng);
      const auto users = random_users(rng);
      const auto projects = random_projects(rng);

      auto expected_tree = original->clone();
      auto got_tree = original->clone();
      // a temporary node named like a child of the default node (a user named "default" below a default node
      // with a child "default") is a duplicate key: both implementations must fail there in the same state
      const bool expected_failed = duplicate_key([&] {
         reference_add_all_auto_users(*expected_tree, *users, *projects, *acl_list);
      });
      const bool got_failed = duplicate_key([&] {
         ocs::ShareTree::add_all_auto_users(*got_tree, *users, *projects, *acl_list);
      });
      failed += expected_failed ? 1 : 0;

      std::string expected = expected_failed ? "failed:" : "";
      std::string got = got_failed ? "failed:" : "";
      dump(*expected_tree, expected);
      dump(*got_tree, got);
      if (expected != got) {
         if (mismatches++ < 5) {
            std::string before;
            dump(*original, before);
            printf("tree %d differs\n  before:    %s\n  reference: %s\n  library:   %s\n", tree, before.c_str(),
                   expected.c_str(), got.c_str());
         }
      }
      const int temp = count_temp(*expected_tree);
      temp_nodes += temp;
      trees_with_temp += temp > 0 ? 1 : 0;
   }
   printf("random trees: %d temporary nodes in %d trees, %d trees with a duplicate key, %d mismatches\n", temp_nodes,
          trees_with_temp, failed, mismatches);
   CHECK(1, "add_all_auto_users() gives the tree the former implementation gives, for every random tree",
         mismatches == 0);
   CHECK(2, "the trees exercise the temporary nodes", trees_with_temp > 1000 && temp_nodes > 10000);
}

/**
 * @brief A large tree as in CS-1329 (100 projects with a default leaf each, many users) gives the same tree
 *
 * Also prints the time of both implementations; the check is on the result only.
 *
 * @return nothing; CHECK records the results
 */
static void
test_large_tree() {
   constexpr int PROJECTS = 100;
   constexpr int USERS = 300;
   auto root = ocs::tom::ElementPtr<ocs::tom::STN>::create();
   root->set<STN_name>("Root");
   auto projects = ocs::tom::ListPtr<ocs::tom::PR>::create("projects");
   int own_nodes = 0;
   for (int p = 0; p < PROJECTS; p++) {
      const std::string name = "prj" + std::to_string(p);
      projects->emplace_back<PR_name>(name.c_str());
      const auto pnode = root->emplace_back_in<STN_children, STN_name>(name.c_str());
      pnode.emplace_back_in<STN_children, STN_name>(DEFAULT_NODE_NAME);
      // a few users with their own node in the project
      for (int u = p; u < USERS; u += 97) {
         pnode.emplace_back_in<STN_children, STN_name>(("user" + std::to_string(u)).c_str());
         own_nodes++;
      }
   }
   root->emplace_back_in<STN_children, STN_name>(DEFAULT_NODE_NAME);
   auto users = ocs::tom::ListPtr<ocs::tom::UU>::create("users");
   for (int u = 0; u < USERS; u++) {
      users->emplace_back<UU_name>(("user" + std::to_string(u)).c_str());
   }
   const auto acl_list = usersets();

   auto expected_tree = root->clone();
   auto got_tree = root->clone();
   const auto t0 = std::chrono::steady_clock::now();
   reference_add_all_auto_users(*expected_tree, *users, *projects, *acl_list);
   const auto t1 = std::chrono::steady_clock::now();
   ocs::ShareTree::add_all_auto_users(*got_tree, *users, *projects, *acl_list);
   const auto t2 = std::chrono::steady_clock::now();

   std::string expected;
   std::string got;
   dump(*expected_tree, expected);
   dump(*got_tree, got);
   const int temp = count_temp(*got_tree);
   printf("large tree: %d temporary nodes, former %.3f s, now %.3f s\n", temp,
          std::chrono::duration<double>(t1 - t0).count(), std::chrono::duration<double>(t2 - t1).count());
   CHECK(3, "on a tree of 100 projects with default leaves the result is the former one", expected == got);
   CHECK(4, "every user without an own node gets a temporary node per project and below the root",
         temp == PROJECTS * USERS - own_nodes + USERS);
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
      {"STAU-01", "temporary user nodes on random trees (CS-3504)",
       "ocs::ShareTree::add_all_auto_users() gives the tree its former implementation gives",
       {"build 5000 random trees, user lists and project lists with acl and xacl",
        "resolve the default nodes with both implementations on copies of the tree", "compare the trees"},
       "both trees are equal node by node for every random tree",
       {}, {1, 2}, test_random_trees},
      {"STAU-02", "temporary user nodes on a large tree (CS-3504)",
       "100 projects with a default leaf each, 300 users, shaped like the CS-1329 share tree S5",
       {"build the tree", "resolve the default nodes with both implementations", "compare the trees"},
       "both trees are equal and hold the expected number of temporary nodes",
       {}, {3, 4}, test_large_tree},
   });
}
