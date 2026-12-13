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
 * @brief Module test of duplicate keys in unique fields: the debug checks, the dropped table and the logic error of the lookup (CS-3052, HDL-07, HDL-08)
 *
 * A list below the hash threshold is searched linearly, a list above it
 * through its table; every case runs on both. The free forms that replaced
 * the old interface throw where the old functions aborted on a duplicate.
 */

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <sys/wait.h>
#include <unistd.h>

#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_ElementCore.h"
#include "tom/ocs_Raw.h"
#include "tom/ocs_Select.h"
#include "tom/detail/ocs_ListP.h"

#include "ocs_module_test.h"
#include "ocs_test_model.h"
#include "tom/ocs_Types.h"
#include "uti/sge_hostname.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_string.h"
#include "ocs_test_cell.h"

using namespace ocs::tom;

/** @brief A list below the hash threshold, searched linearly */
static constexpr std::uint32_t SHORT_LIST = 5;

/** @brief A list above the hash threshold, searched through its table */
static constexpr std::uint32_t LONG_LIST = 40;

/**
 * @brief Whether a call throws the duplicate key exception, with a message naming field, key and list
 * @param call the call
 * @param field the field name the message must hold
 * @param key the key the message must hold, quoted
 * @param list the list name the message must hold
 * @return true if it threw so
 */
static bool
throws_duplicate(const std::function<void()> &call, const char *field, const char *key, const char *list) {
   try {
      call();
   } catch (const FieldException &e) {
      const std::string quoted = std::string{"\""} + key + "\"";
      return e.reason() == FieldException::Reason::DuplicateKey && std::strstr(e.what(), field) != nullptr &&
             std::strstr(e.what(), quoted.c_str()) != nullptr && std::strstr(e.what(), list) != nullptr;
   }
   return false;
}

/**
 * @brief A list of tasks numbered 1 to n
 * @param n the number of tasks
 * @return the list
 */
static ListPtr<JAT>
make_tasks(const std::uint32_t n) {
   auto tasks = ListPtr<JAT>::create("tasks");
   for (std::uint32_t i = 1; i <= n; i++) {
      tasks->emplace_back<JAT_task_number>(i);
   }
   return tasks;
}

/**
 * @brief A list of user entries named u1 to un
 * @param n the number of entries
 * @return the list
 */
static ListPtr<UE>
make_entries(const std::uint32_t n) {
   auto entries = ListPtr<UE>::create("entries");
   for (std::uint32_t i = 1; i <= n; i++) {
      entries->emplace_back<UE_name>(("u" + std::to_string(i)).c_str());
   }
   return entries;
}

/**
 * @brief A list of execution hosts named host-1 to host-n, in lower case
 * @param n the number of hosts
 * @return the list
 */
[[maybe_unused]] static ListPtr<EH>
make_hosts(const std::uint32_t n) {
   auto hosts = ListPtr<EH>::create("hosts");
   for (std::uint32_t i = 1; i <= n; i++) {
      hosts->emplace_back<EH_name>(Host{("host-" + std::to_string(i)).c_str()});
   }
   return hosts;
}

/**
 * @brief Whether the table of a field of a list is built and published
 * @param lp the list
 * @param nm the field
 * @return true if it is
 */
static bool
has_table(const ConstRawList lp, const int nm) {
   return list_hash_table(lp.raw(), field_pos(lp.descr(), nm)) != nullptr;
}

/**
 * @brief Whether every task of a list is found under its number, and the list holds n tasks
 * @param tasks the list
 * @param n the expected number of tasks
 * @return true if the list is consistent
 */
static bool
tasks_consistent(const ConstList<JAT> tasks, const std::uint32_t n) {
   if (tasks.size() != n) {
      return false;
   }
   for (const auto task : tasks) {
      if (tasks.find_first<JAT_task_number>(task.get<JAT_task_number>()).raw() != task.raw()) {
         return false;
      }
   }
   return true;
}

/**
 * @brief HDL-07 step 5: a debug build catches a duplicate key at the append and at the set
 * @return nothing; CHECK records the results
 */
