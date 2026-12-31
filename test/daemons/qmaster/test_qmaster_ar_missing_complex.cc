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
 * @brief Unit tests for an advance reservation whose requested complex does not exist any more
 *
 * An advance reservation holds copies of its hosts and queue instances. When a complex was deleted these copies still
 * named it, and the code that looked up its definition used the result unchecked. In the scheduler this ended
 * sge_qmaster, in a request it failed with an internal error (CS-3789).
 *
 * qconf refuses to delete a complex that a reservation needs, so only a module test reaches the matching, the booking
 * and the checks of a changed host or queue with a missing definition. The complex is called `gone` here. The tests
 * also pin when a reservation needs a complex, and which reservations are read from the spool area.
 */

#include <cstdio>
#include <cstring>
#include <exception>
#include <functional>
#include <string>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_advance_reservation.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_object.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_AN.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JG.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_RESL.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "sched/sge_resource_utilization.h"
#include "sched/sge_select_queue.h"
#include "sched/sge_serf.h"

#include "sge_advance_reservation_qmaster.h"

#include "ocs_test_cell.h"
#include "ocs_test_model.h"

static int failures = 0;

/**
 * @brief Run one check, an exception is a failure
 * @param id    the test id, printed with the outcome
 * @param what  what is checked
 * @param check returns whether it holds
 */
static void
run(const char *id, const char *what, const std::function<bool()> &check) {
   std::string reason;
   bool ok = false;
   try {
      ok = check();
   } catch (const std::exception &e) {
      reason = e.what();
   }
   if (ok) {
      printf("ok    [%s] %s\n", id, what);
   } else {
      printf("FAIL  [%s] %s%s%s\n", id, what, reason.empty() ? "" : ": exception ", reason.c_str());
      failures++;
   }
}

/**
 * @brief The text of the first answer
 * @param answers the answer list
 * @return the text, empty without an answer
 */
static std::string
first_text(const ocs::tom::ListPtr<ocs::tom::AN> &answers) {
   if (answers && !answers->empty()) {
      return answers->front().get<AN_text>();
   }
   return "";
}

/**
 * @brief Define a complex of type INT
 * @param centry_list the complex list
 * @param name        its name
 * @param consumable  CONSUMABLE_NO or CONSUMABLE_YES
 * @param defaultval  its default request
 */
static void
define(const ocs::tom::List<ocs::tom::CE> centry_list, const char *name, const uint32_t consumable,
       const char *defaultval) {
   const auto ep = centry_list.emplace_back<CE_name>(name);
   ep.set<CE_shortcut>(name);
   ep.set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::INT));
   ep.set<CE_relop>(CMPLXLE_OP);
   ep.set<CE_requestable>(REQU_YES);
   ep.set<CE_consumable>(consumable);
   ep.set<CE_defaultval>(defaultval);
   ocs_centry_fill_default(ep);
}

/**
 * @brief The defined complexes: slots, `other` with the default request 3 and the fixed value `fixed`
 * @return the complex list, `gone` is not in it
 */
static ocs::tom::ListPtr<ocs::tom::CE>
create_centry_list() {
   auto centry_list = ocs::tom::ListPtr<ocs::tom::CE>::create("");
   define(*centry_list, SGE_ATTR_SLOTS, CONSUMABLE_YES, "1");
   define(*centry_list, "other", CONSUMABLE_YES, "3");
   define(*centry_list, "fixed", CONSUMABLE_NO, "0");
   return centry_list;
}

/**
 * @brief Give an object a value and an empty utilization
 * @tparam ConfigF field with the values
 * @tparam ActualF field with the utilization
 * @param ep    the host or queue instance
 * @param name  the name of the complex
 * @param value the value
 */
