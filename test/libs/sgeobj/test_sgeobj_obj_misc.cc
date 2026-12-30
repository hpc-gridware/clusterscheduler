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
 * @brief Unit tests for run-time typed sgeobj helpers on the checked raw API (CS-3103)
 *
 * Covers host_list_locate(), which takes the host list as a raw handle, and
 * the freeing of the master list slots of the data store, which are indexed
 * by the object type at run time, and sge_resolve_hostname() on names that
 * never reach the resolver.
 */

#include <cstdio>
#include <cstring>
#include <string>
#include <utility>

#include "comm/cl_commlib.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/ocs_DataStore.h"
#include "sgeobj/sge_advance_reservation.h"
#include "sgeobj/sge_event.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Raw.h"
#include "uti/sge.h"

#include "ocs_test_model.h"
#include "ocs_test_cell.h"

// ---------------------------------------------------------------------------
// Test infrastructure
// ---------------------------------------------------------------------------

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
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
         printf("ok    [T%02d] %s\n", (id), (label)); \
      } \
   } while (0)

// ---------------------------------------------------------------------------
// host_list_locate()
// ---------------------------------------------------------------------------

/**
 * @brief host_list_locate() on raw and typed host lists, on empty and foreign lists
 */
static void
test_host_list_locate() {
   auto hosts = ocs::tom::ListPtr<ocs::tom::EH>::create("hosts");
   const auto global_host = hosts->emplace_back<EH_name>(ocs::tom::Host(SGE_GLOBAL_NAME));
   const auto template_host = hosts->emplace_back<EH_name>(ocs::tom::Host(SGE_TEMPLATE_NAME));

   // a typed handle converts to the raw handle of the parameter
   CHECK(1, "typed list: global is found", host_list_locate(*hosts, SGE_GLOBAL_NAME) == global_host.raw());
   // a raw pointer converts as well
   const ocs::tom::ListData *raw_hosts = hosts->raw();
   CHECK(2, "raw list: template is found", host_list_locate(raw_hosts, SGE_TEMPLATE_NAME) == template_host.raw());
   CHECK(3, "unknown host: nullptr", host_list_locate(*hosts, "no_such_host_x") == nullptr);
   CHECK(4, "nullptr host name: nullptr", host_list_locate(*hosts, nullptr) == nullptr);
   CHECK(5, "nullptr list: nullptr", host_list_locate(nullptr, SGE_GLOBAL_NAME) == nullptr);

   auto empty = ocs::tom::ListPtr<ocs::tom::EH>::create("empty");
   CHECK(6, "empty list: nullptr", host_list_locate(*empty, SGE_GLOBAL_NAME) == nullptr);

   // a list of another type finds nothing (the old lookup on NoName), and does not throw
   auto centries = ocs::tom::ListPtr<ocs::tom::CE>::create("centries");
   centries->emplace_back<CE_name>(SGE_GLOBAL_NAME);
   bool threw = false;
   ocs::tom::ElementData *found = nullptr;
   try {
      found = host_list_locate(*centries, SGE_GLOBAL_NAME);
   } catch (...) {
      threw = true;
   }
   CHECK(7, "foreign list: nullptr, no throw", !threw && found == nullptr);
}

// ---------------------------------------------------------------------------
// DataStore::free_master_list() / free_all_master_lists()
// ---------------------------------------------------------------------------

/**
 * @brief The master list slots are freed through raw owners and hold nullptr afterwards
 */
