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
 * @brief The descriptor registry, see tom/ocs_Descr.h
 */

#include <cstddef>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <dlfcn.h>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

#include "uti/ocs_Bits.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdlib.h"

#include "tom/ocs_Types.h"
#include "tom/detail/ocs_MultitypeP.h"
#include "tom/detail/ocs_Stats.h"
#include "tom/msg_tom.h"
#include "tom/ocs_Descr.h"
#include "tom/ocs_Model.h"

static_assert(offsetof(tom_descr_block<2>, e) == sizeof(tom_descr_header),
              "the entries of a block must follow its header without a gap");

namespace {

   /** @brief The registered descriptors of the process, keyed by their hash */
   struct tom_descr_registry {
      std::mutex mtx;                                               ///< guards everything below
      std::unordered_multimap<uint64_t, tom_descr_header *> map; ///< registered descriptors by hash
      size_t soft_cap{TOM_DESCR_SOFT_CAP};                     ///< registry size above which copies are private
      bool cap_reported{false};                                     ///< the soft cap warning was logged since the last shrink
      TOM_STATS_CODE(size_t peak{0};)                              ///< largest size the map reached (statistics build)
   };

   /**
    * @brief The pointer to the one registry of the process
    *
    * The registry is allocated on first use and never destroyed, so that a
    * descriptor released by a thread that outlives the static destructors still
    * finds it. The pointer lives in the data of the object holding this code, so
    * its address names that object (N-A-22).
    *
    * @return the pointer, set to the registry
    */
   tom_descr_registry *&registry_slot() {
      static tom_descr_registry *r = new tom_descr_registry;
      return r;
   }

   /**
    * @brief The one registry of the process
    * @return the registry
    */
   tom_descr_registry &registry() {
      return *registry_slot();
   }

   /**
    * @brief The file name of the loaded object an address belongs to
    * @param addr the address
    * @return the file name, or "unknown"
    */
   std::string object_of(const void *addr) {
      Dl_info info{};
      if (addr != nullptr && dladdr(addr, &info) != 0 && info.dli_fname != nullptr) {
         return info.dli_fname;
      }
      return "unknown";
   }

   /**
    * @brief The header in front of the entries of a descriptor
    * @param dp the entries of a static or counted descriptor
    * @return its header
    */
   tom_descr_header *header_of(const ocs::tom::FieldDescr *dp) {
      return reinterpret_cast<tom_descr_header *>(const_cast<ocs::tom::FieldDescr *>(dp)) - 1;
   }

   /**
    * @brief The entries behind a header
    * @param h the header of a counted descriptor
    * @return its entries
    */
   ocs::tom::FieldDescr *entries_of(tom_descr_header *h) {
      return reinterpret_cast<ocs::tom::FieldDescr *>(h + 1);
   }

   /**
    * @brief Number of entries of a descriptor, without the terminating one
    * @param dp the entries
    * @return the count
    */
   uint32_t count_entries(const ocs::tom::FieldDescr *dp) {
      uint32_t n = 0;
      while (mt_get_type(dp[n].mt) != MT_END) {
         n++;
      }
      return n;
   }

   /**
    * @brief Whether two descriptors have the same entries
    *
    * Process-local flags (#MT_DESCR_INTERNED) are not part of the comparison.
    *
    * @param a the entries of one descriptor
    * @param b the entries of the other
    * @param n the number of entries of both, without the terminating one
    * @return true if every entry has the same field number, type and slot offset
    */
   bool same_entries(const ocs::tom::FieldDescr *a, const ocs::tom::FieldDescr *b, const uint32_t n) {
      for (uint32_t i = 0; i < n; i++) {
         if (a[i].nm != b[i].nm ||
             ocs::uti::clear_bits(a[i].mt, MT_DESCR_INTERNED) != ocs::uti::clear_bits(b[i].mt, MT_DESCR_INTERNED) ||
             a[i].off != b[i].off) {
            return false;
         }
      }
      return true;
   }

