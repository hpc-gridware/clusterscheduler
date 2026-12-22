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
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 * 
 *   Copyright: 2001 by Sun Microsystems, Inc.
 * 
 *   All Rights Reserved.
 * 
 *  Portions of this code are Copyright 2011 Univa Inc.
 * 
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Hash tables over list fields
 */

#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <new>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>

#include <ankerl/unordered_dense.h>

/* do not compile in monitoring code */
#ifndef NO_SGE_COMPILE_DEBUG
/// Suppresses the monitoring code in the rmon macros for this file
#define NO_SGE_COMPILE_DEBUG
#endif

#include "uti/ocs_Bits.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/ocs_Alloc.h"

#include "tom/ocs_Types.h"
#include "tom/detail/ocs_Hash.h"
#include "tom/ocs_ListCore.h"
#include "tom/detail/ocs_ListP.h"
#include "tom/detail/ocs_MultitypeP.h"
#include "tom/detail/ocs_Stats.h"
#include "tom/msg_tom.h"
#include "tom/ocs_Descr.h"

#include "tom/ocs_ElementCore.h"
#include "tom/ocs_Model.h"

/**
 * @defgroup tom_hash Hash tables of the lists
 * @brief An abstraction layer between the lists and their hash tables
 *
 * A field marked #MT_HASH gets a hash table over its values, so looking an
 * element up by that field does not have to walk the list.
 *
 * The tables are ankerl::unordered_dense maps (open addressing, Robin Hood
 * hashing, CS-3469). A table stores one value per key. The lists need **non
 * unique** keys as well, so for those the table stores a pointer to a chain of
 * @ref non_unique_hash nodes rather than to the element itself. The wrapper
 * functions here hide that difference: insert, remove and search behave the
 * same whether the field was declared #MT_UNIQUE or not.
 *
 * Keys: a number is stored by value. A string (#MT_STRING) is stored as a
 * std::string_view on the value inside the element, without a copy; so an
 * element leaves the table before such a value changes or is freed (the
 * setters call ocs::tom::detail::hash_remove() first, freeing an element calls
 * ocs::tom::detail::hash_remove_elem()), and the view of a non unique key moves
 * to another element of its chain when the element it refers to leaves
 * (ocs::tom::detail::hash_remove()). A host name (#MT_HOST) is compared in its
 * normalised form (ocs::tom::detail::hash_key()), which the element does not
 * hold, so it is stored as a std::string copy.
 *
 * @see @ref mt_field_attributes
 */


// the file-local part of the hash layer; the functions are defined below with their qualified names
namespace ocs::tom::detail {
   /// Lists shorter than this are searched linearly by this thread; see ocs::tom::detail::hash_set_min_elems()
   static thread_local uint32_t hash_min_elems = TOM_HASH_MIN_ELEMS;

   /// Marks a threshold of this thread that was neither set nor read from the environment yet
   constexpr uint32_t HASH_MIN_ELEMS_UNSET = UINT32_MAX;

   /// The threshold of this thread for host fields; see ocs::tom::detail::hash_set_min_elems_host()
   static thread_local uint32_t hash_min_elems_host = HASH_MIN_ELEMS_UNSET;

   /**
    * @brief The threshold of the calling thread for a host field
    *
    * Until the thread sets one, it is taken once from the environment variable `OCS_TOM_HASH_MIN_ELEMS_HOST`,
    * and without it from #TOM_HASH_MIN_ELEMS_HOST. The variable makes values comparable in a measurement
    * without rebuilding.
    *
    * @return the list length below which a host field is searched linearly
    */
   static uint32_t host_min_elems() {
      if (hash_min_elems_host == HASH_MIN_ELEMS_UNSET) {
         const char *env = getenv("OCS_TOM_HASH_MIN_ELEMS_HOST");
         char *end = nullptr;
         const unsigned long value = env != nullptr && *env != '\0' ? strtoul(env, &end, 10) : 0;
         hash_min_elems_host = env != nullptr && *env != '\0' && *end == '\0' && value < HASH_MIN_ELEMS_UNSET ?
                                  static_cast<uint32_t>(value) : TOM_HASH_MIN_ELEMS_HOST;
      }
      return hash_min_elems_host;
   }

   /// The threshold of this thread for string fields; see ocs::tom::detail::hash_set_min_elems_string()
   static thread_local uint32_t hash_min_elems_string = HASH_MIN_ELEMS_UNSET;

   /**
    * @brief The threshold of the calling thread for a string field
    *
    * The general threshold of the thread until the thread sets one of its own.
    *
    * @return the list length below which a string field is searched linearly
    */
   static uint32_t string_min_elems() {
      return hash_min_elems_string == HASH_MIN_ELEMS_UNSET ? hash_min_elems : hash_min_elems_string;
   }

   static void hash_destroy(tom_htable *htp);

   static void hash_count_free(tom_htable ht);

   static tom_hash_slot *hash_alloc_slots(const ocs::tom::ListData *lp);

   static tom_hash_slot *hash_publish_slots(const ocs::tom::ListData *lp);

} // namespace ocs::tom::detail

/// One node of the chain a non unique hash key maps to, defined below
struct non_unique_hash;

/// Head and tail of the chain a non unique hash key maps to
struct non_unique_header {
   non_unique_hash *first; ///< first node of the chain
   non_unique_hash *last;  ///< last node, kept so appending stays O(1)
};

/**
 * @brief One element in the chain a non unique hash key maps to
 *
 * Doubly linked so that removing one element is O(1) once found — the caller
 * already holds the node, and does not have to walk the chain to unlink it.
 */
struct non_unique_hash {
   non_unique_hash *prev; ///< previous node, or nullptr at the head of the chain
   non_unique_hash *next; ///< next node, or nullptr at the end of the chain
   const void *data;      ///< the element this node stands for
};

namespace ocs::tom::detail {
   /**
    * @brief The lookup key of an #MT_STRING key table: the NUL-terminated value, not yet measured
    *
    * StringKeyEqual compares it with a stored key by strncmp() and never needs its length, and StringKeyHash
    * measures it only where it hashes it.
    */
   struct CStringKey {
      const char *str; ///< the NUL-terminated characters, never nullptr
   };

   /**
    * @brief The hash of string keys, transparent for a CStringKey
    *
    * The key is read as big endian 64 bit words, each folded into the hash by one multiplication; a key of fewer
    * than 8 bytes is its own hash. Both overloads give the same hash for the same characters. The hash is not marked as
    * avalanching, so ankerl mixes its result once more; this function only has to be cheap on the short names
    * that are keys, cheaper than wyhash, and to keep them apart.
    */
   struct StringKeyHash {
      using is_transparent = void; ///< lookups with a CStringKey or a std::string_view

      static constexpr std::uint64_t fold_mul = UINT64_C(0x9e3779b97f4a7c15); ///< odd multiplier of the fold