static void
test_debug_checks() {
#ifdef ENABLE_DEBUG_CHECKS
   int check = 1;
   for (const std::uint32_t n : {SHORT_LIST, LONG_LIST}) {
      const char *size = n == SHORT_LIST ? "below the hash threshold" : "above the hash threshold";

      auto tasks = make_tasks(n);
      const List<JAT> typed = tasks.get();
      ElementPtr<JAT> task = ElementPtr<JAT>::create();
      task.get().set<JAT_task_number>(3u);
      const bool typed_append = throws_duplicate([&] { typed.push_back(std::move(task)); }, "JAT_task_number", "3", "tasks") &&
                                task && typed.size() == n;
      const Element<JAT> last = typed.back();
      const bool typed_set = throws_duplicate([&] { last.set<JAT_task_number>(3u); }, "JAT_task_number", "3", "tasks") &&
                             last.get<JAT_task_number>() == n;
      CHECK(check++, (std::string{"a typed append and a typed set of a duplicate number throw, "} + size).c_str(),
            typed_append && typed_set);

      // the free forms that replaced lAppendElem(), lSetUlong() and lAddUlong(), which aborted here
      ElementPtr<JAT> other = ElementPtr<JAT>::create();
      other.get().set<JAT_task_number>(3u);
      const bool free_number =
         throws_duplicate([&] { ocs::tom::append(typed.raw(), std::move(other)); }, "JAT_task_number", "3", "tasks") &&
         throws_duplicate([&] { ocs::tom::set<JAT_task_number>(last.raw(), 3u); }, "JAT_task_number", "3", "tasks") &&
         throws_duplicate([&] { ocs::tom::add<JAT_task_number>(last.raw(), 3 - n); }, "JAT_task_number", "3",
                          "tasks") &&
         typed.size() == n && last.get<JAT_task_number>() == n;

      auto entries = make_entries(n);
      const bool typed_string =
         throws_duplicate([&] { entries->back().set<UE_name>("u2"); }, "UE_name", "u2", "entries");
      // the free forms that replaced lAddElemStr() and lSetString(); the list reference form needs the raw list
      ocs::tom::ListData *entries_raw = entries.release();
      const bool free_string =
         throws_duplicate([&] { static_cast<void>(ocs::tom::emplace_back<UE_name>(&entries_raw, "u2")); }, "UE_name",
                          "u2", "entries") &&
         throws_duplicate([&] { ocs::tom::set<UE_name>(RawList{entries_raw}.back().raw(), "u2"); }, "UE_name", "u2",
                          "entries");
      entries = ListPtr<UE>(entries_raw);
      const bool free_string_unchanged = entries->size() == n;

      // host names are compared as the table compares them: a name in upper case is the same host
      auto hosts = make_hosts(n);
      const bool typed_host =
         throws_duplicate([&] { hosts->back().set<EH_name>(Host{"HOST-2"}); }, "EH_name", "HOST-2", "hosts");
      // the free forms that replaced lAddElemHost() and lSetHost()
      ocs::tom::ListData *hosts_raw = hosts.release();
      const bool free_host =
         throws_duplicate([&] { static_cast<void>(ocs::tom::emplace_back<EH_name>(&hosts_raw, "HOST-2")); },
                          "EH_name", "HOST-2", "hosts") &&
         throws_duplicate([&] { ocs::tom::set<EH_name>(RawList{hosts_raw}.back().raw(), "HOST-2"); }, "EH_name",
                          "HOST-2", "hosts");
      hosts = ListPtr<EH>(hosts_raw);
      const bool free_host_unchanged = hosts->size() == n;

      CHECK(check++, (std::string{"a typed set of a duplicate string and host name throws, "} + size).c_str(),
            typed_string && typed_host);
      CHECK(check++, (std::string{"the free forms that replaced the old interface throw on a duplicate number, "
                                  "string and host name, where the old functions aborted, "} + size).c_str(),
            free_number && free_string && free_string_unchanged && free_host && free_host_unchanged);
   }
#else
   for (int check = 1; check <= 6; check++) {
      CHECK(check, "the checks at the append and the set exist in debug builds only; this is a release build", true);
   }
#endif
}

/**
 * @brief HDL-07 step 4: an append or set of a duplicate drops the published table, in every build
 *
 * In a debug build the checks are suspended, so that the release behaviour
 * is what runs.
 *
 * @return nothing; CHECK records the results
 */
