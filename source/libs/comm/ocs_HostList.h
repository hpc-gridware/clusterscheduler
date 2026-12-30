#pragma once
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
 * @brief The host name cache of the commlib, on a std::list with a hash index (CS-3262)
 *
 * Lives beside the commlib rather than in lists/, because it works on #cl_com_host_spec_t.
 */

#include <atomic>
#include <cstddef>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <netinet/in.h>

#include "comm/cl_data_types.h"
#include "comm/ocs_HostAliasList.h"

/** @name How long a cached resolution is kept
 *
 * Three different ages because the three cases differ: a name that failed to
 * resolve is retried soonest, a successful entry is refreshed less often, and
 * an untouched entry is dropped last. The `MAX_` values bound what an
 * administrator may configure.
 * @{
 */
#define CL_HOST_LIST_DEFAULT_RERESOLVE_TIME  (1  * 60)      ///< Retry a name that did not resolve, after a minute
#define CL_HOST_LIST_DEFAULT_UPDATE_TIME     (2  * 60)      ///< Re-resolve a good entry after two minutes
#define CL_HOST_LIST_DEFAULT_LIFE_TIME      (10  * 60)      ///< Drop an entry nobody asked for after ten minutes

#define CL_HOST_LIST_MAX_RERESOLVE_TIME  (10 * 60)          ///< Upper bound for the retry interval
#define CL_HOST_LIST_MAX_UPDATE_TIME     (30 * 60)          ///< Upper bound for the refresh interval
#define CL_HOST_LIST_MAX_LIFE_TIME       (24 * 60 * 60)     ///< Upper bound for the entry lifetime
/** @} */

namespace ocs::comm {

   /** @brief Frees a cache entry with HostResolve::free_hostspec() */
   struct HostSpecDeleter {
      /**
       * @brief Free the entry and everything it holds
       * @param spec the entry, may be nullptr
       * @return nothing
       */
      void operator()(cl_com_host_spec_t *spec) const noexcept;
   };

   /** @brief An owned cache entry */
   using HostSpecPtr = std::unique_ptr<cl_com_host_spec_t, HostSpecDeleter>;

   /**
    * @brief A deep copy of a cache entry
    * @param spec the entry
    * @return the copy
    * @throw std::bad_alloc if memory runs out
    */
   HostSpecPtr copy_host_spec(const cl_com_host_spec_t &spec);

   /** @brief How the cache compares names and how long it keeps its entries */
   struct HostListConfig {
      cl_host_resolve_method_t resolve_method{CL_SHORT};   ///< Whether names are compared short or fully qualified
      std::string local_domain_name;                       ///< The domain for short comparison, empty for none
      std::string host_alias_file;                         ///< Path to the alias file, empty for none
      unsigned long entry_life_time{0};                    ///< How long an entry survives untouched
      unsigned long entry_update_time{0};                  ///< How long a resolution stays valid
      unsigned long entry_reresolve_time{0};               ///< How soon an unresolvable name is retried
      long last_refresh_time{0};                           ///< When the last sweep ran

      /**
       * @brief The local domain as the C functions take it
       * @return the domain, or nullptr for none; valid until the domain changes
       */
      [[nodiscard]] const char *domain() const {
         return local_domain_name.empty() ? nullptr : local_domain_name.c_str();
      }
   };

   /**
    * @brief The host name cache
    *
    * Replaces the host list on top of the raw list. The list owns its entries; a pointer to an entry stays valid
    * while the entry is in the list, which is why they are held in a std::list. Entries looked up by a name are
    * found through a hash index on that name; address entries (no unresolved name) are searched linearly.
    *
    * The commlib holds the lock over whole regions (look up, then copy the result out), so the lock is handed
    * out with lock() and the members that need it take the guard as a token. The alias table has a mutex of its
    * own (a leaf lock) and is reached without the list lock, as before; so is the flag that the alias file has
    * to be read again. The mutex is not recursive, as the raw list mutex was not.
    */
   class HostList {
   public:
      /** @brief A guard of the list mutex, the token the locked member functions require */
      using Lock = std::unique_lock<std::mutex>;
      /** @brief The entries, in the order they were added */
      using Entries = std::list<HostSpecPtr>;

   private:
      /** @brief Hash of a host name that looks a view up without making a std::string of it */
      struct NameHash {
         using is_transparent = void;   ///< allows find() with a std::string_view

         /**
          * @brief Hash a name
          * @param name the name
          * @return its hash
          */
         std::size_t operator()(const std::string_view name) const noexcept {
            return std::hash<std::string_view>{}(name);
         }
      };

#if defined(__cpp_lib_generic_unordered_lookup)
      /** @brief A name to look up: a view where the library looks up without a std::string (C++20) */
      using LookupName = std::string_view;
#else
      /** @brief A name to look up: a library without heterogeneous unordered lookup gets a std::string made */
      using LookupName = std::string;
#endif

      /** @brief The index of the entries by unresolved name */
      using NameIndex = std::unordered_map<std::string, Entries::iterator, NameHash, std::equal_to<>>;

      mutable std::mutex mutex_;                                       ///< guards everything below but aliases_
      HostListConfig config_;                                          ///< resolve method, domain, file, times
      Entries entries_;                                                ///< the cached hosts
      NameIndex by_name_;                                              ///< entries by unresolved name
      HostAliasList aliases_;                                          ///< the aliases, with their own mutex
      std::atomic<bool> alias_file_changed_{false};                    ///< the alias file has to be read again

