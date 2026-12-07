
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
 *  Portions of this software are Copyright (c) 2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Module test of the commlib host alias table (CS-3262)
 *
 * Since step 8f of the commlib redesign the host alias table of a host list is an ocs::comm::HostAliasList on a
 * std::vector:
 *   - HALIAS-01 add keeps the order, refuses a second alias for a resolved name, lookups ignore case;
 *   - HALIAS-02 remove_alias takes out the first entry with exactly this alias;
 *   - HALIAS-03 threads adding an alias for the same name at the same time: exactly one wins, the check and the
 *     insert are one step;
 *   - HALIAS-04 the cl_com_* functions on top of it: an alias replaces the resolved name, the host list copy keeps
 *     it, removing it gives the resolved name back.
 */

#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "uti/sge_stdlib.h"

#include "comm/cl_commlib.h"
#include "comm/cl_host_list.h"
#include "comm/ocs_HostAliasList.h"

#include "ocs_module_test.h"

namespace {

   /**
    * @brief HALIAS-01: add and look up
    * @return nothing
    */
   void
   test_add_and_lookup() {
      ocs::comm::HostAliasList list;
      CHECK(1, "a new table is empty and knows no name",
            list.size() == 0 && list.entries().empty() && !list.alias_of("one") && !list.resolved_name_of("1"));
      const bool added = list.add("one", "1") && list.add("two", "2") && list.add("three", "3");
      CHECK(2, "three names get an alias each, in order",
            added && list.size() == 3 && list.entries().size() == 3 && list.entries()[0].resolved_name == "one" &&
            list.entries()[1].alias_name == "2" && list.entries()[2].resolved_name == "three");
      CHECK(3, "a second alias for a name is refused, also with the name in other case",
            !list.add("two", "2-again") && !list.add("TWO", "2-again") && list.size() == 3);
      CHECK(4, "alias_of() finds the alias of a resolved name ignoring case",
            list.alias_of("one") == std::string("1") && list.alias_of("THREE") == std::string("3") &&
            !list.alias_of("four") && !list.alias_of("on"));
      CHECK(5, "resolved_name_of() finds the name behind an alias ignoring case",
            list.resolved_name_of("2") == std::string("two") && !list.resolved_name_of("4"));
   }

   /**
    * @brief HALIAS-02: remove
    * @return nothing
    */
   void
   test_remove() {
      ocs::comm::HostAliasList list;
      list.add("one", "same");
      list.add("two", "same");
      list.add("three", "Other");
      CHECK(11, "an alias is removed only on an exact match",
            !list.remove_alias("other") && !list.remove_alias("Same") && list.size() == 3);
      const std::optional<ocs::comm::HostAlias> removed = list.remove_alias("same");
      CHECK(12, "the first entry with the alias is removed and handed back",
            removed && removed->resolved_name == "one" && removed->alias_name == "same" && list.size() == 2 &&
            list.entries()[0].resolved_name == "two");
      CHECK(13, "a removed name can get an alias again",
            list.add("one", "new") && list.alias_of("one") == std::string("new"));
      CHECK(14, "removing a missing alias changes nothing", !list.remove_alias("missing") && list.size() == 3);
   }

   /** @brief Rounds of HALIAS-03 */
   constexpr int ROUNDS = 200;

   /** @brief Threads racing in each round of HALIAS-03 */
   constexpr int RACERS = 8;

   /**
    * @brief HALIAS-03: concurrent adds for the same name
    * @return nothing
    */
   void
   test_concurrent_add() {
      bool one_winner = true;
      bool one_entry = true;
      for (int round = 0; round < ROUNDS; ++round) {
         ocs::comm::HostAliasList list;
         std::atomic<bool> go{false};
         std::atomic<int> winners{0};
         std::vector<std::thread> racers;
         for (int racer = 0; racer < RACERS; ++racer) {
            racers.emplace_back([&list, &go, &winners, racer] {
               while (!go.load()) {
                  std::this_thread::yield();
               }
               if (list.add("host", "alias-" + std::to_string(racer))) {
                  ++winners;
               }
            });
         }
         go.store(true);
         for (std::thread &racer : racers) {
            racer.join();
         }
         one_winner = one_winner && winners.load() == 1;
         one_entry = one_entry && list.size() == 1;
      }
      CHECK(21, "exactly one of the threads adds its alias in every round", one_winner);
      CHECK(22, "the table holds one entry for the name in every round", one_entry);
   }

   /** @brief The alias HALIAS-04 gives the resolved name of localhost */
   const char *const TEST_ALIAS = "ocs-test-alias";

