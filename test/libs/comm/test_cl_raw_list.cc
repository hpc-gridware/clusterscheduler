
/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2024 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Module test of the commlib raw list and the commlib string list (CS-3262)
 *
 * Pins the behaviour of cl_raw_list.cc while the commlib redesign (step 8) replaces its users by std::
 * containers, and of ocs::comm::StringList, which replaced the string list on top of the raw list in step 8b:
 *   - RAW-01 setup and cleanup, with and without list locking, and the rejected arguments;
 *   - RAW-02 append order, navigation in both directions and the search by data pointer;
 *   - RAW-03 removing elements at the front, in the middle and at the end;
 *   - RAW-04 dechaining an element and appending it again;
 *   - RAW-05 the list lock keeps a second thread out until it is released;
 *   - RAW-06 the string list, an ocs::comm::StringList since step 8b: copies, duplicates, removal of the first
 *     match, the result for a missing string, draining, and two threads appending at once;
 *   - RAW-07 searching a nullptr list returns nullptr instead of crashing.
 */

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "comm/lists/cl_lists.h"
#include "comm/lists/ocs_StringList.h"

#include "ocs_module_test.h"

namespace {

   /** @brief Data of the first element; only its address matters to the raw list */
   char data1[] = "string_1";

   /** @brief Data of the second element */
   char data2[] = "string_2";

   /** @brief Data of the third element */
   char data3[] = "string_3";

   /**
    * @brief Set up a locked raw list holding data1, data2 and data3 in this order
    * @param list_p receives the list
    * @return true if the list was set up and every append succeeded
    */
   bool
   make_list_of_three(cl_raw_list_t **list_p) {
      if (cl_raw_list_setup(list_p, "raw list", 1) != CL_RETVAL_OK) {
         return false;
      }
      return cl_raw_list_append_elem(*list_p, data1) != nullptr && cl_raw_list_append_elem(*list_p, data2) != nullptr &&
             cl_raw_list_append_elem(*list_p, data3) != nullptr;
   }

   /**
    * @brief Remove every element, whose data the test owns, and free the list
    * @param list_p the list, set to nullptr
    * @return the result of cl_raw_list_cleanup()
    */
   int
   drop_list(cl_raw_list_t **list_p) {
      while (cl_raw_list_elem_t *elem = cl_raw_list_get_first_elem(*list_p)) {
         cl_raw_list_remove_elem(*list_p, elem);
      }
      return cl_raw_list_cleanup(list_p);
   }

   /**
    * @brief Whether the list holds exactly these data pointers, in this order, in both directions
    * @param list_p the list
    * @param expected the data pointers from first to last
    * @return true if the forward walk, the backward walk and the element count all match
    */
   bool
   holds(cl_raw_list_t *list_p, const std::vector<void *> &expected) {
      if (cl_raw_list_get_elem_count(list_p) != expected.size()) {
         return false;
      }
      size_t i = 0;
      for (auto *elem = cl_raw_list_get_first_elem(list_p); elem != nullptr; elem = cl_raw_list_get_next_elem(elem)) {
         if (i >= expected.size() || elem->data != expected[i++]) {
            return false;
         }
      }
      if (i != expected.size()) {
         return false;
      }
      for (auto *elem = cl_raw_list_get_least_elem(list_p); elem != nullptr; elem = cl_raw_list_get_last_elem(elem)) {
         if (i == 0 || elem->data != expected[--i]) {
            return false;
         }
      }
      return i == 0;
   }

