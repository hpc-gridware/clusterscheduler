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
 * @brief Module test of the endpoint list of the commlib (CS-3347, CS-3262)
 *
 * Since step 8g of the commlib redesign the endpoint list is an ocs::comm::EndpointList: a std::list of entries
 * with an std::unordered_map index, one std::mutex, copies handed out only. The lock fault scenarios of CS-3347
 * (EPLIST-02 to EPLIST-05 of the raw list version) have no counterpart any more: the list has no lock that can
 * fail. The race of CS-3347, two threads defining the same endpoint, is pinned by EPLIST-04.
 *   - EPLIST-01 define appends new endpoints in order and updates known ones; a static entry stays static;
 *   - EPLIST-02 undefine removes non-static entries only, the index follows;
 *   - EPLIST-03 refresh removes unused non-static entries once per refresh interval;
 *   - EPLIST-04 threads defining, finding and removing the same endpoint at once keep list and index consistent;
 *   - EPLIST-05 an endpoint without a key is found by host, name and id;
 *   - EPLIST-06 cl_com_create_endpoint() accepts nullptr for the address;
 *   - EPLIST-07 the cl_com_*_known_endpoint_* functions on top of the global list.
 */

#include <atomic>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"
#include "comm/ocs_EndpointList.h"

#include "ocs_module_test.h"

namespace {

   /**
    * @brief Create an endpoint with an address
    * @param host the host name
    * @param name the component name
    * @param id the component id
    * @param address the address in dotted form
    * @return the endpoint; the caller frees it with cl_com_free_endpoint()
    */
   cl_com_endpoint_t *
   make_endpoint(const char *host, const char *name, const unsigned long id, const char *address) {
      struct in_addr addr{};
      inet_pton(AF_INET, address, &addr);
      return cl_com_create_endpoint(host, name, id, &addr);
   }

   /**
    * @brief EPLIST-01: define and find
    * @return nothing
    */
   void
   test_define() {
      ocs::comm::EndpointList list(100, 10);
      cl_com_endpoint_t *a = make_endpoint("host-a", "execd", 1, "10.0.0.1");
      cl_com_endpoint_t *b = make_endpoint("host-b", "execd", 1, "10.0.0.2");
      cl_com_endpoint_t *c = make_endpoint("host-a", "qmaster", 1, "10.0.0.1");

      list.define(*a, 6445, CL_CM_AC_ENABLED, false, 1000);
      list.define(*b, 6446, CL_CM_AC_DISABLED, true, 1001);
      list.define(*c, 6444, CL_CM_AC_UNDEFINED, false, 1002);
      const std::vector<ocs::comm::EndpointEntry> entries = list.entries();
      CHECK(1, "three endpoints are appended in order with their data",
            list.size() == 3 && entries.size() == 3 && entries[0].comp_host == "host-a" &&
            entries[0].comp_name == "execd" && entries[1].comp_host == "host-b" && entries[1].is_static &&
            entries[2].comp_name == "qmaster" && entries[0].service_port == 6445 && entries[0].last_used == 1000);

      const std::optional<ocs::comm::EndpointEntry> found = list.find(*b);
      CHECK(2, "find() hands out a copy of the entry",
            found && found->service_port == 6446 && found->autoclose == CL_CM_AC_DISABLED && found->is_static &&
            found->last_used == 1001 && found->hash_id == b->hash_id);

      list.define(*a, 7000, CL_CM_AC_DISABLED, true, 2000);
      list.define(*b, 7001, CL_CM_AC_ENABLED, false, 2001);
      const std::optional<ocs::comm::EndpointEntry> updated_a = list.find(*a);
      const std::optional<ocs::comm::EndpointEntry> updated_b = list.find(*b);
      CHECK(3, "defining a known endpoint updates port, autoclose and last use and appends nothing",
            list.size() == 3 && updated_a && updated_a->service_port == 7000 &&
            updated_a->autoclose == CL_CM_AC_DISABLED && updated_a->last_used == 2000 && updated_b &&
            updated_b->service_port == 7001 && updated_b->last_used == 2001);
      CHECK(4, "an entry becomes static, but a static entry stays static",
            updated_a && updated_a->is_static && updated_b && updated_b->is_static);

      cl_com_free_endpoint(&a);
      cl_com_free_endpoint(&b);
      cl_com_free_endpoint(&c);
   }

