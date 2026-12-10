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
 * @brief Module test of the SSL setup of the commlib (CS-3262)
 *
 * The file names of an SSL setup distinguish a name that is not set (nullptr) from one that is set but empty
 * (""). Clients pass "" for the server certificate and key, servers may pass "" for the client certificate;
 * such a setup must be copied by cl_com_dup_ssl_setup(), which cl_com_specify_ssl_configuration() calls for
 * every TLS process:
 *   - SSLSETUP-01 a client-only and a server-only setup with empty names are created and copied;
 *   - SSLSETUP-02 a setup created incomplete (names not set) is refused by the copy, as it always was.
 */

#include <cstdio>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"

#include "ocs_module_test.h"

namespace {

#if defined(OCS_WITH_OPENSSL)
   /**
    * @brief Create a setup and copy it
    * @param client the client certificate file, may be nullptr
    * @param server the server certificate file, may be nullptr
    * @param key the server key file, may be nullptr
    * @param allow_incomplete passed to cl_com_create_ssl_setup()
    * @param[out] created the result of cl_com_create_ssl_setup()
    * @return the result of cl_com_dup_ssl_setup()
    */
   int
   create_and_dup(const char *client, const char *server, const char *key, const bool allow_incomplete,
                  int &created) {
      cl_ssl_setup_t *setup = nullptr;
      cl_ssl_setup_t *copy = nullptr;
      created = cl_com_create_ssl_setup(&setup, CL_SSL_PEM_FILE, CL_SSL_TLS, client, server, key, allow_incomplete,
                                        true);
      const int duplicated = created == CL_RETVAL_OK ? cl_com_dup_ssl_setup(&copy, setup) : created;
      if (copy != nullptr) {
         cl_com_free_ssl_setup(&copy);
      }
      if (setup != nullptr) {
         cl_com_free_ssl_setup(&setup);
      }
      return duplicated;
   }

   /**
    * @brief SSLSETUP-01: setups with names that are set but empty are copied
    * @return nothing
    */
   void
   test_empty_names() {
      int created = CL_RETVAL_UNKNOWN;
      const int client_only = create_and_dup("/tmp/client.pem", "", "", false, created);
      CHECK(1, "a client-only setup with empty server certificate and key is created and copied",
            created == CL_RETVAL_OK && client_only == CL_RETVAL_OK);
      const int server_only = create_and_dup("", "/tmp/server.pem", "/tmp/server.key", false, created);
      CHECK(2, "a server-only setup with an empty client certificate is created and copied",
            created == CL_RETVAL_OK && server_only == CL_RETVAL_OK);
   }

   /**
    * @brief SSLSETUP-02: a setup with names that are not set is refused by the copy
    * @return nothing
    */
   void
   test_unset_names() {
      int created = CL_RETVAL_UNKNOWN;
      const int incomplete = create_and_dup("/tmp/client.pem", nullptr, nullptr, true, created);
      CHECK(11, "a setup created incomplete is created, but its copy is refused with CL_RETVAL_PARAMS",
            created == CL_RETVAL_OK && incomplete == CL_RETVAL_PARAMS);
      cl_ssl_setup_t *setup = nullptr;
      CHECK(12, "a setup without a client certificate is refused with CL_RETVAL_PARAMS",
            cl_com_create_ssl_setup(&setup, CL_SSL_PEM_FILE, CL_SSL_TLS, nullptr, "", "", true, true) ==
            CL_RETVAL_PARAMS && setup == nullptr);
   }
#else
   /**
    * @brief SSLSETUP-00: without OpenSSL a missing setup is refused
    * @return nothing
    */
   void
   test_no_ssl() {
      cl_ssl_setup_t *copy = nullptr;
      CHECK(1, "copying no setup is refused", cl_com_dup_ssl_setup(&copy, nullptr) == CL_RETVAL_PARAMS);
   }
#endif

} // namespace

/** @brief Run the scenarios
 * @param argc argument count
 * @param argv arguments, see ocs_module_test.h for the report options
 * @return 0 if every check passed, 1 otherwise
 */
int
main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
#if defined(OCS_WITH_OPENSSL)
      {"SSLSETUP-01", "SSL setups with empty file names (CS-3262)",
       "a name that is set but empty is a name: cl_com_dup_ssl_setup() copies such a setup",
       {"create and copy a client-only setup", "create and copy a server-only setup"},
       "both are created and copied",
       {}, {1, 2}, test_empty_names},
      {"SSLSETUP-02", "SSL setups with file names that are not set (CS-3262)",
       "only a name that is not set makes a setup incomplete, and an incomplete setup is not copied",
       {"create an incomplete setup and copy it", "create a setup without a client certificate"},
       "the copy of the incomplete setup and the setup without a client certificate are refused",
       {}, {11, 12}, test_unset_names},
#else
      {"SSLSETUP-00", "SSL setup without OpenSSL (CS-3262)",
       "without OpenSSL no setup can be made, a copy of none is refused",
       {"copy no setup"}, "the copy is refused",
       {}, {1}, test_no_ssl},
#endif
   });
}