   /**
    * @brief RAW-01: setup and cleanup
    * @return nothing
    */
   void
   test_setup_cleanup() {
      CHECK(1, "setup without a list pointer is CL_RETVAL_PARAMS",
            cl_raw_list_setup(nullptr, "raw list", 1) == CL_RETVAL_PARAMS);
      cl_raw_list_t *list = nullptr;
      CHECK(2, "setup without a name is CL_RETVAL_PARAMS", cl_raw_list_setup(&list, nullptr, 1) == CL_RETVAL_PARAMS);

      int ret = cl_raw_list_setup(&list, "raw list", 1);
      CHECK(3, "setup with locking gives an empty list with its own copy of the name and a mutex",
            ret == CL_RETVAL_OK && list != nullptr && cl_raw_list_get_elem_count(list) == 0 &&
            list->list_mutex != nullptr && strcmp(list->list_name, "raw list") == 0 &&
            cl_raw_list_get_first_elem(list) == nullptr && cl_raw_list_get_least_elem(list) == nullptr);
      cl_raw_list_t *kept = list;
      CHECK(4, "setup into a pointer that is already set is CL_RETVAL_PARAMS and keeps the list",
            cl_raw_list_setup(&list, "other", 1) == CL_RETVAL_PARAMS && list == kept);

      cl_raw_list_append_elem(list, data1);
      CHECK(5, "cleanup of a list that holds an element is CL_RETVAL_LIST_NOT_EMPTY and keeps the list",
            cl_raw_list_cleanup(&list) == CL_RETVAL_LIST_NOT_EMPTY && list == kept &&
            cl_raw_list_get_elem_count(list) == 1);
      CHECK(6, "cleanup of the emptied list frees it and sets the pointer to nullptr",
            drop_list(&list) == CL_RETVAL_OK && list == nullptr);
      CHECK(7, "cleanup of a nullptr list is CL_RETVAL_PARAMS",
            cl_raw_list_cleanup(&list) == CL_RETVAL_PARAMS && cl_raw_list_cleanup(nullptr) == CL_RETVAL_PARAMS);

      ret = cl_raw_list_setup(&list, "unlocked list", 0);
      CHECK(8, "setup without locking gives a list without a mutex whose lock and unlock do nothing",
            ret == CL_RETVAL_OK && list->list_mutex == nullptr && cl_raw_list_lock(list) == CL_RETVAL_OK &&
            cl_raw_list_lock(list) == CL_RETVAL_OK && cl_raw_list_unlock(list) == CL_RETVAL_OK);
      CHECK(9, "lock and unlock of a nullptr list are CL_RETVAL_PARAMS, its count is 0",
            cl_raw_list_lock(nullptr) == CL_RETVAL_PARAMS && cl_raw_list_unlock(nullptr) == CL_RETVAL_PARAMS &&
            cl_raw_list_get_elem_count(nullptr) == 0);
      cl_raw_list_cleanup(&list);
   }

   /**
    * @brief RAW-02: append order, navigation and search
    * @return nothing
    */
   void
   test_append_and_search() {
      cl_raw_list_t *list = nullptr;
      CHECK(11, "three appends succeed", make_list_of_three(&list));
      CHECK(12, "the list holds them in append order, forward and backward", holds(list, {data1, data2, data3}));

      cl_raw_list_elem_t *elem = cl_raw_list_search_elem(list, data2);
      CHECK(13, "search finds the element of a data pointer",
            elem != nullptr && elem->data == data2 && cl_raw_list_get_next_elem(elem)->data == data3 &&
            cl_raw_list_get_last_elem(elem)->data == data1);
      char same_text[] = "string_2";
      CHECK(14, "search compares pointers, not contents", cl_raw_list_search_elem(list, same_text) == nullptr);
      CHECK(15, "the first element has no predecessor, the last no successor",
            cl_raw_list_get_last_elem(cl_raw_list_get_first_elem(list)) == nullptr &&
            cl_raw_list_get_next_elem(cl_raw_list_get_least_elem(list)) == nullptr &&
            cl_raw_list_get_next_elem(nullptr) == nullptr && cl_raw_list_get_last_elem(nullptr) == nullptr);
      CHECK(16, "appending nullptr data or to a nullptr list appends nothing",
            cl_raw_list_append_elem(list, nullptr) == nullptr && cl_raw_list_append_elem(nullptr, data1) == nullptr &&
            cl_raw_list_get_elem_count(list) == 3);
      CHECK(17, "the same data pointer can be appended twice, search finds the first",
            cl_raw_list_append_elem(list, data1) != nullptr && holds(list, {data1, data2, data3, data1}) &&
            cl_raw_list_search_elem(list, data1) == cl_raw_list_get_first_elem(list));
      drop_list(&list);
   }