   /**
    * @brief EPLIST-02: undefine
    * @return nothing
    */
   void
   test_undefine() {
      ocs::comm::EndpointList list(100, 10);
      cl_com_endpoint_t *a = make_endpoint("host-a", "execd", 1, "10.0.0.1");
      cl_com_endpoint_t *b = make_endpoint("host-b", "execd", 1, "10.0.0.2");
      cl_com_endpoint_t *missing = make_endpoint("host-c", "execd", 1, "10.0.0.3");
      list.define(*a, 1, CL_CM_AC_UNDEFINED, false, 1000);
      list.define(*b, 2, CL_CM_AC_UNDEFINED, true, 1000);

      CHECK(11, "an unknown endpoint is not removed", !list.undefine(*missing) && list.size() == 2);
      CHECK(12, "a static endpoint is not removed", !list.undefine(*b) && list.find(*b) && list.size() == 2);
      CHECK(13, "a non-static endpoint is removed from list and index",
            list.undefine(*a) && !list.find(*a) && list.size() == 1 && list.entries()[0].comp_host == "host-b");
      list.define(*a, 3, CL_CM_AC_UNDEFINED, false, 1001);
      const std::optional<ocs::comm::EndpointEntry> again = list.find(*a);
      CHECK(14, "a removed endpoint can be defined again",
            again && again->service_port == 3 && list.size() == 2 && list.entries()[1].comp_host == "host-a");

      cl_com_free_endpoint(&a);
      cl_com_free_endpoint(&b);
      cl_com_free_endpoint(&missing);
   }

   /**
    * @brief EPLIST-03: refresh
    * @return nothing
    */
   void
   test_refresh() {
      ocs::comm::EndpointList list(10, 5);
      const long start = list.last_refresh_time();
      cl_com_endpoint_t *a = make_endpoint("host-a", "execd", 1, "10.0.0.1");
      cl_com_endpoint_t *b = make_endpoint("host-b", "execd", 1, "10.0.0.2");
      cl_com_endpoint_t *c = make_endpoint("host-c", "execd", 1, "10.0.0.3");
      list.define(*a, 1, CL_CM_AC_UNDEFINED, false, start);
      list.define(*b, 2, CL_CM_AC_UNDEFINED, true, start);
      list.define(*c, 3, CL_CM_AC_UNDEFINED, false, start + 8);

      CHECK(21, "nothing is removed before the refresh interval has passed",
            list.refresh(start + 4).empty() && list.size() == 3 && list.last_refresh_time() == start);
      const std::vector<ocs::comm::EndpointEntry> first = list.refresh(start + 11);
      CHECK(22, "after the interval the entries unused for longer than the life time are removed, static ones stay",
            first.size() == 1 && first[0].comp_host == "host-a" && list.size() == 2 && !list.find(*a) &&
            list.find(*b) && list.find(*c) && list.last_refresh_time() == start + 11);
      CHECK(23, "the next sweep waits for the interval again", list.refresh(start + 15).empty() && list.size() == 2);
      const std::vector<ocs::comm::EndpointEntry> second = list.refresh(start + 19);
      CHECK(24, "the next sweep removes the next expired entry",
            second.size() == 1 && second[0].comp_host == "host-c" && list.size() == 1 && list.find(*b));

      // the boundaries: a sweep runs at last sweep + interval, an entry used at now - life time survives it
      list.define(*a, 1, CL_CM_AC_UNDEFINED, false, start + 14);
      const std::vector<ocs::comm::EndpointEntry> third = list.refresh(start + 24);
      CHECK(25, "a sweep runs once the interval has passed exactly, an entry exactly at its life time survives",
            third.empty() && list.last_refresh_time() == start + 24 && list.find(*a));

      cl_com_free_endpoint(&a);
      cl_com_free_endpoint(&b);
      cl_com_free_endpoint(&c);
   }

   /** @brief Rounds of EPLIST-04 */
   constexpr int ROUNDS = 100;

   /** @brief Threads defining the endpoint in each round of EPLIST-04 */
   constexpr int DEFINERS = 6;

   /**
    * @brief EPLIST-04: concurrent define, find and undefine of one endpoint
    * @return nothing
    */
   void
   test_concurrent_define() {
      cl_com_endpoint_t *a = make_endpoint("host-a", "execd", 1, "10.0.0.1");
      bool once = true;
      bool consistent = true;
      for (int round = 0; round < ROUNDS; ++round) {
         ocs::comm::EndpointList list(100, 10);
         std::atomic<bool> go{false};
         std::vector<std::thread> threads;
         for (int definer = 0; definer < DEFINERS; ++definer) {
            threads.emplace_back([&list, &go, a, definer] {
               while (!go.load()) {
                  std::this_thread::yield();
               }
               for (int i = 0; i < 50; ++i) {
                  list.define(*a, definer, CL_CM_AC_UNDEFINED, false, 1000 + i);
                  [[maybe_unused]] const auto found = list.find(*a);
                  if (definer == 0 && i % 2 == 0) {
                     list.undefine(*a);
                  }
               }
            });
         }
         go.store(true);
         for (std::thread &thread : threads) {
            thread.join();
         }
         list.define(*a, 99, CL_CM_AC_UNDEFINED, false, 2000);
         const std::optional<ocs::comm::EndpointEntry> found = list.find(*a);
         once = once && list.size() == 1 && list.entries().size() == 1;
         consistent = consistent && found && found->service_port == 99 && list.undefine(*a) && list.size() == 0 &&
                      !list.find(*a);
      }
      CHECK(31, "the endpoint is in the list at most once in every round", once);
      CHECK(32, "list and index agree in every round: the entry is found, removed and gone", consistent);
      cl_com_free_endpoint(&a);
   }

