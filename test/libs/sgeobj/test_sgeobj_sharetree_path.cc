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
 * @brief Unit tests for the share tree path search of `libs/sgeobj` (CS-3517)
 *
 * The path search behind `qconf -astnode/-mstnode/-dstnode/-sstnode` looks a component after "/" up in the hash of
 * the children list and a component after "." in a name index. Both have to give exactly what the linear search
 * gave: "/" names a direct child, "." a node at any depth below, "*" any node, the first match in pre-order wins,
 * and a node that matched a component is not descended into for the same component. The linear search of 9.2.0
 * is kept here as the reference; the tests compare it with the search, with and without an index, on random trees
 * whose names repeat at several depths, also while leaves are appended and removed.
 */

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "basis_types.h"
#include "sgeobj/ocs_ShareTreeNameIndex.h"
#include "sgeobj/sge_sharetree.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "ocs_module_test.h"

namespace {
   /// the names a node of a random tree gets: few, so that they repeat below each other and in several subtrees
   const std::vector<std::string> NODE_NAMES = {"a", "b", "c", "d", "e", "a", "b", "default"};

   /// the components a random path is made of: the node names, the wildcard, an unknown name and the empty one
   const std::vector<std::string> COMPONENTS = {"a", "b", "c", "d", "e", "default", "*", "*", "x", ""};

   /// the result of a search: the node and the nodes from below the root down to it
   struct Result {
      ocs::tom::Element<ocs::tom::STN> node;           ///< the node, empty if the path does not resolve
      std::vector<ocs::tom::Element<ocs::tom::STN>> chain;  ///< the ancestors as the search reports them
   };

   /**
    * @brief The linear search of 9.2.0 (search_by_path() before CS-3517), the reference
    *
    * @param ep root of the [sub]tree
    * @param name the path component this node has to match; nullptr at the start of the search
    * @param path the rest of the path
    * @param delim the delimiter that preceded @p name
    * @param[out] chain receives the nodes from below the root down to the match, sized at the match
    * @param depth the depth @p ep sits at, 0 for the root
    * @return the node, or an empty handle
    */
   ocs::tom::Element<ocs::tom::STN>
   reference_search(const ocs::tom::Element<ocs::tom::STN> ep, const char *name, const char *path, int delim,
                    std::vector<ocs::tom::Element<ocs::tom::STN>> &chain, const int depth) {
      ocs::tom::Element<ocs::tom::STN> ret;
      std::string buf;

      if (name == nullptr) {
         delim = '.';
      }
      if (name == nullptr || !strcmp(name, "*") || !strcmp(name, ep.get<STN_name>())) {
         if (*path == 0) {
            if (name) {
               ret = ep;
               chain.assign(static_cast<size_t>(depth), ocs::tom::Element<ocs::tom::STN>());
               chain[depth - 1] = ep;
            }
            return ret;
         }
         if (*path == '.' || *path == '/') {
            delim = *path++;
         }
         const char *component = path;
         while (*path && *path != '.' && *path != '/') {
            path++;
         }
         buf.assign(component, static_cast<size_t>(path - component));
         name = buf.c_str();
      } else if (delim == '/') {
         return {};
      }

      for (auto child = ep.get<STN_children>().front(); child && !ret; child = child.next()) {
         ret = reference_search(child, name, path, delim, chain, depth + 1);
      }
      if (ret && depth > 0) {
         chain[depth - 1] = ep;
      }
      return ret;
   }

   /**
    * @brief Resolve a path the way the reference did it
    * @param root the root
    * @param path the path
    * @return the result
    */
   Result
   reference(const ocs::tom::Element<ocs::tom::STN> root, const std::string &path) {
      Result r;
      if (path == "/") {
         r.node = root;
         return r;
      }
      r.node = reference_search(root, nullptr, path.c_str(), 0, r.chain, 0);
      if (!r.node) {
         r.chain.clear();
      }
      return r;
   }

   /**
    * @brief Resolve a path with the search under test
    * @param root the root
    * @param path the path
    * @param index the index to use, nullptr for none
    * @return the result
    */
   Result
   search(const ocs::tom::Element<ocs::tom::STN> root, const std::string &path, ocs::ShareTreeNameIndex *index) {
      Result r;
      ancestors_t ancestors{};
      r.node = search_named_node_path(root, path.c_str(), &ancestors, index);
      for (int i = 0; i < ancestors.depth; i++) {
         r.chain.push_back(ancestors.nodes[i]);
      }
      free_ancestors(&ancestors);
      return r;
   }