static void
test_dropped_table() {
   const UniqueCheckSuspension suspension;

   auto tasks = make_tasks(LONG_LIST);
   static_cast<void>(tasks->find_first<JAT_task_number>(1u));
   const bool built = has_table(tasks.get(), JAT_task_number);
   auto ep = ElementPtr<JAT>::create();
   ep->set<JAT_task_number>(3u);
   tasks->push_back(std::move(ep));
   const bool dropped = !has_table(tasks.get(), JAT_task_number);
   // stage 2: the next lookup builds the table again, meets the duplicate and throws, publishing nothing
   const bool lookup_throws = throws_duplicate([&] { static_cast<void>(tasks->find_first<JAT_task_number>(3u)); },
                                               "JAT_task_number", "3", "tasks");
   CHECK(7, "an append of a duplicate number does not throw and drops the table; the next lookup throws and publishes "
            "no table", built && dropped && lookup_throws && !has_table(tasks.get(), JAT_task_number) &&
            tasks->size() == LONG_LIST + 1);

   auto entries = make_entries(LONG_LIST);
   static_cast<void>(entries->find_first<UE_name>("u1"));
   const bool string_built = has_table(entries.get(), UE_name);
   entries->back().set<UE_name>("u2");
   const bool string_dropped = !has_table(entries.get(), UE_name);
   CHECK(8, "a set of a duplicate string drops the table", string_built && string_dropped);

   auto unique = make_tasks(LONG_LIST);
   static_cast<void>(unique->find_first<JAT_task_number>(1u));
   const Element<JAT> renamed = unique->back();
   renamed.set<JAT_task_number>(1000u);
   auto more_owner = ElementPtr<JAT>::create();
   more_owner->set<JAT_task_number>(1001u);
   const Element<JAT> more = unique->push_back(std::move(more_owner));
   CHECK(9, "a set and an append of new keys keep the table and are found through it",
         has_table(unique.get(), JAT_task_number) &&
         unique->find_first<JAT_task_number>(1000u).raw() == renamed.raw() &&
         unique->find_first<JAT_task_number>(1001u).raw() == more.raw() &&
         !unique->find_first<JAT_task_number>(LONG_LIST) && tasks_consistent(unique.get(), LONG_LIST + 1));
}

/**
 * @brief A list holding a key twice in a unique field, built with the debug check suspended
 * @param n the number of tasks; task n gets the number 2
 * @return the list, without a table
 */
static ListPtr<JAT>
make_tasks_with_duplicate(const std::uint32_t n) {
   const UniqueCheckSuspension suspension;
   auto tasks = make_tasks(n);
   tasks->back().set<JAT_task_number>(2u);
   return tasks;
}

/**
 * @brief HDL-07 steps 1 to 3: a lookup on a unique field that holds a key twice throws
 *
 * Above the hash threshold the lookup builds the table, meets the second
 * element and publishes nothing, in every build; below it a debug build's
 * linear search goes on to the end of the list, while a release build stops at
 * the first match and finds the first of the two (CS-3052). The free lookup on
 * a raw list, which replaced lGetElemUlong(), throws where the core throws, as
 * the old lookup aborted there.
 *
 * @return nothing; CHECK records the results
 */
static void
test_lookup() {
   int check = 14;
#ifdef ENABLE_DEBUG_CHECKS
   constexpr bool linear_finds_duplicate = true;
#else
   constexpr bool linear_finds_duplicate = false;   // a release build stops a linear lookup at the first match
#endif
   for (const std::uint32_t n : {LONG_LIST, SHORT_LIST}) {
      const char *size = n == SHORT_LIST ? "below the hash threshold" : "above the hash threshold";
      const bool finds_duplicate = n == LONG_LIST || linear_finds_duplicate;
      auto tasks = make_tasks_with_duplicate(n);
      const List<JAT> typed = tasks.get();

      // several threads look up at the same time, twice each; every lookup throws and none publishes a table
      std::vector<int> threw(4, 0);
      std::vector<std::thread> threads;
      for (std::size_t t = 0; t < threw.size(); t++) {
         threads.emplace_back([&, t] {
            // the field names of the message come from the object model, which is process-wide
            ocs::module_test::install_gcs_model();
            for (int i = 0; i < 2; i++) {
               threw[t] += throws_duplicate([&] { static_cast<void>(typed.find_first<JAT_task_number>(2u)); },
                                            "JAT_task_number", "2", "tasks") ? 1 : 0;
            }
         });
      }
      for (auto &thread : threads) {
         thread.join();
      }
      bool all = true;
      for (const int t : threw) {
         all = all && t == (finds_duplicate ? 2 : 0);
      }
      CHECK(check++, (std::string{finds_duplicate ? "every lookup of the repeated key throws, from four threads, and "
                                                    "no table is published, "
                                                  : "no lookup of the repeated key throws in a release build, from "
                                                    "four threads, and no table is published, "} + size).c_str(),
            all && !has_table(typed, JAT_task_number));

      // the free lookup on the raw list: throws where the old lookup aborted, else finds the first of the two
      const bool free_lookup =
         finds_duplicate
            ? throws_duplicate([&] { static_cast<void>(ocs::tom::find_first<JAT_task_number>(typed.raw(), 2u)); },
                               "JAT_task_number", "2", "tasks")
            : static_cast<const ocs::tom::ElementData *>(ocs::tom::find_first<JAT_task_number>(typed.raw(), 2u)) ==
                 typed.front().next().raw();
      CHECK(check++, (std::string{finds_duplicate ? "the free lookup throws, " : "the free lookup finds the first of "
                                                                                 "the two, "} + size).c_str(),
            free_lookup);

      // above the threshold every lookup builds the table and throws; below it only the repeated key is found twice
      const bool other = n == LONG_LIST
                            ? throws_duplicate([&] { static_cast<void>(typed.find_first<JAT_task_number>(1u)); },
                                               "JAT_task_number", "2", "tasks")
                            : typed.find_first<JAT_task_number>(1u).raw() == typed.front().raw();
      CHECK(check++, (std::string{"a lookup of another key "} +
                      (n == LONG_LIST ? "throws as well, the table cannot be built, " : "finds its element, ") + size)
                        .c_str(), other);
   }

   // a field hashed without MT_UNIQUE holds a key several times by design: found first, then the next
   auto changes = ListPtr<CX>::create("changes");
   for (std::uint32_t i = 0; i < LONG_LIST; i++) {
      changes->emplace_back<CX_variable>(i % 2 == 0 ? "a" : "b");
   }
   const void *iterator = nullptr;
   const ocs::tom::ElementData *first = ocs::tom::find_first<CX_variable>(changes->raw(), "a", &iterator);
   const ocs::tom::ElementData *second = ocs::tom::find_next<CX_variable>(changes->raw(), "a", &iterator);
   CHECK(20, "a non unique hashed field holding a key many times is looked up and iterated as before",
         first == changes->front().raw() && second != nullptr && second != first &&
         std::strcmp(ConstElement<CX>{second}.get<CX_variable>(), "a") == 0);
}