   /**
    * @brief EPLIST-05: an endpoint without a key
    * @return nothing
    */
   void
   test_endpoint_without_key() {
      ocs::comm::EndpointList list(100, 10);
      cl_com_endpoint_t *a = make_endpoint("localhost", "execd", 1, "127.0.0.1");
      list.define(*a, 1, CL_CM_AC_UNDEFINED, false, 1000);

      cl_com_endpoint_t keyless{};
      keyless.comp_host = "localhost";
      keyless.comp_name = "execd";
      keyless.comp_id = 1;
      keyless.addr = a->addr;
      const std::optional<ocs::comm::EndpointEntry> found = list.find(keyless);
      CHECK(41, "an endpoint without a key is found by host, name and id", found && found->service_port == 1);
      keyless.comp_id = 2;
      CHECK(42, "another id does not match", !list.find(keyless));
      keyless.comp_id = 1;
      list.define(keyless, 5, CL_CM_AC_UNDEFINED, false, 1001);
      const std::optional<ocs::comm::EndpointEntry> updated = list.find(*a);
      CHECK(43, "defining it updates the known entry and appends none",
            list.size() == 1 && updated && updated->service_port == 5);

      // a host name that does not compare equal, but the same address, name and id: the key of the entry
      keyless.comp_host = "ocs-no-such-host.invalid";
      list.define(keyless, 6, CL_CM_AC_UNDEFINED, false, 1002);
      const std::optional<ocs::comm::EndpointEntry> by_key = list.find(keyless);
      CHECK(44, "an endpoint without a key and another host name is found under the key, by find() and define()",
            list.size() == 1 && by_key && by_key->service_port == 6 && list.undefine(keyless) && list.size() == 0);

      // define() of an entry of another list
      list.define(*a, 7, CL_CM_AC_ENABLED, true, 1003);
      ocs::comm::EndpointList other(100, 10);
      other.define(list.entries()[0], 1004);
      const std::vector<ocs::comm::EndpointEntry> copied = other.entries();
      CHECK(45, "an entry of another list is taken over with port, autoclose mode and static flag",
            copied.size() == 1 && copied[0].service_port == 7 && copied[0].autoclose == CL_CM_AC_ENABLED &&
            copied[0].is_static && copied[0].last_used == 1004 && other.find(*a));
      cl_com_free_endpoint(&a);
   }

   /**
    * @brief EPLIST-06: an endpoint can be created without an address
    * @return nothing
    */
   void
   test_create_endpoint_without_address() {
      cl_com_endpoint_t *endpoint = cl_com_create_endpoint("localhost", "execd", 6, nullptr);
      CHECK(51, "EPLIST: the endpoint is created", endpoint != nullptr);
      CHECK(52, "EPLIST: its address is 0 and its other parts are taken over",
            endpoint != nullptr && endpoint->addr.s_addr == 0 && endpoint->comp_host == "localhost" &&
            endpoint->comp_name == "execd" && endpoint->comp_id == 6 && !endpoint->hash_id.empty());
      cl_com_free_endpoint(&endpoint);
   }

