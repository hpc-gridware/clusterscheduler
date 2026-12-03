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
 * @brief Module test of ocs::UniqueFifo
 */

#include <cstddef>
#include <new>
#include <string>
#include <type_traits>
#include <utility>

#include "uti/ocs_UniqueFifo.h"

#include "ocs_module_test.h"

/** @brief Number of allocations that still succeed before one fails, -1 for no limit */
static int allocations_left = -1;

/**
 * @brief Global allocation that fails once when #allocations_left has run down to 0
 * @param size size in bytes
 * @return the memory
 */
void *operator new(const std::size_t size) {
   if (allocations_left == 0) {
      allocations_left = -1;
      throw std::bad_alloc();
   }
   if (allocations_left > 0) {
      --allocations_left;
   }
   // the aligned form is not replaced
   return ::operator new(size, std::align_val_t{__STDCPP_DEFAULT_NEW_ALIGNMENT__});
}

/**
 * @brief Counterpart of the global allocation above
 * @param p the memory
 */
void operator delete(void *p) noexcept {
   ::operator delete(p, std::align_val_t{__STDCPP_DEFAULT_NEW_ALIGNMENT__});
}

/**
 * @brief Counterpart of the global allocation above, with the size
 * @param p the memory
 */
void operator delete(void *p, std::size_t) noexcept {
   ::operator delete(p, std::align_val_t{__STDCPP_DEFAULT_NEW_ALIGNMENT__});
}

// the queue holds pointers into itself
static_assert(!std::is_copy_constructible_v<ocs::UniqueFifo<std::string>>);
static_assert(!std::is_copy_assignable_v<ocs::UniqueFifo<std::string>>);

/**
 * @brief A name that is too long to be stored inside the std::string
 * @param i number of the name
 * @return the name
 */
static std::string
name(const int i) {
   return "a_user_name_that_needs_memory_of_its_own_" + std::to_string(i);
}

/** @brief Arrival order, duplicates, pushing again after pop_front(), clear() */
static void
test_order() {
   ocs::UniqueFifo<std::string> fifo;
   CHECK(1, "a new queue is empty", fifo.empty() && fifo.size() == 0);
   CHECK(2, "new values are added", fifo.push("c") && fifo.push("a") && fifo.push("b"));
   CHECK(3, "a duplicate is dropped", !fifo.push("a") && fifo.size() == 3);
   CHECK(4, "the oldest value comes first", fifo.pop_front() == "c");
   CHECK(5, "a value can be pushed again after it was taken out", fifo.push("c") && fifo.size() == 3);
   CHECK(6, "the others keep their order, the new one is last",
         fifo.pop_front() == "a" && fifo.pop_front() == "b" && fifo.pop_front() == "c" && fifo.empty());

   fifo.push("x");
   fifo.clear();
   CHECK(7, "clear() empties the queue and forgets the duplicates", fifo.empty() && fifo.push("x"));
}

/** @brief The pointers into the set stay valid while it grows */
static void
test_rehash() {
   constexpr int count = 10000;
   ocs::UniqueFifo<std::string> fifo;
   bool added = true;
   for (int i = 0; i < count; ++i) {
      added = fifo.push(name(i)) && added;
   }
   CHECK(10, "10000 values are added", added && fifo.size() == count);
   bool in_order = true;
   for (int i = 0; i < count; ++i) {
      in_order = fifo.pop_front() == name(i) && in_order;
   }
   CHECK(11, "they come out complete and in order", in_order && fifo.empty());
}

/** @brief A push that fails leaves the queue unchanged */
static void
test_out_of_memory() {
   constexpr int count = 300;
   ocs::UniqueFifo<std::string> fifo;
   int failed = 0;
   bool unchanged = true;
   bool added = true;
   for (int i = 0; i < count; ++i) {
      // let the first, the second, ... allocation of this push fail until the push needs no more
      for (int n = 0;; ++n) {
         std::string value = name(i);
         bool thrown = false;
         bool result = false;
         allocations_left = n;
         try {
            result = fifo.push(std::move(value));
         } catch (const std::bad_alloc &) {
            thrown = true;
         }
         allocations_left = -1;
         if (!thrown) {
            added = result && added;
            break;
         }
         ++failed;
         unchanged = fifo.size() == static_cast<std::size_t>(i) && unchanged;
      }
   }
   CHECK(20, "allocations failed in every push", failed >= count);
   CHECK(21, "a failed push does not change the size", unchanged);
   CHECK(22, "a value can be pushed after its push failed", added && fifo.size() == count);
   bool in_order = true;
   for (int i = 0; i < count && !fifo.empty(); ++i) {
      in_order = fifo.pop_front() == name(i) && in_order;
   }
   CHECK(23, "all values come out in order", in_order && fifo.empty());
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"UNIQUEFIFO-01", "order and duplicates",
       "the queue keeps the arrival order and drops duplicates",
       {"push three values and a duplicate", "take one out and push it again", "clear the queue"},
       "the values come out in the order of their arrival, a value that was taken out can be pushed again",
       {}, {1, 2, 3, 4, 5, 6, 7}, test_order},
      {"UNIQUEFIFO-02", "many values",
       "the queue stays correct while its hash table grows",
       {"push 10000 values", "take all of them out"},
       "all values come out in order",
       {}, {10, 11}, test_rehash},
      {"UNIQUEFIFO-03", "failed push",
       "a push that throws leaves the queue unchanged",
       {"let every single allocation of 300 pushes fail once", "repeat the push", "take all values out"},
       "the size does not change, the repeated push adds the value, nothing is lost",
       {}, {20, 21, 22, 23}, test_out_of_memory},
   });
}
