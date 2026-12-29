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
 * @brief Host name resolution of the commlib and its host name cache
 *
 * Resolving a host name or an address through the cache, comparing host names
 * under the configured resolve method, and refreshing the cache from the
 * resolver and the host alias file.
 */

#include <string>
#include <string_view>

#include <arpa/inet.h>

#include "comm/cl_data_types.h"

namespace ocs::comm {
   class HostList;       ///< The host name cache, see `ocs_HostList.h`
}

int cl_com_gethostname(std::string *unique_hostname, struct in_addr *copy_addr, struct hostent **he_copy,
                       int *system_error_value);

int cl_com_host_list_refresh(ocs::comm::HostList *host_list);

int cl_com_host_list_forget_host(const char *hostname, int *removed);

int cl_com_cached_gethostbyname(const char *hostname, std::string *unique_hostname, struct in_addr *copy_addr,
                                struct hostent **he_copy, int *system_error_value);

int cl_com_cached_gethostbyaddr(struct in_addr *addr, std::string *unique_hostname, struct hostent **he_copy,
                                int *system_error_val);

const char *cl_com_get_h_error_string(int h_error);

int cl_com_compare_hosts(const char *host1, const char *host2);

int ocs_compare_hosts(std::string_view host1, std::string_view host2);

int cl_com_set_resolve_method(cl_host_resolve_method_t method, char *local_domain_name);

/** @brief Take the part of a resolver result the commlib uses
 *
 * @param he the resolver result
 * @return the name, the aliases and the addresses of @p he
 */
cl_com_hostent_t ocs_commlib_hostent_value(const struct hostent &he);

int cl_com_free_hostspec(cl_com_host_spec_t **hostspec);

/** @brief Write a resolver result to the log
 *
 * @param hostent_p the result
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for nullptr or a result without address
 *
 * @note Like #cl_com_dump_endpoint, defined only behind
 *       `CL_DO_COMMUNICATION_DEBUG`.
 */
int cl_com_print_host_info(const cl_com_hostent_t *hostent_p);