      /**
       * @brief Hash a key of known length
       * @param key the key
       * @return the hash
       */
      std::size_t operator()(const std::string_view key) const noexcept {
         std::uint64_t h = 0;
         std::uint64_t w = 0;
         std::size_t n = 0;
         // full words, loaded big endian so that the first byte is the most significant one
         for (; n + 8 <= key.size(); n += 8) {
            std::uint64_t word;
            std::memcpy(&word, key.data() + n, sizeof(word));
            if constexpr (std::endian::native == std::endian::little) {
               word = __builtin_bswap64(word);
            }
            h = (h ^ word) * fold_mul;
         }
         // the rest of fewer than 8 bytes, in the same big endian order
         for (; n < key.size(); ++n) {
            w = (w << 8) | static_cast<unsigned char>(key[n]);
         }
         return static_cast<std::size_t>(h ^ w);
      }

      /**
       * @brief Hash a NUL-terminated key
       *
       * The key is measured with strlen() first: the vectorised scan plus the word-wise hash is faster than one
       * byte-wise pass that tests every byte for the NUL (measured with test_list_api_perf, CS-3529).
       *
       * @param key the key
       * @return the hash, equal to the one of a std::string_view on the same characters
       */
      std::size_t operator()(const CStringKey key) const noexcept {
         return (*this)(std::string_view(key.str));
      }
   };

   /**
    * @brief The equality of string keys, transparent for a CStringKey
    *
    * The stored keys are views on NUL-terminated values. A CStringKey is compared without measuring it first and
    * without reading past its NUL.
    */
   struct StringKeyEqual {
      using is_transparent = void; ///< lookups with a CStringKey or a std::string_view

      /**
       * @brief Compare two views
       * @param a one key
       * @param b the other key
       * @return true if the characters are equal
       */
      bool operator()(const std::string_view a, const std::string_view b) const noexcept {
         return a == b;
      }

      /**
       * @brief Compare a NUL-terminated key with a view
       * @param a the NUL-terminated key
       * @param b the view
       * @return true if @p a has exactly the characters of @p b
       */
      bool operator()(const CStringKey a, const std::string_view b) const noexcept {
         // strncmp() stops at the NUL of a, so a[b.size()] is read only if a is at least that long
         return std::strncmp(a.str, b.data(), b.size()) == 0 && a.str[b.size()] == '\0';
      }

      /**
       * @brief Compare a view with a NUL-terminated key
       * @param a the view
       * @param b the NUL-terminated key
       * @return true if @p b has exactly the characters of @p a
       */
      bool operator()(const std::string_view a, const CStringKey b) const noexcept {
         return (*this)(b, a);
      }
   };

   /// The hash of host keys: ankerl's wyhash, transparent so that a lookup needs no std::string
   struct HostKeyHash {
      using is_transparent = void; ///< lookups with a std::string_view
      using is_avalanching = void; ///< wyhash mixes all bits, ankerl adds no mixing step

      /**
       * @brief Hash a key
       * @param key the key
       * @return the hash
       */
      std::size_t operator()(const std::string_view key) const noexcept {
         return ankerl::unordered_dense::hash<std::string_view>{}(key);
      }
   };

   /// Keys of an #MT_UINT32 field, by value
   using Uint32Keys = ankerl::unordered_dense::map<std::uint32_t, const void *>;

   /// Keys of an #MT_UINT64 field, by value
   using Uint64Keys = ankerl::unordered_dense::map<std::uint64_t, const void *>;

   /// Keys of an #MT_STRING field: views on the values inside the elements
   using StringKeys = ankerl::unordered_dense::map<std::string_view, const void *, StringKeyHash, StringKeyEqual>;

   /// Keys of an #MT_HOST field: copies of the normalised host names
   using HostKeys = ankerl::unordered_dense::map<std::string, const void *, HostKeyHash, std::equal_to<>>;

   /// The key table of one field, by the type of the field
   using KeyTable = std::variant<Uint32Keys, Uint64Keys, StringKeys, HostKeys>;

   /// Maps an element of a non unique table to its chain node
   using ChainTable = ankerl::unordered_dense::map<const void *, non_unique_hash *>;
} // namespace ocs::tom::detail

/**
 * @brief A hash table of a list: the key table, plus the chains for non unique keys
 *
 * Lookups run under the read lock of the list from several threads at once: they use only the const
 * find() of the maps, which writes nothing.
 */
struct _tom_htable {
   ocs::tom::detail::KeyTable keys;   ///< maps a field value to an element, or to a @ref non_unique_header
   ocs::tom::detail::ChainTable nuht; ///< maps an element back to its chain node; used by a non unique table only
   bool unique = true; ///< the field is #MT_UNIQUE: keys map to elements, nuht stays empty
   int pos = -1;       ///< descriptor position of the field the table is built on
#ifdef OCS_TOM_STATS
   int nm = 0;              ///< the field the table is built on, for the statistics
   bool looked_up = false;  ///< the table was looked up at least once, for the statistics
#endif
};

namespace ocs::tom::detail {
   /**
    * @brief The key as a key table of type Map takes it
    * @tparam Map one of the types of #KeyTable
    * @param key the key as ocs::tom::detail::hash_key() gives it: pointer to the number, or to the characters,
    *        with their length if known
    * @return the number, or a view on the characters (which are NUL-terminated); measured only without a length
    */
   template <typename Map>
   static auto table_key(const HashKey key) {
      if constexpr (std::is_same_v<Map, Uint32Keys>) {
         return *static_cast<const std::uint32_t *>(key.ptr);
      } else if constexpr (std::is_same_v<Map, Uint64Keys>) {
         return *static_cast<const std::uint64_t *>(key.ptr);
      } else {
         const auto *chars = static_cast<const char *>(key.ptr);
         return key.len != HashKey::unknown ? std::string_view(chars, key.len) : std::string_view(chars);
      }
   }

   /**
    * @brief The key as a lookup in a key table of type Map takes it
    *
    * Like table_key(), but a string key of an #MT_STRING table stays a CStringKey, so that the lookup reads its
    * characters only once. Only for find and erase: a stored key must be a view on the value of its element.
    *
    * @tparam Map one of the types of #KeyTable
    * @param key the key as ocs::tom::detail::hash_key() gives it: pointer to the number, or to the characters,
    *        with their length if known
    * @return the number, a CStringKey for an #MT_STRING table, or a view on the characters for an #MT_HOST table
    */
   template <typename Map>
   static auto lookup_key(const HashKey key) {
      if constexpr (std::is_same_v<Map, StringKeys>) {
         return CStringKey{static_cast<const char *>(key.ptr)};
      } else {
         return table_key<Map>(key);
      }
   }

