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
 * @brief The commlib endpoint: who a participant is, its index key and the lookup key (CS-3741)
 *
 * Kept apart from the control messages, which it has nothing to do with besides being part of the CM and CRM.
 */

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

#include <arpa/inet.h>

/** @brief Who a participant is
 *
 * The identification triple `comp_host`, `comp_name`, `comp_id` is what makes
 * an endpoint unique in a cluster - two components of the same name and id on
 * the same host are the same endpoint, and a service refuses the second with
 * #CL_CRM_CS_ENDPOINT_NOT_UNIQUE.
 *
 * An endpoint owns its names. It is made with cl_com_create_endpoint() or cl_com_dup_endpoint() (or `new`) and
 * freed with cl_com_free_endpoint(). A lookup does not need one: the lists take an ocs::comm::EndpointKey, which
 * only views the names.
 */
struct cl_com_endpoint_t {
   std::string comp_host;     ///< Host the component runs on
   std::string comp_name;     ///< Component name, e.g. `"qmaster"`
   unsigned long comp_id{0};  ///< Component id
   struct in_addr addr{};     ///< Resolved address of `comp_host`
   std::string hash_id;       ///< Address, name and id as one string, the key of the endpoint indexes; empty: no key
};

namespace ocs::comm {

   /** @brief Longest component name an endpoint may carry */
   inline constexpr std::size_t ENDPOINT_MAX_NAME_LENGTH = 256;

   /**
    * @brief Room for an endpoint key built on the stack: two numbers, two separators and a name of at most
    *        #ENDPOINT_MAX_NAME_LENGTH characters fit with room to spare
    */
   using EndpointKeyBuffer = std::array<char, 512>;

   /**
    * @brief The key of an endpoint in the commlib endpoint indexes, `addr:name:id`, written into a buffer
    *
    * The parts are separated, so that different endpoints get different keys (CS-3347): the address and the id
    * are numbers without a `:`, so the first and the last `:` delimit the name, whatever it contains. A name too
    * long for the buffer gives a truncated key; it matches no stored key, because a stored endpoint's name is at
    * most #ENDPOINT_MAX_NAME_LENGTH characters long.
    *
    * @param buffer where the key is written
    * @param addr the resolved address
    * @param comp_name the component name
    * @param comp_id the component id
    * @return the key, a view into the buffer
    */
   std::string_view format_endpoint_key(EndpointKeyBuffer &buffer, const struct in_addr &addr,
                                        std::string_view comp_name, unsigned long comp_id) noexcept;

   /**
    * @brief An endpoint to look up: views of the names, nothing owned
    *
    * The send path looks the receiver up with the caller's component name and the resolved host name; a key
    * views them, so a send copies no name. A key made from a stored endpoint views that endpoint's members and
    * must not outlive it.
    */
   struct EndpointKey {
      std::string_view comp_host;   ///< Host the component runs on
      std::string_view comp_name;   ///< Component name
      unsigned long comp_id{0};     ///< Component id
      struct in_addr addr{};        ///< Resolved address of `comp_host`
      std::string_view hash_id;     ///< The index key; empty: the endpoint is compared along the list

      /** @brief An empty key */
      EndpointKey() = default;

      /**
       * @brief A key of its parts
       * @param host host the component runs on
       * @param name component name
       * @param id component id
       * @param address resolved address of the host
       * @param key the index key, see format_endpoint_key(); empty to compare along the list
       */
      EndpointKey(const std::string_view host, const std::string_view name, const unsigned long id,
                  const struct in_addr &address, const std::string_view key) noexcept
         : comp_host(host), comp_name(name), comp_id(id), addr(address), hash_id(key) {
      }

      /**
       * @brief The key of a stored endpoint, viewing its members (implicit, so that an endpoint can be passed
       *        where a key is expected)
       * @param endpoint the endpoint; it must outlive the key
       */
      EndpointKey(const cl_com_endpoint_t &endpoint) noexcept   // NOLINT(google-explicit-constructor)
         : comp_host(endpoint.comp_host), comp_name(endpoint.comp_name), comp_id(endpoint.comp_id),
           addr(endpoint.addr), hash_id(endpoint.hash_id) {
      }
   };

} // namespace ocs::comm

/**
 * @brief Build an endpoint from its three parts
 * @param comp_host host the component runs on
 * @param comp_name component name, at most ocs::comm::ENDPOINT_MAX_NAME_LENGTH characters
 * @param comp_id component id
 * @param in_addr resolved address of the host, may be nullptr: the endpoint then has the address 0
 * @return the new endpoint, which the caller frees with cl_com_free_endpoint(), or nullptr if a name is missing
 *         or the component name is too long
 */
cl_com_endpoint_t *cl_com_create_endpoint(const char *comp_host,
                                          const char *comp_name,
                                          unsigned long comp_id,
                                          const struct in_addr *in_addr);

/**
 * @brief Copy an endpoint
 * @param endpoint the original
 * @return the copy, which the caller frees with cl_com_free_endpoint(), or nullptr if there is no original
 */
cl_com_endpoint_t *cl_com_dup_endpoint(const cl_com_endpoint_t *endpoint);

/**
 * @brief Release an endpoint
 * @param endpoint the endpoint, made with cl_com_create_endpoint(), cl_com_dup_endpoint() or `new`; set to nullptr
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if there is no endpoint
 */
int cl_com_free_endpoint(cl_com_endpoint_t **endpoint);

/**
 * @brief Render an endpoint as `addr:name:id`, the key of the endpoint in the commlib endpoint indexes
 * @param endpoint the endpoint
 * @return the key
 */
std::string cl_create_endpoint_string(const cl_com_endpoint_t &endpoint);

int cl_com_compare_endpoints(const ocs::comm::EndpointKey &endpoint1, const ocs::comm::EndpointKey &endpoint2);

/** @brief Write an endpoint to the log
 *
 * @param endpoint the endpoint
 * @param text prefix for the log line
 *
 * @note Defined only when `CL_DO_COMMUNICATION_DEBUG` is on, which it is not
 *       by default - so this is documented here rather than at the
 *       definition, which doxygen never reaches.
 */
void cl_com_dump_endpoint(cl_com_endpoint_t *endpoint, const char *text);
