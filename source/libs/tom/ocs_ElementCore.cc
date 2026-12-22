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
 * @brief The run-time core of the typed object model
 */

#include "tom/ocs_ElementCore.h"

#include <cstring>
#include <iterator>
#include <string>
#include <utility>

#include "uti/ocs_Bootstrap.h"
#include "uti/ocs_Pattern.h"
#include "uti/ocs_TerminationManager.h"
#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/ocs_Alloc.h"
#include "uti/sge_string.h"

#include "tom/detail/ocs_Hash.h"
#include "tom/detail/ocs_ListP.h"
#include "tom/detail/ocs_MultitypeP.h"
#include "tom/detail/ocs_Stats.h"

#include "tom/ocs_ListCore.h"

// indexed by the enum _enum_lMultiType of tom/ocs_Types.h; change both together
const char *multitypes[] = {"MT_END", "MT_DOUBLE", "MT_UINT32", "MT_INT64", "MT_BOOL",  "MT_INT32",
                            "MT_STRING", "MT_LIST", "MT_OBJECT", "MT_REF", "MT_HOST", "MT_UINT64"};

namespace ocs::tom {

   namespace {
      /** @brief The nesting depth of UniqueCheckSuspension guards in the calling thread */
      thread_local int unique_check_suspended = 0;

      /**
       * @brief The hash key of a new value, normalised like ocs::tom::detail::hash_key() normalises the stored one
       * @param mt the field's multitype
       * @param value the new value, as for check_unique_on_set()
       * @param host_key buffer of CL_MAXHOSTNAMELEN + 1 characters for a normalised host name
       * @return the key, with its length for a host name; a key with a nullptr for an unset string or host
       */
      ocs::tom::detail::HashKey key_of_value(const int mt, const void *value, char *host_key) {
         if (mt_get_type(mt) == MT_HOST) {
            if (value == nullptr) {
               return {};
            }
            const std::size_t len = ocs_hostcpy_upper(host_key, static_cast<const char *>(value));
            return ocs::tom::detail::HashKey{host_key, len};
         }
         return ocs::tom::detail::HashKey{value};
      }

      /**
       * @brief Whether two hash keys of a field are equal
       * @param mt the field's multitype
       * @param a a key, not nullptr
       * @param b a key, not nullptr
       * @return true if equal
       */
      bool keys_equal(const int mt, const void *a, const void *b) {
         switch (mt_get_type(mt)) {
            case MT_UINT32:
               return *static_cast<const uint32_t *>(a) == *static_cast<const uint32_t *>(b);
            case MT_UINT64:
               return *static_cast<const uint64_t *>(a) == *static_cast<const uint64_t *>(b);
            default:
               return strcmp(static_cast<const char *>(a), static_cast<const char *>(b)) == 0;
         }
      }

      /**
       * @brief Another element of a list that holds a key in a unique field
       *
       * Through the field's table where the list has one or reaches the hash
       * threshold, building it if needed, so that filling a long list stays
       * linear; by a linear search below the threshold and in a list created
       * without hashing.
       *
       * Used only by the duplicate key checks of a debug build; in a
       * statistics build its lookups are booked as the check's
       * (ocs::tom::stats::CheckScope), not as the program's.
       *
       * @param lp the list
       * @param pos the field's position
       * @param self the element the key belongs to, which is not counted
       * @param key the key, normalised, not nullptr
       * @return the other element, or nullptr
       */
      const ocs::tom::ElementData *find_other(const ocs::tom::ListData *lp, const int pos,
                                              const ocs::tom::ElementData *self, const ocs::tom::detail::HashKey key) {
         TOM_STATS_CODE(const ocs::tom::stats::CheckScope check_scope;)
         if (const tom_htable ht = ocs::tom::detail::hash_lookup_table(lp, pos); ht != nullptr) {
            const void *iterator = nullptr;
            const ocs::tom::ElementData *found = ocs::tom::detail::hash_first(ht, key, true, &iterator);
            return found != self ? found : nullptr;
         }
         const int mt = lp->descr[pos].mt;
         char host_key[CL_MAXHOSTNAMELEN + 1];
         for (const ocs::tom::ElementData *ep = lp->first; ep != nullptr; ep = ep->next) {
            if (ep == self) {
               continue;
            }
            const ocs::tom::detail::HashKey other = ocs::tom::detail::hash_key(ep, pos, host_key);
            if (other.ptr != nullptr && keys_equal(mt, other.ptr, key.ptr)) {
               return ep;
            }
         }
         return nullptr;
      }
   } // namespace

