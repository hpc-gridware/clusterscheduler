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
 * @brief Keys of the hash tables of the lists: string keys that refer to the values inside the elements,
 *        host keys, and the order of the elements of a non unique key (CS-3469)
 *
 * The hash table of an #MT_STRING field stores a view on the value inside the element instead of a copy. These
 * tests change, exchange and free such values while the element is in a hashed list, then reuse the freed memory
 * and grow the table, so that a view left on a freed value shows as a wrong lookup (and as an error under ASAN).
 * Host keys must find what the linear search finds (needs SGE_ROOT, for the bootstrap file of the cell), and a
 * non unique key must yield its elements in list order after removals and value changes.
 */

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "tom/detail/ocs_Hash.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_ElementCore.h"
#include "tom/ocs_FreeAccess.h"
#include "tom/ocs_Host.h"
#include "tom/ocs_ListCore.h"
#include "tom/ocs_Raw.h"
#include "tom/ocs_Types.h"
#include "uti/ocs_Alloc.h"

#include "ocs_test_model.h"
#include "ocs_test_cell.h"

/** @brief The fields of the object type of these tests */
enum {
   KEY_id = 1, ///< a number with a unique hash
   KEY_name,   ///< a string with a unique hash
   KEY_group,  ///< a string with a non unique hash
   KEY_host,   ///< a host name with a non unique hash
};

LISTDEF(KEY_Type)
   SGE_ULONG (KEY_id,    MT_HASH | MT_UNIQUE)
   SGE_STRING(KEY_name,  MT_HASH | MT_UNIQUE)
   SGE_STRING(KEY_group, MT_HASH)
   SGE_HOST  (KEY_host,  MT_HASH)
LISTEND(KEY_Type)

/// Number of failed checks
static int s_fail = 0;

/**
 * @brief Record one check
 * @param id the number of the check
 * @param label what is checked
 * @param ok the result
 */
static void check(const int id, const char *label, const bool ok) {
   std::printf("%s [T%02d] %s\n", ok ? "ok   " : "FAIL ", id, label);
   if (!ok) {
      s_fail++;
   }
}

/**
 * @brief Append an element
 * @param lp the list
 * @param id the unique number
 * @param name the unique string
 * @param group the non unique string
 * @param host the host name
 * @return the element, owned by the list
 */
static ocs::tom::ElementData *add(const ocs::tom::RawList lp, const std::uint32_t id, const std::string &name,
                                  const char *group, const char *host) {
   auto ep = ocs::tom::RawElementPtr::create(KEY_Type);
   ep->set(KEY_id, id);
   ep->set(KEY_name, name.c_str());
   ep->set(KEY_group, group);
   ep->set(KEY_host, ocs::tom::Host(host));
   return lp.push_back(std::move(ep)).raw();
}

/**
 * @brief The element the unique string lookup finds
 * @param lp the list
 * @param name the key
 * @return the element, or nullptr
 */
static const ocs::tom::ElementData *by_name(const ocs::tom::ConstRawList lp, const char *name) {
   return lp.find_first(KEY_name, name).raw();
}

/**
 * @brief The elements a non unique lookup yields, in the order lookup_first() and lookup_next() return them
 * @tparam T the field type
 * @param lp the list
 * @param nm the field
 * @param key the key
 * @return the elements
 */
template <ocs::tom::FieldType T>
static std::vector<const ocs::tom::ElementData *> all_of(const ocs::tom::ConstRawList lp, const int nm,
                                                          const ocs::tom::KeyArgOf<T> key) {
   std::vector<const ocs::tom::ElementData *> found;
   const int pos = ocs::tom::field_pos(lp.descr(), nm);
   const void *it = nullptr;
   for (const ocs::tom::ElementData *ep = ocs::tom::lookup_first<T>(lp.raw(), pos, key, &it); ep != nullptr;
        ep = ocs::tom::lookup_next<T>(lp.raw(), pos, key, &it)) {
      found.push_back(ep);
   }
   return found;
}

/**
 * @brief The elements of a list that hold a string value, in list order: what a non unique lookup has to yield
 * @param lp the list
 * @param nm the string field
 * @param value the value
 * @return the elements
 */