   /**
    * @brief Number of entries of a descriptor that have a value
    * @param dp the entries
    * @param n their number, without the terminating one
    * @return the count of entries whose slot offset is not #TOM_ABSENT
    */
   uint32_t count_present(const ocs::tom::FieldDescr *dp, const uint32_t n) {
      uint32_t np = 0;
      for (uint32_t i = 0; i < n; i++) {
         if (dp[i].off != TOM_ABSENT) {
            np++;
         }
      }
      return np;
   }

   /**
    * @brief Size of a counted descriptor with its header and reverse map
    * @param n number of entries, without the terminating one
    * @param np number of entries that have a value
    * @return the bytes to allocate
    */
   size_t counted_size(const uint32_t n, const uint32_t np) {
      return sizeof(tom_descr_header) + (n + 1) * sizeof(ocs::tom::FieldDescr) + (np < n ? np * sizeof(int16_t) : 0);
   }

   /**
    * @brief Allocate a counted copy of a descriptor, holding one reference
    *
    * With absent fields the copy gets the reverse map from slot to position
    * behind its terminating entry (N-B-6).
    *
    * The header, the entries and the reverse map are one block from the
    * non-throwing `::operator new`, released by free_counted().
    *
    * @param dp the entries to copy
    * @param n their number, without the terminating one
    * @param hash their hash
    * @return the header of the copy, or nullptr if out of memory
    */
   tom_descr_header *alloc_counted(const ocs::tom::FieldDescr *dp, const uint32_t n, const uint64_t hash) {
      const uint32_t np = count_present(dp, n);
      void *mem = ::operator new(counted_size(n, np), std::nothrow);
      if (mem == nullptr) {
         return nullptr;
      }
      auto *h = new (mem) tom_descr_header{1, n, np, hash};
      ocs::tom::FieldDescr *e = entries_of(h);
      memcpy(e, dp, (n + 1) * sizeof(ocs::tom::FieldDescr));
      e[0].mt = ocs::uti::set_bits(e[0].mt, MT_DESCR_INTERNED);
      if (np < n) {
         auto *rmap = reinterpret_cast<int16_t *>(e + n + 1);
         for (uint32_t pos = 0; pos < n; pos++) {
            if (e[pos].off != TOM_ABSENT) {
               rmap[pos + e[pos].off] = static_cast<int16_t>(pos);
            }
         }
      }
      return h;
   }

   /**
    * @brief Free a counted descriptor whose last reference is gone
    * @param h its header, from alloc_counted()
    */
   void free_counted(tom_descr_header *h) {
      h->~tom_descr_header();
      ::operator delete(static_cast<void *>(h));
   }

   /**
    * @brief Take a reference unless the count already dropped to zero
    *
    * A descriptor at zero is being freed by the thread that released it last and
    * must not be revived.
    *
    * @param h the header
    * @return true if a reference was taken
    */
   bool ref_if_alive(tom_descr_header *h) {
      uint32_t refs = h->refs.load(std::memory_order_relaxed);
      while (refs != 0) {
         if (h->refs.compare_exchange_weak(refs, refs + 1, std::memory_order_acquire, std::memory_order_relaxed)) {
            return true;
         }
      }
      return false;
   }

   /**
    * @brief The static block of the type a descriptor starts with
    * @param dp the entries of a descriptor
    * @return the static block the installed object model holds for the type of entry 0, or nullptr if there is
    *         none
    */
   const ocs::tom::FieldDescr *static_block_for(const ocs::tom::FieldDescr *dp) {
      return ocs::tom::descr_static_for(dp[0].nm);
   }

} // namespace

/**
 * @brief Whether a descriptor is reference counted
 * @param dp the entries of a descriptor, or nullptr
 * @return true for a counted descriptor, false for a static one, one without header and nullptr
 */
bool ocs::tom::descr_is_counted(const ocs::tom::FieldDescr *dp) {
   return dp != nullptr && ocs::uti::has_all(dp[0].mt, MT_DESCR_INTERNED);
}

