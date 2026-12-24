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
 * @brief The order in which a set of objects referring to each other is applied, see the header
 */

#include <algorithm>
#include <functional>
#include <queue>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_DependencyOrder.h"

namespace {
   /// the positions in the operation of each name it holds
   using PositionMap = std::unordered_map<std::string, std::vector<size_t>>;

   /**
    * @brief The objects of the operation one object reaches through objects outside it
    *
    * A depth-first walk from @p start that steps through every name the operation does
    * not hold and stops at every name it does. An iterative walk with an explicit stack,
    * because a chain of host groups may be as long as the operation is large.
    *
    * @param self the position of the object the walk starts from
    * @param start the name of that object
    * @param positions the positions of the names of the operation
    * @param edges the references of an object on the final state
    * @param deps receives the positions the object depends on, never @p self
    * @return none
    */
   void collect_dependencies(const size_t self, const std::string &start, const PositionMap &positions,
                             const ocs::DependencyEdges &edges, std::set<size_t> &deps) {
      DENTER(TOP_LAYER);
      std::unordered_set<std::string> visited{start};
      std::vector<std::string> stack{start};

      while (!stack.empty()) {
         const std::string current = std::move(stack.back());
         stack.pop_back();

         for (const auto &next : edges(current)) {
            if (const auto it = positions.find(next); it != positions.end()) {
               /* An object of the operation ends the path. Its own name is a cycle
                * through objects outside the operation, which the apply function of
                * the type refuses; it is no reason to wait for itself. */
               for (const size_t pos : it->second) {
                  if (pos != self && next != start) {
                     deps.insert(pos);
                  }
               }
               continue;
            }
            if (visited.insert(next).second) {
               stack.push_back(next);
            }
         }
      }
      DRETURN_VOID;
   }
}

namespace {
   /**
    * @brief The strongly connected components of the dependency relation
    *
    * Tarjan's algorithm, iterative for the same reason as collect_dependencies(): a
    * chain may be as long as the operation. A component of more than one object is a
    * cycle of the relation; every other object is a component of its own.
    *
    * @param deps per object: the objects it depends on
    * @param count receives the number of components
    * @return per object: the number of its component
    */
   std::vector<size_t> strong_components(const std::vector<std::vector<size_t>> &deps, size_t &count) {
      DENTER(TOP_LAYER);
      const size_t n = deps.size();
      constexpr size_t unvisited = static_cast<size_t>(-1);
      std::vector<size_t> index(n, unvisited); ///< per object: the order the walk reached it in
      std::vector<size_t> low(n, 0);           ///< per object: the smallest index it reaches on the stack
      std::vector<size_t> component(n, unvisited);
      std::vector<bool> on_stack(n, false);
      std::vector<size_t> stack;                       ///< the objects whose component is still open
      std::vector<std::pair<size_t, size_t>> walk;     ///< the path of the walk: object, next dependency to visit
      size_t next_index = 0;
      count = 0;

      for (size_t root = 0; root < n; ++root) {
         if (index[root] != unvisited) {
            continue;
         }
         index[root] = low[root] = next_index++;
         stack.push_back(root);
         on_stack[root] = true;
         walk.emplace_back(root, 0);

         while (!walk.empty()) {
            const size_t v = walk.back().first;
            if (walk.back().second < deps[v].size()) {
               const size_t w = deps[v][walk.back().second++];
               if (index[w] == unvisited) {
                  index[w] = low[w] = next_index++;
                  stack.push_back(w);
                  on_stack[w] = true;
                  walk.emplace_back(w, 0);
               } else if (on_stack[w]) {
                  low[v] = std::min(low[v], index[w]);
               }
               continue;
            }

            // all dependencies of v visited: v closes a component when nothing below it reached higher
            if (low[v] == index[v]) {
               size_t w;
               do {
                  w = stack.back();
                  stack.pop_back();
                  on_stack[w] = false;
                  component[w] = count;
               } while (w != v);
               ++count;
            }
            walk.pop_back();
            if (!walk.empty()) {
               const size_t parent = walk.back().first;
               low[parent] = std::min(low[parent], low[v]);
            }
         }
      }
      DRETURN(component);
   }
}

namespace ocs {
   /** @brief The order in which the objects of one operation are applied, see the header
    *
    * The cycles of the relation are its strongly connected components. Kahn's
    * algorithm runs on the components, each object outside a cycle being a component
    * of its own, with the ready components taken by their first position in @p names:
    * the order of the operation is kept wherever no dependency decides otherwise, and
    * a cycle is applied in one piece, in the order it came, where its first object
    * stands - before everything that depends on it.
    *
    * @param names the objects of the operation, in the order they came
    * @param edges the references of an object on the final state
    * @return the indices into @p names, in the order to apply them; each index once
    */
   std::vector<size_t> dependency_order(const std::vector<std::string> &names, const DependencyEdges &edges) {
      DENTER(TOP_LAYER);
      const size_t n = names.size();

      PositionMap positions;
      for (size_t i = 0; i < n; ++i) {
         positions[names[i]].push_back(i);
      }

      /* The walks of the objects run through the same stored objects again and again;
       * asking the caller once per name keeps a deep stored hierarchy from being read
       * once per object of the operation. */
      std::unordered_map<std::string, std::vector<std::string>> known;
      const DependencyEdges cached = [&known, &edges](const std::string &name) -> std::vector<std::string> {
         if (const auto it = known.find(name); it != known.end()) {
            return it->second;
         }
         return known.emplace(name, edges(name)).first->second;
      };

      std::vector<std::vector<size_t>> deps(n); ///< per object: the objects it depends on
      for (size_t i = 0; i < n; ++i) {
         std::set<size_t> found;
         collect_dependencies(i, names[i], positions, cached, found);
         deps[i].assign(found.begin(), found.end());
      }

      size_t count = 0;
      const std::vector<size_t> component = strong_components(deps, count);

      // per component: its objects in the order they came, the first one being its place
      std::vector<std::vector<size_t>> members(count);
      for (size_t i = 0; i < n; ++i) {
         members[component[i]].push_back(i);
      }

      std::vector<size_t> waiting_for(count, 0);        ///< per component: how many components it still waits for
      std::vector<std::vector<size_t>> unblocks(count); ///< per component: the components waiting for it
      for (size_t c = 0; c < count; ++c) {
         std::set<size_t> needed;
         for (const size_t i : members[c]) {
            for (const size_t dep : deps[i]) {
               if (component[dep] != c) {
                  needed.insert(component[dep]);
               }
            }
         }
         waiting_for[c] = needed.size();
         for (const size_t d : needed) {
            unblocks[d].push_back(c);
         }
      }

      // keyed by the first position of a component, which is unique: the order of the operation
      std::priority_queue<size_t, std::vector<size_t>, std::greater<>> ready;
      for (size_t c = 0; c < count; ++c) {
         if (waiting_for[c] == 0) {
            ready.push(members[c].front());
         }
      }

      std::vector<size_t> order;
      order.reserve(n);
      while (!ready.empty()) {
         const size_t c = component[ready.top()];
         ready.pop();
         order.insert(order.end(), members[c].begin(), members[c].end());
         for (const size_t waiter : unblocks[c]) {
            if (--waiting_for[waiter] == 0) {
               ready.push(members[waiter].front());
            }
         }
      }

      DRETURN(order);
   }
}