/**
 * @brief HDL-08: an operation that throws leaves the list, its elements and its table consistent
 *
 * Freeing twice or not at all shows under the address sanitizer.
 *
 * @return nothing; CHECK records the results
 */
static void
test_valid_after_throw() {
#ifdef ENABLE_DEBUG_CHECKS
   auto tasks = make_tasks(LONG_LIST);
   const List<JAT> typed = tasks.get();
   static_cast<void>(typed.find_first<JAT_task_number>(1u));

   bool thrown = false;
   try {
      ElementPtr<JAT> task = ElementPtr<JAT>::create();
      task.get().set<JAT_task_number>(7u);
      typed.push_back(std::move(task));
   } catch (const FieldException &) {
      thrown = true;
   }
   CHECK(10, "after a throw from an append the list, its elements and its table are consistent",
         thrown && has_table(typed, JAT_task_number) && tasks_consistent(typed, LONG_LIST));

   thrown = false;
   try {
      typed.front().set<JAT_task_number>(7u);
   } catch (const FieldException &) {
      thrown = true;
   }
   CHECK(11, "after a throw from a set the list, its elements and its table are consistent",
         thrown && has_table(typed, JAT_task_number) && tasks_consistent(typed, LONG_LIST) &&
         typed.front().get<JAT_task_number>() == 1);

   auto reduced = typed.select(what<JAT_task_number>(), "reduced");
   thrown = false;
   try {
      reduced->front().set<JAT_status>(1u);
   } catch (const FieldException &e) {
      thrown = e.reason() == FieldException::Reason::AbsentField;
   }
   CHECK(12, "after a throw from a set on an absent field the reduced list is consistent",
         thrown && tasks_consistent(reduced.get(), LONG_LIST));

   typed.front().set<JAT_task_number>(500u);
   const bool usable = typed.find_first<JAT_task_number>(500u).raw() == typed.front().raw() &&
                       !typed.find_first<JAT_task_number>(1u) && tasks_consistent(typed, LONG_LIST);
   CHECK(13, "the list stays usable for a change and a lookup", usable);
#else
   for (int check = 10; check <= 13; check++) {
      CHECK(check, "the throws come from the debug checks, which exist in debug builds only; this is a release build",
            true);
   }
#endif
}

/**
 * @brief A copy of a text in C memory, as adopt() takes it over
 *
 * @param text the text
 * @return the NUL-terminated copy from ocs::uti::c_alloc(), owned by the caller
 */
static char *
c_string(const std::string_view text) {
   char *const copy = ocs::uti::c_alloc<char>(text.size() + 1);
   std::memcpy(copy, text.data(), text.size());
   return copy;
}

/**
 * @brief adopt() takes a string over without a copy and keeps the hash table as set() does (CS-3332)
 *
 * Every string handed to adopt() belongs to the field from then on, also when it is not stored: a leak or a
 * double free shows under the address sanitizer.
 *
 * @return nothing; CHECK records the results
 */