   /**
    * @brief Look a key up in the key table
    * @param ht the table
    * @param key the key, see lookup_key()
    * @return the element or chain head stored under the key, or nullptr
    */
   static const void *key_find(const _tom_htable *ht, const HashKey key) {
      return std::visit([key](const auto &keys) -> const void * {
         using Map = std::decay_t<decltype(keys)>;
         const auto it = keys.find(lookup_key<Map>(key));
         return it != keys.end() ? it->second : nullptr;
      }, ht->keys);
   }

   /**
    * @brief Store an element or chain head under a key
    *
    * A key that is there already gets the new value; a string key is then set from @p key, so that the view
    * refers to the value of the element stored now. The views are equal in content, so hash and place stay.
    *
    * @param ht the table
    * @param key the key, see table_key(); for a string the value inside the element
    * @param data the element or chain head
    */
   static void key_store(_tom_htable *ht, const HashKey key, const void *data) {
      std::visit([key, data](auto &keys) {
         using Map = std::decay_t<decltype(keys)>;
         auto [it, inserted] = keys.try_emplace(table_key<Map>(key), data);
         if (!inserted) {
            if constexpr (std::is_same_v<Map, StringKeys>) {
               it->first = table_key<Map>(key);
            }
            it->second = data;
         }
      }, ht->keys);
   }

   /**
    * @brief Remove a key from the key table
    * @param ht the table
    * @param key the key, see lookup_key()
    */
   static void key_erase(_tom_htable *ht, const HashKey key) {
      std::visit([key](auto &keys) {
         using Map = std::decay_t<decltype(keys)>;
         keys.erase(lookup_key<Map>(key));
      }, ht->keys);
   }

   /**
    * @brief Number of keys in the key table
    * @param ht the table
    * @return the number
    */
   static std::size_t key_count(const _tom_htable *ht) {
      return std::visit([](const auto &keys) { return keys.size(); }, ht->keys);
   }

   /**
    * @brief Number of buckets of the key table
    * @param ht the table
    * @return the number
    */
   static std::size_t key_buckets(const _tom_htable *ht) {
      return std::visit([](const auto &keys) { return keys.bucket_count(); }, ht->keys);
   }

   /**
    * @brief Free the chain of every key of a non unique table, as the table is freed
    * @param ht the table
    */
   static void key_free_chains(_tom_htable *ht) {
      std::visit([](auto &keys) {
         for (auto &entry : keys) {
            auto *head = static_cast<non_unique_header *>(const_cast<void *>(entry.second));
            for (non_unique_hash *nuh = head->first; nuh != nullptr;) {
               non_unique_hash *del = nuh;
               nuh = nuh->next;
               ocs::uti::destroy(del);
            }
            ocs::uti::destroy(head);
         }
      }, ht->keys);
   }

   /**
    * @brief Let the string key of a chain refer to the value of another element of the chain
    *
    * The key of a non unique #MT_STRING table is a view on the value of one element of its chain, the one that
    * created the chain. Before that element leaves the chain - its value is about to change or to be freed - the
    * key is set to the value of the element that is now first in the chain, without allocating.
    *
    * @param ht the table, of an #MT_STRING field
    * @param key the value of the element that leaves
    * @param head the chain, with the leaving element unlinked already and at least one element left
    */
   static void key_rebind(_tom_htable *ht, const HashKey key, non_unique_header *head) {
      auto *keys = std::get_if<StringKeys>(&ht->keys);
      if (keys == nullptr) {
         return;
      }
      const auto it = keys->find(lookup_key<StringKeys>(key));
      if (it == keys->end() || it->first.data() != static_cast<const char *>(key.ptr)) {
         // the key refers to another element, which stays
         return;
      }
      // the value of the new first element is equal to the key, so hash and place in the table stay
      const auto *first = static_cast<const ocs::tom::ElementData *>(head->first->data);
      it->first = std::string_view(ocs::tom::detail::value(first, ht->pos).str);
   }
} // namespace ocs::tom::detail

/**
 * @brief Count a hash table that is about to be freed (CS-2993)
 * @param ht the table
 */
void ocs::tom::detail::hash_count_free([[maybe_unused]] const tom_htable ht) {
   TOM_STATS_FIELD(ht->nm, HASH_FREE_USED, ht->looked_up ? 1 : 0);
   TOM_STATS_FIELD(ht->nm, HASH_FREE_UNUSED, ht->looked_up ? 0 : 1);
}

/**
 * @brief Create a new hash table
 *
 * Creates a new, empty hash table for a field of a descriptor. Room for the
 * number of elements known in advance can be reserved, so that the table does
 * not grow while it is filled, e.g. when a whole list is hashed: a unique
 * table reserves a key per element; a non unique one reserves the entries
 * from element to chain node only, its keys are the distinct values, whose
 * number is not known.
 *
 * @param dp descriptor of the list the table is for
 * @param pos position of the hashed field in @p dp
 * @param reserve number of elements the table will hold; 0 reserves nothing
 * @return the new table, or nullptr for a field type that cannot be hashed
 */
tom_htable ocs::tom::detail::hash_create(const ocs::tom::FieldDescr *dp, const int pos, const std::size_t reserve) {
   const ocs::tom::FieldDescr *descr = &dp[pos];
   const int type = mt_get_type(descr->mt);
   if (type != MT_STRING && type != MT_HOST && type != MT_UINT32 && type != MT_UINT64) {
      return nullptr;
   }

   auto *ret = ocs::uti::create<_tom_htable>();
   switch (type) {
      case MT_STRING:
         ret->keys.emplace<ocs::tom::detail::StringKeys>();
         break;
      case MT_HOST:
         ret->keys.emplace<ocs::tom::detail::HostKeys>();
         break;
      case MT_UINT32:
         ret->keys.emplace<ocs::tom::detail::Uint32Keys>();
         break;
      default:
         ret->keys.emplace<ocs::tom::detail::Uint64Keys>();
         break;
   }
   ret->unique = mt_is_unique(descr->mt);
   ret->pos = pos;

   if (reserve > 0) {
      try {
         if (ret->unique) {
            std::visit([reserve](auto &keys) { keys.reserve(reserve); }, ret->keys);
         } else {
            ret->nuht.reserve(reserve);
         }
      } catch (...) {
         ocs::uti::destroy(ret);
         throw;
      }
   }
   TOM_STATS_CODE(ret->nm = descr->nm;)
   TOM_STATS_FIELD(descr->nm, HASH_CREATE, 1);
   // the bucket arrays of both tables only (8 bytes a bucket: distance and fingerprint, value index); the entries
   // are not counted
   TOM_STATS_FIELD(descr->nm, HASH_BUCKET_B,
                   (ocs::tom::detail::key_buckets(ret) + ret->nuht.bucket_count()) *
                      sizeof(ankerl::unordered_dense::bucket_type::standard));
   return ret;
}