   std::string key_text(const int mt, const void *key) {
      switch (mt_get_type(mt)) {
         case MT_UINT32:
            return std::to_string(*static_cast<const uint32_t *>(key));
         case MT_UINT64:
            return std::to_string(*static_cast<const uint64_t *>(key));
         default:
            return static_cast<const char *>(key);
      }
   }

   namespace {

      /**
       * @brief The first element of a list that holds a value in a field, by a linear search
       *
       * The search stops at the first match; only a debug build goes on to the
       * end of the list for a unique field and throws on a second match
       * (N-H-18). A release build reads no further than it needs: the lists
       * below the hash threshold are the most searched ones, in the scheduler
       * above all. The lookup of the core, search_first(), takes this path
       * when the field has no table.
       *
       * @tparam Match the type of the comparison
       * @param lp the list, not nullptr
       * @param pos the field's position
       * @param match whether an element holds the value
       * @param iterator the lookup's state, for the old ...Next functions
       * @return the element, or nullptr
       * @throw FieldException with reason DuplicateKey, naming type, field, key and list (debug build)
       */
      template <typename Match>
      ocs::tom::ElementData *search_linear(const ocs::tom::ListData *lp, const int pos, Match match,
                                           const void **iterator) {
         *iterator = nullptr;
         [[maybe_unused]] const int mt = lp->descr[pos].mt;
#ifdef ENABLE_DEBUG_CHECKS
         const bool to_end = mt_do_hashing(mt) && mt_is_unique(mt);
#else
         constexpr bool to_end = false;
#endif
         ocs::tom::ElementData *found = nullptr;
         for (ocs::tom::ElementData *ep = lp->first; ep != nullptr; ep = ep->next) {
            if (!match(ep)) {
               continue;
            }
            if (found == nullptr) {
               found = ep;
               if (!to_end) {
                  break;
               }
            } else {
               char host_key[CL_MAXHOSTNAMELEN + 1];
               const ocs::tom::detail::HashKey key = ocs::tom::detail::hash_key(ep, pos, host_key);
               throw_duplicate_key(lp->descr[pos].nm, lp->descr, key.ptr != nullptr ? key_text(mt, key.ptr) : "",
                                   lp->name());
            }
         }
         *iterator = found;
         return found;
      }

      /**
       * @brief The first element of a list that holds a value in a field, the lookup of the core
       *
       * Through the field's table where the list has one or reaches the hash
       * threshold, building it if needed (#ocs::tom::detail::hash_lookup_table, which
       * throws on a repeated key of a unique field); otherwise search_linear().
       *
       * @tparam Match the type of the comparison
       * @param lp the list, not nullptr
       * @param pos the field's position
       * @param hash_key the value as the table stores it (a pointer to the number, or the characters)
       * @param match whether an element holds the value, for the linear search
       * @param iterator the lookup's state, for the old ...Next functions
       * @return the element, or nullptr
       * @throw FieldException with reason DuplicateKey, naming type, field, key and list
       */
      template <typename Match>
      ocs::tom::ElementData *search_first(const ocs::tom::ListData *lp, const int pos,
                                          const ocs::tom::detail::HashKey hash_key,
                                          Match match,
                              const void **iterator) {
         if (const tom_htable ht = ocs::tom::detail::hash_lookup_table(lp, pos); ht != nullptr) {
            *iterator = nullptr;
            return ocs::tom::detail::hash_first(ht, hash_key, mt_is_unique(lp->descr[pos].mt), iterator);
         }
         return search_linear(lp, pos, match, iterator);
      }
   } // namespace

   namespace {
      /**
       * @brief The next element after the iterator's that holds a value, the linear part of the Next lookups
       *
       * Through the field's table where the list has one; the iterator is
       * nullptr after the last match, as the old ...Next functions left it.
       *
       * @param lp the list, not nullptr
       * @param pos the field's position
       * @param match whether an element holds the value
       * @param iterator the lookup's state; nullptr gives no element
       * @return the element, or nullptr
       */
      template <typename Match>
      ocs::tom::ElementData *search_next(const ocs::tom::ListData *lp, const int pos, Match match,
                                         const void **iterator) {
         if (*iterator == nullptr) {
            return nullptr;
         }
         if (const tom_htable ht = list_hash_table(lp, pos); ht != nullptr) {
            return ocs::tom::detail::hash_next(ht, iterator);
         }
         for (ocs::tom::ElementData *ep = static_cast<const ocs::tom::ElementData *>(*iterator)->next; ep != nullptr;
              ep = ep->next) {
            if (match(ep)) {
               *iterator = ep;
               return ep;
            }
         }
         *iterator = nullptr;
         return nullptr;
      }
   } // namespace

