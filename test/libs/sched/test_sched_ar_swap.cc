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
 * @brief Unit tests for ocs::ArResourceSwap and ocs::ScopedQsState
 *
 * A job in an advance reservation is matched while the hosts and queue instances show the resources of the
 * reservation. When the matching ended with an exception, the hosts of sge_qmaster kept the values of the
 * reservation, and the thread went on treating the cluster as empty (CS-3790).
 *
 * The matching is replaced by code that throws, returns or sorts the lists: qconf refuses the change of the
 * configuration that made the matching throw, so no client can provoke it any more. The tests compare the capacities
 * and the bookings of the hosts, the queue instance and the reservation before, during and after.
 */

#include <cstdio>
#include <stdexcept>
#include <string>

#include "uti/ocs_string_format.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_schedd_conf.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "sge_select_queue.h"

#include "ocs_test_cell.h"
#include "ocs_test_model.h"

static int failures = 0;

/** What the lists hold as long as nothing is exchanged, see snapshot() */
static constexpr char ORIGINAL[] =
   "global glob=10/4; host_a slots=16/3 extra=8/1; host_b slots=32/5; | q@host_a slots=10/2; | "
   "global glob=0/0; host_a slots=1/0 held=6/0; | q@host_a slots=1/0;";
/** What the lists hold while the reservation is shown */
static constexpr char SWAPPED[] =
   "global glob=0/0; host_a slots=1/0 held=6/0; host_b slots=32/5; | q@host_a slots=1/0; | "
   "global glob=10/4; host_a slots=16/3 extra=8/1; | q@host_a slots=10/2;";

/**
 * @brief Record the outcome of one check
 * @param id       the test id, printed with the outcome
 * @param what     what was checked
 * @param got      the value found
 * @param expected the value it should have
 */
static void
check(const char *id, const char *what, const std::string &got, const std::string &expected) {
   if (got == expected) {
      printf("ok    [%s] %s\n", id, what);
   } else {
      printf("FAIL  [%s] %s\n      expected \"%s\"\n      got      \"%s\"\n", id, what, expected.c_str(), got.c_str());
      failures++;
   }
}

/**
 * @brief Name of a queue state
 * @param state the state
 * @return its name
 */
static std::string
state_name(const qs_state_t state) {
   return state == QS_STATE_FULL ? "full" : "empty";
}

/** @brief Two hosts, the global host, a queue instance and a reservation on the global host, one host and the queue */
struct Cluster {
   ocs::tom::ListPtr<ocs::tom::EH> hosts = ocs::tom::ListPtr<ocs::tom::EH>::create("");     ///< the hosts
   ocs::tom::ListPtr<ocs::tom::QU> queues = ocs::tom::ListPtr<ocs::tom::QU>::create("");    ///< the queue instances
   ocs::tom::ElementPtr<ocs::tom::AR> ar = ocs::tom::ElementPtr<ocs::tom::AR>::create();    ///< the reservation
   sge_assignment_t a{};                                                                    ///< refers to all of them

   Cluster();
};

/**
 * @brief Give a host or a queue instance one resource
 * @tparam ConfigF field with the capacities
 * @tparam ActualF field with the bookings
 * @param ep       the host or queue instance
 * @param name     the name of the resource
 * @param capacity its capacity
 * @param booked   the amount in use
 */
template <auto ConfigF, auto ActualF, typename Handle>
static void
add_resource(const Handle ep, const char *name, const double capacity, const double booked) {
   ep.template emplace_back_in<ConfigF, CE_name>(name).template set<CE_doubleval>(capacity);
   ep.template emplace_back_in<ActualF, RUE_name>(name).template set<RUE_utilized_now>(booked);
}