/**
 * @brief The static block of the type whose first field is a given one
 * @param nm the field number of the first field of the type
 * @return the block the installed object model holds for the type, or
 *         nullptr if no model is installed or no type of it starts with the field
 */
const ocs::tom::FieldDescr *ocs::tom::descr_static_for(const int nm) {
   const ocs::tom::TypeTable *table = ocs::tom::type_table(nm);
   if (table == nullptr || table->descr == nullptr || mt_get_type(table->descr[0].mt) == MT_END ||
       table->descr[0].nm != nm) {
      return nullptr;
   }
   return table->descr;
}

/**
 * @brief The static block of the type a field belongs to
 *
 * Field numbers are allocated in one block per type, so the type of the
 * installed object model whose range contains the field is its type, and the
 * field sits at the offset from the first field number of the type.
 *
 * @param nm the field number
 * @param pos set to the position of the field in the block
 * @return the block the installed object model holds for the type, or
 *         nullptr if no model is installed or no type of it contains the field
 */
const ocs::tom::FieldDescr *ocs::tom::descr_static_containing(const int nm, int *pos) {
   const ocs::tom::TypeTable *table = ocs::tom::type_table(nm);
   if (table == nullptr || table->descr == nullptr) {
      return nullptr;
   }
   const int k = nm - table->fields[0].nm;
   if (table->descr[k].nm != nm) {
      return nullptr;
   }
   *pos = k;
   return table->descr;
}

/**
 * @brief Whether a descriptor is the static block of its type
 * @param dp the entries of a descriptor, or nullptr
 * @return true if dp is the block the installed object model holds for its type
 */
bool ocs::tom::descr_is_static(const ocs::tom::FieldDescr *dp) {
   return dp != nullptr && !ocs::tom::descr_is_counted(dp) && static_block_for(dp) == dp;
}

/**
 * @brief The shared descriptor equal to a given one, with a reference for the caller
 *
 * Looks up the registry for a descriptor with the same entries and takes a
 * reference on it. On a miss a counted copy is registered. Above the soft cap the
 * copy stays private: it is reference counted like a registered one but never
 * found by a later lookup, and a warning is logged once. The argument is left to
 * the caller; it may be static, counted or a plain array without header.
 *
 * @param dp the entries of the descriptor, terminated by #MT_END
 * @return the shared or private descriptor holding one reference for the caller,
 *         or nullptr if dp is nullptr or memory is exhausted
 */
const ocs::tom::FieldDescr *ocs::tom::descr_intern(const ocs::tom::FieldDescr *dp) {
   DENTER(TOM_LAYER);

   if (dp == nullptr) {
      DRETURN(nullptr);
   }

   const uint32_t n = count_entries(dp);
   const uint64_t hash = ocs::tom::descr_hash(dp, n);
   tom_descr_registry &reg = registry();
   tom_descr_header *fresh = nullptr;
   size_t cap;
   {
      std::lock_guard<std::mutex> lock(reg.mtx);

      auto [first, last] = reg.map.equal_range(hash);
      for (auto it = first; it != last; ++it) {
         tom_descr_header *h = it->second;
         if (h->n == n && same_entries(entries_of(h), dp, n)) {
            if (ref_if_alive(h)) {
               TOM_STATS_TYPE(dp[0].nm, DESCR_INTERN_HIT, 1);
               DRETURN(entries_of(h));
            }
            // dead, its releasing thread frees it; replace the entry
            fresh = alloc_counted(dp, n, hash);
            if (fresh == nullptr) {
               DRETURN(nullptr);
            }
            it->second = fresh;
            TOM_STATS_TYPE(dp[0].nm, DESCR_INTERN_NEW, 1);
            TOM_STATS_TYPE(dp[0].nm, DESCR_INTERN_NEW_B, counted_size(n, count_present(dp, n)));
            DRETURN(entries_of(fresh));
         }
      }

      fresh = alloc_counted(dp, n, hash);
      if (fresh == nullptr) {
         DRETURN(nullptr);
      }
      if (reg.map.size() < reg.soft_cap) {
         reg.map.emplace(hash, fresh);
         TOM_STATS_CODE(reg.peak = std::max(reg.peak, reg.map.size());)
         TOM_STATS_TYPE(dp[0].nm, DESCR_INTERN_NEW, 1);
         TOM_STATS_TYPE(dp[0].nm, DESCR_INTERN_NEW_B, counted_size(n, count_present(dp, n)));
         DRETURN(entries_of(fresh));
      }
      TOM_STATS_TYPE(dp[0].nm, DESCR_PRIVATE, 1);
      TOM_STATS_TYPE(dp[0].nm, DESCR_PRIVATE_B, counted_size(n, count_present(dp, n)));
      if (reg.cap_reported) {
         DRETURN(entries_of(fresh));
      }
      reg.cap_reported = true;
      cap = reg.soft_cap;
   }

   // log outside the lock; the copy stays private
   WARNING(MSG_TOM_DESCR_SOFTCAPREACHED_U, static_cast<uint32_t>(cap));
   DRETURN(entries_of(fresh));
}