template <auto ConfigF, auto ActualF, typename Handle>
static void
add_value(const Handle ep, const char *name, const int value) {
   const auto config = ep.template emplace_back_in<ConfigF, CE_name>(name);
   config.template set<CE_doubleval>(value);
   config.template set<CE_stringval>(std::to_string(value).c_str());
   // what centry_list_fill_config() copies from the definition as long as it exists
   config.template set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::INT));
   config.template set<CE_relop>(CMPLXLE_OP);
   config.template set<CE_requestable>(REQU_YES);
   config.template set<CE_consumable>(CONSUMABLE_YES);
   ep.template emplace_back_in<ActualF, RUE_name>(name);
}

/** @brief The default requests of a job that does not request the missing complex */
static void
test_matching() {
   printf("\n--- matching ---\n");

   const auto centry_list = create_centry_list();

   run("T01", "a parallel job is limited by the default request of the other complex only", [&centry_list] {
      const auto host = ocs::tom::ElementPtr<ocs::tom::EH>::create();
      add_value<EH_consumable_config_list, EH_resource_utilization>(*host, "gone", 1);
      add_value<EH_consumable_config_list, EH_resource_utilization>(*host, "other", 9);
      const auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
      const auto pe = ocs::tom::ElementPtr<ocs::tom::PE>::create();
      pe->set<PE_name>("test_pe");

      sge_assignment_t a{};
      a.job = *job;
      a.pe = *pe;
      a.pe_name = "test_pe";
      a.centry_list = *centry_list;
      a.start = DISPATCH_TIME_NOW;
      a.now = 1000;
      a.duration = 60;

      int slots = 0;
      bool found_master_host = false;
      const auto result = parallel_rc_slots_by_time(
         &a, &slots, host->get<EH_consumable_config_list>(), host->get<EH_resource_utilization>(),
         ocs::tom::ConstList<ocs::tom::HL>(), false, ocs::tom::ConstElement<ocs::tom::EH>(),
         ocs::tom::Element<ocs::tom::QU>(), DOMINANT_LAYER_GLOBAL, 0.0, GLOBAL_TAG, false, false, found_master_host,
         false, SGE_GLOBAL_NAME, false);
      assignment_release(&a);
      return result == DISPATCH_OK && slots == 3;
   });

   // the default request of `other` is 3
   for (const int amount : {3, 2}) {
      const bool expected = amount == 3;
      run(expected ? "T02" : "T03",
          expected ? "a sequential job matches when the other complex has enough"
                   : "a sequential job does not match when the other complex has too little",
          [&centry_list, amount, expected] {
             const auto hosts = ocs::tom::ListPtr<ocs::tom::EH>::create("");
             const auto global = hosts->emplace_back<EH_name>(ocs::tom::Host("global"));
             add_value<EH_consumable_config_list, EH_resource_utilization>(global, "gone", 1);
             add_value<EH_consumable_config_list, EH_resource_utilization>(global, "other", amount);
             const auto host = hosts->emplace_back<EH_name>(ocs::tom::Host("host_a"));
             const auto queue = ocs::tom::ElementPtr<ocs::tom::QU>::create();
             queue->set<QU_full_name>("q@host_a");
             queue->set<QU_qname>("q");
             queue->set<QU_qhostname>(ocs::tom::Host("host_a"));
             queue->set<QU_job_slots>(10);
             add_value<QU_consumable_config_list, QU_resource_utilization>(*queue, SGE_ATTR_SLOTS, 10);

             return sge_select_queue(ocs::tom::List<ocs::tom::CE>(), *queue, host, *hosts, *centry_list, false, 1,
                                     ocs::tom::ConstList<ocs::tom::ST>(), ocs::tom::ConstList<ocs::tom::US>(),
                                     ocs::tom::ConstElement<ocs::tom::JB>()) == expected;
          });
   }
}

