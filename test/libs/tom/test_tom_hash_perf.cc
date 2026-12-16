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
 * @brief Compares std::unordered_map with ankerl::unordered_dense, the table of the TOM hash indices
 *
 * The hash indices of the typed object model (tom/detail/ocs_Hash.cc) are built on ankerl::unordered_dense since
 * CS-3469; until then they used a chained table of libuti with one allocation per entry plus a copy of the key,
 * which was removed with CS-3491. This test measures the operations the indices use, with the key shapes and sizes
 * of a cluster, for two tables:
 *
 * - `std`: std::unordered_map (node based, one allocation per entry),
 * - `dense`: ankerl::unordered_dense::map 4.11.0 (open addressing, Robin Hood with backward shift deletion,
 *   values in one dense vector).
 *
 * Each table is measured with its own hash and, so that the table structure alone is compared, with the hash of
 * the other: `std` = std::hash, `wy` = ankerl's wyhash. A hash that does not declare itself avalanching (std) gets
 * ankerl's mixing step on top inside `dense`; without it the sequential job ids would all fall into one bucket
 * there.
 *
 * Non unique keys (fields hashed without #MT_UNIQUE, looked up with find_first/find_next) are modelled per table
 * the natural way: `std` as std::unordered_multimap, `dense` as a map from the key to a std::vector of elements.
 *
 * String keys reach the tables as in production: ocs_Hash.cc gets a `const char *` (hash_key()), so both tables
 * are handed a string_view built from the C string and pay its strlen().
 *
 * The non unique tables always start empty, where hash_build() would presize them.
 *
 * The non unique remove searches the elements of the key, O(elements per key); the data set `mhost1000` shows
 * what that costs. ocs_Hash.cc finds the chain node through a second table from the element in O(1) instead.
 *
 * `std` with the functors of this file does not cache the hash code in its nodes (libstdc++ treats a user hash as
 * fast); a default std::unordered_map<std::string> with std::hash<std::string> would cache it, 8 bytes per node more.
 *
 * Memory is counted by replacing the global operator new/delete: live allocations and their usable size
 * (malloc_usable_size(), so the size class of the allocator in use; 0 on a platform that has no such call)
 * after inserting all keys into an empty table. Rehash peaks and allocator slab overhead are not counted.
 *
 * Every sample runs its body until at least Config::min_sample_ns of measured time have passed (0.2 ms, with
 * `-full` 1 ms), so small tables are not measured at the resolution of the clock. Numbers are only comparable from
 * an optimised build; the header line says whether this one is (`optimized=1`).
 *
 * Output: one line per measurement, `PERF <table> <hash> <data> <n> <op> <median_ns> <min_ns>` (ns per operation)
 * and `MEM <table> <hash> <data> <n> <allocs_per_entry> <bytes_per_entry> <bytes_per_entry_presized>`. The test
 * fails (exit 1) only when a table returns a wrong result, never on a time.
 *
 * Usage: `test_tom_hash_perf [-full] [-reps <n>]`; the default run stays at 10k entries and finishes in seconds,
 * `-full` adds the sizes of a big cluster (100k jobs, 100k queue instances).
 */

#if defined(__linux__)
#include <malloc.h>
#elif defined(__FreeBSD__)
#include <malloc_np.h>
#elif defined(__APPLE__)
#include <malloc/malloc.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <functional>
#include <initializer_list>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include <ankerl/unordered_dense.h>

// ---------------------------------------------------------------------------------------------------------------
// allocation counting
// ---------------------------------------------------------------------------------------------------------------

namespace {
   /// Live allocations through operator new and the sum of their usable sizes; the test is single-threaded
   struct AllocCounter {
      std::int64_t count = 0; ///< allocations not freed yet
      std::int64_t bytes = 0; ///< usable bytes of these allocations
   };

   /// The counter of the whole process
   AllocCounter alloc_counter;

   /**
    * @brief The usable size of an allocation, which is what it costs in the allocator's size class
    * @param p the memory from malloc() or aligned_alloc()
    * @return the usable size, or 0 on a platform that cannot tell
    */
   std::int64_t usable_size(void *p) {
#if defined(__linux__) || defined(__FreeBSD__)
      return static_cast<std::int64_t>(malloc_usable_size(p));
#elif defined(__APPLE__)
      return static_cast<std::int64_t>(malloc_size(p));
#else
      return 0;
#endif
   }

   /**
    * @brief Allocate memory and count it
    * @param size requested size in bytes
    * @param align required alignment, 0 for the default of malloc()
    * @return the memory
    * @throw std::bad_alloc when there is none
    */
   void *counted_alloc(std::size_t size, const std::size_t align) {
      if (size == 0) {
         size = 1;
      }
      void *p = nullptr;
      if (align == 0) {
         p = malloc(size);
      } else if (posix_memalign(&p, std::max(align, sizeof(void *)), size) != 0) {
         // posix_memalign instead of aligned_alloc: glibc 2.12 (xlx-amd64) has no aligned_alloc
         p = nullptr;
      }
      if (p == nullptr) {
         throw std::bad_alloc();
      }
      alloc_counter.count++;
      alloc_counter.bytes += usable_size(p);
      return p;
   }

   /**
    * @brief Free memory from counted_alloc() and uncount it
    * @param p the memory, or nullptr
    */
   void counted_free(void *p) noexcept {
      if (p != nullptr) {
         alloc_counter.count--;
         alloc_counter.bytes -= usable_size(p);
         free(p);
      }
   }
} // namespace

/**
 * @brief Counting replacement of the global operator new
 * @param size requested size
 * @return the memory
 */
void *operator new(const std::size_t size) {
   return counted_alloc(size, 0);
}

/**
 * @brief Counting replacement of the global operator new[]
 * @param size requested size
 * @return the memory
 */
void *operator new[](const std::size_t size) {
   return counted_alloc(size, 0);
}

/**
 * @brief Counting replacement of the global aligned operator new
 * @param size requested size
 * @param align required alignment
 * @return the memory
 */
void *operator new(const std::size_t size, const std::align_val_t align) {
   return counted_alloc(size, static_cast<std::size_t>(align));
}

/**
 * @brief Counting replacement of the global aligned operator new[]
 * @param size requested size
 * @param align required alignment
 * @return the memory
 */
void *operator new[](const std::size_t size, const std::align_val_t align) {
   return counted_alloc(size, static_cast<std::size_t>(align));
}

/**
 * @brief Counting replacement of the global nothrow operator new
 * @param size requested size
 * @param tag selects the nothrow form
 * @return the memory, or nullptr
 */
void *operator new(const std::size_t size, [[maybe_unused]] const std::nothrow_t &tag) noexcept {
   try {
      return counted_alloc(size, 0);
   } catch (...) {
      return nullptr;
   }
}

/**
 * @brief Counting replacement of the global nothrow operator new[]
 * @param size requested size
 * @param tag selects the nothrow form
 * @return the memory, or nullptr
 */
void *operator new[](const std::size_t size, [[maybe_unused]] const std::nothrow_t &tag) noexcept {
   try {
      return counted_alloc(size, 0);
   } catch (...) {
      return nullptr;
   }
}

/**
 * @brief Counting replacement of the global operator delete
 * @param p the memory
 */
void operator delete(void *p) noexcept {
   counted_free(p);
}

/**
 * @brief Counting replacement of the global operator delete[]
 * @param p the memory
 */
void operator delete[](void *p) noexcept {
   counted_free(p);
}

/**
 * @brief Counting replacement of the global sized operator delete
 * @param p the memory
 * @param size the requested size, not needed
 */
void operator delete(void *p, [[maybe_unused]] std::size_t size) noexcept {
   counted_free(p);
}

/**
 * @brief Counting replacement of the global sized operator delete[]
 * @param p the memory
 * @param size the requested size, not needed
 */
void operator delete[](void *p, [[maybe_unused]] std::size_t size) noexcept {
   counted_free(p);
}

/**
 * @brief Counting replacement of the global aligned operator delete
 * @param p the memory
 * @param align the alignment, not needed
 */
void operator delete(void *p, [[maybe_unused]] std::align_val_t align) noexcept {
   counted_free(p);
}

/**
 * @brief Counting replacement of the global aligned operator delete[]
 * @param p the memory
 * @param align the alignment, not needed
 */
void operator delete[](void *p, [[maybe_unused]] std::align_val_t align) noexcept {
   counted_free(p);
}

/**
 * @brief Counting replacement of the global sized aligned operator delete
 * @param p the memory
 * @param size the requested size, not needed
 * @param align the alignment, not needed
 */
void operator delete(void *p, [[maybe_unused]] std::size_t size,
                     [[maybe_unused]] std::align_val_t align) noexcept {
   counted_free(p);
}

/**
 * @brief Counting replacement of the global sized aligned operator delete[]
 * @param p the memory
 * @param size the requested size, not needed
 * @param align the alignment, not needed
 */
void operator delete[](void *p, [[maybe_unused]] std::size_t size,
                       [[maybe_unused]] std::align_val_t align) noexcept {
   counted_free(p);
}

namespace {
   // ------------------------------------------------------------------------------------------------------------
   // hash functions
   // ------------------------------------------------------------------------------------------------------------

   /**
    * @brief The view a lookup passes for a key: a string_view for a string, the value for an integer
    *
    * Built from the C string, as ocs_Hash.cc has only a `const char *`: the strlen() is paid here as it is by the
    * key tables of ocs_Hash.cc.
    *
    * @param key the stored key
    * @return the view, NUL-terminated
    */
   std::string_view key_view(const std::string &key) {
      return {key.c_str()};
   }

   /**
    * @brief The view a lookup passes for a key: a string_view for a string, the value for an integer
    * @param key the stored key
    * @return the key itself
    */
   std::uint32_t key_view(const std::uint32_t key) {
      return key;
   }

   /// std::hash, transparent for strings
   struct StdHash {
      using is_transparent = void; ///< lookups with a string_view, no temporary std::string

      /**
       * @brief std::hash of a string key
       * @param key the key
       * @return the hash
       */
      std::size_t operator()(const std::string_view key) const noexcept {
         return std::hash<std::string_view>{}(key);
      }

      /**
       * @brief std::hash of an integer key (the identity in libstdc++)
       * @param key the key
       * @return the hash
       */
      std::size_t operator()(const std::uint32_t key) const noexcept {
         return std::hash<std::uint32_t>{}(key);
      }
   };

   /// ankerl::unordered_dense::hash (wyhash), which ankerl knows to be avalanching
   struct WyHash {
      using is_transparent = void; ///< lookups with a string_view, no temporary std::string
      using is_avalanching = void; ///< ankerl adds no mixing step of its own

      /**
       * @brief wyhash of a string key
       * @param key the key
       * @return the hash
       */
      std::size_t operator()(const std::string_view key) const noexcept {
         return ankerl::unordered_dense::hash<std::string_view>{}(key);
      }

      /**
       * @brief wyhash mix of an integer key
       * @param key the key
       * @return the hash
       */
      std::size_t operator()(const std::uint32_t key) const noexcept {
         return ankerl::unordered_dense::hash<std::uint32_t>{}(key);
      }
   };

   /// What a pass over all entries returns, so that the pass cannot be optimised away and can be checked
   struct IterResult {
      std::size_t count = 0; ///< entries seen
      std::uintptr_t sum = 0; ///< sum of the stored pointers
   };

   /**
    * @brief A node based or open addressing map from the standard interface (std::unordered_map, ankerl)
    * @tparam Map the map type, mapping K to const void *
    * @tparam K key type
    */
   template <typename Map, typename K>
   class StdLikeMap {
      Map map_; ///< the table

   public:
      /**
       * @brief Create the table
       * @param reserve number of entries known in advance, 0 for none
       */
      explicit StdLikeMap(const std::size_t reserve) {
         if (reserve != 0) {
            map_.reserve(reserve);
         }
      }

      /**
       * @brief Store an entry
       * @param key the key, copied into the table
       * @param value the value
       */
      void insert(const K &key, const void *value) {
         map_.emplace(K(key_view(key)), value);
      }

      /**
       * @brief Store an entry whose key must be new, in one probe
       * @param key the key
       * @param value the value
       * @return true when stored, false when the key was there already
       */
      bool insert_unique(const K &key, const void *value) {
         return map_.try_emplace(K(key_view(key)), value).second;
      }

      /**
       * @brief Look a key up, with a string_view for a string key (no temporary)
       * @param key the key
       * @return the value, or nullptr
       */
      [[nodiscard]] const void *find(const K &key) const {
         const auto it = map_.find(key_view(key));
         return it != map_.end() ? it->second : nullptr;
      }

      /**
       * @brief Remove an entry
       * @param key the key
       */
      void erase(const K &key) {
         if (const auto it = map_.find(key_view(key)); it != map_.end()) {
            map_.erase(it);
         }
      }

      /**
       * @brief Number of entries
       * @return the number
       */
      [[nodiscard]] std::size_t size() const {
         return map_.size();
      }

      /**
       * @brief Visit all entries
       * @return count and pointer sum
       */
      [[nodiscard]] IterResult iterate() const {
         IterResult result;
         for (const auto &[key, value] : map_) {
            result.count++;
            result.sum += reinterpret_cast<std::uintptr_t>(value);
         }
         return result;
      }
   };

   /// std::unordered_map with hash H
   template <typename K, typename H>
   using StdMap = StdLikeMap<std::unordered_map<K, const void *, H, std::equal_to<>>, K>;

   /// ankerl::unordered_dense::map with hash H
   template <typename K, typename H>
   using DenseMap = StdLikeMap<ankerl::unordered_dense::map<K, const void *, H, std::equal_to<>>, K>;

   // ------------------------------------------------------------------------------------------------------------
   // non unique tables
   // ------------------------------------------------------------------------------------------------------------

   /**
    * @brief Non unique keys in std::unordered_multimap
    * @tparam K key type
    * @tparam H hash
    */
   template <typename K, typename H>
   class StdMulti {
      std::unordered_multimap<K, const void *, H, std::equal_to<>> map_; ///< the table

   public:
      /**
       * @brief Add an element under a key
       * @param key the key
       * @param ep the element
       */
      void insert(const K &key, const void *ep) {
         map_.emplace(K(key_view(key)), ep);
      }

      /**
       * @brief Visit all elements of a key
       * @param key the key
       * @return count and pointer sum of the elements
       */
      [[nodiscard]] IterResult visit(const K &key) const {
         IterResult result;
         auto [it, end] = map_.equal_range(key_view(key));
         for (; it != end; ++it) {
            result.count++;
            result.sum += reinterpret_cast<std::uintptr_t>(it->second);
         }
         return result;
      }

      /**
       * @brief Remove one element: walks the elements of its key until it is found
       * @param key the element's key
       * @param ep the element
       */
      void remove(const K &key, const void *ep) {
         auto [it, end] = map_.equal_range(key_view(key));
         for (; it != end; ++it) {
            if (it->second == ep) {
               map_.erase(it);
               return;
            }
         }
      }

      /**
       * @brief Number of elements
       * @return the number
       */
      [[nodiscard]] std::size_t size() const {
         return map_.size();
      }

      /**
       * @brief Visit all elements
       * @return count and pointer sum
       */
      [[nodiscard]] IterResult iterate() const {
         IterResult result;
         for (const auto &[key, value] : map_) {
            result.count++;
            result.sum += reinterpret_cast<std::uintptr_t>(value);
         }
         return result;
      }
   };

   /**
    * @brief Non unique keys in ankerl::unordered_dense::map, one std::vector of elements per key
    * @tparam K key type
    * @tparam H hash
    */
   template <typename K, typename H>
   class DenseMulti {
      ankerl::unordered_dense::map<K, std::vector<const void *>, H, std::equal_to<>> map_; ///< key to elements
      std::size_t count_ = 0;                                                             ///< number of elements

   public:
      /**
       * @brief Add an element under a key
       * @param key the key
       * @param ep the element
       */
      void insert(const K &key, const void *ep) {
         map_.try_emplace(key_view(key)).first->second.push_back(ep);
         count_++;
      }

      /**
       * @brief Visit all elements of a key
       * @param key the key
       * @return count and pointer sum of the elements
       */
      [[nodiscard]] IterResult visit(const K &key) const {
         IterResult result;
         if (const auto it = map_.find(key_view(key)); it != map_.end()) {
            for (const void *ep : it->second) {
               result.count++;
               result.sum += reinterpret_cast<std::uintptr_t>(ep);
            }
         }
         return result;
      }

      /**
       * @brief Remove one element: searches the vector of its key, moves the last element into the gap
       * @param key the element's key
       * @param ep the element
       */
      void remove(const K &key, const void *ep) {
         const auto it = map_.find(key_view(key));
         if (it == map_.end()) {
            return;
         }
         auto &elems = it->second;
         if (const auto pos = std::find(elems.begin(), elems.end(), ep); pos != elems.end()) {
            *pos = elems.back();
            elems.pop_back();
            count_--;
         }
         if (elems.empty()) {
            map_.erase(it);
         }
      }

      /**
       * @brief Number of elements
       * @return the number
       */
      [[nodiscard]] std::size_t size() const {
         return count_;
      }

      /**
       * @brief Visit all elements
       * @return count and pointer sum
       */
      [[nodiscard]] IterResult iterate() const {
         IterResult result;
         for (const auto &[key, elems] : map_) {
            for (const void *ep : elems) {
               result.count++;
               result.sum += reinterpret_cast<std::uintptr_t>(ep);
            }
         }
         return result;
      }
   };

   // ------------------------------------------------------------------------------------------------------------
   // data sets
   // ------------------------------------------------------------------------------------------------------------

   /// Stands for a list element: the tables store its address
   struct FakeElement {
      std::array<std::byte, 256> payload; ///< an arbitrary size of the order of a small list element
   };

   /// Keys and elements for the unique case
   template <typename K>
   struct UniqueData {
      std::string name;                ///< name in the output
      std::vector<K> keys;             ///< the stored keys
      std::vector<K> miss_keys;        ///< keys that are not stored, as many as keys
      std::vector<std::size_t> order;  ///< random permutation of the indices, for lookups and deletes
      std::vector<FakeElement> pool;   ///< the elements
      std::vector<const void *> values; ///< values[i] is the element of keys[i]
   };

   /// Keys and elements for the non unique case
   struct MultiData {
      std::string name;                     ///< name in the output
      std::vector<std::string> keys;        ///< the distinct keys
      std::vector<std::size_t> entry_key;   ///< index into keys for each element
      std::vector<std::size_t> entry_order; ///< random permutation of the elements, for removal
      std::vector<std::size_t> key_order;   ///< random permutation of the keys, for lookups
      std::vector<FakeElement> pool;        ///< the elements
      std::vector<const void *> values;     ///< values[i] is element i
   };

   /// The fixed seed of all data sets; the run is deterministic
   constexpr std::uint64_t seed = 20261211;

   /**
    * @brief A random permutation of 0 .. n-1
    * @param n number of indices
    * @param rng the generator
    * @return the permutation
    */
   std::vector<std::size_t> permutation(const std::size_t n, std::mt19937_64 &rng) {
      std::vector<std::size_t> order(n);
      for (std::size_t i = 0; i < n; i++) {
         order[i] = i;
      }
      std::shuffle(order.begin(), order.end(), rng);
      return order;
   }

   /**
    * @brief Fill pool, values and order of a unique data set
    * @tparam K key type
    * @param data the data set, with keys set
    * @param rng the generator
    */
   template <typename K>
   void finish_unique(UniqueData<K> &data, std::mt19937_64 &rng) {
      const std::size_t n = data.keys.size();
      data.pool.resize(n);
      data.values.resize(n);
      for (std::size_t i = 0; i < n; i++) {
         data.values[i] = &data.pool[i];
      }
      data.order = permutation(n, rng);
   }

   /**
    * @brief String keys: queue instance names (`all.q@host-00042.lab`, 20 characters, beyond the short string
    *        buffer of std::string) or host names (`host-00042.lab`, 14 characters, inside it)
    * @param n number of keys
    * @param hosts true for host names, false for queue instance names
    * @return the data set
    */
   UniqueData<std::string> make_string_data(const std::size_t n, const bool hosts) {
      std::mt19937_64 rng(seed + n + (hosts ? 1 : 0));
      UniqueData<std::string> data;
      data.name = hosts ? "host" : "qinst";
      for (std::size_t i = 0; i < n; i++) {
         if (hosts) {
            data.keys.push_back(std::format("host-{:05}.lab", i));
            data.miss_keys.push_back(std::format("node-{:05}.lab", i));
         } else {
            data.keys.push_back(std::format("all.q@host-{:05}.lab", i));
            data.miss_keys.push_back(std::format("test.q@host-{:05}.lab", i));
         }
      }
      finish_unique(data, rng);
      return data;
   }

   /**
    * @brief Integer keys: job ids, ascending from 1000000 with gaps of 1 to 3 (deleted and finished jobs);
    *        the missing keys are the ids after the last one
    * @param n number of keys
    * @return the data set
    */
   UniqueData<std::uint32_t> make_jobid_data(const std::size_t n) {
      std::mt19937_64 rng(seed + n + 2);
      std::uniform_int_distribution<std::uint32_t> gap(1, 3);
      UniqueData<std::uint32_t> data;
      data.name = "jobid";
      std::uint32_t id = 1000000;
      for (std::size_t i = 0; i < n; i++) {
         id += gap(rng);
         data.keys.push_back(id);
      }
      for (std::size_t i = 0; i < n; i++) {
         data.miss_keys.push_back(id + 1 + static_cast<std::uint32_t>(i));
      }
      finish_unique(data, rng);
      return data;
   }

   /**
    * @brief Non unique string keys: n elements (queue instances) under n / per_key host names
    * @param n number of elements
    * @param per_key elements per key
    * @return the data set
    */
   MultiData make_multi_data(const std::size_t n, const std::size_t per_key) {
      std::mt19937_64 rng(seed + n + per_key);
      MultiData data;
      data.name = std::format("mhost{}", per_key);
      const std::size_t nkeys = n / per_key;
      for (std::size_t k = 0; k < nkeys; k++) {
         data.keys.push_back(std::format("host-{:05}.lab", k));
      }
      data.pool.resize(n);
      for (std::size_t i = 0; i < n; i++) {
         data.entry_key.push_back(i % nkeys);
         data.values.push_back(&data.pool[i]);
      }
      data.entry_order = permutation(n, rng);
      data.key_order = permutation(nkeys, rng);
      return data;
   }

   // ------------------------------------------------------------------------------------------------------------
   // measuring
   // ------------------------------------------------------------------------------------------------------------

   /// Run parameters
   struct Config {
      bool full = false;          ///< the big sizes
      double min_sample_ns = 2e5; ///< measured time a sample collects at least; 1 ms with -full
      int reps = 5;               ///< measured repetitions
      int warmup = 1;             ///< repetitions before, not measured
   };

   /// Number of wrong results; non-zero fails the test
   int failures = 0;

   /// Keeps the results of the measured loops alive
   volatile std::uintptr_t sink = 0;

   /// The clock of all measurements
   using Clock = std::chrono::steady_clock;

   /**
    * @brief Nanoseconds between two time points
    * @param from start
    * @param to end
    * @return the difference in ns
    */
   double ns_between(const Clock::time_point from, const Clock::time_point to) {
      return std::chrono::duration<double, std::nano>(to - from).count();
   }

   /**
    * @brief Record a wrong result
    * @param ok the condition that must hold
    * @param what the measurement, for the message
    */
   void expect(const bool ok, const std::string &what) {
      if (!ok) {
         failures++;
         std::printf("FAILED %s\n", what.c_str());
      }
   }

   /**
    * @brief One sample: the body as often as it takes to collect Config::min_sample_ns of measured time
    * @tparam Body callable returning the measured nanoseconds of one pass
    * @param cfg run parameters
    * @param ops operations per pass
    * @param body the pass
    * @return ns per operation
    */
   template <typename Body>
   double sample(const Config &cfg, const std::size_t ops, Body &body) {
      double ns = 0;
      std::size_t passes = 0;
      // at most 1000000 passes, so that a pass the clock cannot resolve does not loop forever
      do {
         ns += body();
         passes++;
      } while (ns < cfg.min_sample_ns && passes < 1000000);
      return ns / static_cast<double>(passes * ops);
   }

   /**
    * @brief Take warm-up plus reps samples of a timed body and print median and minimum per operation
    * @tparam Body callable returning the measured nanoseconds of one pass
    * @param cfg run parameters
    * @param label `<table> <hash> <data> <n>` of the output line
    * @param op the operation, for the output line
    * @param ops operations per pass
    * @param body the pass
    */
   template <typename Body>
   void measure(const Config &cfg, const std::string &label, const char *op, const std::size_t ops, Body &&body) {
      for (int i = 0; i < cfg.warmup; i++) {
         static_cast<void>(sample(cfg, ops, body));
      }
      std::vector<double> samples;
      for (int i = 0; i < cfg.reps; i++) {
         samples.push_back(sample(cfg, ops, body));
      }
      std::sort(samples.begin(), samples.end());
      const std::size_t mid = samples.size() / 2;
      const double median = samples.size() % 2 == 1 ? samples[mid] : (samples[mid - 1] + samples[mid]) / 2;
      std::printf("PERF %s %-10s %10.1f %10.1f\n", label.c_str(), op, median, samples.front());
   }

   /**
    * @brief The output label of one measurement series
    * @param table table name
    * @param hash hash name
    * @param data data set name
    * @param n number of entries
    * @return the label with fixed column widths
    */
   std::string make_label(const char *table, const char *hash, const std::string &data, const std::size_t n) {
      return std::format("{:<5} {:<4} {:<9} {:>7}", table, hash, data, n);
   }

   /**
    * @brief Holds a table made by a factory on the heap, so that its destruction can be timed
    * @tparam Make the factory type
    */
   template <typename Make>
   struct Holder {
      std::invoke_result_t<Make &, std::size_t> table; ///< the table, constructed in place from the prvalue

      /**
       * @brief Create the table in place
       * @param make the factory
       * @param reserve the reserve count passed to it
       */
      Holder(Make &make, const std::size_t reserve) : table(make(reserve)) {
      }
   };

   /**
    * @brief Live allocations and bytes a table holds after inserting all keys
    * @tparam K key type
    * @tparam Make callable creating the table from a reserve count
    * @param data the data set
    * @param make the factory
    * @param reserve the reserve count passed to make
    * @return the counter difference
    */
   template <typename K, typename Make>
   AllocCounter memory_of(const UniqueData<K> &data, Make &&make, const std::size_t reserve) {
      const AllocCounter before = alloc_counter;
      AllocCounter after;
      {
         auto table = make(reserve);
         for (std::size_t i = 0; i < data.keys.size(); i++) {
            table.insert(data.keys[i], data.values[i]);
         }
         after = alloc_counter;
      }
      return {after.count - before.count, after.bytes - before.bytes};
   }

   /**
    * @brief All measurements of one unique table on one data set
    * @tparam K key type
    * @tparam Make callable creating the table from a reserve count (0 = none)
    * @param cfg run parameters
    * @param table table name
    * @param hash hash name
    * @param data the data set
    * @param make the factory
    */
   template <typename K, typename Make>
   void bench_unique(const Config &cfg, const char *table, const char *hash, const UniqueData<K> &data, Make &&make) {
      const std::size_t n = data.keys.size();
      const std::string label = make_label(table, hash, data.name, n);

      // insert into an empty table, which grows (appending to a hashed list), and into a presized one (hash_build())
      for (const std::size_t reserve : {std::size_t{0}, n}) {
         measure(cfg, label, reserve == 0 ? "insert" : "insert_rsv", n, [&] {
            auto t = make(reserve);
            const auto t0 = Clock::now();
            for (std::size_t i = 0; i < n; i++) {
               t.insert(data.keys[i], data.values[i]);
            }
            const auto t1 = Clock::now();
            expect(t.size() == n, label + " insert size");
            return ns_between(t0, t1);
         });
      }

      // insert with the check for a repeated key of a unique field (hash_build(), hash_insert_changed())
      measure(cfg, label, "insert_chk", n, [&] {
         auto t = make(0);
         std::size_t stored = 0;
         const auto t0 = Clock::now();
         for (std::size_t i = 0; i < n; i++) {
            stored += t.insert_unique(data.keys[i], data.values[i]) ? 1 : 0;
         }
         const auto t1 = Clock::now();
         expect(stored == n && t.size() == n, label + " insert_chk");
         return ns_between(t0, t1);
      });

      auto t = make(0);
      for (std::size_t i = 0; i < n; i++) {
         t.insert(data.keys[i], data.values[i]);
      }

      measure(cfg, label, "find_hit", n, [&] {
         std::size_t found = 0;
         std::uintptr_t sum = 0;
         const auto t0 = Clock::now();
         for (const std::size_t i : data.order) {
            const void *v = t.find(data.keys[i]);
            found += v == data.values[i] ? 1 : 0;
            sum += reinterpret_cast<std::uintptr_t>(v);
         }
         const auto t1 = Clock::now();
         sink = sink + sum;
         expect(found == n, label + " find_hit");
         return ns_between(t0, t1);
      });

      measure(cfg, label, "find_miss", n, [&] {
         std::size_t found = 0;
         const auto t0 = Clock::now();
         for (const std::size_t i : data.order) {
            found += t.find(data.miss_keys[i]) != nullptr ? 1 : 0;
         }
         const auto t1 = Clock::now();
         sink = sink + found;
         expect(found == 0, label + " find_miss");
         return ns_between(t0, t1);
      });

      measure(cfg, label, "iterate", n, [&] {
         const auto t0 = Clock::now();
         const IterResult r = t.iterate();
         const auto t1 = Clock::now();
         sink = sink + r.sum;
         expect(r.count == n, label + " iterate");
         return ns_between(t0, t1);
      });

      measure(cfg, label, "erase", n, [&] {
         auto e = make(0);
         for (std::size_t i = 0; i < n; i++) {
            e.insert(data.keys[i], data.values[i]);
         }
         const auto t0 = Clock::now();
         for (const std::size_t i : data.order) {
            e.erase(data.keys[i]);
         }
         const auto t1 = Clock::now();
         expect(e.size() == 0, label + " erase");
         return ns_between(t0, t1);
      });

      // freeing a filled table: TOM frees tables with their lists, and drops them on a changed unique key; the table
      // is presized like one from hash_build()
      measure(cfg, label, "destroy", n, [&] {
         auto holder = std::make_unique<Holder<Make>>(make, n);
         for (std::size_t i = 0; i < n; i++) {
            holder->table.insert(data.keys[i], data.values[i]);
         }
         const auto t0 = Clock::now();
         holder.reset();
         const auto t1 = Clock::now();
         return ns_between(t0, t1);
      });

      const AllocCounter grown = memory_of(data, make, 0);
      const AllocCounter presized = memory_of(data, make, n);
      std::printf("MEM  %s %8.2f %8.1f %8.1f\n", label.c_str(), static_cast<double>(grown.count) / n,
                  static_cast<double>(grown.bytes) / n, static_cast<double>(presized.bytes) / n);
   }

   /**
    * @brief All measurements of one non unique table on one data set
    * @tparam Make callable creating an empty table
    * @param cfg run parameters
    * @param table table name
    * @param hash hash name
    * @param data the data set
    * @param make the factory
    */
   template <typename Make>
   void bench_multi(const Config &cfg, const char *table, const char *hash, const MultiData &data, Make &&make) {
      const std::size_t n = data.values.size();
      const std::size_t nkeys = data.keys.size();
      const std::string label = make_label(table, hash, data.name, n);

      measure(cfg, label, "insert", n, [&] {
         auto t = make();
         const auto t0 = Clock::now();
         for (std::size_t i = 0; i < n; i++) {
            t.insert(data.keys[data.entry_key[i]], data.values[i]);
         }
         const auto t1 = Clock::now();
         expect(t.size() == n, label + " insert size");
         return ns_between(t0, t1);
      });

      const AllocCounter before = alloc_counter;
      auto t = make();
      for (std::size_t i = 0; i < n; i++) {
         t.insert(data.keys[data.entry_key[i]], data.values[i]);
      }
      const AllocCounter after = alloc_counter;

      // one operation = one key looked up and all its elements visited (find_first, then find_next to the end)
      measure(cfg, label, "find_all", nkeys, [&] {
         IterResult total;
         const auto t0 = Clock::now();
         for (const std::size_t k : data.key_order) {
            const IterResult r = t.visit(data.keys[k]);
            total.count += r.count;
            total.sum += r.sum;
         }
         const auto t1 = Clock::now();
         sink = sink + total.sum;
         expect(total.count == n, label + " find_all");
         return ns_between(t0, t1);
      });

      measure(cfg, label, "iterate", n, [&] {
         const auto t0 = Clock::now();
         const IterResult r = t.iterate();
         const auto t1 = Clock::now();
         sink = sink + r.sum;
         expect(r.count == n, label + " iterate");
         return ns_between(t0, t1);
      });

      // one operation = one element removed from its key (hash_remove() of a non unique field)
      measure(cfg, label, "remove", n, [&] {
         auto e = make();
         for (std::size_t i = 0; i < n; i++) {
            e.insert(data.keys[data.entry_key[i]], data.values[i]);
         }
         const auto t0 = Clock::now();
         for (const std::size_t i : data.entry_order) {
            e.remove(data.keys[data.entry_key[i]], data.values[i]);
         }
         const auto t1 = Clock::now();
         expect(e.size() == 0, label + " remove");
         return ns_between(t0, t1);
      });

      std::printf("MEM  %s %8.2f %8.1f %8s\n", label.c_str(), static_cast<double>(after.count - before.count) / n,
                  static_cast<double>(after.bytes - before.bytes) / n, "-");
   }

   /**
    * @brief Every table and hash combination on one unique data set
    * @tparam K key type
    * @param cfg run parameters
    * @param data the data set
    */
   template <typename K>
   void run_unique(const Config &cfg, const UniqueData<K> &data) {
      bench_unique(cfg, "std", "std", data, [](const std::size_t r) { return StdMap<K, StdHash>(r); });
      bench_unique(cfg, "std", "wy", data, [](const std::size_t r) { return StdMap<K, WyHash>(r); });
      bench_unique(cfg, "dense", "wy", data, [](const std::size_t r) { return DenseMap<K, WyHash>(r); });
   }

   /**
    * @brief Every table and hash combination on one non unique data set
    * @param cfg run parameters
    * @param data the data set
    */
   void run_multi(const Config &cfg, const MultiData &data) {
      bench_multi(cfg, "std", "std", data, [] { return StdMulti<std::string, StdHash>(); });
      bench_multi(cfg, "std", "wy", data, [] { return StdMulti<std::string, WyHash>(); });
      bench_multi(cfg, "dense", "wy", data, [] { return DenseMulti<std::string, WyHash>(); });
   }

   /**
    * @brief Print the usage
    * @param prog the program name
    */
   void usage(const char *prog) {
      std::printf("usage: %s [-full] [-reps <n>]\n", prog);
      std::printf("  -full      also the sizes of a big cluster (100k jobs and queue instances)\n");
      std::printf("  -reps <n>  measured repetitions per measurement (default 5, with -full 15)\n");
   }
} // namespace

/**
 * @brief Run the comparison
 * @param argc number of arguments
 * @param argv `-full`, `-reps <n>`
 * @return 0 when every table returned correct results, 1 on a wrong result, 2 on a usage error
 */
int main(const int argc, char *argv[]) {
   Config cfg;
   int reps = 0;
   for (int i = 1; i < argc; i++) {
      if (std::strcmp(argv[i], "-full") == 0) {
         cfg.full = true;
      } else if (std::strcmp(argv[i], "-reps") == 0 && i + 1 < argc) {
         const char *arg = argv[++i];
         const char *end = arg + std::strlen(arg);
         if (const auto [ptr, ec] = std::from_chars(arg, end, reps); ec != std::errc() || ptr != end || reps <= 0) {
            usage(argv[0]);
            return 2;
         }
      } else {
         usage(argv[0]);
         return 2;
      }
   }
   cfg.reps = reps > 0 ? reps : cfg.full ? 15 : 5;
   cfg.min_sample_ns = cfg.full ? 1e6 : 2e5;

#if defined(__OPTIMIZE__)
   constexpr int optimized = 1;
#else
   constexpr int optimized = 0;
#endif
   std::printf("# test_tom_hash_perf: mode=%s reps=%d warmup=%d seed=%llu optimized=%d "
               "ankerl::unordered_dense=%d.%d.%d\n",
               cfg.full ? "full" : "default", cfg.reps, cfg.warmup, static_cast<unsigned long long>(seed), optimized,
               ANKERL_UNORDERED_DENSE_VERSION_MAJOR, ANKERL_UNORDERED_DENSE_VERSION_MINOR,
               ANKERL_UNORDERED_DENSE_VERSION_PATCH);
   if (optimized == 0) {
      std::printf("# not optimised: the times are not valid for a comparison of the tables\n");
   }
   std::printf("# PERF table hash data n op median_ns min_ns (ns per operation)\n");
   std::printf("# MEM  table hash data n allocs_per_entry bytes_per_entry bytes_per_entry_presized "
               "(live after inserting into an empty table)\n");

   const std::vector<std::size_t> job_sizes = cfg.full ? std::vector<std::size_t>{1000, 10000, 100000}
                                                       : std::vector<std::size_t>{1000, 10000};
   for (const std::size_t n : job_sizes) {
      run_unique(cfg, make_string_data(n, false));
   }
   run_unique(cfg, make_string_data(10000, true));
   for (const std::size_t n : job_sizes) {
      run_unique(cfg, make_jobid_data(n));
   }
   run_multi(cfg, make_multi_data(cfg.full ? 100000 : 10000, 10));
   if (cfg.full) {
      run_multi(cfg, make_multi_data(100000, 1000));
   }

   std::printf("# sink %llu\n", static_cast<unsigned long long>(sink));
   if (failures != 0) {
      std::printf("test_tom_hash_perf: %d wrong results\n", failures);
      return 1;
   }
   std::printf("test_tom_hash_perf: ok\n");
   return 0;
}