/**
 * @brief Allocate the slot array of a hashable list, with no table in it
 *
 * One slot per field of the list's descriptor that is marked #MT_HASH, in
 * descriptor order. That includes a field added by ocs::tom::detail::hash_new(), which marks
 * it in the descriptor.
 *
 * The array comes from ocs::uti::create_array(): a slot holds a std::atomic, which does not come into
 * existence by malloc alone. It is released with ocs::uti::destroy_array() (hash_free_slots()).
 *
 * @param lp the list, with lp->nslots > 0
 * @return the array of lp->nslots slots, or nullptr if the descriptor does not match lp->nslots;
 *         out of memory aborts the process
 */
tom_hash_slot *ocs::tom::detail::hash_alloc_slots(const ocs::tom::ListData *lp) {
   auto *slots = ocs::uti::create_array<tom_hash_slot>(lp->nslots);
   uint32_t n = 0;
   for (const auto f : ocs::tom::present_fields(lp->descr)) {
      if (mt_do_hashing(lp->descr[f.pos].mt)) {
         if (n == lp->nslots) {
            break;
         }
         // value-initialised: the table pointer is nullptr already
         slots[n++].pos = f.pos;
      }
   }
   if (n != lp->nslots) {
      // cannot happen while only ocs::tom::detail::hash_new() adds hashed fields; the list stays linear
      ocs::uti::destroy_array(slots);
   }
   return slots;
}

/**
 * @brief The slot array of a hashable list, allocated if it has none yet
 *
 * Concurrent first lookups, which run under a read lock, may each allocate an
 * array: the first to publish it by compare-and-swap wins, the others free
 * theirs and use the winner's.
 *
 * @param lp the list, with lp->nslots > 0
 * @return the slot array, or nullptr if the descriptor does not match lp->nslots
 */
tom_hash_slot *ocs::tom::detail::hash_publish_slots(const ocs::tom::ListData *lp) {
   tom_hash_slot *slots = list_slots(lp);
   if (slots != nullptr) {
      return slots;
   }
   tom_hash_slot *fresh = ocs::tom::detail::hash_alloc_slots(lp);
   if (fresh == nullptr) {
      return nullptr;
   }
   if (lp->ht.compare_exchange_strong(slots, fresh, std::memory_order_acq_rel, std::memory_order_acquire)) {
      return fresh;
   }
   // another reader published its array first; slots now holds that one
   ocs::uti::destroy_array(fresh);
   return slots;
}

/**
 * @brief Build the hash table of one field of a list over all its elements
 *
 * The table is private to the caller until it is published in a slot. Building
 * only reads the list, so concurrent readers may each build one. A key of a
 * unique field held by a second element is a logic error (N-H-18): the partial
 * table is freed, nothing is published, and the exception names type, field,
 * key and list; so every later lookup builds the table again and throws again.
 *
 * @param lp the list, not nullptr
 * @param pos position of the field in the list's descriptor
 * @return the table, or nullptr when it cannot be allocated
 * @throw ocs::tom::FieldException with reason DuplicateKey
 */
tom_htable ocs::tom::detail::hash_build(const ocs::tom::ListData *lp, const int pos) {
   char host_key[CL_MAXHOSTNAMELEN + 1];

   tom_htable ht = ocs::tom::detail::hash_create(lp->descr, pos, lp->nelem);
   if (ht != nullptr) {
      const int mt = lp->descr[pos].mt;
      const bool unique = mt_is_unique(mt);
      for (const ocs::tom::ElementData *ep = lp->first; ep != nullptr; ep = ep->next) {
         const HashKey key = ocs::tom::detail::hash_key(ep, pos, host_key);
         if (unique && key.ptr != nullptr) {
            // a unique key held twice: the table is not published, every later lookup builds it again and throws
            if (ocs::tom::detail::key_find(ht, key) != nullptr) {
               const std::string text = ocs::tom::key_text(mt, key.ptr);
               ocs::tom::detail::hash_destroy(&ht);
               ocs::tom::throw_duplicate_key(lp->descr[pos].nm, lp->descr, text, lp->name());
            }
         }
         try {
            ocs::tom::detail::hash_insert(ep, key, ht, unique);
         } catch (...) {
            ocs::tom::detail::hash_destroy(&ht);
            throw;
         }
      }
   }
   return ht;
}

/**
 * @brief The hash table of a field for a lookup, built by the first lookup
 *
 * A list that is hashable and has at least the calling thread's threshold of
 * elements (ocs::tom::detail::hash_set_min_elems()) gets the table of the field on its first lookup, and with
 * the first table of the list its slot array. Concurrent first lookups, which
 * run under a read lock, may each allocate an array and build a table: the
 * first to publish each by compare-and-swap wins, the others free theirs and
 * use the winner's. A table that exists is kept when the list shrinks below
 * the threshold.
 *
 * In a statistics build a lookup made inside a duplicate key check
 * (ocs::tom::stats::CheckScope) books no lookup length and no linear search,
 * and a table it builds counts as `hash_build_check`, not as `hash_build_lazy`.
 *
 * @param lp the list, not nullptr
 * @param pos position of the field in the list's descriptor
 * @return the table, or nullptr when the list is to be searched linearly
 * @throw ocs::tom::FieldException with reason DuplicateKey when a unique field holds a key twice, see
 *        #ocs::tom::detail::hash_build
 */
tom_htable ocs::tom::detail::hash_lookup_table(const ocs::tom::ListData *lp, const int pos) {
   // a list that is never hashed, or a field that is not hashed in it, is searched linearly
   if (lp->nslots == 0 || !mt_do_hashing(lp->descr[pos].mt)) {
      return nullptr;
   }

   const uint32_t nelem = lp->nelem;
   TOM_STATS_CODE(
      const int nm = lp->descr[pos].nm;
      // the lookups of a duplicate key check are not the program's
      const bool check = ocs::tom::stats::in_check();
      // the list length at lookup time, for choosing the threshold
      if (!check) {
         ocs::tom::stats::add_field(nm, nelem < 4 ? ocs::tom::stats::LOOKUP_LEN_LT4 :
                                        nelem < 8 ? ocs::tom::stats::LOOKUP_LEN_LT8 :
                                        nelem < 16 ? ocs::tom::stats::LOOKUP_LEN_LT16 :
                                        nelem < 32 ? ocs::tom::stats::LOOKUP_LEN_LT32 :
                                        nelem < 64 ? ocs::tom::stats::LOOKUP_LEN_LT64 :
                                        nelem < 128 ? ocs::tom::stats::LOOKUP_LEN_LT128 :
                                        ocs::tom::stats::LOOKUP_LEN_GE128, 1);
      }
   )

   tom_hash_slot *slot = list_hash_slot(lp, pos);
   tom_htable ht = slot != nullptr ? slot->get() : nullptr;
   if (ht != nullptr) {
      return ht;
   }
   const int type = mt_get_type(lp->descr[pos].mt);
   const uint32_t min_elems = type == MT_HOST ? ocs::tom::detail::host_min_elems()
                            : type == MT_STRING ? ocs::tom::detail::string_min_elems()
                                               : ocs::tom::detail::hash_min_elems;
   if (nelem < min_elems) {
      TOM_STATS_FIELD(nm, LOOKUP_LINEAR, check ? 0 : 1);
      return nullptr;
   }

   if (slot == nullptr) {
      // the first table of the list: its slot array comes with it
      if (ocs::tom::detail::hash_publish_slots(lp) == nullptr || (slot = list_hash_slot(lp, pos)) == nullptr) {
         return nullptr;
      }
      ht = slot->get();
      if (ht != nullptr) {
         return ht;
      }
   }

   tom_htable fresh = ocs::tom::detail::hash_build(lp, pos);
   if (fresh == nullptr) {
      return nullptr;
   }
   if (slot->ht.compare_exchange_strong(ht, fresh, std::memory_order_acq_rel, std::memory_order_acquire)) {
      TOM_STATS_FIELD(nm, HASH_BUILD_LAZY, check ? 0 : 1);
      TOM_STATS_FIELD(nm, HASH_BUILD_CHECK, check ? 1 : 0);
      return fresh;
   }
   // another reader published its table first; ht now holds that one
   ocs::tom::detail::hash_destroy(&fresh);
   return ht;
}

