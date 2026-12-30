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
#include <netdb.h>   // ::hostent: an undeclared struct hostent in the class would declare ocs::comm::hostent

#include "comm/cl_data_types.h"

namespace ocs::comm {
   class HostList;       ///< The host name cache, see `ocs_HostList.h`

   /** @brief Host name resolution of the commlib
    *
    * A stateless facade: the host name cache and the resolve configuration are the host list the commlib holds
    * (see cl_com_get_host_list()), so the class keeps no state of its own and is not instantiated. All functions
    * return the `CL_RETVAL_*` codes and fill the out-parameters as described at their definitions.
    */
   class HostResolve final {
   public:
      HostResolve() = delete; ///< @brief Not instantiated, all members are static

      static int gethostname(std::string *unique_hostname, struct in_addr *copy_addr, struct hostent **he_copy,
                             int *system_error_value);

      static int refresh(HostList *host_list);

      static int forget(const char *hostname, int *removed);

      static int cached_by_name(const char *hostname, std::string *unique_hostname, struct in_addr *copy_addr,
                                struct hostent **he_copy, int *system_error_value);

      static int cached_by_addr(struct in_addr *addr, std::string *unique_hostname, struct hostent **he_copy,
                                int *system_error_val);

      static const char *h_error_string(int h_error);

      static int compare(const char *host1, const char *host2);

      static int compare(std::string_view host1, std::string_view host2);

      static int set_method(cl_host_resolve_method_t method, char *local_domain_name);

      /** @brief Take the part of a resolver result the commlib uses
       *
       * @param he the resolver result
       * @return the name, the aliases and the addresses of @p he
       */
      static cl_com_hostent_t hostent_value(const struct hostent &he);

      static int free_hostspec(cl_com_host_spec_t **hostspec);

      /** @brief Write a resolver result to the log
       *
       * @param hostent_p the result
       * @return #CL_RETVAL_OK on success, #CL_RETVAL_PARAMS for nullptr or a result without address
       *
       * @note Like #cl_com_dump_endpoint, defined only behind
       *       `CL_DO_COMMUNICATION_DEBUG`.
       */
      static int print_host_info(const cl_com_hostent_t *hostent_p);
   };
} // namespace ocs::comm
