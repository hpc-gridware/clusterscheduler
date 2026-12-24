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

#include <functional>
#include <queue>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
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

namespace ocs {
   /** @brief The order in which the objects of one operation are applied, see the header
    *
    * Kahn's algorithm with the ready objects taken in the order of @p names, so the
    * order of the operation is kept wherever no dependency decides otherwise.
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

      std::vector<size_t> waiting_for(n, 0);       ///< per object: how many objects it still waits for
      std::vector<std::vector<size_t>> unblocks(n); ///< per object: the objects waiting for it
      for (size_t i = 0; i < n; ++i) {
         std::set<size_t> deps;
         collect_dependencies(i, names[i], positions, edges, deps);
         waiting_for[i] = deps.size();
         for (const size_t dep : deps) {
            unblocks[dep].push_back(i);
         }
      }

      // the smallest position first: the order of the operation among the ready objects
      std::priority_queue<size_t, std::vector<size_t>, std::greater<>> ready;
      for (size_t i = 0; i < n; ++i) {
         if (waiting_for[i] == 0) {
            ready.push(i);
         }
      }

      std::vector<size_t> order;
      order.reserve(n);
      std::vector<bool> placed(n, false);
      while (!ready.empty()) {
         const size_t i = ready.top();
         ready.pop();
         order.push_back(i);
         placed[i] = true;
         for (const size_t waiter : unblocks[i]) {
            if (--waiting_for[waiter] == 0) {
               ready.push(waiter);
            }
         }
      }

      // what is left waits on a cycle; applied in the order it came, the apply reports the cycle
      for (size_t i = 0; i < n; ++i) {
         if (!placed[i]) {
            order.push_back(i);
         }
      }

      DRETURN(order);
   }
}