/**
 * @brief Set the list length below which the calling thread builds no hash table
 *
 * The value is per thread: a thread that
 * never calls this function uses #TOM_HASH_MIN_ELEMS. Threads with different values may share lists,
 * since a table, once built, is maintained and used by every thread.
 *
 * The thresholds of host and string fields are set to the same value; ocs::tom::detail::hash_set_min_elems_host()
 * and ocs::tom::detail::hash_set_min_elems_string() set them apart afterwards.
 *
 * @param n the new threshold; 0 builds a table on the first lookup of any hashable list
 */
void ocs::tom::detail::hash_set_min_elems(const uint32_t n) {
   ocs::tom::detail::hash_min_elems = n;
   ocs::tom::detail::hash_min_elems_host = n;
   ocs::tom::detail::hash_min_elems_string = n;
}

/**
 * @brief Set the list length below which the calling thread builds no hash table for a host field
 *
 * Host fields are compared after normalising the stored name, which makes a linear search dearer than for
 * other keys; their threshold can therefore differ. Without a call the environment variable
 * `OCS_TOM_HASH_MIN_ELEMS_HOST` decides, else #TOM_HASH_MIN_ELEMS_HOST.
 *
 * @param n the new threshold for host fields; 0 builds a table on the first lookup of any hashable list
 */
void ocs::tom::detail::hash_set_min_elems_host(const uint32_t n) {
   ocs::tom::detail::hash_min_elems_host = n == ocs::tom::detail::HASH_MIN_ELEMS_UNSET ? n - 1 : n;
}

/**
 * @brief Set the list length below which the calling thread builds no hash table for a string field
 *
 * A thread that works on lists of its own can hash short string-keyed lists without changing the other threads:
 * the scheduler thread looks up complex entries, queue names and resource names in short lists of its run copy
 * over and over again. Without a call the general threshold of the thread applies.
 *
 * @param n the new threshold for string fields; 0 builds a table on the first lookup of any hashable list
 */
void ocs::tom::detail::hash_set_min_elems_string(const uint32_t n) {
   ocs::tom::detail::hash_min_elems_string = n == ocs::tom::detail::HASH_MIN_ELEMS_UNSET ? n - 1 : n;
}

/**
 * @brief Set the list length below which the calling thread searches a string key field linearly
 *
 * The public form of ocs::tom::detail::hash_set_min_elems_string() for product code outside the list core.
 *
 * @param n the new threshold; 0 builds a hash table on the first lookup of any hashable list
 */
void ocs::tom::set_thread_string_hash_threshold(const std::uint32_t n) {
   ocs::tom::detail::hash_set_min_elems_string(n);
}

/**
 * @brief Set the list length below which the calling thread searches a host key field linearly
 *
 * The public form of ocs::tom::detail::hash_set_min_elems_host() for product code outside the list core.
 *
 * @param n the new threshold; 0 builds a hash table on the first lookup of any hashable list
 */
void ocs::tom::set_thread_host_hash_threshold(const std::uint32_t n) {
   ocs::tom::detail::hash_set_min_elems_host(n);
}

/**
 * @brief Insert a new element in a hash table
 *
 * Stores @p ep under @p key, honouring whether the table holds unique or non
 * unique keys.
 *
 * A unique table never meets a key it holds already for another element: the
 * build refuses a list with a repeated key (#ocs::tom::detail::hash_build) and an
 * insert after a change drops the table instead (#ocs::tom::detail::hash_insert_changed),
 * both since N-H-18 (CS-3052). So a unique insert is a plain store.
 *
 * A non unique key gets a chain; the element is appended to it, so the chain
 * holds its elements in the order they were inserted.
 *
 * @param ep the element to be stored in a hash list
 * @param key the hash key, from #ocs::tom::detail::hash_key; for a string the value inside @p ep
 * @param ht the table to insert into
 * @param unique true when the field was declared #MT_UNIQUE
 */
void ocs::tom::detail::hash_insert(const ocs::tom::ElementData *ep, const HashKey key, tom_htable ht,
                                   const bool unique) {
   if (ht == nullptr || ep == nullptr || key.ptr == nullptr) {
      return;
   }
   TOM_STATS_FIELD(ht->nm, HASH_INSERT, 1);

   if (unique) {
      ocs::tom::detail::key_store(ht, key, ep);
      return;
   }

   auto *head = static_cast<non_unique_header *>(const_cast<void *>(ocs::tom::detail::key_find(ht, key)));
   if (head != nullptr) {
      // only an element that is not in the chain yet is appended
      if (ht->nuht.contains(ep)) {
         return;
      }
      auto *nuh = ocs::uti::create<non_unique_hash>();
      nuh->data = ep;
      nuh->prev = head->last;
      nuh->next = nullptr;
      try {
         ht->nuht.try_emplace(ep, nuh);
      } catch (...) {
         ocs::uti::destroy(nuh);
         throw;
      }
      nuh->prev->next = nuh;
      head->last = nuh;
   } else {
      // no chain for this key yet
      head = ocs::uti::create<non_unique_header>();
      non_unique_hash *nuh = nullptr;
      try {
         nuh = ocs::uti::create<non_unique_hash>();
         nuh->prev = nullptr;
         nuh->next = nullptr;
         nuh->data = ep;
         head->first = nuh;
         head->last = nuh;
         if (!ht->nuht.try_emplace(ep, nuh).second) {
            // the element is in the chain of another key already, which a consistent table cannot hold
            ocs::uti::destroy(nuh);
            ocs::uti::destroy(head);
            return;
         }
      } catch (...) {
         ocs::uti::destroy(nuh);
         ocs::uti::destroy(head);
         throw;
      }
      try {
         ocs::tom::detail::key_store(ht, key, head);
      } catch (...) {
         ht->nuht.erase(ep);
         ocs::uti::destroy(nuh);
         ocs::uti::destroy(head);
         throw;
      }
   }
}