   namespace {

      /// How the cluster normalises host names, read once per lookup instead of once per compared element
      struct HostCompare {
         bool ignore_fqdn;      ///< compare the short names only (bootstrap `ignore_fqdn`)
         bool default_domain;   ///< a default domain is configured (bootstrap `default_domain`)
      };

      /**
       * @brief The host name normalisation of this process, for a series of same_host() calls
       * @return the settings sge_hostcpy() applies
       */
      HostCompare host_compare() {
         return {ocs::Bootstrap::get_ignore_fqdn(), ocs::Bootstrap::has_default_domain()};
      }

      /**
       * @brief The lower case form of an ASCII character, as strcasecmp() compares in the C locale
       * @param c the character
       * @return its lower case form
       */
      constexpr unsigned char ascii_lower(const unsigned char c) {
         return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
      }

      /**
       * @brief Whether a host name stored in an element equals a wanted one, as the cluster compares host names
       *
       * The result is that of comparing sge_hostcpy(stored) with @p wanted case-insensitively. A linear host
       * lookup compares every element, so the common forms are compared in place, without the copy: a plain
       * name, or its short name when `ignore_fqdn` is set. A host group name, a matcher, a configured default
       * domain and a name at the length limit take the copying way.
       *
       * @param stored the stored host name, or nullptr
       * @param wanted the wanted host name, already normalised by sge_hostcpy()
       * @param how the normalisation, from host_compare()
       * @return true if both name the same host
       */
      bool same_host(const char *stored, const char *wanted, const HostCompare &how) {
         if (stored == nullptr) {
            return false;
         }
         if (!how.default_domain && !ocs::is_hgroup_name(stored) && !ocs::is_matcher(stored)) {
            constexpr std::size_t limit = CL_MAXHOSTNAMELEN - 1;   // sge_hostcpy() keeps at most this much
            std::size_t i = 0;
            for (; i < limit; i++) {
               const auto c = static_cast<unsigned char>(stored[i]);
               if (c == '\0' || (how.ignore_fqdn && c == '.')) {
                  return wanted[i] == '\0';
               }
               if (ascii_lower(c) != ascii_lower(static_cast<unsigned char>(wanted[i]))) {
                  return false;
               }
            }
            // at the length limit: let sge_hostcpy() truncate as it does
         }
         char normalised[CL_MAXHOSTNAMELEN + 1];
         sge_hostcpy(normalised, stored);
         return SGE_STRCASECMP(normalised, wanted) == 0;
      }

   } // namespace

   template <FieldType T>
      requires KeyFieldType<T>
   ocs::tom::ElementData *lookup_first(const ocs::tom::ListData *lp, const int pos, const KeyArgOf<T> value,
                                       const void **iterator) {
      if constexpr (T == FieldType::String || T == FieldType::Host) {
         // no element holds a null name: neither the table nor the linear search is asked
         if (value == nullptr) {
            *iterator = nullptr;
            return nullptr;
         }
      }
      if constexpr (T == FieldType::Uint32) {
         const ocs::tom::detail::HashKey key{&value};
         return search_first(lp, pos, key, [pos, value](const ocs::tom::ElementData *ep) {
            return ocs::tom::detail::value(ep, pos).ul == value;
         }, iterator);
      } else if constexpr (T == FieldType::Uint64) {
         const ocs::tom::detail::HashKey key{&value};
         return search_first(lp, pos, key, [pos, value](const ocs::tom::ElementData *ep) {
            return ocs::tom::detail::value(ep, pos).ul64 == value;
         }, iterator);
      } else if constexpr (T == FieldType::String) {
         const ocs::tom::detail::HashKey key{value};
         return search_first(lp, pos, key, [pos, value](const ocs::tom::ElementData *ep) {
            const char *s = ocs::tom::detail::value(ep, pos).str;
            return s != nullptr && strcmp(s, value) == 0;
         }, iterator);
      } else {
         // the table path needs the upper case key, the linear one the normalised name; as lGetElemHostFirst()
         // did, only the key of the path taken is built, a host lookup being among the most frequent ones
         if (const tom_htable ht = ocs::tom::detail::hash_lookup_table(lp, pos); ht != nullptr) {
            char host_key[CL_MAXHOSTNAMELEN + 1];
            const ocs::tom::detail::HashKey key{host_key, ocs_hostcpy_upper(host_key, value)};
            *iterator = nullptr;
            return ocs::tom::detail::hash_first(ht, key, mt_is_unique(lp->descr[pos].mt), iterator);
         }
         char wanted[CL_MAXHOSTNAMELEN + 1];
         sge_hostcpy(wanted, value);
         const HostCompare how = host_compare();
         return search_linear(lp, pos, [pos, &wanted, &how](const ocs::tom::ElementData *ep) {
            return same_host(ocs::tom::detail::value(ep, pos).host, wanted, how);
         }, iterator);
      }
   }