/** @brief The missing complex is left out of a booking, everything else is booked */
static void
test_booking() {
   printf("\n--- booking ---\n");

   const auto centry_list = create_centry_list();
   const auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_job_number>(17);

   run("T11", "the resource diagram gets the other complex", [&centry_list, &job] {
      const auto host = ocs::tom::ElementPtr<ocs::tom::EH>::create();
      host->set<EH_name>(ocs::tom::Host("host_a"));
      add_value<EH_consumable_config_list, EH_resource_utilization>(*host, "gone", 6);
      add_value<EH_consumable_config_list, EH_resource_utilization>(*host, "other", 9);
      const auto gdil = ocs::tom::ElementPtr<ocs::tom::JG>::create();
      const int mods = rc_add_job_utilization(*gdil, *job, ocs::tom::ConstElement<ocs::tom::PE>(), 1,
                                              SCHEDULING_RECORD_ENTRY_TYPE_RUNNING, *host, *centry_list, 1, "host_a",
                                              1000, 60, HOST_TAG, false, true, true,
                                              ocs::tom::ConstList<ocs::tom::GRU>());
      return mods == 1 && !host->find_first_in<EH_resource_utilization, RUE_name>("other").get<RUE_utilized>().empty();
   });

   run("T12", "the usage of a queue instance gets the other complex", [&centry_list, &job] {
      const auto queue = ocs::tom::ElementPtr<ocs::tom::QU>::create();
      queue->set<QU_full_name>("q@host_a");
      add_value<QU_consumable_config_list, QU_resource_utilization>(*queue, "gone", 6);
      add_value<QU_consumable_config_list, QU_resource_utilization>(*queue, "other", 9);
      const int mods = qinstance_debit_consumable(*queue, *job, ocs::tom::ConstElement<ocs::tom::PE>(), *centry_list,
                                                  2, true, true, nullptr);
      return mods == 1 &&
             queue->find_first_in<QU_resource_utilization, RUE_name>("other").get<RUE_utilized_now>() == 6.0;
   });
}

/**
 * @brief A reservation with one slot on a host
 * @param request the complex it requests, may be nullptr
 * @return the list with the reservation
 */
static ocs::tom::ListPtr<ocs::tom::AR>
create_ar_list(const char *request) {
   auto ar_list = ocs::tom::ListPtr<ocs::tom::AR>::create("");
   const auto ar = ar_list->emplace_back<AR_id>(42);
   const auto granted = ar.emplace_back_in<AR_granted_slots, JG_qname>("q@host_a");
   granted.set<JG_qhostname>(ocs::tom::Host("host_a"));
   granted.set<JG_slots>(1);
   if (request != nullptr) {
      ar.emplace_back_in<AR_resource_list, CE_name>(request).set<CE_doubleval>(3);
   }
   return ar_list;
}

/** @brief A changed host is compared with the reservations on it */
static void
test_host_change() {
   printf("\n--- change of a host ---\n");

   const auto centry_list = create_centry_list();
   const auto ar_list = create_ar_list("gone");

   for (const int amount : {5, 1}) {
      const bool denied = amount == 1;
      run(denied ? "T22" : "T21",
          denied ? "refused when the other complex gets less than what is reserved"
                 : "accepted when the other complex has enough",
          [&centry_list, &ar_list, amount, denied] {
             const auto host = ocs::tom::ElementPtr<ocs::tom::EH>::create();
             host->set<EH_name>(ocs::tom::Host("host_a"));
             add_value<EH_consumable_config_list, EH_resource_utilization>(*host, "gone", 5);
             add_value<EH_consumable_config_list, EH_resource_utilization>(*host, "other", amount);
             host->find_first_in_rw<EH_resource_utilization, RUE_name>("other")
                .emplace_back_in<RUE_utilized, RDE_time>(1000)
                .set<RDE_amount>(3);
             ocs::tom::ListPtr<ocs::tom::AN> answers;
             return ar_list_has_reservation_due_to_host_complex_attr(*ar_list, &answers, *host, *centry_list) ==
                    denied;
          });
   }
}