/**
 * @brief Remove an element from a hash list
 *
 * Removes ep from a hash table for data field specified by pos. A unique
 * table holds each key for one element only (N-H-18), so the entry under the
 * element's key is its own and a plain delete removes it.
 *
 * The key is computed from the element's current value, so this is called
 * before a hashed value changes or is freed. A string key of a non unique
 * table that refers to the value of @p ep is moved to the element that is
 * first in the chain afterwards (key_rebind()).
 *
 * @param ep the element to be removed
 * @param pos position of the data field
 */
void ocs::tom::detail::hash_remove(const ocs::tom::ElementData *ep, const int pos) {
   if (ep == nullptr || pos < 0) {
      return;
   }

   /* only a bound element is hashed, in the tables of the list that holds it */
   const tom_htable ht = elem_hash_table(ep, pos);
   if (ht == nullptr) {
      return;
   }

   char host_key[CL_MAXHOSTNAMELEN + 1];
   const HashKey key = ocs::tom::detail::hash_key(ep, pos, host_key);
   if (key.ptr == nullptr) {
      return;
   }
   if (mt_is_unique(ep->descr[pos].mt)) {
      ocs::tom::detail::key_erase(ht, key);
      return;
   }

   auto *head = static_cast<non_unique_header *>(const_cast<void *>(ocs::tom::detail::key_find(ht, key)));
   if (head == nullptr) {
      return;
   }
   const auto node = ht->nuht.find(ep);
   if (node == ht->nuht.end()) {
      // the element is not in the chain of its key
      return;
   }
   non_unique_hash *nuh = node->second;
   if (head->first == nuh) {
      head->first = nuh->next;
      if (head->last == nuh) {
         head->last = nullptr;
      } else {
         head->first->prev = nullptr;
      }
   } else if (head->last == nuh) {
      head->last = nuh->prev;
      head->last->next = nullptr;
   } else {
      nuh->prev->next = nuh->next;
      nuh->next->prev = nuh->prev;
   }
   ht->nuht.erase(node);
   ocs::uti::destroy(nuh);

   if (head->first == nullptr) {
      ocs::tom::detail::key_erase(ht, key);
      ocs::uti::destroy(head);
   } else {
      ocs::tom::detail::key_rebind(ht, key, head);
   }
}

/**
 * @brief Insert an element into the table of one field after the element was added or its value changed
 *
 * The insertion of the modifying paths: appending, inserting and setting.
 * When the field is unique and its table already holds the key for another
 * element, the table is not trusted any more: it is freed and unpublished,
 * so that the next lookup builds it again from the list (N-H-18). The
 * modification itself goes on; a debug build has stopped it before with its
 * own check. Runs under exclusive access to the list, like every
 * modification.
 *
 * @param ep the element, bound to a list
 * @param pos position of the field
 */
void ocs::tom::detail::hash_insert_changed(const ocs::tom::ElementData *ep, const int pos) {
   const tom_htable ht = elem_hash_table(ep, pos);
   if (ht == nullptr) {
      return;
   }
   char host_key[CL_MAXHOSTNAMELEN + 1];
   const HashKey key = ocs::tom::detail::hash_key(ep, pos, host_key);
   if (key.ptr == nullptr) {
      return;
   }
   const bool unique = mt_is_unique(ep->descr[pos].mt);
   if (unique) {
      if (const void *stored = ocs::tom::detail::key_find(ht, key); stored != nullptr && stored != ep) {
         tom_hash_slot *slot = list_hash_slot(elem_list(ep), pos);
         tom_htable dropped = slot->get();
         slot->set(nullptr);
         ocs::tom::detail::hash_destroy(&dropped);
         return;
      }
   }
   ocs::tom::detail::hash_insert(ep, key, ht, unique);
}

/**
 * @brief Insert an element into the hash tables of its list
 *
 * Insert the element ep into all hash tables of the list it is bound
 * in. An element that is not bound is in no table. A unique table that
 * already holds one of the element's keys is dropped instead
 * (#ocs::tom::detail::hash_insert_changed).
 *
 * @param ep the element to be hashed
 */
void ocs::tom::detail::hash_elem(const ocs::tom::ElementData *ep) {
   if (ep == nullptr) {
      return;
   }

   const ocs::tom::ListData *lp = elem_list(ep);
   if (lp == nullptr) {
      return;
   }

   const tom_hash_slot *slots = list_slots(lp);
   if (slots == nullptr) {
      return;
   }
   for (uint32_t i = 0; i < lp->nslots; i++) {
      ocs::tom::detail::hash_insert_changed(ep, slots[i].pos);
   }
}

/**
 * @brief Remove an element from all hash tables of its list
 *
 * The counterpart of #ocs::tom::detail::hash_elem: removes the bound element ep from every
 * table of the list that holds it. An element that is not bound is in no
 * table, so nothing is done.
 *
 * @param ep the element to be removed from the tables
 */
void ocs::tom::detail::hash_remove_elem(const ocs::tom::ElementData *ep) {
   if (ep == nullptr) {
      return;
   }

   const ocs::tom::ListData *lp = elem_list(ep);
   if (lp == nullptr) {
      return;
   }

   const tom_hash_slot *slots = list_slots(lp);
   if (slots == nullptr) {
      return;
   }
   for (uint32_t i = 0; i < lp->nslots; i++) {
      if (slots[i].get() != nullptr) {
         ocs::tom::detail::hash_remove(ep, slots[i].pos);
      }
   }
}

/**
 * @brief Find first object for a certain key
 *
 * Searches for key in the hash table for data field described by
 * pos in the list lp.
 * If an element is found, it is returned.
 * If the hash table uses non unique hash keys, iterator returns the
 * necessary data for consecutive calls of ocs::tom::detail::hash_next() returning
 * objects with the same hash key.
 *
 * In a statistics build the lookup is counted on the table's field, unless it
 * is made inside a duplicate key check (ocs::tom::stats::CheckScope).
 *
 * @param ht the table to search
 * @param key the key to use for the search
 * @param unique true when the table holds unique keys
 * @param[out] iterator receives the state #ocs::tom::detail::hash_next continues from
 *
 * @return first object found matching key, if no object found: nullptr
 *
 * @see #ocs::tom::detail::hash_next
 */