static std::vector<const ocs::tom::ElementData *> linear(const ocs::tom::ConstRawList lp, const int nm,
                                                         const char *value) {
   std::vector<const ocs::tom::ElementData *> found;
   for (const ocs::tom::ConstRawElement ep : lp) {
      const char *held = ep.get<const char *>(nm);
      if (held != nullptr && std::strcmp(held, value) == 0) {
         found.push_back(ep.raw());
      }
   }
   return found;
}

/**
 * @brief Allocate and fill strings of the given length, so that freed memory of that size is reused and overwritten
 * @param length the string length
 * @return the strings, to be freed with release_clobber()
 */
static std::vector<char *> clobber(const std::size_t length) {
   std::vector<char *> blocks;
   for (int i = 0; i < 64; i++) {
      auto *block = ocs::uti::c_alloc_uninit<char>(length + 1);
      std::memset(block, 'X', length);
      block[length] = '\0';
      blocks.push_back(block);
   }
   return blocks;
}

/**
 * @brief Whether the unique string lookup finds an element under the pattern clobber() writes
 *
 * A table that kept a view on a freed value reads the pattern there once the memory is reused: glibc and jemalloc
 * hand a freed block of the same size out again first. So this finds an element exactly when a view dangles.
 *
 * @param lp the list
 * @param length the length of the freed value
 * @return true when an element is found under the pattern
 */
static bool finds_clobbered(const ocs::tom::ConstRawList lp, const std::size_t length) {
   const std::string pattern(length, 'X');
   return by_name(lp, pattern.c_str()) != nullptr;
}

/**
 * @brief Free the strings of clobber()
 * @param blocks the strings
 */
static void release_clobber(std::vector<char *> &blocks) {
   for (char *&block : blocks) {
      ocs::uti::c_free(block);
   }
   blocks.clear();
}

/**
 * @brief Grow the list, so that its tables are rehashed, and check that every element is still found by its name
 * @param lp the list
 * @param first the first number to use for the new elements
 * @param n the number of new elements
 * @return true when every element of the list is found by its name
 */
static bool grow_and_find_all(const ocs::tom::RawList lp, const std::uint32_t first, const int n) {
   for (int i = 0; i < n; i++) {
      add(lp, first + i, "grown-" + std::to_string(first + i), "grown", "growhost");
   }
   for (const ocs::tom::ConstRawElement ep : ocs::tom::ConstRawList(lp)) {
      if (by_name(lp, ep.get<const char *>(KEY_name)) != ep.raw()) {
         return false;
      }
   }
   return true;
}

/**
 * @brief Unique string key: a value that changes, is exchanged or leaves with its element
 */
static void test_unique_string() {
   std::printf("\n--- unique string key ---\n");
   auto owner = ocs::tom::RawListPtr::create(KEY_Type, ocs::tom::Hashing::On, "keys");
   const ocs::tom::RawList lp = owner.get();
   ocs::tom::ElementData *a = add(lp, 1, "name-aaaaaaaa", "g", "h1");
   ocs::tom::ElementData *b = add(lp, 2, "name-bbbbbbbb", "g", "h1");
   add(lp, 3, "name-cccccccc", "g", "h1");
   check(1, "a unique string key is found", by_name(lp, "name-aaaaaaaa") == a);

   // the set frees the old value: the table must not keep a view on it
   ocs::tom::set(a, KEY_name, "name-renamed");
   auto blocks = clobber(std::strlen("name-aaaaaaaa"));
   check(2, "the old value is not found after a set, no view on the freed value",
         by_name(lp, "name-aaaaaaaa") == nullptr && !finds_clobbered(lp, std::strlen("name-aaaaaaaa")));
   check(3, "the new value is found after a set", by_name(lp, "name-renamed") == a);
   check(4, "every element is found after the table grew", grow_and_find_all(lp, 100, 200));
   release_clobber(blocks);

   // an element that leaves the list takes its value along
   lp.erase(ocs::tom::RawElement(b));
   blocks = clobber(std::strlen("name-bbbbbbbb"));
   check(5, "a removed element is not found, no view on its freed value",
         by_name(lp, "name-bbbbbbbb") == nullptr && !finds_clobbered(lp, std::strlen("name-bbbbbbbb")));
   check(6, "every element is found after a removal", grow_and_find_all(lp, 700, 200));
   release_clobber(blocks);
}

/**
 * @brief Non unique string key: the element whose value the key refers to changes or leaves, order of the chain
 */