/** @brief Which reservations keep a complex from being deleted, and the message naming them */
static void
test_referenced() {
   printf("\n--- deletion of a complex ---\n");

   auto centry_list = create_centry_list();
   define(*centry_list, "cons", CONSUMABLE_YES, "0");
   const auto cons = centry_list->find_first<CE_name>("cons");
   const auto fixed = centry_list->find_first<CE_name>("fixed");

   const auto ar_list = ocs::tom::ListPtr<ocs::tom::AR>::create("");
   ar_list->emplace_back<AR_id>(11);
   ar_list->emplace_back<AR_id>(12).emplace_back_in<AR_resource_list, CE_name>("cons");
   ar_list->emplace_back<AR_id>(13)
      .emplace_back_in<AR_reserved_hosts, EH_name>(ocs::tom::Host("host_a"))
      .emplace_back_in<EH_consumable_config_list, CE_name>("cons")
      .set<CE_doubleval>(3);
   ar_list->emplace_back<AR_id>(14)
      .emplace_back_in<AR_reserved_queues, QU_full_name>("q@host_a")
      .emplace_back_in<QU_consumable_config_list, CE_name>("cons")
      .set<CE_doubleval>(3);
   ar_list->emplace_back<AR_id>(15)
      .emplace_back_in<AR_reserved_hosts, EH_name>(ocs::tom::Host("host_a"))
      .emplace_back_in<EH_consumable_config_list, CE_name>("fixed")
      .set<CE_doubleval>(5);
   // a consumable without a default request that was not requested, the reservation holds nothing of it
   ar_list->emplace_back<AR_id>(16)
      .emplace_back_in<AR_reserved_hosts, EH_name>(ocs::tom::Host("host_a"))
      .emplace_back_in<EH_consumable_config_list, CE_name>("cons");

   const auto is_referenced = [&ar_list](const ocs::tom::ConstElement<ocs::tom::CE> centry, std::string &text) {
      ocs::tom::ListPtr<ocs::tom::AN> answers;
      const bool ret = centry_is_referenced(centry, &answers, ocs::tom::ConstList<ocs::tom::CQ>(),
                                            ocs::tom::ConstList<ocs::tom::EH>(), ocs::tom::ConstList<ocs::tom::RQS>(),
                                            *ar_list);
      text = first_text(answers);
      return ret;
   };

   run("T31", "the reservations are named that request the complex or hold an amount of it, no other one", [&] {
      std::string text;
      return is_referenced(cons, text) && text == "complex \"cons\" is requested by advance reservation 12, 13, 14";
   });
   run("T32", "a fixed value of the host that was not requested does not count", [&] {
      std::string text;
      return !is_referenced(fixed, text) && text.empty();
   });
   run("T33", "a requested fixed value counts", [&] {
      std::string text;
      ar_list->find_first<AR_id>(11).emplace_back_in<AR_resource_list, CE_name>("fixed");
      return is_referenced(fixed, text) && text == "complex \"fixed\" is requested by advance reservation 11";
   });
}

/** @brief A complex that is named only inside a resource map: as a characteristic of an id or in a request */
static void
test_characteristics() {
   printf("\n--- characteristics of a resource map ---\n");

   const auto centry_list = ocs::tom::ListPtr<ocs::tom::CE>::create("");
   define(*centry_list, "memory", CONSUMABLE_NO, "0");
   centry_list->front().set<CE_shortcut>("mem");
   const auto memory = centry_list->front();

   const struct {
      const char *id;        ///< the test id
      const char *request;   ///< the value of the request for the resource map
      bool named;            ///< whether it names the complex
   } cases[] = {
      {"T61", "1", false},
      {"T62", "1[memory=40G]", true},
      {"T63", "1[mem=40G]", true},
      {"T64", "2[id=gpu*,same=memory]", true},
      {"T65", "2[same=id]", false},
      {"T66", "1[id=memory]", false},
      {"T67", "1[model=memory]", false},
   };
   for (const auto &c : cases) {
      run(c.id, c.request, [&c, &memory] {
         const auto requests = ocs::tom::ListPtr<ocs::tom::CE>::create("");
         const auto request = requests->emplace_back<CE_name>("gpu");
         request.set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP));
         request.set<CE_stringval>(c.request);
         return ocs_centry_list_names_complex(*requests, memory) == c.named;
      });
   }

   run("T68", "a bracket in the value of a string is no parameter list", [&memory] {
      const auto requests = ocs::tom::ListPtr<ocs::tom::CE>::create("");
      const auto request = requests->emplace_back<CE_name>("model");
      request.set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::RESTR));
      request.set<CE_stringval>("[memory=1]");
      return !ocs_centry_list_names_complex(*requests, memory);
   });
   run("T69", "the characteristic of an id on a host", [&memory] {
      const auto host = ocs::tom::ElementPtr<ocs::tom::EH>::create();
      const auto map = host->emplace_back_in<EH_consumable_config_list, CE_name>("gpu");
      const auto id = map.emplace_back_in<CE_resource_map_list, RESL_value>("gpu0");
      const bool before = host_is_centry_referenced(*host, memory);
      id.emplace_back_in<RESL_properties, CE_name>("memory");
      return !before && host_is_centry_referenced(*host, memory);
   });
}