   template <FieldType T>
      requires KeyFieldType<T>
   ocs::tom::ElementData *lookup_next(const ocs::tom::ListData *lp, const int pos, const KeyArgOf<T> value,
                                      const void **iterator) {
      if constexpr (T == FieldType::String || T == FieldType::Host) {
         // no element holds a null name, as lookup_first() answers
         if (value == nullptr) {
            *iterator = nullptr;
            return nullptr;
         }
      }
      if constexpr (T == FieldType::Uint32) {
         return search_next(lp, pos, [pos, value](const ocs::tom::ElementData *ep) {
            return ocs::tom::detail::value(ep, pos).ul == value;
         }, iterator);
      } else if constexpr (T == FieldType::Uint64) {
         return search_next(lp, pos, [pos, value](const ocs::tom::ElementData *ep) {
            return ocs::tom::detail::value(ep, pos).ul64 == value;
         }, iterator);
      } else if constexpr (T == FieldType::String) {
         return search_next(lp, pos, [pos, value](const ocs::tom::ElementData *ep) {
            const char *s = ocs::tom::detail::value(ep, pos).str;
            return s != nullptr && strcmp(s, value) == 0;
         }, iterator);
      } else {
         // with a table, the next element comes from the table; the key is needed by the linear way only
         if (*iterator != nullptr && list_hash_table(lp, pos) != nullptr) {
            return ocs::tom::detail::hash_next(list_hash_table(lp, pos), iterator);
         }
         char wanted[CL_MAXHOSTNAMELEN + 1];
         sge_hostcpy(wanted, value);
         const HostCompare how = host_compare();
         return search_next(lp, pos, [pos, &wanted, &how](const ocs::tom::ElementData *ep) {
            return same_host(ocs::tom::detail::value(ep, pos).host, wanted, how);
         }, iterator);
      }
   }

   // the lookups exist for the four key field types; callers link against these instantiations
   template ocs::tom::ElementData *lookup_first<FieldType::Uint32>(const ocs::tom::ListData *, int,
                                                                   KeyArgOf<FieldType::Uint32>, const void **);
   template ocs::tom::ElementData *lookup_first<FieldType::Uint64>(const ocs::tom::ListData *, int,
                                                                   KeyArgOf<FieldType::Uint64>, const void **);
   template ocs::tom::ElementData *lookup_first<FieldType::String>(const ocs::tom::ListData *, int,
                                                                   KeyArgOf<FieldType::String>, const void **);
   template ocs::tom::ElementData *lookup_first<FieldType::Host>(const ocs::tom::ListData *, int,
                                                                 KeyArgOf<FieldType::Host>, const void **);
   template ocs::tom::ElementData *lookup_next<FieldType::Uint32>(const ocs::tom::ListData *, int,
                                                                  KeyArgOf<FieldType::Uint32>, const void **);
   template ocs::tom::ElementData *lookup_next<FieldType::Uint64>(const ocs::tom::ListData *, int,
                                                                  KeyArgOf<FieldType::Uint64>, const void **);
   template ocs::tom::ElementData *lookup_next<FieldType::String>(const ocs::tom::ListData *, int,
                                                                  KeyArgOf<FieldType::String>, const void **);
   template ocs::tom::ElementData *lookup_next<FieldType::Host>(const ocs::tom::ListData *, int,
                                                                KeyArgOf<FieldType::Host>, const void **);