static void test_non_unique_string() {
   std::printf("\n--- non unique string key ---\n");
   auto owner = ocs::tom::RawListPtr::create(KEY_Type, ocs::tom::Hashing::On, "groups");
   const ocs::tom::RawList lp = owner.get();
   std::vector<ocs::tom::ElementData *> elems;
   for (std::uint32_t i = 0; i < 12; i++) {
      elems.push_back(add(lp, i, "e" + std::to_string(i), i % 3 == 0 ? "group-zero" : i % 3 == 1 ? "group-one"
                                                                                                    : "group-two",
                          "h"));
   }
   const ocs::tom::ConstRawList clp = lp;
   bool order = true;
   for (const char *g : {"group-zero", "group-one", "group-two"}) {
      order = order && all_of<ocs::tom::FieldType::String>(clp, KEY_group, g) == linear(clp, KEY_group, g);
   }
   check(11, "a non unique key yields its elements in list order", order);

   // elems[0] created the chain of group-zero, so the key refers to its value; then the value changes
   ocs::tom::set(elems[0], KEY_group, "group-moved");
   auto blocks = clobber(std::strlen("group-zero"));
   check(12, "the key stays when the element it referred to changes its value",
         all_of<ocs::tom::FieldType::String>(clp, KEY_group, "group-zero") == linear(clp, KEY_group, "group-zero"));
   check(13, "the changed element is found under its new value",
         all_of<ocs::tom::FieldType::String>(clp, KEY_group, "group-moved").size() == 1);
   grow_and_find_all(lp, 100, 300);
   check(14, "the key is still found after the table grew",
         all_of<ocs::tom::FieldType::String>(clp, KEY_group, "group-zero") == linear(clp, KEY_group, "group-zero"));
   release_clobber(blocks);

   // the element the key refers to now (elems[3]) leaves the list, then one from the middle of the chain
   lp.erase(ocs::tom::RawElement(elems[3]));
   lp.erase(ocs::tom::RawElement(elems[7]));
   blocks = clobber(std::strlen("group-zero"));
   grow_and_find_all(lp, 500, 300);
   order = true;
   for (const char *g : {"group-zero", "group-one", "group-two", "group-moved"}) {
      order = order && all_of<ocs::tom::FieldType::String>(clp, KEY_group, g) == linear(clp, KEY_group, g);
   }
   check(15, "after removals every key yields its elements in list order", order);
   release_clobber(blocks);

   // the last elements of a key leave: the key is gone
   for (ocs::tom::ElementData *ep : elems) {
      if (ep != elems[3] && ep != elems[7] && ep != elems[0] &&
          std::strcmp(ocs::tom::ConstRawElement(ep).get<const char *>(KEY_group), "group-zero") == 0) {
         lp.erase(ocs::tom::RawElement(ep));
      }
   }
   check(16, "a key whose elements all left yields nothing",
         all_of<ocs::tom::FieldType::String>(clp, KEY_group, "group-zero").empty());
}

/**
 * @brief Host keys: the hashed lookup finds what the linear search finds, for several spellings of a name
 */
static void test_host() {
   std::printf("\n--- host key ---\n");
   // the normalised form of a host name depends on the bootstrap file (ignore_fqdn, default_domain), which the
   // private cell of main() provides
   auto hashed = ocs::tom::RawListPtr::create(KEY_Type, ocs::tom::Hashing::On, "hosts");
   auto plain = ocs::tom::RawListPtr::create(KEY_Type, ocs::tom::Hashing::Off, "hosts");
   const char *hosts[] = {"node-a.example.com", "NODE-B.example.com", "node-c", "Node-D.Example.Com"};
   std::uint32_t id = 0;
   for (int round = 0; round < 3; round++) {
      for (const char *h : hosts) {
         add(hashed.get(), id, "n" + std::to_string(id), "g", h);
         add(plain.get(), id, "n" + std::to_string(id), "g", h);
         id++;
      }
   }
   const char *probes[] = {"node-a.example.com", "NODE-A.EXAMPLE.COM", "node-a", "node-b.example.com", "node-b",
                           "NODE-C", "node-c.example.com", "node-d.example.com", "node-e", "Node-D"};
   bool same = true;
   for (const char *p : probes) {
      const auto h = all_of<ocs::tom::FieldType::Host>(ocs::tom::ConstRawList(hashed.get()), KEY_host, p);
      const auto l = all_of<ocs::tom::FieldType::Host>(ocs::tom::ConstRawList(plain.get()), KEY_host, p);
      if (h.size() != l.size()) {
         std::printf("      %s: hashed %zu, linear %zu\n", p, h.size(), l.size());
         same = false;
      }
      // the same elements, by their number, in the same order
      for (std::size_t i = 0; same && i < h.size(); i++) {
         same = ocs::tom::ConstRawElement(h[i]).get<std::uint32_t>(KEY_id) ==
                ocs::tom::ConstRawElement(l[i]).get<std::uint32_t>(KEY_id);
      }
   }
   check(17, "the hashed host lookup finds what the linear search finds, in the same order", same);
}