static void
test_adopt() {
   // a unique hashed string field in a list whose table is built
   auto entries = make_entries(LONG_LIST);
   static_cast<void>(entries->find_first<UE_name>("u1"));
   const Element<UE> renamed = entries->back();
   char *const text = c_string("adopted");
   renamed.adopt<UE_name>(text);
   CHECK(21, "adopt() stores the string itself and keeps the table: found under the new name, not the old",
         renamed.get<UE_name>() == text && has_table(entries.get(), UE_name) &&
         entries->find_first<UE_name>("adopted").raw() == renamed.raw() &&
         !entries->find_first<UE_name>(("u" + std::to_string(LONG_LIST)).c_str()) && entries->size() == LONG_LIST);

   // the same text again: the field keeps its string, the new one is freed; the field's own block is a no-op
   renamed.adopt<UE_name>(c_string("adopted"));
   const bool kept = renamed.get<UE_name>() == text;
   renamed.adopt<UE_name>(text);
   CHECK(22, "adopt() of an equal text keeps the stored string, of the stored block itself changes nothing",
         kept && renamed.get<UE_name>() == text && entries->find_first<UE_name>("adopted").raw() == renamed.raw());

   // nullptr unsets the field, as set(nullptr) does; a long text is taken over complete
   const ElementPtr<VA> var = ElementPtr<VA>::create();
   var->adopt<VA_value>(nullptr);
   const bool unset = var->get<VA_value>() == nullptr;
   std::string long_text(4 << 20, 'l');
   char *const long_block = c_string(long_text);
   var->adopt<VA_value>(long_block);
   CHECK(23, "adopt(nullptr) leaves the field unset, a text of several MB is stored as the very block",
         unset && var->get<VA_value>() == long_block && std::strlen(var->get<VA_value>()) == long_text.size());

   // a host field: the table normalises the name, as for set()
   auto hosts = make_hosts(LONG_LIST);
   static_cast<void>(hosts->find_first<EH_name>(Host{"host-1"}));
   const Element<EH> host = hosts->back();
   host.adopt<EH_name>(c_string("adopted-host"));
   CHECK(24, "adopt() into a host field keeps the table; the name is found in upper case",
         has_table(hosts.get(), EH_name) && hosts->find_first<EH_name>(Host{"ADOPTED-HOST"}).raw() == host.raw());

   // refused: the string is freed by adopt(), the caller never frees it
   const Element<UE> no_entry;
   const ElementPtr<VA> reduced = ElementPtr<VA>::create(layout<VA_variable>());
   bool empty_handle = false;
   bool absent = false;
   try {
      no_entry.adopt<UE_name>(c_string("lost"));
   } catch (const FieldException &e) {
      empty_handle = e.reason() == FieldException::Reason::EmptyHandle;
   }
   try {
      reduced->adopt<VA_value>(c_string("lost"));
   } catch (const FieldException &e) {
      absent = e.reason() == FieldException::Reason::AbsentField;
   }
   CHECK(25, "an empty handle throws EmptyHandle, a reduced element AbsentField; the string is freed by adopt()",
         empty_handle && absent);

#ifdef ENABLE_DEBUG_CHECKS
   const bool duplicate =
      throws_duplicate([&] { entries->front().adopt<UE_name>(c_string("u2")); }, "UE_name", "u2", "entries");
   CHECK(26, "a debug build refuses a duplicate in a unique field; the field keeps its value, the string is freed",
         duplicate && std::strcmp(entries->front().get<UE_name>(), "u1") == 0 &&
         entries->find_first<UE_name>("u1").raw() == entries->front().raw());
#else
   CHECK(26, "the duplicate check exists in debug builds only; this is a release build", true);
#endif
}

/**
 * @brief A string lookup scans the key once and still matches only the exact key (CS-3529)
 *
 * The table hashes and compares the NUL-terminated key without measuring it first: a key that is a prefix of a
 * stored one, or that a stored one is a prefix of, must miss, and an empty key must match only an empty value.
 *
 * @return nothing; CHECK records the results
 */
