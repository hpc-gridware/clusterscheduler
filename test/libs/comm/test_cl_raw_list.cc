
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
 * @brief Module test of the commlib string list (CS-3262)
 *
 * The program pinned the behaviour of the commlib raw list while the commlib redesign replaced its users by
 * std:: containers. The raw list is gone since CS-3262 step 3 of the connection list, and with it scenarios
 * RAW-01 to RAW-05 and RAW-07. What is left is the scenario of ocs::comm::StringList, which replaced the string
 * list on top of the raw list in step 8b:
 *   - RAW-06 copies, duplicates, removal of the first match, the result for a missing string, draining, and two
 *     threads appending at once.
 *
 * The program keeps its name, so that the module test list of the testsuite still finds it.
 */

#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "comm/lists/ocs_StringList.h"

#include "ocs_module_test.h"

namespace {

   /**
    * @brief RAW-06: the string list, an ocs::comm::StringList since CS-3262 step 8b
    *
    * Keeps the behaviour the former commlib string list had: copies in append order, duplicates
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

} // namespace

/** @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"RAW-06", "string list (CS-3262)",
       "ocs::comm::StringList keeps copies in append order, holds duplicates, removes the first match, hands "
       "everything out with take_all() and is safe for concurrent appends",
       {"append three strings, one twice", "change the caller's string", "look up and remove strings, a missing "
        "one, a duplicate and the empty string", "drain the list", "append 1000 strings from each of two threads"},
       "the order and contents are as appended, a missing string reports false, one duplicate goes per removal, "
       "the drain empties the list, no concurrent append is lost",
       {}, {51, 52, 53, 54, 55, 56, 57, 58, 59, 60}, test_string_list},
   });
}
