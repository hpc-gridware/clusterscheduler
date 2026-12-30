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
 * @brief The known endpoints of the commlib, on a std::list with a hash index (CS-3262)
 *
 * Unlike the list classes in lists/ it lives beside the commlib, because it works on #cl_com_endpoint_t and
 * compares host names with HostResolve::compare().
 */

#include <cstddef>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <version>

#include <netinet/in.h>

#include "comm/ocs_Endpoint.h"
#include "comm/ocs_XmlTypes.h"

#define CL_ENDPOINT_LIST_DEFAULT_LIFE_TIME     (60 * 60 * 24)  ///< Forget an endpoint after a day of silence
#define CL_ENDPOINT_LIST_DEFAULT_REFRESH_TIME  (10)           ///< Seconds between two sweeps for expired entries

namespace ocs::comm {

   /** @brief What the commlib knows about one endpoint; the list hands out copies of it */
   struct EndpointEntry {
      std::string comp_host;                                     ///< Host the component runs on
      std::string comp_name;                                     ///< Component name, e.g. `"qmaster"`
      unsigned long comp_id{0};                                  ///< Component id
      struct in_addr addr{};                                     ///< Resolved address of `comp_host`
      std::string hash_id;                                       ///< The key: address, name and id as one string
      int service_port{0};                                       ///< The port it listens on
      cl_xml_connection_autoclose_t autoclose{CL_CM_AC_UNDEFINED}; ///< Whether its connections may be closed
      bool is_static{false};                                     ///< A static entry never expires
      long last_used{0};                                         ///< When anything was last heard from it
   };

   /**
    * @brief The known endpoints of the commlib, or the matches of a search
    *
    * Replaces the former endpoint list on top of the raw list and a chained hash table of libuti: the entries are
    * kept in a std::list in the order they were defined, and an std::unordered_map from the key (address, component
    * name and id, as cl_create_endpoint_string() builds it) to the entry finds them. An endpoint without a key is
    * searched sequentially with cl_com_compare_endpoints() semantics, as before. The lookups take an EndpointKey,
    * which views the names; a cl_com_endpoint_t converts to one.
    *
    * Every member function takes the list's mutex for its whole duration and hands out copies only. The mutex is a
    * leaf lock, except for that sequential search, which calls HostResolve::compare() and with it the host list
    * lock, as the old list did under its lock.
    */
   class EndpointList {
   public:
      /**
       * @brief Create an empty list
       * @param entry_life_time seconds an unused non-static entry survives, 0 for the default
       * @param refresh_interval seconds between two sweeps for expired entries, 0 for the default
       */
      explicit EndpointList(long entry_life_time = 0, long refresh_interval = 0);

      EndpointList(const EndpointList &) = delete;
      EndpointList &operator=(const EndpointList &) = delete;

      /**
       * @brief Record what is known about an endpoint
       *
       * Updates the entry when it is there, which also refreshes its last-used time, and appends one otherwise.
       * A static entry stays static.
       *
       * @param endpoint who it is; the list keeps its own copy
       * @param service_port the port it listens on
       * @param autoclose whether its connections may be closed to make room
       * @param is_static true for an entry that must never expire
       * @param now the current time, the entry's last-used time
       * @throw std::bad_alloc if the list cannot grow
       */
      void define(const EndpointKey &endpoint, int service_port, cl_xml_connection_autoclose_t autoclose,
                  bool is_static, long now);

      /**
       * @brief Record an entry taken from another list
       * @param entry the entry; its port, autoclose mode and static flag are taken over
       * @param now the current time, the entry's last-used time
       * @throw std::bad_alloc if the list cannot grow
       */
      void define(const EndpointEntry &entry, long now);

      /**
       * @brief Forget an endpoint
       * @param endpoint who it is
       * @return true if it was removed, false if the list holds no entry for it or a static one
       */
      bool undefine(const EndpointKey &endpoint);

      /**
       * @brief The entry of an endpoint
       * @param endpoint who it is
       * @return a copy of the entry, or std::nullopt if the list holds none
       */
      [[nodiscard]] std::optional<EndpointEntry> find(const EndpointKey &endpoint) const;

      /**
       * @brief Remove the non-static entries unused for longer than the entry life time
       *
       * Does nothing until the refresh interval has passed since the last sweep.
       *
       * @param now the current time
       * @return the removed entries, in list order
       */
      std::vector<EndpointEntry> refresh(long now);

      /**
       * @brief Change how long an unused non-static entry survives
       * @param entry_life_time the time in seconds
       */
      void set_entry_life_time(long entry_life_time);

      /**
       * @brief How long an unused non-static entry survives
       * @return the time in seconds
       */
      [[nodiscard]] long entry_life_time() const;

      /**
       * @brief The time between two sweeps for expired entries
       * @return the time in seconds
       */
      [[nodiscard]] long refresh_interval() const;

      /**
       * @brief When the last sweep ran
       * @return the time in seconds since the epoch
       */
      [[nodiscard]] long last_refresh_time() const;

      /**
       * @brief A copy of every entry
       * @return the entries in the order they were defined
       */
      [[nodiscard]] std::vector<EndpointEntry> entries() const;

      /**
       * @brief The number of entries
       * @return the number
       */
      [[nodiscard]] std::size_t size() const;

   private:
      using Entries = std::list<EndpointEntry>;

      /** @brief Hash of a key that looks a std::string_view up without making a std::string of it */
      struct KeyHash {
         using is_transparent = void;   ///< allows find() with a std::string_view

         /**
          * @brief Hash a key
          * @param key the key
          * @return its hash
          */
         std::size_t operator()(const std::string_view key) const noexcept {
            return std::hash<std::string_view>{}(key);
         }
      };

#if defined(__cpp_lib_generic_unordered_lookup)
      /** @brief A key to look up: a view where the library looks up without a std::string (C++20) */
      using LookupKey = std::string_view;
#else
      /** @brief A key to look up: a library without heterogeneous unordered lookup gets a std::string made */
      using LookupKey = std::string;
#endif
      /** @brief Key of an entry to the entry */
      using Index = std::unordered_map<std::string, Entries::iterator, KeyHash, std::equal_to<>>;

      [[nodiscard]] Entries::iterator find_locked(const EndpointKey &endpoint);
      void define_locked(Entries::iterator found, EndpointEntry &&entry, long now);
      // the helpers above expect the caller to hold mutex_

      mutable std::mutex mutex_;                              ///< guards everything below
      Entries entries_;                                       ///< the entries in the order they were defined
      Index index_;                                           ///< key of an entry to the entry
      long entry_life_time_;                                  ///< seconds an unused non-static entry survives
      long refresh_interval_;                                 ///< seconds between two sweeps
      long last_refresh_time_;                                ///< when the last sweep ran
   };

} // namespace ocs::comm

/// Drop the expired entries of an endpoint list now, logging each; see the definition in ocs_EndpointList.cc
int cl_com_endpoint_list_refresh(ocs::comm::EndpointList *endpoint_list);
