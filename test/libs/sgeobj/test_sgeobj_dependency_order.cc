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
 * @brief Unit tests for ocs::dependency_order() in `libs/sgeobj` (CS-3701)
 */

#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "sgeobj/ocs_DependencyOrder.h"

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `PASS`/`FAIL` with the test's id and label and counts the failure, so
 * a run reports every problem rather than stopping at the first.
 *
 * @param id the test number, printed as `[Tnn]`
 * @param label what the check is about, printed on failure
 * @param expr the condition that must hold
 */
#define CHECK(id, label, expr) \
   do { \
      if (!(expr)) { \
         printf("FAIL  [T%02d] %s\n", (id), (label)); \
         ++s_fail; \
      } else { \
         printf("PASS  [T%02d] %s\n", (id), (label)); \
      } \
   } while (0)

/// a final state: each name and the names it refers to
using Graph = std::map<std::string, std::vector<std::string>>;

/** @brief The order of an operation on a graph, as names
 *
 * @param names the objects of the operation, in the order they came
 * @param graph the final state
 * @return the names of the operation in the order dependency_order() gives
 */
static std::vector<std::string>
order_of(const std::vector<std::string> &names, const Graph &graph) {
   const auto edges = [&graph](const std::string &name) {
      const auto it = graph.find(name);
      return it != graph.end() ? it->second : std::vector<std::string>{};
   };
   std::vector<std::string> result;
   for (const size_t i : ocs::dependency_order(names, edges)) {
      result.push_back(names[i]);
   }
   return result;
}

/** @brief Without references the order of the operation is kept
 *
 * @return none
 */
static void
test_no_references() {
   const std::vector<std::string> names{"@c", "@a", "@b"};
   CHECK(1, "no references: order kept", order_of(names, {}) == names);
   CHECK(2, "empty operation: empty order", order_of({}, {}).empty());
}

/** @brief A referenced object goes first, also along a chain
 *
 * @return none
 */
static void
test_chain() {
   // @a names @b, @a came first
   CHECK(3, "direct reference: referenced first",
         order_of({"@a", "@b"}, {{"@a", {"@b"}}}) == (std::vector<std::string>{"@b", "@a"}));

   // @a -> @b -> @c -> @d, in the order of the chain
   const Graph chain{{"@a", {"@b"}}, {"@b", {"@c"}}, {"@c", {"@d"}}};
   CHECK(4, "chain: reversed",
         order_of({"@a", "@b", "@c", "@d"}, chain) == (std::vector<std::string>{"@d", "@c", "@b", "@a"}));

   // an unrelated object keeps its place in front
   CHECK(5, "chain: unrelated object first",
         order_of({"@z", "@a", "@b"}, {{"@a", {"@b"}}}) == (std::vector<std::string>{"@z", "@b", "@a"}));
}

/** @brief The cycle that only an intermediate state holds is avoided
 *
 * Stored: `@m` contains `@x`, `@x` contains `@y`. The operation changes `@y` to contain
 * `@m` and `@x` to no longer contain `@y`; `@m` is not part of it. The new texts give
 * no edge between `@x` and `@y`, but on the final state `@y` reaches `@x` through
 * `@m`, so `@x` goes first. Applied the other way round, `@y -> @m -> @x -> @y` would
 * be a cycle and `@y` would be refused.
 *
 * @return none
 */
static void
test_intermediate_cycle() {
   const Graph final_state{{"@y", {"@m"}}, {"@m", {"@x"}}, {"@x", {}}};
   CHECK(6, "intermediate cycle: @x before @y",
         order_of({"@y", "@x"}, final_state) == (std::vector<std::string>{"@x", "@y"}));

   // a path through an object of the operation is no dependency of its own
   const Graph through{{"@a", {"@b"}}, {"@b", {"@c"}}};
   CHECK(7, "path through an object of the operation: only the direct one",
         order_of({"@a", "@c", "@b"}, through) == (std::vector<std::string>{"@c", "@b", "@a"}));
}

/** @brief A real cycle is left to the apply, in one piece and in the order it came
 *
 * @return none
 */
static void
test_cycle() {
   const Graph cycle{{"@a", {"@b"}}, {"@b", {"@a"}}, {"@d", {"@e"}}};
   CHECK(8, "cycle: at the place of its first object, in the order it came",
         order_of({"@b", "@a", "@d", "@e"}, cycle) == (std::vector<std::string>{"@b", "@a", "@e", "@d"}));

   // a cycle through an object outside the operation back to the same object
   const Graph self_cycle{{"@a", {"@m"}}, {"@m", {"@a"}}};
   CHECK(9, "cycle back to itself: no wait for itself",
         order_of({"@a"}, self_cycle) == (std::vector<std::string>{"@a"}));

   // a cycle among objects outside the operation does not hang the walk
   const Graph outside{{"@a", {"@m"}}, {"@m", {"@n"}}, {"@n", {"@m", "@b"}}};
   CHECK(10, "cycle outside the operation: walk ends",
         order_of({"@a", "@b"}, outside) == (std::vector<std::string>{"@b", "@a"}));
}

/** @brief A cycle is ordered like one object against the objects around it
 *
 * Mutual references are refused by the apply, but the objects outside the cycle
 * still get their order: what depends on the cycle comes after all of it, also when
 * it came first, and what the cycle depends on comes before it. Placed after the
 * cycle, an object referring to a member the apply accepts finds it.
 *
 * @return none
 */
