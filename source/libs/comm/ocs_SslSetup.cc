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
 *  The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *  Copyright: 2001 by Sun Microsystems, Inc.
 *
 *  All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief The certificates and keys a secure commlib handle uses
 *
 * Moved out of cl_communication.cc (CS-3762).
 */

#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "uti/sge_rmon_macros.h"

#include "comm/cl_commlib.h"
#include "comm/ocs_SslSetup.h"

#if defined(OCS_WITH_OPENSSL)
/** @brief Build an SSL configuration for the TLS framework
 *
 * @param setup receives the configuration, must hold none
 * @param ssl_cert_mode whether the file parameters are names or PEM data
 * @param ssl_method which method is handed to `SSL_CTX_new()`
 * @param ssl_client_cert_file certificate used to verify the peer, may be empty
 * @param ssl_server_cert_file certificate identifying us
 * @param ssl_server_key_file key identifying us
 * @param allow_incomplete accept a configuration that is missing files
 * @param needs_client_cert fail when the client certificate cannot be read;
 *        the qmaster passes false, because `act_qmaster` can name a host for
 *        which no certificate exists
 * @return #CL_RETVAL_OK on success, else a `CL_RETVAL_*` code; @p setup is unchanged on an error
 */
int
ocs::comm::SslSetup::create(Ptr *setup, cl_ssl_cert_mode_t ssl_cert_mode, cl_ssl_method_t ssl_method,
                            const char *ssl_client_cert_file, const char *ssl_server_cert_file,
                            const char *ssl_server_key_file, bool allow_incomplete, bool needs_client_cert) {
   DENTER(COMMD_LAYER);

   if (setup == nullptr) {
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (*setup != nullptr) {
      DPRINTF_LAYER(COMMD_LAYER, "setup configuration pointer is not nullptr");
      DRETURN(CL_RETVAL_PARAMS);
   }

   switch (ssl_method) {
      case CL_SSL_TLS:
         break;
      default:
         DPRINTF_LAYER(COMMD_LAYER, "unsupported ssl method");
         DRETURN(CL_RETVAL_PARAMS);
   }

   // the constructor is private, so std::make_unique() cannot be used; out of memory terminates (CS-3105)
   Ptr tmp_setup{new SslSetup()};

   tmp_setup->ssl_cert_mode = ssl_cert_mode;
   tmp_setup->ssl_method = ssl_method;

   if (ssl_client_cert_file != nullptr) {
      tmp_setup->ssl_client_cert_file = ssl_client_cert_file;
   } else {
      DPRINTF_LAYER(COMMD_LAYER, "client certificate file not set");
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (ssl_server_cert_file != nullptr) {
      tmp_setup->ssl_server_cert_file = ssl_server_cert_file;
   } else if (!allow_incomplete) {
      DPRINTF_LAYER(COMMD_LAYER, "server certificate file not set");
      DRETURN(CL_RETVAL_PARAMS);
   }

   if (ssl_server_key_file != nullptr) {
      tmp_setup->ssl_server_key_file = ssl_server_key_file;
   } else if (!allow_incomplete) {
      DPRINTF_LAYER(COMMD_LAYER, "server key file not set");
      DRETURN(CL_RETVAL_PARAMS);
   }

   tmp_setup->needs_client_cert = needs_client_cert;
   *setup = std::move(tmp_setup);

   DRETURN(CL_RETVAL_OK);
}
#endif

/** @brief Copy an SSL configuration
 *
 * The copy passes the checks of create() again, without allowing an incomplete setup: a setup created with
 * `allow_incomplete` is refused.
 *
 * @param copy receives the copy, must hold none
 * @param source the original
 * @return #CL_RETVAL_OK on success, #CL_RETVAL_SSL_NOT_SUPPORTED without OpenSSL, else a `CL_RETVAL_*` code
 */
int
ocs::comm::SslSetup::copy([[maybe_unused]] Ptr *copy, const SslSetup *source) {
   if (source == nullptr) {
      return CL_RETVAL_PARAMS;
   }

#if defined(OCS_WITH_OPENSSL)
   // only a name that is not set is handed on as nullptr, so that a setup created incomplete is refused; a name
   // that is set but empty ("", what clients pass for the server files) is copied as "" and accepted
   const auto file = [](const std::optional<std::string> &name) {
      return name ? name->c_str() : nullptr;
   };
   return create(copy,
                 source->ssl_cert_mode,
                 source->ssl_method,
                 file(source->ssl_client_cert_file),
                 file(source->ssl_server_cert_file),
                 file(source->ssl_server_key_file),
                 false, source->needs_client_cert);
#else
   return CL_RETVAL_SSL_NOT_SUPPORTED;
#endif
}
