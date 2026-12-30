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
 * @brief The commlib endpoint helpers (CS-3741)
 */

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "comm/lists/cl_errors.h"
#include "comm/ocs_CommDebug.h"
#include "comm/ocs_Endpoint.h"
#include "comm/ocs_HostResolve.h"
#include "uti/ocs_or_null.h"
#include "uti/sge_rmon_macros.h"

/** @brief Release an endpoint
 * @param endpoint the endpoint, made with cl_com_create_endpoint(), cl_com_dup_endpoint() or `new`; set to nullptr
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS if there is no endpoint
 */
int cl_com_free_endpoint(cl_com_endpoint_t **endpoint) { /* CR check */
   if (endpoint == nullptr || *endpoint == nullptr) {
      return CL_RETVAL_PARAMS;
   }
   delete *endpoint;
   *endpoint = nullptr;
   return CL_RETVAL_OK;
}

/** @brief Copy an endpoint
 * @param endpoint the original
 * @return the copy, which the caller frees with cl_com_free_endpoint(), or nullptr if there is no original
 */
cl_com_endpoint_t *cl_com_dup_endpoint(const cl_com_endpoint_t *endpoint) {
   if (endpoint == nullptr) {
      return nullptr;
   }
   return new cl_com_endpoint_t(*endpoint);
}

/** @brief The key of an endpoint, `addr:name:id`, written into a buffer
 * @param buffer where the key is written
 * @param addr the resolved address
 * @param comp_name the component name
 * @param comp_id the component id
 * @return the key, a view into the buffer; truncated if the name does not fit
 */
std::string_view ocs::comm::format_endpoint_key(EndpointKeyBuffer &buffer, const struct in_addr &addr,
                                                const std::string_view comp_name,
                                                const unsigned long comp_id) noexcept {
   const int length = snprintf(buffer.data(), buffer.size(), "%lu:%.*s:%lu", static_cast<unsigned long>(addr.s_addr),
                               static_cast<int>(comp_name.size()), comp_name.data(), comp_id);
   if (length < 0) {
      return {};
   }
   return {buffer.data(), std::min(static_cast<std::size_t>(length), buffer.size() - 1)};
}

/** @brief Render an endpoint as `addr:name:id`, the key of the endpoint in the commlib endpoint indexes
 *
 * See ocs::comm::format_endpoint_key() for the form.
 *
 * @param endpoint the endpoint
 * @return the key
 */
std::string cl_create_endpoint_string(const cl_com_endpoint_t &endpoint) {
   ocs::comm::EndpointKeyBuffer buffer;
   return std::string(ocs::comm::format_endpoint_key(buffer, endpoint.addr, endpoint.comp_name, endpoint.comp_id));
}

/** @brief Build an endpoint from its three parts
 * @param host host the component runs on
 * @param name component name, at most ocs::comm::ENDPOINT_MAX_NAME_LENGTH characters
 * @param id component id
 * @param in_addr resolved address of the host, may be nullptr: the endpoint then has the address 0
 * @return the new endpoint, which the caller frees with cl_com_free_endpoint(), or nullptr if a name is missing
 *         or the component name is too long
 */
cl_com_endpoint_t *cl_com_create_endpoint(const char *host, const char *name,
                                          unsigned long id, const struct in_addr *in_addr) {
   if (host == nullptr || name == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "parameter errors");
      return nullptr;
   }
   if (strlen(name) > ocs::comm::ENDPOINT_MAX_NAME_LENGTH) {
      DPRINTF_LAYER(COMMD_LAYER, "max supported component name length is 256");
      return nullptr;
   }

   auto *endpoint = new cl_com_endpoint_t;
   endpoint->comp_host = host;
   endpoint->comp_name = name;
   endpoint->comp_id = id;
   endpoint->addr.s_addr = in_addr != nullptr ? in_addr->s_addr : 0;
   endpoint->hash_id = cl_create_endpoint_string(*endpoint);
   return endpoint;
}

/** @brief Are these the same endpoint?
 *
 * The host names are compared in place with HostResolve::compare(), without a copy.
 *
 * @param endpoint1 one endpoint
 * @param endpoint2 the other
 * @return 1 when component name, id and host all match, else 0
 */
int cl_com_compare_endpoints(const ocs::comm::EndpointKey &endpoint1, const ocs::comm::EndpointKey &endpoint2) {
   if (endpoint1.comp_id != endpoint2.comp_id || endpoint1.comp_name != endpoint2.comp_name) {
      return 0;
   }
   return ocs::comm::HostResolve::compare(endpoint1.comp_host, endpoint2.comp_host) == CL_RETVAL_OK ? 1 : 0;
}

#if CL_DO_COMMUNICATION_DEBUG
/** @brief Write an endpoint as debug messages, only with CL_DO_COMMUNICATION_DEBUG
 *
 * @param endpoint the endpoint, may be nullptr
 * @param text a text written in front
 */
void cl_com_dump_endpoint(cl_com_endpoint_t* endpoint, const char* text) {
   if (endpoint == nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "endpoint is nullptr");
      return;
   }
   if (text != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "%s \"%s/%s/%d\"", ocs::uti::or_null(text), endpoint->comp_host.c_str(),
                    endpoint->comp_name.c_str(), (int)endpoint->comp_id);
   } else {
      DPRINTF_LAYER(COMMD_LAYER, " \"%s/%s/%d\"", endpoint->comp_host.c_str(), endpoint->comp_name.c_str(),
                    (int)endpoint->comp_id);
   }
}
#endif