static void
test_cycle_neighbours() {
   const Graph after{{"@c", {"@a"}}, {"@a", {"@b"}}, {"@b", {"@a"}}};
   CHECK(13, "mutual references: the object depending on them comes after both",
         order_of({"@c", "@a", "@b"}, after) == (std::vector<std::string>{"@a", "@b", "@c"}));

   const Graph before{{"@a", {"@b", "@z"}}, {"@b", {"@a"}}};
   CHECK(14, "mutual references: what they depend on comes before both",
         order_of({"@a", "@b", "@z"}, before) == (std::vector<std::string>{"@z", "@a", "@b"}));

   // three objects in a ring, one hanging off each end
   const Graph ring{{"@d", {"@b"}}, {"@a", {"@b"}}, {"@b", {"@c"}}, {"@c", {"@a", "@e"}}};
   CHECK(15, "ring of three: in the order it came, between its neighbours",
         order_of({"@d", "@c", "@a", "@b", "@e"}, ring) ==
            (std::vector<std::string>{"@e", "@c", "@a", "@b", "@d"}));
}

/** @brief A reference to a name no object carries decides nothing
 *
 * Neither stored nor in the operation: the apply reports the object referring to it,
 * the order is that of the operation.
 *
 * @return none
 */
static void
test_unknown_reference() {
   CHECK(16, "unknown name: order kept",
         order_of({"@a", "@b"}, {{"@a", {"@x"}}}) == (std::vector<std::string>{"@a", "@b"}));

   // an object depending on the one with the unknown reference still waits for it
   CHECK(17, "unknown name: a dependent still follows the object referring to it",
         order_of({"@b", "@a"}, {{"@a", {"@x"}}, {"@b", {"@a"}}}) == (std::vector<std::string>{"@a", "@b"}));
}

/** @brief Edge cases of cycles: a direct self-reference, two cycles linked to each other
 *
 * @return none
 */
static void
test_cycle_edges() {
   CHECK(18, "direct self-reference: no wait for itself",
         order_of({"@a", "@b"}, {{"@a", {"@a"}}}) == (std::vector<std::string>{"@a", "@b"}));

   // the cycle of @c and @d refers to the cycle of @a and @b
   const Graph linked{{"@a", {"@b"}}, {"@b", {"@a"}}, {"@c", {"@d", "@a"}}, {"@d", {"@c"}}};
   CHECK(19, "two cycles: the referenced one first, each in the order it came",
         order_of({"@c", "@d", "@a", "@b"}, linked) == (std::vector<std::string>{"@a", "@b", "@c", "@d"}));
}

/** @brief An object naming a name that occurs twice waits for both occurrences
 *
 * @return none
 */
static void
test_duplicate_dependency() {
   CHECK(20, "duplicate name referenced: after both occurrences",
         order_of({"@a", "@c", "@a"}, {{"@c", {"@a"}}}) == (std::vector<std::string>{"@a", "@a", "@c"}));
}

/** @brief A wide stored hierarchy is read once, not once per object of the operation
 *
 * 1000 objects of the operation each contain the stored `@u`, which contains 5000
 * stored groups. Every name is asked for once: the 1000, `@u` and the 5000.
 *
 * @return none
 */
static void
test_wide_outside() {
   const int objects = 1000;
   const int stored = 5000;
   std::vector<std::string> names;
   for (int i = 0; i < objects; ++i) {
      names.push_back("@g" + std::to_string(i));
   }
   std::vector<std::string> umbrella;
   for (int i = 0; i < stored; ++i) {
      umbrella.push_back("@s" + std::to_string(i));
   }
   std::map<std::string, int> calls;
   const auto edges = [&](const std::string &name) {
      ++calls[name];
      if (name == "@u") {
         return umbrella;
      }
      return name.rfind("@g", 0) == 0 ? std::vector<std::string>{"@u"} : std::vector<std::string>{};
   };
   const auto order = ocs::dependency_order(names, edges);
   bool kept = order.size() == names.size();
   for (size_t i = 0; kept && i < order.size(); ++i) {
      kept = order[i] == i;
   }
   bool once = calls.size() == static_cast<size_t>(objects + 1 + stored);
   for (const auto &[name, count] : calls) {
      once = once && count == 1;
   }
   CHECK(21, "wide stored hierarchy: order kept", kept);
   CHECK(22, "wide stored hierarchy: every name asked for once", once);
}

/** @brief A name twice in the operation keeps its order
 *
 * @return none
 */
static void
test_duplicates() {
   CHECK(11, "duplicate names: order kept, both after what they name",
         order_of({"@a", "@b", "@a"}, {{"@a", {"@b"}}}) == (std::vector<std::string>{"@b", "@a", "@a"}));
}

/** @brief A long chain, as many host groups as the former chunk size and more
 *
 * @return none
 */
static void
test_long_chain() {
   const int n = 2000;
   Graph chain;
   std::vector<std::string> names;
   for (int i = 0; i < n; ++i) {
      names.push_back("@g" + std::to_string(i));
      if (i + 1 < n) {
         chain["@g" + std::to_string(i)] = {"@g" + std::to_string(i + 1)};
      }
   }
   const auto order = order_of(names, chain);
   bool reversed = order.size() == names.size();
   for (int i = 0; reversed && i < n; ++i) {
      reversed = order[i] == names[n - 1 - i];
   }
   CHECK(12, "chain of 2000: reversed", reversed);
}

/** @brief Run the tests of ocs::dependency_order()
 *
 * @return 0 when every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   test_no_references();
   test_chain();
   test_intermediate_cycle();
   test_cycle();
   test_duplicates();
   test_long_chain();
   test_cycle_neighbours();
   test_unknown_reference();
   test_cycle_edges();
   test_duplicate_dependency();
   test_wide_outside();

   printf("\n%s — %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