static void
test_free_master_lists() {
   static_cast<void>(ocs::DataStore::replace_master_list<SGE_TYPE_USERSET>(
      ocs::tom::ListPtr<ocs::tom::US>::create("usersets")));
   CHECK(8, "slot holds the list", ocs::DataStore::master_list_raw(SGE_TYPE_USERSET));
   ocs::DataStore::free_master_list(SGE_TYPE_USERSET);
   CHECK(9, "free_master_list(): slot is nullptr", !ocs::DataStore::master_list_raw(SGE_TYPE_USERSET));
   // freeing an empty slot again is harmless
   ocs::DataStore::free_master_list(SGE_TYPE_USERSET);
   CHECK(10, "free_master_list() twice: slot is nullptr",
         !ocs::DataStore::master_list_raw(SGE_TYPE_USERSET));

   static_cast<void>(ocs::DataStore::replace_master_list<SGE_TYPE_USERSET>(
      ocs::tom::ListPtr<ocs::tom::US>::create("usersets")));
   static_cast<void>(ocs::DataStore::replace_master_list<SGE_TYPE_EXECHOST>(
      ocs::tom::ListPtr<ocs::tom::EH>::create("hosts")));
   ocs::DataStore::free_all_master_lists();
   bool all_null = true;
   for (int type = SGE_TYPE_FIRST; type < SGE_TYPE_ALL; type++) {
      if (ocs::DataStore::master_list_raw(static_cast<sge_object_type>(type))) {
         all_null = false;
      }
   }
   CHECK(11, "free_all_master_lists(): every slot is nullptr", all_null);
}

// ---------------------------------------------------------------------------
// DataStore::master_list_raw() / master_list_raw_rw() / replace_master_list_raw()
// ---------------------------------------------------------------------------

/**
 * @brief The raw accessors of the master lists of a type given at run time
 *
 * An empty slot gives empty handles; replace_master_list_raw() hands the previous list back as an owner and
 * leaves the new one in the slot, which the typed and the raw accessors then see alike.
 */
static void
test_raw_master_list_access() {
   ocs::DataStore::free_master_list(SGE_TYPE_USERSET);
   CHECK(12, "master_list_raw(): empty slot gives an empty handle", !ocs::DataStore::master_list_raw(SGE_TYPE_USERSET));
   CHECK(13, "master_list_raw_rw(): empty slot gives an empty handle",
         !ocs::DataStore::master_list_raw_rw(SGE_TYPE_USERSET));

   auto users = ocs::tom::ListPtr<ocs::tom::US>::create("usersets");
   const ocs::tom::ListData *users_raw = users.get().raw();
   auto previous = ocs::DataStore::replace_master_list_raw(SGE_TYPE_USERSET, ocs::tom::RawListPtr(std::move(users)));
   CHECK(14, "replace_master_list_raw(): an empty slot gives an empty owner back", !previous);
   CHECK(15, "replace_master_list_raw(): the slot holds the new list",
         ocs::DataStore::master_list_raw(SGE_TYPE_USERSET).raw() == users_raw
         && ocs::DataStore::master_list<SGE_TYPE_USERSET>().raw() == users_raw);

   ocs::DataStore::master_list_raw_rw(SGE_TYPE_USERSET).push_back(ocs::tom::ElementPtr<ocs::tom::US>::create());
   CHECK(16, "master_list_raw_rw(): changes the list in the slot",
         ocs::DataStore::master_list<SGE_TYPE_USERSET>().size() == 1);

   previous = ocs::DataStore::replace_master_list_raw(SGE_TYPE_USERSET, ocs::tom::RawListPtr());
   CHECK(17, "replace_master_list_raw(): the previous list comes back as the owner", previous.get().raw() == users_raw);
   CHECK(18, "replace_master_list_raw(): an empty owner leaves the slot empty",
         !ocs::DataStore::master_list_raw(SGE_TYPE_USERSET));
}

// ---------------------------------------------------------------------------
// sge_resolve_hostname()
// ---------------------------------------------------------------------------

/**
 * @brief sge_resolve_hostname() refuses an over-long name instead of truncating it (CS-3214)
 *
 * None of the names checked here reaches the resolver, so no commlib setup is needed.
 */