static void
test_string_lookup() {
   // u1 to u40 above the threshold, the table built by the first lookup
   auto entries = make_entries(LONG_LIST);
   const bool hits = entries->find_first<UE_name>("u1").raw() == entries->front().raw() &&
                     entries->find_first<UE_name>("u40").raw() == entries->back().raw() &&
                     has_table(entries.get(), UE_name);
   CHECK(27, "a string key is found, also one that is a prefix of other stored keys", hits);

   // "u" and "u4" are prefixes of stored keys, "u400" and "u1x" have a stored key as prefix
   const bool misses = !entries->find_first<UE_name>("u") && !entries->find_first<UE_name>("u400") &&
                       !entries->find_first<UE_name>("u1x") && !entries->find_first<UE_name>("") &&
                       entries->find_first<UE_name>("u4").raw() == entries->front().next().next().next().raw();
   CHECK(28, "a key that is a prefix of a stored key, has one as prefix, or is empty misses unless stored itself",
         misses);

   // an empty value is a key of its own; erasing u10 by key leaves its prefix u1 in place
   entries->emplace_back<UE_name>("");
   const std::size_t erased = entries->erase<UE_name>("u10");
   CHECK(29, "an empty value is found under the empty key; erase by key removes the exact key only",
         entries->find_first<UE_name>("").raw() == entries->back().raw() && erased == 1 &&
         !entries->find_first<UE_name>("u10") && entries->find_first<UE_name>("u1").raw() == entries->front().raw() &&
         entries->find_first<UE_name>("u11") && has_table(entries.get(), UE_name) && entries->size() == LONG_LIST);
}

/**
 * @brief The host key comes from one normalising copy, equal to sge_hostcpy() plus sge_strtoupper() (CS-3529)
 *
 * The private cell sets ignore_fqdn and no default domain, so a host name is cut at its first dot, while a host
 * group and a matcher are passed through whole; both are upper-cased.
 *
 * @return nothing; CHECK records the results
 */
static void
test_host_key() {
   const std::vector<std::string> names{
      "", "host-1", "HOST-1", "host-1.example.com", "Host-1.Example.COM", "@allhosts", "@Grp.Sub",
      "host:gpu*.a.example.com", "host:GPU*.B.example.com", "ip:10.0.0.1", "h\xe9st.x",
      std::string(CL_MAXHOSTNAMELEN - 1, 'c'), std::string(CL_MAXHOSTNAMELEN, 'd'),
      std::string(CL_MAXHOSTNAMELEN + 20, 'e'), std::string(CL_MAXHOSTNAMELEN - 3, 'f') + ".example.com",
      "@" + std::string(CL_MAXHOSTNAMELEN + 5, 'g')};
   bool same = true;
   for (const std::string &name : names) {
      char expected[CL_MAXHOSTNAMELEN + 1];
      char got[CL_MAXHOSTNAMELEN + 1];
      sge_hostcpy(expected, name.c_str());
      sge_strtoupper(expected, CL_MAXHOSTNAMELEN);
      const std::size_t len = ocs_hostcpy_upper(got, name.c_str());
      if (std::strcmp(expected, got) != 0 || len != std::strlen(got)) {
         printf("ocs_hostcpy_upper(\"%s\") gives \"%s\" of length %zu, expected \"%s\"\n", name.c_str(), got, len,
                expected);
         same = false;
      }
   }
   CHECK(30, "ocs_hostcpy_upper() copies short names, FQDNs, groups, matchers and over-long names as sge_hostcpy() "
             "and sge_strtoupper() do, and gives the length", same);

   char untouched[] = "abc";
   CHECK(31, "a nullptr argument gives 0 and leaves the destination as it is",
         ocs_hostcpy_upper(untouched, nullptr) == 0 && std::strcmp(untouched, "abc") == 0 &&
         ocs_hostcpy_upper(nullptr, "x") == 0);

   // the table holds the keys from hash_key(), the lookup builds its key with the length
   auto hosts = make_hosts(LONG_LIST);
   Element<EH> seventh = hosts->front();
   for (int i = 1; i < 7; i++) {
      seventh = seventh.next();
   }
   CHECK(32, "a host table finds a name in another case and as FQDN, and misses a name it is a prefix of",
         hosts->find_first<EH_name>(Host{"HOST-7.Example.COM"}).raw() == seventh.raw() &&
         hosts->find_first<EH_name>(Host{"host-7"}).raw() == seventh.raw() &&
         !hosts->find_first<EH_name>(Host{"host-77"}) && !hosts->find_first<EH_name>(Host{"host-"}) &&
         has_table(hosts.get(), EH_name));

   // the core lookups answer a null name themselves, with and without a table, and reset the iterator
   bool null_misses = true;
   for (const std::uint32_t n : {SHORT_LIST, LONG_LIST}) {
      auto host_list = make_hosts(n);
      auto entry_list = make_entries(n);
      const int host_pos = field_pos(host_list->raw()->descr, EH_name);
      const int name_pos = field_pos(entry_list->raw()->descr, UE_name);
      const void *iterator = &null_misses;
      null_misses = null_misses &&
                    lookup_first<FieldType::Host>(host_list->raw(), host_pos, nullptr, &iterator) == nullptr &&
                    iterator == nullptr;
      iterator = &null_misses;
      null_misses = null_misses &&
                    lookup_first<FieldType::String>(entry_list->raw(), name_pos, nullptr, &iterator) == nullptr &&
                    iterator == nullptr;
      iterator = host_list->front().raw();
      null_misses = null_misses &&
                    lookup_next<FieldType::Host>(host_list->raw(), host_pos, nullptr, &iterator) == nullptr &&
                    iterator == nullptr;
      iterator = entry_list->front().raw();
      null_misses = null_misses &&
                    lookup_next<FieldType::String>(entry_list->raw(), name_pos, nullptr, &iterator) == nullptr &&
                    iterator == nullptr;
   }
   CHECK(34, "the core lookups of a null host or string name find nothing and reset the iterator, below and above "
             "the hash threshold", null_misses);
}

