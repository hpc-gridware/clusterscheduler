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
 * @brief Module test: the deferred deletion of TLS contexts from several threads at once (CS-3467)
 *
 * A context that is still used by connections when its handle lets go of it is put on a deletion list and deleted
 * when its last connection goes. The list and the connection counts were used without a lock, so two threads
 * releasing contexts or closing connections at the same time raced on them.
 *
 * Several threads each create client contexts and run them through the deferred deletion: a connection is
 * registered, the context is marked for deletion and goes to the list, the connection is dropped and the context is
 * deleted from the list. Under AddressSanitizer or ThreadSanitizer a race shows as a report; in a plain build it
 * often corrupts the list or deletes a context twice.
 */

#include <array>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "uti/ocs_OpenSSL.h"
#include "uti/sge_dstring.h"

#include "ocs_module_test.h"

using ocs::uti::OpenSSL;

namespace {
   constexpr int THREADS = 8;       ///< threads that release contexts at the same time
   constexpr int ROUNDS = 200;      ///< contexts each thread runs through the deferred deletion

   /// a file of CA certificates a client context can load; empty if the host has none
   std::string ca_file;

   /**
    * @brief Find a file of CA certificates of the host
    * @return its path, empty if none of the usual ones exists
    */
   std::string
   ocs_test_find_ca_file() {
      for (const char *const path : {"/etc/pki/tls/certs/ca-bundle.crt", "/etc/ssl/certs/ca-certificates.crt",
                                     "/etc/ssl/cert.pem", "/usr/local/share/certs/ca-root-nss.crt"}) {
         std::error_code error;
         if (std::filesystem::is_regular_file(path, error)) {
            return path;
         }
      }
      return {};
   }

   /**
    * @brief Run contexts through the deferred deletion
    * @param rounds how many contexts
    * @param created counts the contexts that could be created
    * @return nothing
    */
   void
   ocs_test_release_contexts(const int rounds, std::atomic<int> &created) {
      for (int round = 0; round < rounds; ++round) {
         DSTRING_STATIC(error_dstr, 1024);
         OpenSSL::OpenSSLContext *context = OpenSSL::OpenSSLContext::create(false, ca_file, "", &error_dstr, false);
         if (context == nullptr) {
            continue;
         }
         ++created;
         // a connection still uses the context when its handle lets go of it: it goes to the deletion list
         context->inc_connection_count();
         OpenSSL::OpenSSLContext::mark_context_for_deletion(context);
         // the last connection goes: the context is deleted from the list
         context->dec_connection_count();
      }
   }
} // namespace

/**
 * @brief Several threads run contexts through the deferred deletion at the same time [T01-T02]
 * @return nothing; CHECK records the results
 */
static void
test_concurrent_deletion() {
   if (ca_file.empty()) {
      ocs::module_test::unsupported("no file of CA certificates found, a client context cannot be created");
      return;
   }
   DSTRING_STATIC(error_dstr, 1024);
   OpenSSL::OpenSSLContext *probe = OpenSSL::OpenSSLContext::create(false, ca_file, "", &error_dstr, false);
   CHECK(1, "a client context can be created from the CA file of the host", probe != nullptr);
   if (probe == nullptr) {
      printf("   %s\n", sge_dstring_get_string(&error_dstr));
      return;
   }
   OpenSSL::OpenSSLContext::mark_context_for_deletion(probe);

   std::atomic<int> created{0};
   std::vector<std::thread> threads;
   for (int i = 0; i < THREADS; ++i) {
      threads.emplace_back(ocs_test_release_contexts, ROUNDS, std::ref(created));
   }
   for (std::thread &thread : threads) {
      thread.join();
   }
   printf("   %d threads, %d contexts created and released\n", THREADS, created.load());
   CHECK(2, "every thread creates its contexts, each one goes to the deletion list and is deleted from it, without "
            "a crash", created == THREADS * ROUNDS);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   DSTRING_STATIC(error_dstr, 1024);
   if (!OpenSSL::initialize(&error_dstr)) {
      printf("cannot initialize OpenSSL: %s\n", sge_dstring_get_string(&error_dstr));
      return 1;
   }
   ca_file = ocs_test_find_ca_file();

   return ocs::module_test::run(argc, argv, {
      {"TLSCTX-01", "deferred deletion of TLS contexts from several threads (CS-3467)",
       "the deletion list and the connection counts of the contexts are used under one mutex",
       {"eight threads each create 200 client contexts",
        "each context gets a connection, is marked for deletion (it goes to the list) and loses the connection "
        "(it is deleted from the list)"},
       "every context is created and released, nothing crashes; a sanitizer build reports no race",
       {}, {1, 2}, test_concurrent_deletion},
   });
}