/** @brief Create the objects with the values of ORIGINAL */
Cluster::Cluster() {
   const auto global = hosts->emplace_back<EH_name>(ocs::tom::Host("global"));
   add_resource<EH_consumable_config_list, EH_resource_utilization>(global, "glob", 10, 4);
   const auto host_a = hosts->emplace_back<EH_name>(ocs::tom::Host("host_a"));
   add_resource<EH_consumable_config_list, EH_resource_utilization>(host_a, "slots", 16, 3);
   add_resource<EH_consumable_config_list, EH_resource_utilization>(host_a, "extra", 8, 1);
   const auto host_b = hosts->emplace_back<EH_name>(ocs::tom::Host("host_b"));
   add_resource<EH_consumable_config_list, EH_resource_utilization>(host_b, "slots", 32, 5);

   const auto queue = queues->emplace_back<QU_full_name>("q@host_a");
   add_resource<QU_consumable_config_list, QU_resource_utilization>(queue, "slots", 10, 2);

   ar->set<AR_id>(42);
   const auto reserved_global = ar->emplace_back_in<AR_reserved_hosts, EH_name>(ocs::tom::Host("global"));
   add_resource<EH_consumable_config_list, EH_resource_utilization>(reserved_global, "glob", 0, 0);
   const auto reserved_host = ar->emplace_back_in<AR_reserved_hosts, EH_name>(ocs::tom::Host("host_a"));
   add_resource<EH_consumable_config_list, EH_resource_utilization>(reserved_host, "slots", 1, 0);
   add_resource<EH_consumable_config_list, EH_resource_utilization>(reserved_host, "held", 6, 0);
   const auto reserved_queue = ar->emplace_back_in<AR_reserved_queues, QU_full_name>("q@host_a");
   add_resource<QU_consumable_config_list, QU_resource_utilization>(reserved_queue, "slots", 1, 0);

   a.ar_id = 42;
   a.ar = *ar;
   a.host_list = *hosts;
   a.queue_list = *queues;
}

/**
 * @brief The capacities and bookings of all elements of a list, "name resource=capacity/booked ...;" for each
 * @tparam NameF   field with the name of an element
 * @tparam ConfigF field with the capacities
 * @tparam ActualF field with the bookings
 * @param list the hosts or queue instances
 * @return the text
 */
template <auto NameF, auto ConfigF, auto ActualF, typename Handle>
static std::string
list_text(const Handle list) {
   std::string text;
   for (const auto ep : list) {
      text.append(ep.template get<NameF>());
      for (const auto resource : ep.template get<ConfigF>()) {
         const char *name = resource.template get<CE_name>();
         const auto booking = ep.template find_first_in<ActualF, RUE_name>(name);
         ocs::uti::sprintf_append(text, " %s=%g/%g", name, resource.template get<CE_doubleval>(),
                                  booking ? booking.template get<RUE_utilized_now>() : -1.0);
      }
      text.append("; ");
   }
   return text;
}

/**
 * @brief The resources of hosts, queue instances, reserved hosts and reserved queue instances
 * @param c the objects
 * @return the text, comparable with ORIGINAL and SWAPPED
 */
static std::string
snapshot(const Cluster &c) {
   std::string text = list_text<EH_name, EH_consumable_config_list, EH_resource_utilization>(*c.hosts);
   text.append("| ").append(list_text<QU_full_name, QU_consumable_config_list, QU_resource_utilization>(*c.queues));
   text.append("| ").append(
      list_text<EH_name, EH_consumable_config_list, EH_resource_utilization>(c.ar->get<AR_reserved_hosts>()));
   text.append("| ").append(
      list_text<QU_full_name, QU_consumable_config_list, QU_resource_utilization>(c.ar->get<AR_reserved_queues>()));
   text.pop_back();
   return text;
}