   void throw_access_error(const ocs::tom::ElementData *ep, const int nm, const int first_nm) {
      if (ep == nullptr) {
         throw_field_exception(FieldException::Reason::NullElement, nm, nullptr);
      }
      if (ep->descr[0].nm != first_nm) {
         throw_field_exception(FieldException::Reason::ForeignField, nm, ep->descr);
      }
      throw_field_exception(FieldException::Reason::AbsentField, nm, ep->descr);
   }

   UniqueCheckSuspension::UniqueCheckSuspension() noexcept {
      unique_check_suspended++;
   }

   UniqueCheckSuspension::~UniqueCheckSuspension() {
      unique_check_suspended--;
   }

   void check_unique_on_add_debug(const ocs::tom::ListData *lp, const ocs::tom::ElementData *ep) {
      if (lp == nullptr || ep == nullptr || unique_check_suspended != 0) {
         return;
      }
      const ocs::tom::FieldDescr *descr = lp->descr;
      const uint32_t n = ocs::tom::descr_header_of(descr)->n;
      char host_key[CL_MAXHOSTNAMELEN + 1];
      for (uint32_t pos = 0; pos < n; pos++) {
         const int mt = descr[pos].mt;
         if (!mt_do_hashing(mt) || !mt_is_unique(mt) || ep->descr[pos].off == TOM_ABSENT) {
            continue;
         }
         const ocs::tom::detail::HashKey key = ocs::tom::detail::hash_key(ep, static_cast<int>(pos), host_key);
         if (key.ptr != nullptr && find_other(lp, static_cast<int>(pos), ep, key) != nullptr) {
            throw_duplicate_key(descr[pos].nm, descr, key_text(mt, key.ptr), lp->name());
         }
      }
   }

   void check_unique_on_set_debug(const ocs::tom::ElementData *ep, const int pos, const void *value) {
      if (unique_check_suspended != 0) {
         return;
      }
      const int mt = ep->descr[pos].mt;
      if (!mt_do_hashing(mt) || !mt_is_unique(mt)) {
         return;
      }
      const ocs::tom::ListData *lp = elem_list(ep);
      if (lp == nullptr) {
         return;
      }
      char host_key[CL_MAXHOSTNAMELEN + 1];
      const ocs::tom::detail::HashKey key = key_of_value(mt, value, host_key);
      if (key.ptr != nullptr && find_other(lp, pos, ep, key) != nullptr) {
         throw_duplicate_key(ep->descr[pos].nm, ep->descr, key_text(mt, key.ptr), lp->name());
      }
   }

   void legacy_abort(const char *function, const FieldException &e) {
      DENTER(TOM_LAYER);
      CRITICAL("%s: %s", function, e.what());
      ocs::TerminationManager::trigger_abort();
      std::abort();
   }

   int present_pos(const ocs::tom::FieldDescr *descr, const int nm) noexcept {
      const int pos = field_pos(descr, nm);
      if (pos < 0 || descr[pos].off == TOM_ABSENT) {
         return -1;
      }
      return pos;
   }

   const char *type_name(const int mt) noexcept {
      if (mt >= 0 && mt < static_cast<int>(std::size(::multitypes))) {
         return ::multitypes[mt];
      }
      return "unknown multitype";
   }

   int field_type(const ocs::tom::FieldDescr *descr, const int nm) noexcept {
      const int pos = present_pos(descr, nm);
      return pos < 0 ? static_cast<int>(MT_END) : mt_get_type(descr[pos].mt);
   }

   int descr_length(const ocs::tom::FieldDescr *descr) noexcept {
      if (descr == nullptr) {
         return -1;
      }
      int n = 0;
      while (mt_get_type(descr[n].mt) != MT_END) {
         n++;
      }
      return n;
   }

   int layout_difference(const ocs::tom::FieldDescr *a, const ocs::tom::FieldDescr *b) noexcept {
      if (a == nullptr || b == nullptr) {
         return 1;
      }
      const int n = descr_length(a);
      const int m = descr_length(b);
      if (n <= 0 || m <= 0) {
         return 2;
      }
      if (n != m) {
         return 3;
      }
      for (int i = 0; i < n; i++) {
         // both full length: the same fields must be present (CS-439)
         if (a[i].nm != b[i].nm || mt_get_type(a[i].mt) != mt_get_type(b[i].mt) ||
             (a[i].off == TOM_ABSENT) != (b[i].off == TOM_ABSENT)) {
            return 3;
         }
      }
      return 0;
   }