static void
test_resolve_hostname() {
   char unique[CL_MAXHOSTNAMELEN];

   // a name of exactly CL_MAXHOSTNAMELEN characters does not fit with its terminator
   const std::string at_limit(CL_MAXHOSTNAMELEN, 'h');
   memset(unique, 'x', sizeof(unique));
   int ret = sge_resolve_hostname(at_limit.c_str(), unique, EH_name);
   CHECK(19, "name of CL_MAXHOSTNAMELEN characters: length error", ret == CL_RETVAL_HOSTNAME_LENGTH_ERROR);
   CHECK(20, "name of CL_MAXHOSTNAMELEN characters: unique is empty", unique[0] == '\0');

   // its first CL_MAXHOSTNAMELEN - 1 characters could be the name of another host
   const std::string over_long(300, 'h');
   memset(unique, 'x', sizeof(unique));
   ret = sge_resolve_hostname(over_long.c_str(), unique, NoName);
   CHECK(21, "name of 300 characters: length error", ret == CL_RETVAL_HOSTNAME_LENGTH_ERROR);
   CHECK(22, "name of 300 characters: unique is empty", unique[0] == '\0');

   // the special names are kept as they are, without a resolver
   memset(unique, 'x', sizeof(unique));
   ret = sge_resolve_hostname(SGE_GLOBAL_NAME, unique, EH_name);
   CHECK(23, "global: kept as it is", ret == CL_RETVAL_OK && strcmp(unique, SGE_GLOBAL_NAME) == 0);

   CHECK(24, "nullptr name: parameter error", sge_resolve_hostname(nullptr, unique, EH_name) == CL_RETVAL_PARAMS);
}

// ---------------------------------------------------------------------------
// ocs_event_client_id_parse() (CS-3465)
// ---------------------------------------------------------------------------

/**
 * @brief ocs_event_client_id_parse() reads exactly one decimal number in the range of int
 *
 * Before CS-3465 qmaster read the id of `qconf -kec` with strtol() in base 0: "010" was 8, "0x10" 16, "12x" 12 and
 * "" or "abc" 0, i.e. every dynamic event client.
 */
static void
test_event_client_id_parse() {
   int id = -42;
   CHECK(25, "\"10\" is 10", ocs_event_client_id_parse("10", id) && id == 10);
   id = -42;
   CHECK(26, "\"010\" is 10, not octal 8", ocs_event_client_id_parse("010", id) && id == 10);
   id = -42;
   CHECK(27, "\"0\" is EV_ID_ANY", ocs_event_client_id_parse("0", id) && id == EV_ID_ANY);
   id = -42;
   CHECK(28, "\" 12 \" with whitespace is 12", ocs_event_client_id_parse(" 12 ", id) && id == 12);

   id = -42;
   CHECK(29, "\"0x10\" is an error", !ocs_event_client_id_parse("0x10", id));
   CHECK(30, "\"12x\" is an error", !ocs_event_client_id_parse("12x", id));
   CHECK(31, "\"\" is an error", !ocs_event_client_id_parse("", id));
   CHECK(32, "\"abc\" is an error", !ocs_event_client_id_parse("abc", id));
   CHECK(33, "\"2147483648\" (INT_MAX + 1) is an error", !ocs_event_client_id_parse("2147483648", id));
   CHECK(34, "\"4294967296\" (2^32) is an error", !ocs_event_client_id_parse("4294967296", id));
   CHECK(35, "\"99999999999999999999\" is an error", !ocs_event_client_id_parse("99999999999999999999", id));
   CHECK(36, "nullptr is an error", !ocs_event_client_id_parse(nullptr, id));
   CHECK(37, "a failed parse leaves the id unchanged", id == -42);

   CHECK(38, "\"2147483647\" (INT_MAX) is accepted",
         ocs_event_client_id_parse("2147483647", id) && id == 2147483647);

   id = -42;
   CHECK(39, "\"-1\" is an error", !ocs_event_client_id_parse("-1", id) && id == -42);
   CHECK(40, "\"+10\" is 10", ocs_event_client_id_parse("+10", id) && id == 10);
   CHECK(41, "\"ALL\" (not the keyword all) is an error", !ocs_event_client_id_parse("ALL", id));
}