ocs::tom::ElementData *ocs::tom::detail::hash_first(tom_htable ht, const HashKey key, bool unique,
                                                    const void **iterator) {
   if (iterator == nullptr) {
      return nullptr;
   }

   if (ht == nullptr || key.ptr == nullptr) {
      *iterator = nullptr;
      return nullptr;
   }
   // a duplicate key check's lookup is not counted and leaves the table unused for the statistics
   TOM_STATS_CODE(
      if (!ocs::tom::stats::in_check()) {
         ht->looked_up = true;
         ocs::tom::stats::add_field(ht->nm, ocs::tom::stats::HASH_LOOKUP, 1);
      }
   )

   const void *found = ocs::tom::detail::key_find(ht, key);
   if (unique) {
      *iterator = nullptr;
      return static_cast<ocs::tom::ElementData *>(const_cast<void *>(found));
   }
   if (found == nullptr) {
      *iterator = nullptr;
      return nullptr;
   }
   const auto *head = static_cast<const non_unique_header *>(found);
   *iterator = head->first;
   return static_cast<ocs::tom::ElementData *>(const_cast<void *>(head->first->data));
}

/**
 * @brief Find next object matching a key
 *
 * Returns the next object matching the same key as a previous call
 * to ocs::tom::detail::hash_first or ocs::tom::detail::hash_next.
 *
 * @param ht the table to search
 * @param[in,out] iterator the state from #ocs::tom::detail::hash_first, advanced by this call
 *
 * @return object if found, else nullptr
 *
 * @note Objects with the same key are returned in the order they were
 *       inserted into the table, which is their order in the list.
 *
 * @see #ocs::tom::detail::hash_first
 */
ocs::tom::ElementData *ocs::tom::detail::hash_next(tom_htable ht, const void **iterator) {
   ocs::tom::ElementData *ep = nullptr;
   non_unique_hash *nuh = (non_unique_hash *) *iterator;

   if (ht == nullptr) {
      return nullptr;
   }

   nuh = nuh->next;
   if (nuh != nullptr) {
      ep = (ocs::tom::ElementData *) nuh->data;
      *iterator = nuh;
   } else {
      *iterator = nullptr;
   }

   return ep;
}

/**
 * @brief Free one hash table, the chains of a non unique table included
 *
 * @param htp the table to free; set to nullptr. A nullptr table is ignored.
 */
void ocs::tom::detail::hash_destroy(tom_htable *htp) {
   tom_htable ht = *htp;
   if (ht == nullptr) {
      return;
   }
   ocs::tom::detail::hash_count_free(ht);
   if (!ht->unique) {
      /* a non unique table: delete the chain of every key */
      ocs::tom::detail::key_free_chains(ht);
   }
   ocs::uti::destroy(*htp);
}

/**
 * @brief Mark a new list as hashable, with one slot per hashed field of its type
 *
 * Called when a list is created, after its descriptor is set, and by
 * #ocs::tom::make_hashable on a list that becomes hashable. Only the number
 * of hashed fields is recorded; a list with none is never hashed. The slot
 * array is allocated with the first table of the list, by the first lookup on
 * a field of a long enough list (#ocs::tom::detail::hash_lookup_table), so a list that
 * is never searched costs no allocation.
 *
 * @param lp the list, with its descriptor and no slot array
 * @param hashable false to leave the list unhashable, so that it is always searched linearly
 * @return true; kept for the callers, which treated a failed slot allocation here
 */
bool ocs::tom::detail::hash_init_slots(ocs::tom::ListData *lp, const bool hashable) {
   lp->nslots = 0;
   lp->ht.store(nullptr, std::memory_order_relaxed);
   if (!hashable) {
      return true;
   }

   for (const auto f : ocs::tom::present_fields(lp->descr)) {
      if (mt_do_hashing(lp->descr[f.pos].mt)) {
         lp->nslots++;
      }
   }
   return true;
}

/**
 * @brief Free the hash tables of a list and keep its slots
 *
 * The elements stay in the list; they are in no table afterwards, until
 * the next lookup on a field builds its table again.
 *
 * @param lp the list; nullptr is ignored
 */
void ocs::tom::detail::hash_free_tables(ocs::tom::ListData *lp) {
   if (lp == nullptr) {
      return;
   }
   // a list that was never searched has no slot array, and so no table
   tom_hash_slot *slots = list_slots(lp);
   if (slots == nullptr) {
      return;
   }
   for (uint32_t i = 0; i < lp->nslots; i++) {
      tom_htable ht = slots[i].get();
      ocs::tom::detail::hash_destroy(&ht);
      slots[i].set(nullptr);
   }
}

/**
 * @brief Free the hash tables of a list and its slot array
 *
 * Called when the list itself is freed.
 *
 * @param lp the list; nullptr is ignored
 */
void ocs::tom::detail::hash_free_slots(ocs::tom::ListData *lp) {
   if (lp == nullptr) {
      return;
   }
   ocs::tom::detail::hash_free_tables(lp);
   tom_hash_slot *slots = list_slots(lp);
   ocs::uti::destroy_array(slots);
   lp->ht.store(nullptr, std::memory_order_release);
   lp->nslots = 0;
}


/**
 * @brief Create new hash table, if it does not yet exist
 *
 * Usually hash tables are defined in the object type definition
 * for each object type in libs/gdi.
 *
 * There are cases where for a certain application additional hash
 * tables shall be defined to speed up certain access methods.
 *
 * ocs::tom::detail::hash_new_check can be used to create a hash table for a list
 * on the contents of a certain field.
 * If it already exist, nothing is done.
 *
 * The caller can choose whether the field contents have to be
 * unique within the list or not.
 *
 * @code
 * create a non unique hash index on the job owner for a job list
 * ocs::tom::detail::hash_new_check(job_list, JB_owner, false);
 * @endcode
 *
 * @param lp the list to hold the new hash table
 * @param nm the field on which to create the hash table
 * @param unique unique contents or not
 *
 * @return 1 on success, else 0
 *
 * @see #ocs::tom::detail::hash_new
 */
int ocs::tom::detail::hash_new_check(ocs::tom::ListData *lp, int nm, bool unique) {
   const ocs::tom::FieldDescr *descr = lp != nullptr ? lp->descr : nullptr;
   int pos = descr != nullptr ? ocs::tom::present_pos(descr, nm) : -1;

   if (descr != nullptr && pos >= 0) {
      if (list_hash_slot(lp, pos) == nullptr) {
         return ocs::tom::detail::hash_new(lp, nm, unique);
      }
   }

   return 1;
}