   /**
    * @brief RAW-03: removing elements
    * @return nothing
    */
   void
   test_remove() {
      cl_raw_list_t *list = nullptr;
      make_list_of_three(&list);
      CHECK(21, "removing the middle element returns its data and relinks its neighbours",
            cl_raw_list_remove_elem(list, cl_raw_list_search_elem(list, data2)) == data2 &&
            holds(list, {data1, data3}));
      CHECK(22, "removing an element that is not found (nullptr) returns nullptr and changes nothing",
            cl_raw_list_remove_elem(list, cl_raw_list_search_elem(list, data2)) == nullptr &&
            cl_raw_list_remove_elem(nullptr, cl_raw_list_get_first_elem(list)) == nullptr &&
            holds(list, {data1, data3}));
      CHECK(23, "removing the first element makes the second one first",
            cl_raw_list_remove_elem(list, cl_raw_list_get_first_elem(list)) == data1 && holds(list, {data3}));
      CHECK(24, "removing the last element empties the list",
            cl_raw_list_remove_elem(list, cl_raw_list_get_least_elem(list)) == data3 && holds(list, {}) &&
            cl_raw_list_get_first_elem(list) == nullptr && cl_raw_list_get_least_elem(list) == nullptr);
      cl_raw_list_append_elem(list, data1);
      cl_raw_list_append_elem(list, data2);
      cl_raw_list_append_elem(list, data3);
      CHECK(25, "removing the tail element of a refilled list keeps the rest in order",
            cl_raw_list_remove_elem(list, cl_raw_list_get_least_elem(list)) == data3 && holds(list, {data1, data2}));
      CHECK(26, "the emptied list can be cleaned up", drop_list(&list) == CL_RETVAL_OK && list == nullptr);
   }

   /**
    * @brief RAW-04: dechaining and appending again
    * @return nothing
    */
   void
   test_dechain() {
      cl_raw_list_t *list = nullptr;
      make_list_of_three(&list);
      cl_raw_list_elem_t *first = cl_raw_list_get_first_elem(list);
      CHECK(31, "dechaining the first element takes it out of the chain and clears its links",
            cl_raw_list_dechain_elem(list, first) == CL_RETVAL_OK && holds(list, {data2, data3}) &&
            first->next == nullptr && first->last == nullptr && first->data == data1);
      CHECK(32, "appending the dechained element puts it at the end",
            cl_raw_list_append_dechained_elem(list, first) == CL_RETVAL_OK && holds(list, {data2, data3, data1}));
      cl_raw_list_elem_t *middle = cl_raw_list_search_elem(list, data3);
      CHECK(33, "dechaining and appending a middle element moves it to the end",
            cl_raw_list_dechain_elem(list, middle) == CL_RETVAL_OK &&
            cl_raw_list_append_dechained_elem(list, middle) == CL_RETVAL_OK && holds(list, {data2, data1, data3}));
      CHECK(34, "dechain and append with a nullptr argument are CL_RETVAL_PARAMS",
            cl_raw_list_dechain_elem(list, nullptr) == CL_RETVAL_PARAMS &&
            cl_raw_list_dechain_elem(nullptr, middle) == CL_RETVAL_PARAMS &&
            cl_raw_list_append_dechained_elem(list, nullptr) == CL_RETVAL_PARAMS &&
            cl_raw_list_append_dechained_elem(nullptr, middle) == CL_RETVAL_PARAMS &&
            holds(list, {data2, data1, data3}));
      drop_list(&list);
   }