   bool same_layout_entries(const ocs::tom::FieldDescr *a, const ocs::tom::FieldDescr *b) noexcept {
      if (a == nullptr || b == nullptr) {
         return false;
      }
      if (a == b) {
         return true;
      }
      int i = 0;
      for (; mt_get_type(a[i].mt) != MT_END && mt_get_type(b[i].mt) != MT_END; i++) {
         if (a[i].nm != b[i].nm || mt_get_type(a[i].mt) != mt_get_type(b[i].mt) || a[i].off != b[i].off) {
            return false;
         }
      }
      // both end at the same position, or one is longer
      return mt_get_type(a[i].mt) == MT_END && mt_get_type(b[i].mt) == MT_END;
   }

   bool same_type(const ocs::tom::FieldDescr *a, const ocs::tom::FieldDescr *b) noexcept {
      if (a == nullptr || b == nullptr) {
         return false;
      }
      if (a == b) {
         return true;
      }
      int i = 0;
      for (; mt_get_type(a[i].mt) != MT_END && mt_get_type(b[i].mt) != MT_END; i++) {
         if (a[i].nm != b[i].nm || mt_get_type(a[i].mt) != mt_get_type(b[i].mt)) {
            return false;
         }
      }
      // both end at the same position, or one is longer
      return mt_get_type(a[i].mt) == MT_END && mt_get_type(b[i].mt) == MT_END;
   }

   bool store_string(ocs::tom::ElementData *ep, const int pos, const char *value) {
      const bool is_host = mt_get_type(ep->descr[pos].mt) == MT_HOST;
      char *old_value = is_host ? ocs::tom::detail::value(ep, pos).host : ocs::tom::detail::value(ep, pos).str;

      // nothing to do if both are unset or both hold the same text
      if (value == old_value || (value != nullptr && old_value != nullptr && strcmp(value, old_value) == 0)) {
         return true;
      }

      check_unique_on_set(ep, pos, value);

      char *new_value = nullptr;
      if (value != nullptr) {
         new_value = strdup(value);
         if (new_value == nullptr) {
            return false;
         }
      }

      if (elem_hash_table(ep, pos) != nullptr) {
         ocs::tom::detail::hash_remove(ep, pos);
      }

      if (is_host) {
         ocs::uti::c_free(ocs::tom::detail::value(ep, pos).host);
         ocs::tom::detail::value(ep, pos).host = new_value;
      } else {
         ocs::uti::c_free(ocs::tom::detail::value(ep, pos).str);
         ocs::tom::detail::value(ep, pos).str = new_value;
      }

      ocs::tom::detail::hash_insert_changed(ep, pos);
      return true;
   }

   void store_string_adopted(ocs::tom::ElementData *ep, const int pos, char *value) {
      const bool is_host = mt_get_type(ep->descr[pos].mt) == MT_HOST;
      char *&slot = is_host ? ocs::tom::detail::value(ep, pos).host : ocs::tom::detail::value(ep, pos).str;

      // the field holds this very block already: nothing to take over
      if (value == slot) {
         return;
      }
      // same text: keep the old value, as store_string() does, and free the new one
      if (value != nullptr && slot != nullptr && strcmp(value, slot) == 0) {
         ocs::uti::c_free(value);
         return;
      }

      try {
         check_unique_on_set(ep, pos, value);
      } catch (...) {
         ocs::uti::c_free(value);
         throw;
      }

      if (elem_hash_table(ep, pos) != nullptr) {
         ocs::tom::detail::hash_remove(ep, pos);
      }
      ocs::uti::c_free(slot);
      slot = value;
      ocs::tom::detail::hash_insert_changed(ep, pos);
   }

   char *exchange_string(ocs::tom::ElementData *ep, const int pos, char *value) {
      char *&slot = ocs::tom::detail::value(ep, pos).str;
      if (value == slot) {
         return value;
      }
      const bool hashed = elem_hash_table(ep, pos) != nullptr;
      if (hashed) {
         ocs::tom::detail::hash_remove(ep, pos);
      }
      char *old_value = std::exchange(slot, value);
      if (hashed) {
         ocs::tom::detail::hash_insert_changed(ep, pos);
      }
      return old_value;
   }