      HostList() = default;

      /**
       * @brief Abort if a token does not hold the mutex of this list
       * @param lock the token
       * @return nothing
       */
      void check_held(const Lock &lock) const;

      /**
       * @brief Take an entry out of the list and the index
       * @param it the entry
       * @return the entry after it
       */
      Entries::iterator erase(Entries::iterator it);

   public:
      HostList(const HostList &) = delete;
      HostList &operator=(const HostList &) = delete;

      /**
       * @brief Create the cache
       *
       * A time of 0 takes the environment variable SGE_COMMLIB_HOST_LIST_* if set, else the default. A time above
       * its maximum gets the default. The life time must be longer than the update time, which must be longer
       * than the reresolve time.
       *
       * @param list receives the new list, nullptr on failure
       * @param method whether names are compared short or fully qualified
       * @param host_alias_file path to the alias file, may be nullptr
       * @param local_domain_name the domain for short comparison, may be nullptr
       * @param entry_life_time how long an entry survives untouched
       * @param entry_update_time how long a resolution stays valid
       * @param entry_reresolve_time how soon an unresolvable name is retried
       * @return #CL_RETVAL_OK, #CL_RETVAL_PARAMS if the times do not fit together
       */
      static int create(HostList **list, cl_host_resolve_method_t method, const char *host_alias_file,
                        const char *local_domain_name, unsigned long entry_life_time,
                        unsigned long entry_update_time, unsigned long entry_reresolve_time);

      /** @brief Free the list and its entries; nobody may use it any more */
      ~HostList() = default;

      /**
       * @brief Lock the list
       * @return the guard; unlock() or its end releases the list
       */
      [[nodiscard]] Lock lock() const;

      /**
       * @brief The configuration
       * @param lock the token of lock(); the reference may only be used while it holds the mutex
       * @return the configuration
       */
      [[nodiscard]] HostListConfig &config(const Lock &lock);

      /**
       * @brief The alias table; it has its own mutex and is used without the list lock
       * @return the table
       */
      [[nodiscard]] HostAliasList &aliases() {
         return aliases_;
      }

      /**
       * @brief Whether the alias file has to be read again
       * @return the flag
       */
      [[nodiscard]] bool alias_file_changed() const {
         return alias_file_changed_.load();
      }

      /**
       * @brief Mark the alias file as to be read again, or as read
       * @param changed the flag
       * @return nothing
       */
      void set_alias_file_changed(const bool changed) {
         alias_file_changed_.store(changed);
      }

      /**
       * @brief Find the entry looked up by a name
       * @param lock the token of lock()
       * @param unresolved_name the name as the caller gave it; an empty name finds nothing, since an entry
       *        looked up by address has none
       * @return the entry, valid while it is in the list, or nullptr
       */
      [[nodiscard]] cl_com_host_spec_t *find(const Lock &lock, std::string_view unresolved_name) const;

      /**
       * @brief Find the first entry holding an address
       * @param lock the token of lock()
       * @param addr the address
       * @return the entry, valid while it is in the list, or nullptr
       */
      [[nodiscard]] cl_com_host_spec_t *find_address(const Lock &lock, const in_addr &addr) const;

      /**
       * @brief Add an entry at the end; an entry with a name becomes the one find() returns for it
       * @param lock the token of lock()
       * @param spec the entry, not nullptr
       * @return the entry, valid while it is in the list
       * @throw std::bad_alloc if the list cannot grow
       */
      cl_com_host_spec_t *append(const Lock &lock, HostSpecPtr spec);

      /**
       * @brief Remove and free every entry a predicate selects
       * @param lock the token of lock()
       * @param select called for each entry, in order; must not call the list
       * @return the number of removed entries
       */
      std::size_t remove_if(const Lock &lock, const std::function<bool(const cl_com_host_spec_t &)> &select);

      /**
       * @brief The entries
       * @param lock the token of lock(); the reference is valid only while it holds the mutex
       * @return the entries, in the order they were added
       */
      [[nodiscard]] const Entries &entries(const Lock &lock) const;

      /**
       * @brief Deep copies of all entries, to be resolved without the lock and put back with merge_refreshed()
       * @param lock the token of lock()
       * @return the copies, in order
       * @throw std::bad_alloc if memory runs out
       */
      [[nodiscard]] std::vector<HostSpecPtr> copy_entries(const Lock &lock) const;

      /**
       * @brief Put the re-resolved copies back into the cache
       *
       * Each copy replaces the entry it was copied from: the entry with the same unresolved name, or for an address
       * entry one with the same address. Entries the cache got while the copies were resolved are kept, and so is
       * an original resolved later than its copy. A copy whose original left the cache in the meantime, or which
       * is older than its original, is not put back; it stays in @p copies (CS-3347).
       *
       * @param lock the token of lock()
       * @param copies the resolved copies; the ones moved into the cache are left as nullptr
       * @return nothing
       * @throw std::bad_alloc if memory runs out
       */
      void merge_refreshed(const Lock &lock, std::vector<HostSpecPtr> &copies);

      /**
       * @brief Number of entries
       * @param lock the token of lock()
       * @return the number of entries
       */
      [[nodiscard]] std::size_t size(const Lock &lock) const;
   };

} // namespace ocs::comm