/** @brief A reservation with a missing complex is not created, but kept when it is read from the spool area */
static void
test_validate() {
   printf("\n--- creating and reading a reservation ---\n");

   const auto centry_list = create_centry_list();
   define(*centry_list, "map", CONSUMABLE_YES, "0");
   centry_list->find_first<CE_name>("map").set<CE_valtype>(static_cast<uint32_t>(ocs::CEntry::Type::RSMAP));
   const struct {
      const char *id;        ///< the test id
      const char *what;      ///< what the case is about
      const char *name;      ///< the first requested complex
      const char *value;     ///< the requested amount of `other`, the second request
      bool is_spool;         ///< the reservation is read from the spool area
      bool accepted;         ///< the expected result
   } cases[] = {
      {"T41", "new, known complexes", "fixed", "2", false, true},
      {"T42", "new, missing complex", "gone", "2", false, false},
      {"T43", "read, known complexes", "fixed", "2", true, true},
      {"T44", "read, missing complex", "gone", "2", true, true},
      {"T46", "read, missing characteristic in the request of a resource map", "map", "2", true, true},
      {"T45", "read, missing complex and an invalid value of another one", "gone", "abc", true, false},
   };

   for (const auto &c : cases) {
      run(c.id, c.what, [&c, &centry_list] {
         const auto ar = ocs::tom::ElementPtr<ocs::tom::AR>::create();
         ar->set<AR_id>(42);
         ar->set<AR_duration>(3600);
         ar->emplace_back_in<AR_resource_list, CE_name>(c.name)
            .set<CE_stringval>(strcmp(c.name, "map") == 0 ? "3[gone=1]" : "3");
         ar->emplace_back_in<AR_resource_list, CE_name>("other").set<CE_stringval>(c.value);
         ocs::tom::ListPtr<ocs::tom::AN> answers;
         const bool accepted =
            ar_validate(*ar, &answers, true, c.is_spool, ocs::tom::ConstList<ocs::tom::CQ>(),
                        ocs::tom::ConstList<ocs::tom::HGRP>(), *centry_list, ocs::tom::ConstList<ocs::tom::CK>(),
                        ocs::tom::ConstList<ocs::tom::PE>(), ocs::tom::ConstList<ocs::tom::US>());
         // the request stays, and the messages tell only what was refused
         return accepted == c.accepted && accepted == first_text(answers).empty() &&
                ar->get<AR_resource_list>().size() == 2;
      });
   }
}

/**
 * @brief Run the tests
 * @return 0 if all checks held, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_qmaster_ar_missing_complex");

   // host names are compared as the bootstrap file says
   const ocs::test::PrivateCell cell("test_qmaster_ar_missing_complex");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      DRETURN(1);
   }
   ocs::module_test::install_gcs_model();
   sconf_set_qs_state(QS_STATE_FULL);

   test_matching();
   test_booking();
   test_host_change();
   test_referenced();
   test_characteristics();
   test_validate();

   printf("\n%s: %d failure(s)\n", failures == 0 ? "PASSED" : "FAILED", failures);
   DRETURN(failures == 0 ? 0 : 1);
}