   /**
    * @brief Resolve a name through the commlib's host cache
    * @param host the name
    * @return the name the commlib gives back, empty if it cannot resolve the name
    */
   std::string
   resolve(const char *host) {
      char *name = nullptr;
      std::string result;
      if (cl_com_cached_gethostbyname(host, &name, nullptr, nullptr, nullptr) == CL_RETVAL_OK && name != nullptr) {
         result = name;
      }
      sge_free(&name);
      return result;
   }

   /**
    * @brief HALIAS-04: the commlib functions on top of the table
    * @return nothing
    */
   void
   test_commlib_api() {
      const std::string resolved = resolve("localhost");
      if (resolved.empty()) {
         CHECK(31, "an added alias replaces the resolved name", false);
         CHECK(32, "a second alias for the name is refused with CL_RETVAL_ALIAS_EXISTS", false);
         CHECK(33, "a copy of the host list has the alias", false);
         CHECK(34, "the alias is removed, a second removal reports CL_RETVAL_UNKNOWN", false);
         CHECK(35, "without the alias the resolved name comes back", false);
         return;
      }
      const bool added = cl_com_append_host_alias(const_cast<char *>(resolved.c_str()),
                                                  const_cast<char *>(TEST_ALIAS)) == CL_RETVAL_OK;
      CHECK(31, "an added alias replaces the resolved name", added && resolve("localhost") == TEST_ALIAS);
      CHECK(32, "a second alias for the name is refused with CL_RETVAL_ALIAS_EXISTS",
            cl_com_append_host_alias(const_cast<char *>(resolved.c_str()), const_cast<char *>("other-alias")) ==
            CL_RETVAL_ALIAS_EXISTS);

      cl_raw_list_t *copy = nullptr;
      bool copied = cl_host_list_copy(&copy, cl_com_get_host_list(), false) == CL_RETVAL_OK;
      if (copied) {
         const cl_host_list_data_t *data = cl_host_list_get_data(copy);
         copied = data != nullptr && data->host_alias_list->alias_of(resolved) == std::string(TEST_ALIAS) &&
                  data->host_alias_list->size() == 1;
         cl_host_list_cleanup(&copy);
      }
      CHECK(33, "a copy of the host list has the alias", copied);

      CHECK(34, "the alias is removed, a second removal reports CL_RETVAL_UNKNOWN",
            cl_com_remove_host_alias(const_cast<char *>(TEST_ALIAS)) == CL_RETVAL_OK &&
            cl_com_remove_host_alias(const_cast<char *>(TEST_ALIAS)) == CL_RETVAL_UNKNOWN);
      CHECK(35, "without the alias the resolved name comes back", resolve("localhost") == resolved);
   }

} // namespace

/** @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   if (cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr) != CL_RETVAL_OK) {
      printf("cl_com_setup_commlib() failed\n");
      return 1;
   }
   const int ret = ocs::module_test::run(argc, argv, {
      {"HALIAS-01", "host alias table (CS-3262)",
       "ocs::comm::HostAliasList::add() keeps the order and one alias per name, lookups ignore case",
       {"add three aliases", "add a second alias for a name", "look names and aliases up"},
       "the aliases are kept in order, the second alias is refused, lookups find names in any case",
       {}, {1, 2, 3, 4, 5}, test_add_and_lookup},
      {"HALIAS-02", "removing a host alias (CS-3262)",
       "remove_alias() takes out the first entry with exactly this alias",
       {"add two entries with the same alias and one more", "remove with other case", "remove", "remove again"},
       "only an exact match is removed, the first one, and handed back",
       {}, {11, 12, 13, 14}, test_remove},
      {"HALIAS-03", "concurrent adds of a host alias (CS-3262)",
       "eight threads add an alias for the same name at once, 200 rounds",
       {"start the threads together", "join them"},
       "exactly one add succeeds and the table holds one entry in every round",
       {}, {21, 22}, test_concurrent_add},
      {"HALIAS-04", "commlib host aliases (CS-3262)",
       "cl_com_append_host_alias() and cl_com_remove_host_alias() change what cl_com_cached_gethostbyname() returns",
       {"resolve localhost", "alias its resolved name and resolve again", "copy the host list",
        "remove the alias and resolve again"},
       "the alias replaces the name while it exists, the copy has it, removing it gives the name back",
       {}, {31, 32, 33, 34, 35}, test_commlib_api},
   });
   cl_com_cleanup_commlib();
   return ret;
}
