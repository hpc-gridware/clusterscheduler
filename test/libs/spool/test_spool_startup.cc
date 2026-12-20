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
 * @brief Module test of the startup write list and the blocked spooling context of sge_qmaster (CS-3623)
 */

#include <map>
#include <string>
#include <utility>

#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_SPC.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "tom/ocs_Element.h"
#include "spool/sge_spooling.h"
#include "spool/ocs_spool_startup.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"
#include "ocs_test_cell.h"

namespace {
   /// the number of writes and deletes per "type/key" that reached the rule of the test context
   std::map<std::string, int> rule_calls;

   /**
    * @brief The write function of the test rule: counts the call
    * @param answer_list not used
    * @param type not used
    * @param rule not used
    * @param object not used
    * @param key the key the object is written with
    * @param object_type the type of the object
    * @return true
    */
   bool
   count_write([[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
               [[maybe_unused]] ocs::tom::ConstElement<ocs::tom::SPT> type,
               [[maybe_unused]] ocs::tom::ConstElement<ocs::tom::SPR> rule,
               [[maybe_unused]] ocs::tom::ConstRawElement object, const char *key, const sge_object_type object_type) {
      rule_calls[std::to_string(static_cast<int>(object_type)) + "/" + key]++;
      return true;
   }

   /**
    * @brief The delete function of the test rule: counts the call
    * @param answer_list not used
    * @param type not used
    * @param rule not used
    * @param key the key of the object
    * @param object_type the type of the object
    * @return true
    */
   bool
   count_delete([[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                [[maybe_unused]] ocs::tom::ConstElement<ocs::tom::SPT> type,
                [[maybe_unused]] ocs::tom::ConstElement<ocs::tom::SPR> rule, const char *key,
                const sge_object_type object_type) {
      rule_calls["del " + std::to_string(static_cast<int>(object_type)) + "/" + key]++;
      return true;
   }

   /**
    * @brief The transaction function of the test rule: counts the call
    * @param answer_list not used
    * @param rule not used
    * @param cmd not used
    * @return true
    */
   bool
   count_transaction([[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                     [[maybe_unused]] ocs::tom::ConstElement<ocs::tom::SPR> rule,
                     [[maybe_unused]] const spooling_transaction_command cmd) {
      rule_calls["transaction"]++;
      return true;
   }

   /**
    * @brief A spooling context with one rule that only counts the writes, deletes and transactions, the default
    *        for every type
    * @return the context
    */
   ocs::tom::ElementPtr<ocs::tom::SPC>
   make_counting_context() {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      auto context = ocs_spool_create_context(&answer_list, "counting context");
      const auto rule = spool_context_create_rule(&answer_list, context.get(), "counting rule", "none", nullptr,
                                                  nullptr, nullptr, nullptr, nullptr, count_transaction, nullptr,
                                                  nullptr, nullptr, count_write, count_delete, nullptr, nullptr);
      const auto type = spool_context_create_type(&answer_list, context.get(), SGE_TYPE_ALL);
      spool_type_add_rule(&answer_list, type, rule, true);
      return context;
   }

   /**
    * @brief The number of calls that reached the rule for one object
    * @param type the object type
    * @param key the key
    * @return the number of writes
    */
   int
   writes_of(const sge_object_type type, const char *key) {
      const auto it = rule_calls.find(std::to_string(static_cast<int>(type)) + "/" + key);
      return it == rule_calls.end() ? 0 : it->second;
   }
} // namespace

/**
 * @brief A blocked context refuses writes and deletes, and an unblocked one passes them on
 * @return nothing; CHECK records the results
 */
static void
test_blocked_context() {
   rule_calls.clear();
   auto context = make_counting_context();
   auto us = ocs::tom::ElementPtr<ocs::tom::US>::create();
   us->set<US_name>("acl1");

   CHECK(1, "a new context is not blocked", !ocs::spool::writes_blocked(context.get()));

   ocs::spool::startup_block_writes(context.get());
   CHECK(2, "the context is blocked", ocs::spool::writes_blocked(context.get()));

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   const bool written = spool_write_object(&answer_list, context.get(), *us, "acl1", SGE_TYPE_USERSET);
   CHECK(3, "spool_write_object() fails on the blocked context", !written);
   CHECK(4, "the failure carries an error message", answer_list_has_error(&answer_list));
   const bool deleted = spool_delete_object(&answer_list, context.get(), SGE_TYPE_USERSET, "acl1");
   CHECK(5, "spool_delete_object() fails on the blocked context", !deleted);
   CHECK(6, "no call reached the rule", rule_calls.empty());

   std::size_t count = 99;
   CHECK(7, "an empty commit succeeds", ocs::spool::startup_commit(nullptr, context.get(), &count));
   CHECK(8, "an empty commit writes nothing", count == 0 && rule_calls.empty());
   CHECK(9, "the commit lifts the block", !ocs::spool::writes_blocked(context.get()));
   CHECK(10, "spool_write_object() passes after the commit",
         spool_write_object(nullptr, context.get(), *us, "acl1", SGE_TYPE_USERSET) &&
         writes_of(SGE_TYPE_USERSET, "acl1") == 1);

   ocs::tom::ListPtr<ocs::tom::AN> free_answers;
   spool_free_context(&free_answers, std::move(context));
}

/**
 * @brief Every recorded object is written exactly once by the commit, and not before
 * @return nothing; CHECK records the results
 */
static void
test_commit_writes_once() {
   rule_calls.clear();
   auto context = make_counting_context();
   auto acl1 = ocs::tom::ElementPtr<ocs::tom::US>::create();
   acl1->set<US_name>("acl1");
   auto acl2 = ocs::tom::ElementPtr<ocs::tom::US>::create();
   acl2->set<US_name>("acl2");
   auto acl1_new = ocs::tom::ElementPtr<ocs::tom::US>::create();
   acl1_new->set<US_name>("acl1");

   ocs::spool::startup_block_writes(context.get());
   ocs::spool::startup_record(*acl1, SGE_TYPE_USERSET, "acl1");
   ocs::spool::startup_record(*acl2, SGE_TYPE_USERSET, "acl2");
   // recorded again, as a user is by two repairs: written once
   ocs::spool::startup_record(*acl1, SGE_TYPE_USERSET, "acl1");
   // the same key of another type is another object
   ocs::spool::startup_record(*acl2, SGE_TYPE_PROJECT, "acl1");
   // a replaced object: the last handle is written
   ocs::spool::startup_record(*acl1_new, SGE_TYPE_USERSET, "acl1");

   CHECK(11, "three distinct objects are recorded", ocs::spool::startup_record_count() == 3);
   CHECK(12, "nothing is written before the commit", rule_calls.empty());

   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   std::size_t count = 0;
   const bool committed = ocs::spool::startup_commit(&answer_list, context.get(), &count);
   CHECK(13, "the commit succeeds and reports three objects", committed && count == 3);
   CHECK(14, "each object is written exactly once",
         writes_of(SGE_TYPE_USERSET, "acl1") == 1 && writes_of(SGE_TYPE_USERSET, "acl2") == 1 &&
         writes_of(SGE_TYPE_PROJECT, "acl1") == 1 && rule_calls.size() == 3);
   CHECK(15, "the list is empty after the commit", ocs::spool::startup_record_count() == 0);

   // a second commit writes nothing again
   count = 99;
   ocs::spool::startup_commit(&answer_list, context.get(), &count);
   CHECK(16, "a second commit writes nothing", count == 0 && rule_calls.size() == 3 &&
                                               writes_of(SGE_TYPE_USERSET, "acl1") == 1);

   // discard forgets without writing
   ocs::spool::startup_block_writes(context.get());
   ocs::spool::startup_record(*acl2, SGE_TYPE_USERSET, "acl2");
   ocs::spool::startup_discard();
   CHECK(17, "a discarded list is empty and nothing was written",
         ocs::spool::startup_record_count() == 0 && writes_of(SGE_TYPE_USERSET, "acl2") == 1);

   ocs::tom::ListPtr<ocs::tom::AN> free_answers;
   spool_free_context(&free_answers, std::move(context));
}

/**
 * @brief Writes that bypass spool_write_object() wait for the commit while the context is blocked (CS-3623)
 * @return nothing; CHECK records the results
 */
static void
test_deferred_writes() {
   rule_calls.clear();
   auto context = make_counting_context();
   int runs = 0;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   CHECK(20, "outside the blocked startup nothing is deferred",
         !ocs::spool::startup_defer([&runs] { runs++; }) && ocs::spool::startup_deferred_count() == 0);
   ocs::spool::startup_block_writes(context.get());
   const bool deferred = ocs::spool::startup_defer([&runs] { runs++; }) &&
                         ocs::spool::startup_defer([&runs] { runs += 10; });
   CHECK(21, "while blocked the writes are kept, not run",
         deferred && ocs::spool::startup_deferred_count() == 2 && runs == 0);
   CHECK(22, "a transaction while blocked reaches no rule and reports success",
         spool_transaction(&answer_list, context.get(), STC_begin) &&
         spool_transaction(&answer_list, context.get(), STC_commit) && rule_calls["transaction"] == 0);
   CHECK(23, "the commit runs each deferred write once",
         ocs::spool::startup_commit(&answer_list, context.get(), nullptr) && runs == 11 &&
         ocs::spool::startup_deferred_count() == 0);
   CHECK(24, "after the commit a transaction reaches the rule",
         spool_transaction(&answer_list, context.get(), STC_begin) && rule_calls["transaction"] == 1);
   runs = 0;
   ocs::spool::startup_block_writes(context.get());
   ocs::spool::startup_defer([&runs] { runs++; });
   ocs::spool::startup_discard();
   CHECK(25, "a qmaster that loses act_qmaster discards the deferred writes without running them",
         runs == 0 && ocs::spool::startup_deferred_count() == 0);
}

int main(int argc, char *argv[]) {
   // a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_spool_startup");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      return 1;
   }

   ocs::module_test::install_gcs_model();
   return ocs::module_test::run(argc, argv, {
      {"SST-01", "blocked context",
       "a spooling context blocked as sge_qmaster blocks it before it reads its spool",
       {"block the context", "write and delete an object", "commit an empty list", "write again"},
       "write and delete fail with an error and reach no rule; after the commit the write reaches the rule",
       {}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, test_blocked_context},
      {"SST-02", "commit writes once",
       "objects recorded during the load, some of them more than once",
       {"record two user sets, one of them twice and once in a newer version", "record one project",
        "commit", "commit again", "record and discard"},
       "nothing is written before the commit; the commit writes every object exactly once; a second commit and "
       "a discarded list write nothing",
       {}, {11, 12, 13, 14, 15, 16, 17}, test_commit_writes_once},
      {"SST-03", "deferred writes",
       "writes that do not go through spool_write_object(), e.g. the removals of the classic job reader, and "
       "transactions",
       {"defer outside the startup", "block, defer two writes, run a transaction", "commit", "block, defer, discard"},
       "outside the startup nothing is deferred; while blocked the writes wait and transactions reach no rule; the "
       "commit runs each write once; a discard runs none",
       {}, {20, 21, 22, 23, 24, 25}, test_deferred_writes},
   });
}