#if defined(ENABLE_DEBUG_CHECKS)
/**
 * @brief Abort if a reduced descriptor does not have the length of its type (CS-439, N-B-9)
 *
 * A compact reduction, as hand-written arrays were, would make every position
 * past its end a wrong slot. The type is found through the installed object
 * model; without one nothing is checked.
 *
 * @param dp the entries of a descriptor
 * @param n their number, without the terminating one
 */
static void check_full_length(const ocs::tom::FieldDescr *dp, const uint32_t n) {
   if (!ocs::uti::has_all(dp[0].mt, MT_IS_REDUCED) || !ocs::tom::has_model()) {
      return;
   }
   int pos = 0;
   const ocs::tom::FieldDescr *type = ocs::tom::descr_static_containing(dp[0].nm, &pos);
   if (type == nullptr || pos != 0 || count_entries(type) != n) {
      CRITICAL(MSG_TOM_DESCRNOTFULLLENGTH_IU, dp[0].nm, n);
      abort();
   }
}
#endif

/**
 * @brief The descriptor a list or an element holds, with a reference for the caller
 *
 * A counted descriptor gets one more reference. A full descriptor yields the
 * static block of its type, also when it is an equal copy of it; the static
 * block is found through the installed object model. Any other
 * descriptor is interned. Debug builds abort on a reduced descriptor that does
 * not have the length of its type. The argument is left to the caller.
 *
 * @param dp the entries of the descriptor, terminated by #MT_END
 * @return the descriptor to hold, or nullptr if dp is nullptr or memory is exhausted
 */
const ocs::tom::FieldDescr *ocs::tom::descr_acquire(const ocs::tom::FieldDescr *dp) {
   if (dp == nullptr) {
      return nullptr;
   }
   if (ocs::tom::descr_is_counted(dp)) {
      return ocs::tom::descr_ref(dp);
   }
#if defined(ENABLE_DEBUG_CHECKS)
   check_full_length(dp, count_entries(dp));
#endif
   const ocs::tom::FieldDescr *block = static_block_for(dp);
   if (block == dp) {
      return dp;
   }
   if (block != nullptr) {
      const uint32_t n = count_entries(dp);
      if (count_entries(block) == n && same_entries(block, dp, n)) {
         return block;
      }
   }
   return ocs::tom::descr_intern(dp);
}

/**
 * @brief A private counted copy of a descriptor, which the caller may still modify
 *
 * The copy is not registered, so no lookup finds it, and it holds one
 * reference for the caller. It is released with ocs::tom::release_descr().
 *
 * @param dp the entries of the descriptor, terminated by #MT_END
 * @return the copy, or nullptr if dp is nullptr or memory is exhausted
 */