   /**
    * @brief The path of a node for a message
    * @param r the result
    * @return the names of the chain, "/" separated, or "-" when nothing was found
    */
   std::string
   text(const Result &r) {
      if (!r.node) {
         return "-";
      }
      std::string out;
      for (const auto node : r.chain) {
         out += "/";
         out += node ? node.get<STN_name>() : "(empty)";
      }
      return out.empty() ? "/" : out;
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
    * @param[in,out] all receives every node added
    */
   void
   add_children(const ocs::tom::Element<ocs::tom::STN> node, const int depth, std::mt19937 &rng,
                std::vector<ocs::tom::Element<ocs::tom::STN>> &all) {
      if (depth >= 5) {
         return;
      }
      const int children = std::uniform_int_distribution<int>(0, depth == 0 ? 6 : 4)(rng);
      for (int i = 0; i < children; i++) {
         const auto &name = NODE_NAMES[std::uniform_int_distribution<size_t>(0, NODE_NAMES.size() - 1)(rng)];
         if (has_child(node, name)) {
            continue;
         }
         const auto child = node.emplace_back_in<STN_children, STN_name>(name.c_str());
         all.push_back(child);
         if (std::uniform_int_distribution<int>(0, 2)(rng) != 0) {
            add_children(child, depth + 1, rng, all);
         }
      }
   }

   /**
    * @brief A random path: one to four components, each after "/" or "."; the first one also without delimiter
    * @param rng the generator
    * @return the path
    */
   std::string
   random_path(std::mt19937 &rng) {
      std::string path;
      const int components = std::uniform_int_distribution<int>(1, 4)(rng);
      for (int i = 0; i < components; i++) {
         const int d = std::uniform_int_distribution<int>(0, 2)(rng);
         if (i > 0 || d < 2) {
            path += (d == 0) ? "." : "/";
         }
         path += COMPONENTS[std::uniform_int_distribution<size_t>(0, COMPONENTS.size() - 1)(rng)];
      }
      return path;
   }

   /**
    * @brief The exact path of a node, "/" separated from the root
    * @param root the root
    * @param node the node
    * @return the path, empty if the node is not in the tree
    */
   std::string
   exact_path(const ocs::tom::Element<ocs::tom::STN> root, const ocs::tom::Element<ocs::tom::STN> node) {
      if (root == node) {
         return "/";
      }
      for (const auto child : root.get<STN_children>()) {
         if (child == node) {
            return std::string("/") + child.get<STN_name>();
         }
         if (const auto below = exact_path(child, node); !below.empty()) {
            return std::string("/") + child.get<STN_name>() + below;
         }
      }
      return {};
   }

   /**
    * @brief Compare the search, without and with the index, with the reference for one path
    *
    * @param root the root
    * @param index the index of the tree
    * @param path the path
    * @param[in,out] mismatches counts the paths where a search differs; the first ten are printed
    * @return the reference result
    */
   Result
   compare(const ocs::tom::Element<ocs::tom::STN> root, ocs::ShareTreeNameIndex &index, const std::string &path,
           int &mismatches) {
      const auto expected = reference(root, path);
      const auto plain = search(root, path, nullptr);
      const auto indexed = search(root, path, &index);
      for (const auto *got : {&plain, &indexed}) {
         if (got->node != expected.node || got->chain != expected.chain) {
            if (mismatches++ < 10) {
               printf("path \"%s\": reference %s, %s search %s\n", path.c_str(), text(expected).c_str(),
                      got == &plain ? "plain" : "indexed", text(*got).c_str());
            }
         }
      }
      return expected;
   }

   /**
    * @brief Build a random tree
    * @param rng the generator
    * @param[out] all receives every node below the root
    * @return the root
    */
   ocs::tom::ElementPtr<ocs::tom::STN>
   random_tree(std::mt19937 &rng, std::vector<ocs::tom::Element<ocs::tom::STN>> &all) {
      auto root = ocs::tom::ElementPtr<ocs::tom::STN>::create();
      root->set<STN_name>("Root");
      add_children(*root, 0, rng, all);
      return root;
   }

   /**
    * @brief A tree from a list of exact paths, parents first
    * @param paths the paths, "/" separated, each below an existing node
    * @return the root
    */
   ocs::tom::ElementPtr<ocs::tom::STN>
   tree_of(const std::vector<std::string> &paths) {
      auto root = ocs::tom::ElementPtr<ocs::tom::STN>::create();
      root->set<STN_name>("Root");
      for (const auto &path : paths) {
         const auto last = path.find_last_of('/');
         const auto parent = last == 0 ? *root : search_named_node_path(*root, path.substr(0, last).c_str(), nullptr);
         parent.emplace_back_in<STN_children, STN_name>(path.substr(last + 1).c_str());
      }
      return root;
   }

   /**
    * @brief The exact path a search for a path gives, "-" when nothing is found
    * @param root the root
    * @param path the path
    * @param index the index, nullptr for none
    * @return the exact path
    */
   std::string
   resolve(const ocs::tom::Element<ocs::tom::STN> root, const std::string &path, ocs::ShareTreeNameIndex *index) {
      const auto r = search(root, path, index);
      return r.node ? exact_path(root, r.node) : "-";
   }
}

/**
 * @brief The documented semantics on a small tree: "/" direct child, "." any depth, "*" any node
 * @return nothing; CHECK records the results
 */
static void
test_semantics() {
   // Root
   // +- A
   // |  +- B
   // |  |  +- C
   // |  +- X
   // |     +- A
   // |        +- Y
   // +- C
   const auto root = tree_of({"/A", "/A/B", "/A/B/C", "/A/X", "/A/X/A", "/A/X/A/Y", "/C"});
   for (int with_index = 0; with_index < 2; with_index++) {
      ocs::ShareTreeNameIndex index(*root);
      auto *ip = with_index ? &index : nullptr;
      const int base = with_index ? 10 : 0;

      CHECK(base + 1, "\"/A/B/C\" names the node by its exact path", resolve(*root, "/A/B/C", ip) == "/A/B/C");
      CHECK(base + 2, "\"/A/C\": after \"/\" only a direct child matches", resolve(*root, "/A/C", ip) == "-");
      CHECK(base + 3, "\"A.C\": after \".\" a node at any depth below matches", resolve(*root, "A.C", ip) == "/A/B/C");
      CHECK(base + 4, "\"/C\" is the direct child of the root", resolve(*root, "/C", ip) == "/C");
      CHECK(base + 5, "\"C\": the first node of the name in pre-order wins", resolve(*root, "C", ip) == "/A/B/C");
      CHECK(base + 6, "\"*/B\": the wildcard matches any node", resolve(*root, "*/B", ip) == "/A/B");
      CHECK(base + 7, "\"*/C\": the wildcard does not reach below a direct child", resolve(*root, "*/C", ip) == "-");
      CHECK(base + 8, "\"A/Y\": a node that matched a component is not searched below for it",
            resolve(*root, "A/Y", ip) == "-");
      CHECK(base + 9, "\"A.Y\": a \".\" step below the match reaches the inner node",
            resolve(*root, "A.Y", ip) == "/A/X/A/Y");
      CHECK(base + 10, "\"/\" is the root, \"\" and an unknown name are nothing",
            resolve(*root, "/", ip) == "/" && resolve(*root, "", ip) == "-" && resolve(*root, "nosuch", ip) == "-");
   }
}

/**
 * @brief On random trees the search gives, with and without an index, what the linear search gave
 * @return nothing; CHECK records the results
 */
static void
test_random_trees() {
   std::mt19937 rng(3517);
   int mismatches = 0;
   int found = 0;
   int paths = 0;
   for (int tree = 0; tree < 2000; tree++) {
      std::vector<ocs::tom::Element<ocs::tom::STN>> all;
      const auto root = random_tree(rng, all);
      ocs::ShareTreeNameIndex index(*root);
      for (int i = 0; i < 60; i++) {
         if (compare(*root, index, random_path(rng), mismatches).node) {
            found++;
         }
         paths++;
      }
      // the exact path of every node, also spelled with "." instead of "/"
      for (const auto node : all) {
         auto path = exact_path(*root, node);
         compare(*root, index, path, mismatches);
         std::replace(path.begin(), path.end(), '/', '.');
         compare(*root, index, path, mismatches);
         paths += 2;
      }
   }
   printf("%d paths, %d found by random paths, %d mismatches\n", paths, found, mismatches);
   CHECK(21, "the search gives the node and the ancestors the linear search gave, with and without index",
         mismatches == 0);
   CHECK(22, "the random paths find nodes", found > 10000);
}

/**
 * @brief The index follows leaves appended and removed as qconf -astnode and -dstnode do it
 * @return nothing; CHECK records the results
 */
static void
test_changing_trees() {
   std::mt19937 rng(35170);
   int mismatches = 0;
   int added = 0;
   int removed = 0;
   for (int tree = 0; tree < 500; tree++) {
      std::vector<ocs::tom::Element<ocs::tom::STN>> all;
      const auto root = random_tree(rng, all);
      ocs::ShareTreeNameIndex index(*root);
      // the first search builds the index, the changes after it have to be recorded
      compare(*root, index, "a.b", mismatches);
      for (int step = 0; step < 40; step++) {
         if (std::uniform_int_distribution<int>(0, 2)(rng) != 0 || all.empty()) {
            // append a leaf below a random node or the root
            const auto parent = all.empty() || std::uniform_int_distribution<int>(0, 4)(rng) == 0
                                ? *root : all[std::uniform_int_distribution<size_t>(0, all.size() - 1)(rng)];
            const auto &name = NODE_NAMES[std::uniform_int_distribution<size_t>(0, NODE_NAMES.size() - 1)(rng)];
            if (has_child(parent, name)) {
               continue;
            }
            auto children = parent.get<STN_children>();
            ocs::tom::ListPtr<ocs::tom::STN> new_children;
            if (!children) {
               new_children = ocs::tom::ListPtr<ocs::tom::STN>::create("");
               children = *new_children;
            }
            const auto leaf = children.emplace_back<STN_name>(name.c_str());
            if (new_children) {
               parent.set<STN_children>(std::move(new_children));
            }
            index.add_leaf(parent, leaf);
            all.push_back(leaf);
            added++;
         } else {
            // remove a random leaf
            const auto pos = std::uniform_int_distribution<size_t>(0, all.size() - 1)(rng);
            const auto leaf = all[pos];
            if (leaf.get<STN_children>()) {
               continue;
            }
            const auto r = search(*root, exact_path(*root, leaf), nullptr);
            const auto parent = r.chain.size() >= 2 ? r.chain[r.chain.size() - 2]
                                                    : ocs::tom::Element<ocs::tom::STN>(*root);
            index.remove_leaf(leaf);
            const auto siblings = parent.get<STN_children>();
            siblings.erase(leaf);
            if (siblings.empty()) {
               parent.set<STN_children>(nullptr);
            }
            all.erase(all.begin() + static_cast<std::ptrdiff_t>(pos));
            removed++;
         }
         for (int i = 0; i < 10; i++) {
            compare(*root, index, random_path(rng), mismatches);
         }
      }
   }
   printf("%d leaves appended, %d removed, %d mismatches\n", added, removed, mismatches);
   CHECK(31, "after appending and removing leaves the indexed search gives what the linear search gives",
         mismatches == 0);
   CHECK(32, "the trees exercise both changes", added > 5000 && removed > 2000);
}

/**
 * @brief Edge cases: a tree of the root only, a flat tree with a hashed children list
 * @return nothing; CHECK records the results
 */
static void
test_edge_cases() {
   auto lone = ocs::tom::ElementPtr<ocs::tom::STN>::create();
   lone->set<STN_name>("Root");
   ocs::ShareTreeNameIndex lone_index(*lone);
   CHECK(41, "the root is not a match for its own name",
         resolve(*lone, "Root", &lone_index) == "-" && resolve(*lone, "Root", nullptr) == "-");

   // a flat tree long enough for the children list to be hashed
   std::vector<std::string> paths;
   for (int i = 0; i < 5000; i++) {
      paths.push_back("/n" + std::to_string(i));
   }
   paths.emplace_back("/n4999/n17");
   const auto flat = tree_of(paths);
   ocs::ShareTreeNameIndex flat_index(*flat);
   CHECK(42, "a direct child of a long children list is found after \"/\"",
         resolve(*flat, "/n4711", nullptr) == "/n4711" && resolve(*flat, "/n4711", &flat_index) == "/n4711");
   CHECK(43, "\"n17\" is the first node of the name in pre-order, the direct child",
         resolve(*flat, "n17", &flat_index) == "/n17" && resolve(*flat, "n17", nullptr) == "/n17");
   CHECK(44, "\"n4999.n17\" is the node below n4999",
         resolve(*flat, "n4999.n17", &flat_index) == "/n4999/n17" &&
         resolve(*flat, "/n4999/n17", nullptr) == "/n4999/n17");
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
      {"STPATH-01", "the semantics of a share tree path (CS-3517)",
       "\"/\" names a direct child, \".\" a node at any depth below, \"*\" any node; the first match wins",
       {"build a small tree with repeated names", "resolve paths with and without the name index"},
       "every path names the documented node, with and without index",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20}, test_semantics},
      {"STPATH-02", "the search answers like the linear search on random trees (CS-3517)",
       "search_named_node_path() gives the node and the ancestors the 9.2.0 linear search gives",
       {"build 2000 random trees with repeating names", "resolve random paths and the exact path of every node"},
       "both give the same node and the same ancestors for every path",
       {}, {21, 22}, test_random_trees},
      {"STPATH-03", "the name index follows appended and removed leaves (CS-3517)",
       "leaves appended and removed as qconf -astnode and -dstnode do it are recorded in the index",
       {"build 500 random trees", "append and remove random leaves", "resolve random paths after each change"},
       "the indexed search gives what the linear search gives after every change",
       {}, {31, 32}, test_changing_trees},
      {"STPATH-04", "edge cases of the path search (CS-3517)",
       "a tree of the root only, a flat tree with a hashed children list",
       {"resolve the root's name in a tree of the root only", "resolve paths in a flat tree of 5000 nodes"},
       "the root is no match for its own name, long children lists are searched through their hash",
       {}, {41, 42, 43, 44}, test_edge_cases},
   });
}