// ---------------------------------------------------------------------------
// ocs_ar_id_parse() (CS-3466)
// ---------------------------------------------------------------------------

/**
 * @brief ocs_ar_id_parse() tells a decimal advance reservation id from a name, an overflow and an invalid text
 *
 * Before CS-3466 qmaster read the id of `qrdel` with strtol() in base 0: "010" was 8, "0x10" 16 and "4294967298"
 * was cut to 2.
 */
static void
test_ar_id_parse() {
   uint32_t id = 42;
   CHECK(50, "\"10\" is the id 10", ocs_ar_id_parse("10", id) == ocs::ArIdText::Id && id == 10);
   id = 42;
   CHECK(51, "\"010\" is the id 10, not octal 8", ocs_ar_id_parse("010", id) == ocs::ArIdText::Id && id == 10);
   id = 42;
   CHECK(52, "\"4294967295\" (UINT32_MAX) is an id",
         ocs_ar_id_parse("4294967295", id) == ocs::ArIdText::Id && id == 4294967295U);
   id = 42;
   CHECK(53, "\"4294967298\" is out of range, not the id 2",
         ocs_ar_id_parse("4294967298", id) == ocs::ArIdText::OutOfRange && id == 42);
   CHECK(54, "\"99999999999999999999999\" is out of range",
         ocs_ar_id_parse("99999999999999999999999", id) == ocs::ArIdText::OutOfRange);
   CHECK(55, "\"0x10\" is invalid, not the id 16", ocs_ar_id_parse("0x10", id) == ocs::ArIdText::Invalid);
   CHECK(56, "\"12x\" is invalid", ocs_ar_id_parse("12x", id) == ocs::ArIdText::Invalid);
   CHECK(57, "\"my_ar\" is a name", ocs_ar_id_parse("my_ar", id) == ocs::ArIdText::Name);
   CHECK(58, "\"ar*\" is a name pattern", ocs_ar_id_parse("ar*", id) == ocs::ArIdText::Name);
   CHECK(59, "nullptr is invalid", ocs_ar_id_parse(nullptr, id) == ocs::ArIdText::Invalid);
   CHECK(60, "a failed parse leaves the id unchanged", id == 42);

   CHECK(61, "\"4294967296\" (2^32) is out of range", ocs_ar_id_parse("4294967296", id) == ocs::ArIdText::OutOfRange);
   CHECK(62, "\"+4294967298\" is out of range", ocs_ar_id_parse("+4294967298", id) == ocs::ArIdText::OutOfRange);
   CHECK(63, "\"-1\" is invalid, not the id 4294967295", ocs_ar_id_parse("-1", id) == ocs::ArIdText::Invalid);
   CHECK(64, "\"08\" is the id 8", ocs_ar_id_parse("08", id) == ocs::ArIdText::Id && id == 8);
   CHECK(65, "\"+10\" is the id 10", ocs_ar_id_parse("+10", id) == ocs::ArIdText::Id && id == 10);
   CHECK(66, "\" 11 \" is the id 11", ocs_ar_id_parse(" 11 ", id) == ocs::ArIdText::Id && id == 11);
   CHECK(67, "\"00\" is the id 0", ocs_ar_id_parse("00", id) == ocs::ArIdText::Id && id == 0);
}

// ---------------------------------------------------------------------------

/**
 * @brief Run the checks of this module test
 * @return 0 if every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_sgeobj_obj_misc");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      return 1;
   }

   ocs::module_test::install_gcs_model();

   test_host_list_locate();
   test_free_master_lists();
   test_raw_master_list_access();
   test_resolve_hostname();
   test_event_client_id_parse();
   test_ar_id_parse();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