const ocs::tom::FieldDescr *ocs::tom::descr_private(const ocs::tom::FieldDescr *dp) {
   if (dp == nullptr) {
      return nullptr;
   }
   const uint32_t n = count_entries(dp);
   tom_descr_header *h = alloc_counted(dp, n, ocs::tom::descr_hash(dp, n));
   if (h == nullptr) {
      return nullptr;
   }
   TOM_STATS_TYPE(dp[0].nm, DESCR_PRIVATE, 1);
   TOM_STATS_TYPE(dp[0].nm, DESCR_PRIVATE_B, counted_size(n, count_present(dp, n)));
   return entries_of(h);
}

/**
 * @brief Lay out a full-length descriptor that holds some fields of another (CS-439, N-B-1, N-B-5)
 *
 * Every entry of @p src is copied, so the result has the length of the type.
 * The kept fields get their slots in type order; all others are marked
 * #TOM_ABSENT. Unless every field is kept, every entry is marked
 * #MT_IS_REDUCED. The process-local #MT_DESCR_INTERNED stays with the source.
 *
 * @param src a full-length descriptor: a type or a reduction of it
 * @param keep one flag per entry of src, true for the fields to keep; each must be present in src
 * @param[out] out room for the entries of src and the terminating one; undefined on an error
 * @return the number of kept fields, or -1 if keep does not match src
 */
int ocs::tom::descr_layout(const ocs::tom::FieldDescr *src, const std::vector<bool> &keep, ocs::tom::FieldDescr *out) {
   const uint32_t n = src != nullptr ? count_entries(src) : 0;
   if (n == 0 || keep.size() != n || out == nullptr) {
      return -1;
   }
   // a reduction is the common case; a selection of every field drops the mark again
   int slot = 0;
   for (uint32_t pos = 0; pos < n; pos++) {
      if (keep[pos] && src[pos].off == TOM_ABSENT) {
         return -1;
      }
      out[pos].nm = src[pos].nm;
      out[pos].mt = ocs::uti::clear_bits(src[pos].mt, MT_DESCR_INTERNED) | MT_IS_REDUCED;
      out[pos].off = keep[pos] ? slot++ - static_cast<int>(pos) : TOM_ABSENT;
   }
   out[n] = {NoName, MT_END | MT_IS_REDUCED, 0};
   if (static_cast<uint32_t>(slot) == n) {
      for (uint32_t pos = 0; pos <= n; pos++) {
         out[pos].mt = ocs::uti::clear_bits(out[pos].mt, MT_IS_REDUCED);
      }
   }
   return slot;
}

/**
 * @brief The shared descriptor that holds some fields of a type (CS-439)
 *
 * The one builder of reduced descriptors (N-B-5): the result has the full
 * length of the type, see ocs::tom::descr_layout(), and the same field set
 * always yields the same descriptor. Keeping every field of a type yields the
 * type itself.
 *
 * @param src a full-length descriptor: the static block of a type or a reduction of it
 * @param keep one flag per field of src, true for the fields to keep; each must be present in src
 * @return the shared descriptor holding a reference for the caller, or nullptr
 *         if keep does not match src, selects no field, or memory is exhausted
 */
const ocs::tom::FieldDescr *ocs::tom::descr_build(const ocs::tom::FieldDescr *src, const std::vector<bool> &keep) {
   DENTER(TOM_LAYER);

   const uint32_t n = src != nullptr ? count_entries(src) : 0;
   std::vector<ocs::tom::FieldDescr> entries(n + 1);
   const int kept = ocs::tom::descr_layout(src, keep, entries.data());
   if (kept < 0) {
      DRETURN(nullptr);
   }
   if (kept == 0) {
      DRETURN(nullptr);
   }
   if (static_cast<uint32_t>(kept) == n) {
      DRETURN(ocs::tom::descr_acquire(src));
   }
   const ocs::tom::FieldDescr *dp = ocs::tom::descr_intern(entries.data());
   DRETURN(dp);
}