   /**
    * @brief EPLIST-07: the known endpoint functions of the commlib
    * @return nothing
    */
   void
   test_known_endpoints() {
      char host[] = "localhost";
      const bool appended =
              cl_com_append_known_endpoint_from_name(host, "ocs_test", 1, 7001, CL_CM_AC_ENABLED, false) ==
              CL_RETVAL_OK &&
              cl_com_append_known_endpoint_from_name(host, "ocs_test", 2, 7002, CL_CM_AC_DISABLED, true) ==
              CL_RETVAL_OK;
      int port = 0;
      cl_xml_connection_autoclose_t autoclose = CL_CM_AC_UNDEFINED;
      CHECK(61, "known endpoints are appended and report their port and autoclose mode",
            appended && cl_com_get_known_endpoint_port_from_name(host, "ocs_test", 1, &port) == CL_RETVAL_OK &&
            port == 7001 &&
            cl_com_get_known_endpoint_autoclose_mode_from_name(host, "ocs_test", 2, &autoclose) == CL_RETVAL_OK &&
            autoclose == CL_CM_AC_DISABLED);
      CHECK(62, "a static known endpoint is not removed",
            cl_com_remove_known_endpoint_from_name(host, "ocs_test", 2) == CL_RETVAL_UNKNOWN_ENDPOINT &&
            cl_com_get_known_endpoint_port_from_name(host, "ocs_test", 2, &port) == CL_RETVAL_OK);
      CHECK(63, "a non-static known endpoint is removed",
            cl_com_remove_known_endpoint_from_name(host, "ocs_test", 1) == CL_RETVAL_OK);
      port = 42;
      CHECK(64, "a removed endpoint is unknown and reports port 0",
            cl_com_get_known_endpoint_port_from_name(host, "ocs_test", 1, &port) == CL_RETVAL_UNKNOWN_ENDPOINT &&
            port == 0);

      // one character more than ocs::comm::ENDPOINT_MAX_NAME_LENGTH
      const std::string too_long(ocs::comm::ENDPOINT_MAX_NAME_LENGTH + 1, 'n');
      const std::string longest(ocs::comm::ENDPOINT_MAX_NAME_LENGTH, 'n');
      CHECK(65, "a component name longer than the maximum is refused with CL_RETVAL_PARAMS",
            cl_com_append_known_endpoint_from_name(host, too_long.c_str(), 1, 7003, CL_CM_AC_ENABLED, false) ==
            CL_RETVAL_PARAMS &&
            cl_com_get_known_endpoint_port_from_name(host, too_long.c_str(), 1, &port) == CL_RETVAL_PARAMS);
      CHECK(66, "a component name of the maximum length is taken",
            cl_com_append_known_endpoint_from_name(host, longest.c_str(), 1, 7004, CL_CM_AC_ENABLED, false) ==
            CL_RETVAL_OK &&
            cl_com_remove_known_endpoint_from_name(host, longest.c_str(), 1) == CL_RETVAL_OK);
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
      {"EPLIST-01", "defining endpoints (CS-3262)",
       "ocs::comm::EndpointList::define() appends new endpoints in order and updates known ones",
       {"define three endpoints", "find one", "define two of them again with other data"},
       "the entries are kept in order with their data; a known endpoint is updated, a static one stays static",
       {}, {1, 2, 3, 4}, test_define},
      {"EPLIST-02", "removing endpoints (CS-3262)",
       "undefine() removes non-static entries from list and index",
       {"remove an unknown, a static and a non-static endpoint", "define the removed one again"},
       "only the non-static endpoint is removed; it can be defined again",
       {}, {11, 12, 13, 14}, test_undefine},
      {"EPLIST-03", "expiry of endpoints (CS-3262)",
       "refresh() removes non-static entries unused for longer than the life time, once per refresh interval",
       {"define two non-static and a static endpoint", "refresh before and after the interval, twice"},
       "expired non-static entries are removed when the interval has passed, static ones stay",
       {}, {21, 22, 23, 24, 25}, test_refresh},
      {"EPLIST-04", "concurrent definitions of an endpoint (CS-3347, CS-3262)",
       "six threads define one endpoint while one of them also removes it, 100 rounds",
       {"start the threads together", "join them", "define, find and remove the endpoint"},
       "the endpoint is in the list at most once and list and index agree",
       {}, {31, 32}, test_concurrent_define},
      {"EPLIST-05", "an endpoint without a key (CS-3262)",
       "an endpoint without a hash key is found by host, name and id, as cl_com_compare_endpoints() compares",
       {"define an endpoint", "find and define it through a copy without a key"},
       "the copy finds and updates the entry",
       {}, {41, 42, 43, 44, 45}, test_endpoint_without_key},
      {"EPLIST-06", "an endpoint without an address (CS-3347)",
       "cl_com_create_endpoint() accepts nullptr for the address, as documented, and gives the endpoint the address 0",
       {"create an endpoint without an address"},
       "the endpoint is created with the address 0 and the given host, name and id",
       {}, {51, 52}, test_create_endpoint_without_address},
      {"EPLIST-07", "known endpoints of the commlib (CS-3262)",
       "the cl_com_*_known_endpoint_* functions work on the global endpoint list",
       {"append a non-static and a static endpoint", "read port and autoclose mode", "remove both"},
       "port and mode are reported, only the non-static endpoint is removed and then unknown; a component name "
       "longer than the maximum is refused with CL_RETVAL_PARAMS",
       {}, {61, 62, 63, 64, 65, 66}, test_known_endpoints},
   });

   cl_com_cleanup_commlib();
   return ret;
}
