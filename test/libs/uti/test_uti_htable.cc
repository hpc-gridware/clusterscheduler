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

/*
 * Module test of the hash table (CS-3105): every ready made key type is stored, replaced, looked up, deleted
 * and destroyed with entries left in the table. The table copies the keys with the dup function and hands the
 * copies to the matching release function, so a build with the address sanitizer reports any mismatch between
 * the two as an alloc-dealloc mismatch or a leak.
 */

#include <cstdint>
#include <string>
#include <vector>

#include "uti/sge_htable.h"
#include "uti/sge_rmon_macros.h"

#include "ocs_module_test.h"

/** @brief Store, replace, look up and delete keys of one type, then destroy the table with entries left.
 *
 * The keys are passed as addresses of local variables that change after the store, so a hit proves that the
 * table kept its own copy. 300 entries make the table grow, deleting most of them makes it shrink again.
 *
 * @tparam Key the key type
 * @tparam MakeKey callable that turns a number into a key
 * @tparam KeyPtr callable that gives the address of a key
 * @param id the id of the first check
 * @param type name of the key type, for the labels
 * @param table the empty table to fill; it is destroyed at the end
 * @param make_key turns a number into a key
 * @param key_ptr the address the table functions get for a key
 * @return nothing; CHECK records the results
 */
template <typename Key, typename MakeKey, typename KeyPtr>
static void
test_key_type(const int id, const std::string &type, const htable table, MakeKey make_key, KeyPtr key_ptr) {
   constexpr int entries = 300;
   static int values[entries];

   bool ok = true;
   for (int i = 0; i < entries; i++) {
      Key key = make_key(i);
      sge_htable_store(table, key_ptr(key), &values[i]);
      key = make_key(i + entries); // the table must not see this change
   }
   CHECK(id, (type + ": 300 stored keys -> 300 entries").c_str(), sge_htable_get_size(table) == entries);

   for (int i = 0; i < entries; i++) {
      const Key key = make_key(i);
      const void *data = nullptr;
      ok = ok && sge_htable_lookup(table, key_ptr(key), &data) == True && data == &values[i];
   }
   const Key missing = make_key(entries);
   const void *data = nullptr;
   ok = ok && sge_htable_lookup(table, key_ptr(missing), &data) == False;
   CHECK(id + 1, (type + ": every key is found with its value, an unknown key is not found").c_str(), ok);

   // replacing the value of a stored key keeps the number of entries
   const Key first = make_key(0);
   sge_htable_store(table, key_ptr(first), &values[1]);
   ok = sge_htable_lookup(table, key_ptr(first), &data) == True && data == &values[1];
   CHECK(id + 2, (type + ": storing a stored key replaces its value, still 300 entries").c_str(),
         ok && sge_htable_get_size(table) == entries);

   for (int i = 0; i < entries - 10; i++) {
      const Key key = make_key(i);
      sge_htable_delete(table, key_ptr(key));
   }
   ok = sge_htable_get_size(table) == 10;
   for (int i = 0; i < entries; i++) {
      const Key key = make_key(i);
      ok = ok && (sge_htable_lookup(table, key_ptr(key), &data) == True) == (i >= entries - 10);
   }
   CHECK(id + 3, (type + ": after deleting 290 keys only the last 10 are found").c_str(), ok);

   // the 10 entries left are released by the destroy
   sge_htable_destroy(table);
}

/** @brief Module test entry point for the hash table key handling (CS-3105).
 *
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 on success, 1 if any check failed, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_htable");

   static char objects[600];
   const std::vector<std::string> step = {"store 300 keys from a variable that changes after each store",
                                          "look up every key and one unknown key", "store the first key again",
                                          "delete 290 keys and look up all of them",
                                          "destroy the table with 10 entries left"};
   const std::string pass = "all lookups give the stored values; no leak or alloc-dealloc mismatch under ASAN";

   const int ret = ocs::module_test::run(argc, argv, {
      {"HTABLE-01", "uint32_t keys (CS-3105)", "dup_func_uint32_t and ocs_htable_release_uint32_t", step, pass,
       {}, {1, 2, 3, 4}, [] {
          test_key_type<uint32_t>(1, "uint32_t", sge_htable_create(2, dup_func_uint32_t,
                                  ocs_htable_release_uint32_t, hash_func_uint32_t, hash_compare_uint32_t),
                                  [](const int i) { return static_cast<uint32_t>(i); },
                                  [](const uint32_t &key) { return &key; });
       }},
      {"HTABLE-02", "uint64_t keys (CS-3105)", "dup_func_uint64_t and ocs_htable_release_uint64_t, keys above "
       "bit 31", step, pass, {}, {5, 6, 7, 8}, [] {
          test_key_type<uint64_t>(5, "uint64_t", sge_htable_create(2, dup_func_uint64_t,
                                  ocs_htable_release_uint64_t, hash_func_uint64_t, hash_compare_uint64_t),
                                  [](const int i) { return (static_cast<uint64_t>(i) << 32) + i; },
                                  [](const uint64_t &key) { return &key; });
       }},
      {"HTABLE-03", "long keys (CS-3105)", "dup_func_long and ocs_htable_release_long", step, pass,
       {}, {9, 10, 11, 12}, [] {
          test_key_type<long>(9, "long", sge_htable_create(2, dup_func_long, ocs_htable_release_long,
                              hash_func_long, hash_compare_long),
                              [](const int i) { return static_cast<long>(-i); },
                              [](const long &key) { return &key; });
       }},
      {"HTABLE-04", "string keys (CS-3105)", "dup_func_string and ocs_htable_release_string, the empty string "
       "is a key", step, pass, {}, {13, 14, 15, 16}, [] {
          test_key_type<std::string>(13, "string", sge_htable_create(2, dup_func_string,
                                     ocs_htable_release_string, hash_func_string, hash_compare_string),
                                     [](const int i) { return i == 0 ? std::string{} : "key " + std::to_string(i); },
                                     [](const std::string &key) { return key.c_str(); });
       }},
      {"HTABLE-05", "pointer keys (CS-3105)", "dup_func_pointer and ocs_htable_release_pointer; the object "
       "the pointer points to is not released", step, pass, {}, {17, 18, 19, 20}, [] {
          test_key_type<char *>(17, "pointer", sge_htable_create(2, dup_func_pointer,
                                ocs_htable_release_pointer, hash_func_pointer, hash_compare_pointer),
                                [](const int i) { return &objects[i]; },
                                [](char *const &key) { return &key; });
       }},
   });

   DRETURN(ret);
}
