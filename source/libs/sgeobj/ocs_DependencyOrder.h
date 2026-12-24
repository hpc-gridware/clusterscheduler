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
 * @brief The order in which a set of objects referring to each other is applied (CS-3701)
 */

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace ocs {
   /**
    * @brief The names one object refers to, as the final state of an operation holds them
    *
    * Called with any name of the graph, not only with the objects of the operation:
    * the inner nodes of a path are objects the operation does not change. A name no
    * object carries has no references.
    */
   using DependencyEdges = std::function<std::vector<std::string>(const std::string &name)>;

   /**
    * @brief The order in which the objects of one operation are applied (CS-3701)
    *
    * The graph is the final state: the stored objects, with the new versions of the
    * operation's objects in place of the stored ones. Object X of the operation depends
    * on object Y of the operation when X reaches Y through a path whose inner nodes are
    * all **not** part of the operation; Y is then applied first.
    *
    * Applied in such an order no intermediate state holds a cycle the final state does
    * not hold: on a cycle through X, the first object of the operation after X would
    * have to be applied before X. And a cycle of this relation is a cycle of the final
    * state, which the apply function of the type refuses as before.
    *
    * Among objects with no dependency between them the order of @p names is kept, so
    * an operation without references is applied exactly as it came. The objects on a
    * cycle of the relation cannot be ordered; they follow the others in the order of
    * @p names, and applying them reports the cycle.
    *
    * A name occurring more than once is one object applied twice: no occurrence depends
    * on another, so they keep their order.
    *
    * @param names the objects of the operation, in the order they came
    * @param edges the references of an object on the final state
    * @return the indices into @p names, in the order to apply them; each index once
    */
   std::vector<size_t> dependency_order(const std::vector<std::string> &names, const DependencyEdges &edges);
}
