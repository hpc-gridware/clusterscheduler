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
 * @brief The certificates and keys a secure commlib handle uses
 */

#include <memory>
#include <optional>
#include <string>

#include "comm/cl_data_types.h"

namespace ocs::comm {

   /** @brief The certificates and keys a secure handle uses
    *
    * A setup is made only by create() or copy(), which check it and report a refused one with a `CL_RETVAL_*`
    * code, and is held by an SslSetup::Ptr; releasing the Ptr releases the setup. An application builds one and hands
    * it to cl_com_specify_ssl_configuration(), which keeps a copy as the process wide configuration.
    *
    * What #cl_ssl_cert_mode_t selects is documented on the enum itself.
    *
    * @todo create() does not check that the files it is given exist or can be read.
    */
   class SslSetup final {
   public:
      using Ptr = std::unique_ptr<SslSetup>; ///< The owner of a setup

#if defined(OCS_WITH_OPENSSL)
      static int create(Ptr *setup, cl_ssl_cert_mode_t ssl_cert_mode, cl_ssl_method_t ssl_method,
                        const char *ssl_client_cert_file, const char *ssl_server_cert_file,
                        const char *ssl_server_key_file, bool allow_incomplete = false, bool needs_client_cert = true);
#endif

      static int copy(Ptr *copy, const SslSetup *source);

      cl_ssl_cert_mode_t ssl_cert_mode{CL_SSL_PEM_FILE};   ///< Whether the members below are file names or PEM data
      cl_ssl_method_t ssl_method{CL_SSL_TLS};               ///< Passed to `SSL_CTX_new()`
#if defined(OCS_WITH_OPENSSL)
      /** @name File names
       * Each is std::nullopt while it is not set; a name that is set but empty ("", what clients pass for the
       * server files) is a name like any other and counts as set, as the C strings did with nullptr and "".
       * @{ */
      std::optional<std::string> ssl_client_cert_file;   ///< Client certificate used to verify the peer
      std::optional<std::string> ssl_server_cert_file;   ///< Server certificate identifying us
      std::optional<std::string> ssl_server_key_file;    ///< Server key identifying us
      /** @} */
      /// Fail handle creation when the client certificate cannot be read. Default true; the qmaster may set it false,
      /// because `act_qmaster` can name a host for which no certificate exists
      bool needs_client_cert{true};
#endif

   private:
      /** @brief Only create() makes a setup, so that every setup has passed its checks */
      SslSetup() = default;
   };

} // namespace ocs::comm