   /**
    * @brief RAW-05: the list lock keeps a second thread out
    * @return nothing
    */
   void
   test_lock() {
      cl_raw_list_t *list = nullptr;
      cl_raw_list_setup(&list, "locked list", 1);
      std::atomic<bool> got_lock{false};
      std::atomic<int> thread_lock_result{CL_RETVAL_UNKNOWN};

      CHECK(41, "the test thread locks the list", cl_raw_list_lock(list) == CL_RETVAL_OK);
      std::thread other([&] {
         thread_lock_result = cl_raw_list_lock(list);
         got_lock = true;
         cl_raw_list_unlock(list);
      });
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      CHECK(42, "a second thread does not get the lock while the test thread holds it", !got_lock);
      CHECK(43, "the test thread unlocks the list", cl_raw_list_unlock(list) == CL_RETVAL_OK);
      other.join();
      CHECK(44, "the second thread gets the lock after the unlock", got_lock && thread_lock_result == CL_RETVAL_OK);
      cl_raw_list_cleanup(&list);
   }

   /**
    * @brief RAW-06: the string list, an ocs::comm::StringList since CS-3262 step 8b
    *
    * Keeps the behaviour the commlib string list had on top of the raw list: copies in append order, duplicates
    * held, removal of the first match only, a missing string reported.
    *
    * @return nothing
    */
   void
   test_string_list() {
      ocs::comm::StringList list;
      CHECK(51, "a new string list is empty", list.empty() && list.size() == 0 && list.snapshot().empty());

      std::string blub = "blub";
      list.append(blub);
      list.append("blab");
      list.append(blub);
      CHECK(52, "appending keeps the order and holds a duplicate twice",
            (list.snapshot() == std::vector<std::string>{"blub", "blab", "blub"}) && list.size() == 3);
      blub[1] = 'X';
      CHECK(53, "the list holds its own copies of the strings",
            (list.snapshot() == std::vector<std::string>{"blub", "blab", "blub"}));
      CHECK(54, "contains() finds a held string and no other",
            list.contains("blab") && !list.contains("bla") && !list.contains("missing"));
      CHECK(55, "removing a string takes it out", list.remove("blab") &&
                                                  (list.snapshot() == std::vector<std::string>{"blub", "blub"}));
      CHECK(56, "removing a string the list does not hold reports false and changes nothing",
            !list.remove("missing") && list.size() == 2);
      CHECK(57, "removing a duplicate takes out one copy only",
            list.remove("blub") && (list.snapshot() == std::vector<std::string>{"blub"}));
      list.append("");
      CHECK(58, "the empty string is a string like any other",
            list.size() == 2 && list.contains("") && list.remove("") && list.size() == 1);
      const std::vector<std::string> taken = list.take_all();
      CHECK(59, "take_all() hands out every string in order and empties the list",
            (taken == std::vector<std::string>{"blub"}) && list.empty() && list.take_all().empty());

      constexpr int PER_THREAD = 1000;
      std::thread first([&list] {
         for (int i = 0; i < PER_THREAD; ++i) {
            list.append("first " + std::to_string(i));
         }
      });
      std::thread second([&list] {
         for (int i = 0; i < PER_THREAD; ++i) {
            list.append("second " + std::to_string(i));
         }
      });
      first.join();
      second.join();
      const std::vector<std::string> all = list.take_all();
      int next_first = 0;
      int next_second = 0;
      bool in_order = true;
      for (const std::string &text : all) {
         if (text.rfind("first ", 0) == 0) {
            in_order = in_order && text == "first " + std::to_string(next_first++);
         } else {
            in_order = in_order && text == "second " + std::to_string(next_second++);
         }
      }
      CHECK(60, "two threads appending at once lose nothing and keep their own order",
            all.size() == 2 * PER_THREAD && in_order && next_first == PER_THREAD && next_second == PER_THREAD);
   }

