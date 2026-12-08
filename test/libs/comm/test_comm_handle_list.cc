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
 * @brief Module test of the handle list of the commlib (CS-3262)
 *
 * Since step 8j of the commlib redesign the handle list is an ocs::comm::HandleList on a std::vector:
 *   - HLIST-01 append keeps the order, remove takes out only a listed handle, first() and size() follow;
 *   - HLIST-02 handles() is the list seen under the lock, and appends from several threads all arrive.
 */

#include <thread>
#include <vector>

#include "comm/ocs_HandleList.h"

#include "ocs_module_test.h"

namespace {

   /** @brief Handles that are only stored, never used */
   cl_com_handle_t handles[3];

   /**
    * @brief HLIST-01: append, remove, first and size
    * @return nothing
    */
   void
   test_order() {
      ocs::comm::HandleList list;
      CHECK(1, "a new list is empty", list.size() == 0 && list.first() == nullptr);
      {
         const ocs::comm::HandleList::Lock lock = list.lock();
         list.reserve_one_more(lock);
         list.append(lock, &handles[0]);
         list.append(lock, &handles[1]);
         list.append(lock, &handles[2]);
         const std::vector<cl_com_handle_t *> &listed = list.handles(lock);
         CHECK(2, "three handles are listed in the order they were added",
               listed.size() == 3 && listed[0] == &handles[0] && listed[1] == &handles[1] &&
               listed[2] == &handles[2]);
      }
      CHECK(3, "first() and size() see them", list.size() == 3 && list.first() == &handles[0]);
      {
         const ocs::comm::HandleList::Lock lock = list.lock();
         CHECK(4, "removing a listed handle succeeds once",
               list.remove(lock, &handles[0]) && !list.remove(lock, &handles[0]));
         CHECK(5, "the others keep their order",
               list.handles(lock).size() == 2 && list.handles(lock)[0] == &handles[1] &&
               list.handles(lock)[1] == &handles[2]);
         CHECK(6, "an unlisted handle is not removed", !list.remove(lock, nullptr) && list.handles(lock).size() == 2);
      }
      CHECK(7, "first() is the next handle", list.first() == &handles[1] && list.size() == 2);
   }

   /**
    * @brief HLIST-02: appends from several threads
    * @return nothing
    */
   void
   test_threads() {
      constexpr int threads = 4;
      constexpr int per_thread = 1000;
      ocs::comm::HandleList list;
      std::vector<std::thread> workers;
      workers.reserve(threads);
      for (int t = 0; t < threads; t++) {
         workers.emplace_back([&list] {
            for (int i = 0; i < per_thread; i++) {
               const ocs::comm::HandleList::Lock lock = list.lock();
               list.append(lock, &handles[i % 3]);
            }
         });
      }
      for (std::thread &worker : workers) {
         worker.join();
      }
      CHECK(11, "every append of every thread arrived", list.size() == threads * per_thread);
      int removed = 0;
      {
         const ocs::comm::HandleList::Lock lock = list.lock();
         while (list.remove(lock, &handles[1])) {
            removed++;
         }
      }
      // every thread appended handles[1] for each i with i % 3 == 1
      constexpr int expected = threads * (per_thread / 3);
      CHECK(12, "remove() takes out one entry per call, every one of a handle",
            removed == expected && list.size() == static_cast<std::size_t>(threads * per_thread - expected));
   }

} // namespace

/**
 * @brief Run the handle list scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"HLIST-01", "order of the handle list (CS-3262)",
       "ocs::comm::HandleList keeps the handles in the order they were added and removes only listed ones",
       {"append three handles under the lock", "remove one twice and an unlisted one"},
       "the order is kept, only a listed handle is removed, first() and size() follow",
       {}, {1, 2, 3, 4, 5, 6, 7}, test_order},
      {"HLIST-02", "concurrent use of the handle list (CS-3262)",
       "appends from several threads under lock() all arrive",
       {"append from four threads", "remove one handle until it is gone"},
       "the list holds every append, remove() takes one entry per call",
       {}, {11, 12}, test_threads},
   });
}