/// The default domain check passed in its child process, see default_domain_failures()
static bool default_domain_ok = false;

/**
 * @brief Compare both host name normalisations in a cell with a default domain and ignore_fqdn false (CS-3529)
 *
 * A process reads the bootstrap once, so this runs in a child forked before the test reads its own cell. A short
 * name gets the domain appended as far as CL_MAXHOSTNAMELEN allows, an FQDN, a host group and a matcher stay.
 *
 * @return the number of names on which sge_hostcpy() does not give the expected text, or on which
 *         ocs_hostcpy_upper() differs from sge_hostcpy() plus sge_strtoupper() or in its length; -1 if the cell
 *         cannot be created
 */
static int
default_domain_failures() {
   const ocs::test::PrivateCell cell("test_tom_unique_domain", "none", false, "example.com");
   if (!cell.ok()) {
      return -1;
   }
   constexpr std::size_t N = CL_MAXHOSTNAMELEN;
   // the name and what sge_hostcpy() makes of it
   const std::vector<std::pair<std::string, std::string>> cases{
      {"host-1", "host-1.example.com"},
      {"Host-1", "Host-1.example.com"},
      {"host-1.example.org", "host-1.example.org"},
      {"", ".example.com"},
      {"@grp", "@grp"},
      {"host:gpu*", "host:gpu*"},
      {std::string(N - 1, 'a'), std::string(N - 1, 'a')},
      {std::string(N - 2, 'b'), std::string(N - 2, 'b') + "."},
      {std::string(N - 3, 'c'), std::string(N - 3, 'c') + ".e"},
      {std::string(N - 12, 'd'), std::string(N - 12, 'd') + ".example.co"},
      {std::string(N - 13, 'e'), std::string(N - 13, 'e') + ".example.com"},
      {std::string(N + 10, 'f'), std::string(N - 1, 'f')}};
   int failures = 0;
   for (const auto &[name, normalised] : cases) {
      char expected[CL_MAXHOSTNAMELEN + 1];
      char got[CL_MAXHOSTNAMELEN + 1];
      sge_hostcpy(expected, name.c_str());
      const bool copy_ok = normalised == expected;
      sge_strtoupper(expected, CL_MAXHOSTNAMELEN);
      const std::size_t len = ocs_hostcpy_upper(got, name.c_str());
      if (!copy_ok || std::strcmp(expected, got) != 0 || len != std::strlen(got)) {
         printf("default domain: \"%s\" gives \"%s\" of length %zu, expected \"%s\" (upper \"%s\")\n",
                name.c_str(), got, len, normalised.c_str(), expected);
         failures++;
      }
   }
   return failures;
}

/**
 * @brief Report the default domain check, which ran in a child before the scenarios
 *
 * @return nothing; CHECK records the result
 */
static void
test_default_domain() {
   CHECK(33, "with a default domain and ignore_fqdn false, ocs_hostcpy_upper() equals sge_hostcpy() plus "
             "sge_strtoupper(): a short name gets the domain up to the length limit, an FQDN, group and matcher stay",
         default_domain_ok);
}

/**
 * @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments
 * @return the exit code of the module test framework
 */