   /**
    * @brief RAW-07: searching a nullptr list
    * @return nothing
    */
   void
   test_search_nullptr_list() {
      CHECK(71, "searching a nullptr list finds nothing instead of dereferencing it",
            cl_raw_list_search_elem(nullptr, data1) == nullptr);
      CHECK(72, "searching a nullptr list for nullptr data finds nothing",
            cl_raw_list_search_elem(nullptr, nullptr) == nullptr);
      cl_raw_list_t *list = nullptr;
      make_list_of_three(&list);
      CHECK(73, "searching a list for nullptr data finds nothing, no element carries nullptr",
            cl_raw_list_search_elem(list, nullptr) == nullptr && holds(list, {data1, data2, data3}));
      drop_list(&list);
   }

} // namespace

/** @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"RAW-01", "raw list setup and cleanup (CS-3262)",
       "cl_raw_list_setup() creates an empty list, with a mutex only when locking is enabled, and refuses a missing or "
       "already set list pointer; cl_raw_list_cleanup() frees only an empty list",
       {"set up with bad arguments, with locking, and into a set pointer", "clean up a list holding an element",
        "empty it and clean up again", "set up a list without locking and lock it twice"},
       "the bad arguments are CL_RETVAL_PARAMS, a non-empty list is kept with CL_RETVAL_LIST_NOT_EMPTY, an empty list "
       "is freed, a list without locking locks as a no-op",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9}, test_setup_cleanup},
      {"RAW-02", "raw list append, navigation and search (CS-3262)",
       "cl_raw_list_append_elem() appends at the end; first, least, next and last walk the chain; "
       "cl_raw_list_search_elem() finds the first element whose data pointer matches",
       {"append three elements", "walk the list both ways", "search by pointer and by an equal text elsewhere",
        "append nullptr data and the same pointer twice"},
       "the order is the append order, search matches pointers only and finds the first duplicate",
       {}, {11, 12, 13, 14, 15, 16, 17}, test_append_and_search},
      {"RAW-03", "raw list removal (CS-3262)",
       "cl_raw_list_remove_elem() unlinks an element anywhere in the chain and returns its data",
       {"remove the middle, a missing, the first and the last element", "refill the list and remove the tail"},
       "the data comes back, the neighbours are relinked, nullptr changes nothing, the empty list can be cleaned up",
       {}, {21, 22, 23, 24, 25, 26}, test_remove},
      {"RAW-04", "raw list dechain and append again (CS-3262)",
       "cl_raw_list_dechain_elem() unlinks an element without freeing it and cl_raw_list_append_dechained_elem() "
       "puts it back at the end",
       {"dechain the first element and append it", "dechain a middle element and append it",
        "pass nullptr arguments"},
       "the element moves to the end with its data, nullptr arguments are CL_RETVAL_PARAMS",
       {}, {31, 32, 33, 34}, test_dechain},
      {"RAW-05", "raw list lock (CS-3262)",
       "cl_raw_list_lock() keeps a second thread out until cl_raw_list_unlock()",
       {"lock the list", "let a second thread try to lock it for 200 ms", "unlock and join the thread"},
       "the second thread gets the lock only after the unlock",
       {}, {41, 42, 43, 44}, test_lock},
      {"RAW-06", "string list (CS-3262)",
       "ocs::comm::StringList keeps copies in append order, holds duplicates, removes the first match, hands "
       "everything out with take_all() and is safe for concurrent appends",
       {"append three strings, one twice", "change the caller's string", "look up and remove strings, a missing "
        "one, a duplicate and the empty string", "drain the list", "append 1000 strings from each of two threads"},
       "the order and contents are as appended, a missing string reports false, one duplicate goes per removal, "
       "the drain empties the list, no concurrent append is lost",
       {}, {51, 52, 53, 54, 55, 56, 57, 58, 59, 60}, test_string_list},
      {"RAW-07", "raw list search in a nullptr list (CS-3262)",
       "cl_raw_list_search_elem() returns nullptr for a nullptr list; before the fix it read the list type of the "
       "nullptr list after the empty search and crashed",
       {"search a nullptr list for a pointer and for nullptr", "search a list of three for nullptr"},
       "every search returns nullptr, the list is unchanged",
       {}, {71, 72, 73}, test_search_nullptr_list},
   });
}