/**
 * @brief The elements of a TEST list that a string lookup yields, in order
 * @param lp the list
 * @param value the TEST_string value
 * @return the elements
 */
static std::vector<const ocs::tom::ElementData *> test_strings(const ocs::tom::ConstRawList lp, const char *value) {
   return all_of<ocs::tom::FieldType::String>(lp, TEST_string, value);
}

/**
 * @brief The exchange of a hashed string value: the table follows the value that is put in
 *
 * ocs::tom::exchange<F>() hands the old value to the caller, who frees it; the table must not keep a view on it.
 *
 * @param unique true for a unique table on TEST_string, false for a non unique one
 * @param base the number of the first check
 */
static void test_exchange(const bool unique, const int base) {
   std::printf("\n--- exchange of a %s string key ---\n", unique ? "unique" : "non unique");
   auto owner = ocs::tom::RawListPtr::create(ocs::tom::TEST::descriptor.e, ocs::tom::Hashing::On, "exchange");
   const ocs::tom::RawList lp = owner.get();
   ocs::tom::detail::hash_new(lp.raw(), TEST_string, unique);
   std::vector<ocs::tom::ElementData *> elems;
   for (std::uint32_t i = 0; i < 8; i++) {
      auto ep = ocs::tom::RawElementPtr::create(ocs::tom::TEST::descriptor.e);
      ep->set(TEST_uint32, i);
      const std::string value = unique ? "value-" + std::to_string(i) : (i % 2 == 0 ? "value-even" : "value-odd");
      ep->set(TEST_string, value.c_str());
      elems.push_back(lp.push_back(std::move(ep)).raw());
   }
   const ocs::tom::ConstRawList clp = lp;
   const char *old_value = unique ? "value-0" : "value-even";
   check(base, "the key is found before the exchange", test_strings(clp, old_value).front() == elems[0]);

   // elems[0] is the element the key refers to; its value is handed out and freed
   char *mine = strdup("value-exchanged");
   check(base + 1, "the exchange succeeds", ocs::tom::exchange<TEST_string>(elems[0], &mine) == 0 &&
                                                  mine != nullptr && std::strcmp(mine, old_value) == 0);
   ocs::uti::c_free(mine);
   auto blocks = clobber(std::strlen(old_value));
   for (std::uint32_t i = 100; i < 400; i++) {
      auto ep = ocs::tom::RawElementPtr::create(ocs::tom::TEST::descriptor.e);
      ep->set(TEST_uint32, i);
      ep->set(TEST_string, ("grown-" + std::to_string(i)).c_str());
      lp.push_back(std::move(ep));
   }
   check(base + 2, "the new value yields the element after the table grew",
         test_strings(clp, "value-exchanged") == std::vector<const ocs::tom::ElementData *>{elems[0]});
   const auto rest = test_strings(clp, old_value);
   check(base + 3, "the old value yields the other elements holding it, in list order",
         unique ? rest.empty() : rest == linear(clp, TEST_string, old_value));
   const std::string pattern(std::strlen(old_value), 'X');
   check(base + 4, "no element is found under the content of reused memory",
         test_strings(clp, pattern.c_str()).empty());
   release_clobber(blocks);
}

/**
 * @brief Run the tests
 * @return 0 when every check passed, else 1
 */
int main() {
   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_tom_core_hash_keys");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      return 1;
   }

   // every list gets its tables on the first lookup, whatever its length
   ocs::tom::detail::hash_set_min_elems(0);
   test_unique_string();
   test_non_unique_string();
   test_host();
   test_exchange(true, 20);
   test_exchange(false, 30);
   std::printf("\n%s: %d failed\n", s_fail == 0 ? "ok" : "FAILED", s_fail);
   return s_fail == 0 ? 0 : 1;
}