/** @brief The resources of a reservation are shown for the lifetime of the object only */
static void
test_swap() {
   printf("\n--- resources of the reservation ---\n");

   // T01-T03: the regular end of the scope
   {
      Cluster c;
      check("T01", "before", snapshot(c), ORIGINAL);
      {
         const ocs::ArResourceSwap swap(c.a);
         check("T02", "in the scope", snapshot(c), SWAPPED);
      }
      check("T03", "after the scope", snapshot(c), ORIGINAL);
   }

   // T04-T05: an exception leaves the scope
   {
      Cluster c;
      std::string caught;
      try {
         const ocs::ArResourceSwap swap(c.a);
         throw std::runtime_error("matching failed");
      } catch (const std::runtime_error &e) {
         caught = e.what();
      }
      check("T04", "the exception reaches the caller", caught, "matching failed");
      check("T05", "after an exception", snapshot(c), ORIGINAL);
   }

   // T06-T08: the scheduler ends the exchange before the scope ends
   {
      Cluster c;
      {
         ocs::ArResourceSwap swap(c.a);
         swap.restore();
         check("T06", "after restore()", snapshot(c), ORIGINAL);
         swap.restore();
         check("T07", "after a second restore()", snapshot(c), ORIGINAL);
      }
      check("T08", "after the scope that called restore()", snapshot(c), ORIGINAL);
   }

   // T09: the matching sorts the lists of the assignment
   {
      Cluster c;
      {
         const ocs::ArResourceSwap swap(c.a);
         c.a.host_list.sort<ocs::tom::desc<EH_name>>();
      }
      c.a.host_list.sort<ocs::tom::asc<EH_name>>();
      check("T09", "after the hosts were sorted", snapshot(c), ORIGINAL);
   }
}

/** @brief Assignments with nothing or only a part to exchange */
static void
test_partial() {
   printf("\n--- without counterparts ---\n");

   // T10: a job without a reservation
   {
      Cluster c;
      c.a.ar = nullptr;
      const ocs::ArResourceSwap swap(c.a);
      check("T10", "no reservation: nothing is exchanged", snapshot(c), ORIGINAL);
   }

   // T11-T12: a reserved queue instance the job did not select, its host is exchanged nevertheless
   {
      Cluster c;
      c.queues = ocs::tom::ListPtr<ocs::tom::QU>::create("");
      c.a.queue_list = *c.queues;
      {
         const ocs::ArResourceSwap swap(c.a);
         check("T11", "queue instance not selected, in the scope", snapshot(c),
               "global glob=0/0; host_a slots=1/0 held=6/0; host_b slots=32/5; | | "
               "global glob=10/4; host_a slots=16/3 extra=8/1; | q@host_a slots=1/0;");
      }
      check("T12", "queue instance not selected, after the scope", snapshot(c),
            "global glob=10/4; host_a slots=16/3 extra=8/1; host_b slots=32/5; | | "
            "global glob=0/0; host_a slots=1/0 held=6/0; | q@host_a slots=1/0;");
   }
}

/** @brief The evaluation of the queue state is changed for the lifetime of the object only */
static void
test_qs_state() {
   printf("\n--- queue state ---\n");

   sconf_set_qs_state(QS_STATE_FULL);
   {
      const ocs::ScopedQsState state(QS_STATE_EMPTY);
      check("T13", "in the scope", state_name(sconf_get_qs_state()), "empty");
   }
   check("T14", "after the scope", state_name(sconf_get_qs_state()), "full");

   try {
      const ocs::ScopedQsState state(QS_STATE_EMPTY);
      throw std::runtime_error("matching failed");
   } catch (const std::runtime_error &) {
      check("T15", "after an exception", state_name(sconf_get_qs_state()), "full");
   }

   {
      const ocs::ScopedQsState outer(QS_STATE_EMPTY);
      {
         const ocs::ScopedQsState inner(QS_STATE_EMPTY);
      }
      check("T16", "an inner scope leaves the state of the outer one", state_name(sconf_get_qs_state()), "empty");
   }
   check("T17", "after both scopes", state_name(sconf_get_qs_state()), "full");
}

/**
 * @brief Run the tests
 * @return 0 if all checks held, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_sched_ar_swap");

   // host names are compared as the bootstrap file says
   const ocs::test::PrivateCell cell("test_sched_ar_swap");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      DRETURN(1);
   }
   ocs::module_test::install_gcs_model();

   test_swap();
   test_partial();
   test_qs_state();

   printf("\n%s: %d failure(s)\n", failures == 0 ? "PASSED" : "FAILED", failures);
   DRETURN(failures == 0 ? 0 : 1);
}