/**
 * @brief The shared descriptor of a type reduced to a list of its fields (CS-439, N-B-9)
 *
 * For descriptors written down in the code: the fields may be listed in any
 * order and more than once; the result is that of ocs::tom::descr_build().
 *
 * @code
 * static const ocs::tom::FieldDescr *const task_descr =
 *    ocs::tom::descr_reduce(ocs::tom::JAT::descriptor.e, {JAT_task_number, JAT_hold});
 * @endcode
 *
 * @param type the static block of the object type
 * @param fields the field numbers to keep
 * @return the shared descriptor holding a reference for the caller, or nullptr
 *         if a field does not belong to the type, none is given, or memory is exhausted
 */
const ocs::tom::FieldDescr *ocs::tom::descr_reduce(const ocs::tom::FieldDescr *type,
                                                   const std::initializer_list<int> fields) {
   DENTER(TOM_LAYER);

   const uint32_t n = type != nullptr ? count_entries(type) : 0;
   std::vector<bool> keep(n, false);
   for (const int nm : fields) {
      const int pos = n > 0 ? nm - type[0].nm : -1;
      if (pos < 0 || static_cast<uint32_t>(pos) >= n || type[pos].nm != nm) {
         DRETURN(nullptr);
      }
      keep[pos] = true;
   }
   DRETURN(ocs::tom::descr_build(type, keep));
}

/**
 * @brief Take one more reference on a descriptor
 *
 * The caller must already hold a reference, or otherwise keep the descriptor
 * alive, for the duration of the call. Static descriptors are not counted.
 *
 * @param dp the entries of a descriptor, or nullptr
 * @return dp
 */
const ocs::tom::FieldDescr *ocs::tom::descr_ref(const ocs::tom::FieldDescr *dp) {
   if (ocs::tom::descr_is_counted(dp)) {
      header_of(dp)->refs.fetch_add(1, std::memory_order_relaxed);
   }
   return dp;
}

/**
 * @brief Give up one reference on a descriptor and clear the holder
 *
 * The release of the last reference removes the descriptor from the registry,
 * unless a lookup has already replaced it there, and frees it. Static
 * descriptors are not counted; releasing one only clears the holder.
 *
 * @param descr the holder of the reference, or of nullptr; nullptr afterwards
 */
void ocs::tom::release_descr(const ocs::tom::FieldDescr *&descr) noexcept {
   if (!ocs::tom::descr_is_counted(descr)) {
      descr = nullptr;
      return;
   }

   tom_descr_header *h = header_of(descr);
   descr = nullptr;
   if (h->refs.fetch_sub(1, std::memory_order_acq_rel) != 1) {
      return;
   }

   tom_descr_registry &reg = registry();
   {
      std::lock_guard<std::mutex> lock(reg.mtx);

      auto [first, last] = reg.map.equal_range(h->hash);
      for (auto it = first; it != last; ++it) {
         if (it->second == h) {
            reg.map.erase(it);
            break;
         }
      }
      if (reg.map.size() < reg.soft_cap) {
         reg.cap_reported = false;
      }
   }
   free_counted(h);
}

/**
 * @brief The reference count of a descriptor
 * @param dp the entries of a descriptor, or nullptr
 * @return the count of a counted descriptor, 0 for any other
 */
uint32_t ocs::tom::descr_refs(const ocs::tom::FieldDescr *dp) {
   if (!ocs::tom::descr_is_counted(dp)) {
      return 0;
   }
   return header_of(dp)->refs.load(std::memory_order_relaxed);
}

/**
 * @brief Number of values an element of a descriptor holds (CS-439, N-B-7)
 *
 * This is the size of `cont` and the number of values on the wire. For a
 * counted descriptor it comes from the header; any other is walked.
 *
 * @param dp the descriptor
 * @return the number of values, or -1 if dp is nullptr
 */