/**
 * @brief Create new hash table
 *
 * Usually hash tables are defined in the object type definition
 * for each object type in libs/gdi.
 *
 * There are cases where for a certain application additional hash
 * tables shall be defined to speed up certain access methods.
 *
 * ocs::tom::detail::hash_new can be used to create a hash table for a list
 * on the contents of a certain field. Like every other table, it is built by
 * the first lookup on that field.
 * The caller can choose whether the field contents have to be
 * unique within the list or not.
 *
 * @code
 * create a non unique hash index on the job owner for a job list
 * ocs::tom::detail::hash_new(job_list, JB_owner, 0);
 * @endcode
 *
 * @param lp the list to hold the new hash table
 * @param nm the field on which to create the hash table
 * @param unique unique contents or not
 *
 * @return 1 on success, else 0
 */
int ocs::tom::detail::hash_new(ocs::tom::ListData *lp, int nm, bool unique) {
   DENTER(TOM_LAYER);

   const ocs::tom::FieldDescr *descr;
   int pos;

   if (lp == nullptr) {
      DRETURN(0);
   }

   descr = lp->descr;

   pos = ocs::tom::present_pos(descr, nm);

   if (pos < 0) {
      CRITICAL(MSG_TOM_XNOTFOUNDINELEMENT_S, ocs::tom::field_name(nm));
      DRETURN(0);
   }

   tom_hash_slot *slot = list_hash_slot(lp, pos);
   if (slot != nullptr && slot->get() != nullptr) {
      WARNING(MSG_TOM_HASHTABLEALREADYEXISTS_S, ocs::tom::field_name(nm));
      DRETURN(0);
   }

   // a list that is never hashed becomes hashable, with the hashed fields of its type
   if (lp->nslots == 0) {
      ocs::tom::detail::hash_init_slots(lp, true);
   }

   /* A field that is not hashed in the type gets a slot of its own, counted in
    * nslots and marked in the descriptor below, so that the slot array the
    * first lookup allocates from the descriptor contains it. A list that has
    * an array already gets the slot added to it. The slots hold atomics:
    * realloc() would copy their bytes without constructing them, so the slots
    * are built in a new array from ocs::uti::create_array() instead (see
    * ocs::tom::detail::hash_alloc_slots()). */
   if (!mt_do_hashing(descr[pos].mt)) {
      tom_hash_slot *old = list_slots(lp);
      if (old != nullptr) {
         auto *slots = ocs::uti::create_array<tom_hash_slot>(lp->nslots + 1);
         for (uint32_t i = 0; i < lp->nslots; i++) {
            slots[i].pos = old[i].pos;
            slots[i].set(old[i].get());
         }
         slots[lp->nslots].pos = pos;
         ocs::uti::destroy_array(old);
         lp->ht.store(slots, std::memory_order_release);
      }
      lp->nslots++;
   }

   /* The descriptor is shared with other lists, or is the static block of the
    * type, so the hashing information goes into a private copy that only this
    * list and its elements hold (copy on write). */
   const int mt = ocs::uti::set_bits(descr[pos].mt, MT_HASH | (unique ? MT_UNIQUE : 0));
   if (mt != descr[pos].mt) {
      const ocs::tom::FieldDescr *copy = ocs::tom::descr_private(descr);
      if (copy == nullptr) {
         DRETURN(0);
      }
      // the copy is not registered and nobody holds it yet, so it may still be written; the flags are added, so
      // that the reference count mark the copy carries in its first entry stays
      auto &copy_mt = const_cast<ocs::tom::FieldDescr *>(copy)[pos].mt;
      copy_mt = ocs::uti::set_bits(copy_mt, MT_HASH | (unique ? MT_UNIQUE : 0));
      for (ocs::tom::ElementData *ep = lp->first; ep != nullptr; ep = ep->next) {
         ep->descr = copy;
      }
      ocs::tom::release_descr(lp->descr);
      lp->descr = copy;
   }

   DRETURN(1);
}

/**
 * @brief The hash key for one field of an element
 *
 * @param ep the element
 * @param pos position of the field in the descriptor
 * @param host_key scratch buffer of CL_MAXHOSTNAMELEN + 1 characters used when the field is a host name, which
 *        is normalised before hashing
 * @return the key, pointing either into @p ep or into @p host_key, with the length for a host name; a key with
 *         a nullptr for an unset string or host
 */
ocs::tom::detail::HashKey ocs::tom::detail::hash_key(const ocs::tom::ElementData *ep, int pos, char *host_key) {
   HashKey key;

   const ocs::tom::FieldDescr *descr = &(ep->descr[pos]);
   const ocs::tom::FieldValue &value = ocs::tom::detail::value(ep, pos);

   switch (mt_get_type(descr->mt)) {
      case MT_UINT32:
         key = HashKey{&value.ul};
         break;

      case MT_UINT64:
         key = HashKey{&value.ul64};
         break;

      case MT_STRING:
         key = HashKey{value.str};
         break;

      case MT_HOST:
         if (value.host != nullptr && host_key != nullptr) {
            const std::size_t len = ocs_hostcpy_upper(host_key, value.host);
            key = HashKey{host_key, len};
         }
         break;

      default:
         break;
   }

   return key;
}


/**
 * @brief Append fill level and collision statistics of a hash table to a string
 *
 * @param out the string to append to; its content is kept
 * @param ht the table to report on, or nullptr
 * @return @p out
 */
std::string &
ocs::tom::detail::hash_statistics_append(std::string &out, tom_htable ht) {
   if (ht != nullptr) {
      const std::size_t keys = ocs::tom::detail::key_count(ht);
      const std::size_t buckets = ocs::tom::detail::key_buckets(ht);
      ocs::uti::sprintf_append(out, "Keys:\nsize: %zu, %zu entries, load %.2f", buckets, keys,
                               buckets > 0 ? static_cast<double>(keys) / static_cast<double>(buckets) : 0.0);
      if (!ht->unique) {
         ocs::uti::sprintf_append(out, "\nNon Unique Hash Access:\nsize: %zu, %zu entries",
                                  ht->nuht.bucket_count(), ht->nuht.size());
      }
   } else {
      out.append("no hash table");
   }

   return out;
}

/**
 * @brief Drop the non unique hash tables of a list after it has been sorted
 *
 * The chain of a non unique key holds its elements in list order, which the
 * sort has changed, so these tables are freed; the next lookup on such a field
 * builds the table again in the new order. Unique tables map a key to one
 * element and carry no order, so they stay.
 *
 * @param lp the sorted list; nullptr is ignored
 */
void ocs::tom::detail::hash_recreate_after_sort(ocs::tom::ListData *lp) {
   tom_hash_slot *slots = lp != nullptr ? list_slots(lp) : nullptr;
   if (slots != nullptr) {
      for (uint32_t i = 0; i < lp->nslots; i++) {
         tom_hash_slot &slot = slots[i];
         tom_htable ht = slot.get();
         if (ht != nullptr && !mt_is_unique(lp->descr[slot.pos].mt)) {
            ocs::tom::detail::hash_destroy(&ht);
            slot.set(nullptr);
         }
      }
   }
}