int main(int argc, char *argv[]) {
   // CS-3529: the default domain branch needs a bootstrap of its own; a child checks it before this process reads one
   fflush(stdout);
   if (const pid_t child = fork(); child == 0) {
      const int failures = default_domain_failures();
      fflush(stdout);
      _exit(failures == 0 ? 0 : 1);
   } else if (child > 0) {
      int status = 0;
      default_domain_ok = waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
   }

   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_tom_unique");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      return 1;
   }

   ocs::module_test::install_gcs_model();
   return ocs::module_test::run(argc, argv, {
      {"UNIQUE-01", "debug checks",
       "a debug build catches a duplicate key in a unique field where it is created",
       {"append a task with a number the list holds, and set a task's number to one the list holds, through a "
        "typed handle and through the free forms that replaced the old interface",
        "set a user entry's name and a host's name to one the list holds, the host name in upper case",
        "each below and above the hash threshold"},
       "both throw, naming field, key and list, and change nothing (the old interface aborted)",
       {{"HDL-07", "covers step 5"}}, {1, 2, 3, 4, 5, 6}, test_debug_checks},
      {"UNIQUE-02", "dropped table",
       "an append or a set of a duplicate key drops the table it would corrupt",
       {"build the table of a list above the threshold with a lookup, then append a duplicate number",
        "the same with a set of a duplicate string", "set and append new keys"},
       "no throw; the table is gone, the next lookup throws and publishes none; new keys keep the table",
       {{"HDL-07", "covers step 4"}}, {7, 8, 9},
       test_dropped_table},
      {"UNIQUE-03", "valid after a throw",
       "an operation that throws leaves its list consistent",
       {"in a list above the threshold whose table exists, throw from a typed append and a typed set of a duplicate "
        "number, and from a set on an absent field of a reduced element",
        "check the number of elements and look every element up; then change one and look it up"},
       "every check holds; no leak or double free under the address sanitizer",
       {{"HDL-08", "covers"}}, {10, 11, 12, 13}, test_valid_after_throw},
      {"UNIQUE-04", "lookup",
       "a lookup on a unique field that holds a key twice is a logic error in every build",
       {"fill a list above and one below the hash threshold with a task number twice, without a lookup",
        "look the number up through the typed list, twice each from four threads",
        "look it up through the free lookup on the raw list",
        "look up another number",
        "look up and iterate a key held many times in a non unique hashed field"},
       "the typed and the free lookups throw naming field, key and list, and no table is published; above "
       "the threshold every lookup throws, below it only the repeated key; the non unique field is unaffected",
       {{"HDL-07", "covers steps 1 to 3"}}, {14, 15, 16, 17, 18, 19, 20}, test_lookup},
      {"UNIQUE-05", "adopt",
       "adopt() takes a string over without a copy and maintains the hash table as set() does",
       {"adopt a name into an entry of a list above the threshold whose table exists, look up new and old name",
        "adopt an equal text and the stored block itself", "adopt nullptr and a text of several MB",
        "adopt a host name and look it up in upper case",
        "adopt into an empty handle, into a reduced element without the field, and a duplicate (debug build)"},
       "the block itself is stored and found through the table; an equal text keeps the old one; refusals throw "
       "and free the string, nothing leaks under the address sanitizer",
       {}, {21, 22, 23, 24, 25, 26}, test_adopt},
      {"UNIQUE-06", "string lookup",
       "a string lookup reads the key once and matches only the exact key",
       {"look up stored names in a list above the threshold, among them one that is a prefix of others",
        "look up keys that are a prefix of a stored key, that have a stored key as prefix, and the empty key",
        "append an entry with an empty name, look it up; erase a name by key and look up its prefix"},
       "stored keys are found, every other key misses; the empty name is found once stored; the table stays",
       {}, {27, 28, 29}, test_string_lookup},
      {"UNIQUE-07", "host key",
       "the key of a host table comes from one normalising copy that gives its length",
       {"normalise short names, FQDNs, host groups, matchers, upper case, names at and over the length limit and "
        "the empty name with ocs_hostcpy_upper() and with sge_hostcpy() plus sge_strtoupper()",
        "pass nullptr", "look host names up in a list above the threshold in another case, as FQDN and as prefix",
        "look up a null host and string name with the core lookups, first and next, below and above the threshold"},
       "both normalisations are equal and the length is that of the copy; nullptr gives 0; lookups find the host "
       "in every form and miss the prefix; a null name finds nothing and resets the iterator",
       {}, {30, 31, 32, 34}, test_host_key},
      {"UNIQUE-08", "default domain",
       "the host key normalisation with a default domain and ignore_fqdn false",
       {"in a child process with its own cell, normalise short names, an FQDN, a host group, a matcher and names "
        "near and over the length limit with ocs_hostcpy_upper() and with sge_hostcpy() plus sge_strtoupper()"},
       "sge_hostcpy() appends the domain as far as there is room, both normalisations are equal, the length fits",
       {}, {33}, test_default_domain},
   });
}