   void store_hashed_number(ocs::tom::ElementData *ep, const int pos, const std::uint64_t value) {
      ocs::tom::FieldValue &slot = ocs::tom::detail::value(ep, pos);
      const bool is_32 = mt_get_type(ep->descr[pos].mt) == MT_UINT32;
      if (is_32 ? slot.ul == static_cast<uint32_t>(value) : slot.ul64 == value) {
         return;
      }
      if (is_32) {
         const uint32_t value_32 = static_cast<uint32_t>(value);
         check_unique_on_set(ep, pos, &value_32);
      } else {
         check_unique_on_set(ep, pos, &value);
      }

      if (elem_hash_table(ep, pos) != nullptr) {
         ocs::tom::detail::hash_remove(ep, pos);
      }
      if (is_32) {
         slot.ul = static_cast<uint32_t>(value);
      } else {
         slot.ul64 = value;
      }
      ocs::tom::detail::hash_insert_changed(ep, pos);
   }

   void store_list(ocs::tom::ElementData *ep, const int pos, ocs::tom::ListData *value) {
      if (value != ocs::tom::detail::value(ep, pos).glp) {
         free_list(ocs::tom::detail::value(ep, pos).glp);
         ocs::tom::detail::value(ep, pos).glp = value;
      }
   }

   bool store_object(ocs::tom::ElementData *ep, const int pos, ocs::tom::ElementData *value) {
      // the object the field holds already: nothing to do (N-L-4, CS-3062)
      if (value != nullptr && value == ocs::tom::detail::value(ep, pos).obj) {
         return true;
      }
      if (value != nullptr && elem_kind(value) != FREE_ELEM && elem_kind(value) != TRANS_BOUND_ELEM) {
         return false;
      }
      if (value != ocs::tom::detail::value(ep, pos).obj) {
         free_elem(ocs::tom::detail::value(ep, pos).obj);
         ocs::tom::detail::value(ep, pos).obj = value;
         if (value != nullptr) {
            elem_set_object(value);
         }
      }
      return true;
   }

   namespace {
      /**
       * @brief The position of a string field in a list's descriptor, for the linear string lookups
       * @param lp the list, not nullptr
       * @param nm the field number
       * @return the position
       * @throw FieldException with reason AbsentField or WrongType
       */
      int string_lookup_pos(const ocs::tom::ListData *lp, const int nm) {
         const int pos = present_pos(lp->descr, nm);
         if (pos < 0) [[unlikely]] {
            throw_field_exception(FieldException::Reason::AbsentField, nm, lp->descr);
         }
         if (mt_get_type(lp->descr[pos].mt) != MT_STRING) [[unlikely]] {
            throw_field_exception(FieldException::Reason::WrongType, nm, lp->descr);
         }
         return pos;
      }
   } // namespace

   ocs::tom::ElementData *lookup_first_str_nocase(const ocs::tom::ListData *lp, const int nm, const char *value) {
      if (lp == nullptr || value == nullptr) {
         return nullptr;
      }
      return lookup_first_str_nocase_at(lp, string_lookup_pos(lp, nm), value);
   }

   ocs::tom::ElementData *lookup_first_str_nocase_at(const ocs::tom::ListData *lp, const int pos, const char *value) {
      if (lp == nullptr || value == nullptr) {
         return nullptr;
      }
      for (ocs::tom::ElementData *ep = lp->first; ep != nullptr; ep = ep->next) {
         const char *s = ocs::tom::detail::value(ep, pos).str;
         if (s != nullptr && SGE_STRCASECMP(s, value) == 0) {
            return ep;
         }
      }
      return nullptr;
   }

   ocs::tom::ElementData *lookup_first_str_like(const ocs::tom::ListData *lp, const int nm, const char *value) {
      if (lp == nullptr || value == nullptr) {
         return nullptr;
      }
      return lookup_first_str_like_at(lp, string_lookup_pos(lp, nm), value);
   }

   ocs::tom::ElementData *lookup_first_str_like_at(const ocs::tom::ListData *lp, const int pos, const char *value) {
      if (lp == nullptr || value == nullptr) {
         return nullptr;
      }
      const std::size_t len = strlen(value);
      const bool prefix = len > 0 && value[len - 1] == '*';
      for (ocs::tom::ElementData *ep = lp->first; ep != nullptr; ep = ep->next) {
         const char *s = ocs::tom::detail::value(ep, pos).str;
         if (s != nullptr && (strcmp(s, value) == 0 || (prefix && strncmp(s, value, len - 1) == 0))) {
            return ep;
         }
      }
      return nullptr;
   }

} // namespace ocs::tom