int lCountPresent(const ocs::tom::FieldDescr *dp) {
   if (dp == nullptr) {
      return -1;
   }
   if (ocs::tom::descr_is_counted(dp)) {
      return static_cast<int>(header_of(dp)->np);
   }
   return static_cast<int>(count_present(dp, count_entries(dp)));
}

/**
 * @brief Report a value access outside the slots of an element and abort (CS-439)
 *
 * Called by the debug check of ocs::tom::detail::value(): the position is absent in the
 * element's descriptor, lies outside it, or its slot lies outside the values.
 *
 * @param ep the element
 * @param pos the position that was accessed
 */
void ocs::tom::detail::bad_slot(const ocs::tom::ElementData *ep, const int pos) {
   const tom_descr_header *h = ocs::tom::descr_header_of(ep->descr);
   CRITICAL(MSG_TOM_BADSLOT_IIUU, pos, ep->descr[0].nm, h->n, h->np);
   abort();
}

/**
 * @brief Number of registered descriptors
 * @return the size of the registry, without private copies
 */
size_t ocs::tom::descr_registry_size() {
   tom_descr_registry &reg = registry();
   std::lock_guard<std::mutex> lock(reg.mtx);
   return reg.map.size();
}

#ifdef OCS_TOM_STATS
/**
 * @brief The largest number of descriptors the registry held at once
 * @return the peak size of the registry since the process started
 */
size_t ocs::tom::descr_registry_peak() {
   tom_descr_registry &reg = registry();
   std::lock_guard<std::mutex> lock(reg.mtx);
   return reg.peak;
}
#endif

/**
 * @brief The identity of the registry this code uses
 *
 * The address of the registry pointer, in the data of the object holding the
 * code. Two calls return the same value exactly when they use one registry.
 *
 * @return the identity
 */
const void *ocs::tom::descr_registry_id() {
   return &registry_slot();
}

/**
 * @brief Whether a loaded object uses the descriptor registry of this process (N-A-22)
 *
 * An object that links the list library statically carries its own copy of the registry.
 * Its code must still be bound to the copy of the process, which it is when
 * the list library exports its symbols and the loading executable is linked `-rdynamic`.
 * The check calls ocs_tom_descr_registry_seen() of the loaded object, whose
 * call to ocs::tom::descr_registry_id() resolves the way all of its calls into
 * the list core do, and compares the result with the registry of the caller.
 * Every loadable object links the probe with ocs_link_registry_probe() (cmake/OcsRegistryProbe.cmake),
 * since nothing else of it may pull the probe's translation unit out of the static library.
 *
 * @param handle the handle dlopen() returned for the object
 * @param[out] own receives the file name of the object holding the registry of the caller
 * @param[out] seen receives the file name of the object holding the registry the loaded object uses, or "none" if
 *             it has no list library
 * @return true if the loaded object uses the registry of the caller
 */
bool ocs::tom::descr_registry_shared(void *handle, std::string &own, std::string &seen) {
   using seen_func = const void *(*)();
   const void *mine = ocs::tom::descr_registry_id();
   own = object_of(mine);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
   const auto func = reinterpret_cast<seen_func>(dlsym(handle, "ocs_tom_descr_registry_seen"));
#pragma GCC diagnostic pop
   if (func == nullptr) {
      seen = "none";
      return false;
   }
   const void *theirs = func();
   seen = object_of(theirs);
   return theirs == mine;
}

/**
 * @brief Set the soft cap of the registry
 *
 * Meant for tests; the default is #TOM_DESCR_SOFT_CAP. Lowering the cap
 * does not remove registered descriptors.
 *
 * @param cap the new soft cap
 * @return the previous soft cap
 */
size_t ocs::tom::descr_set_soft_cap(const size_t cap) {
   tom_descr_registry &reg = registry();
   std::lock_guard<std::mutex> lock(reg.mtx);
   const size_t prev = reg.soft_cap;
   reg.soft_cap = cap;
   reg.cap_reported = false;
   return prev;
}
