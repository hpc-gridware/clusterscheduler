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
 * @brief Module test of the host name in the TLS certificates (CS-3278)
 *
 * The certificate of a daemon or of qrsh has to carry the qualified host name, clients check
 * it during the handshake. The CN of a certificate is limited to 64 characters, a longer host
 * name has to be accepted as well.
 *
 * The test sets the qualified host name of the process, creates a server context with a
 * self-signed certificate for it and does a TLS handshake over a socketpair with a client
 * context which trusts this certificate and checks a given host name.
 */

#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>

#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "uti/ocs_OpenSSL.h"
#include "uti/sge_component.h"
#include "uti/sge_dstring.h"

#include "ocs_module_test.h"
#include "ocs_test_cell.h"

namespace {
   using ocs::uti::OpenSSL;

   /** @brief A host name of 66 characters, the length of the name in CS-3278 */
   const std::string long_hostname =
         "hpc-ocs-qmaster.us-central1-a.c.thinking-pillar-425712-h4.internal";
   /** @brief A host name of 64 characters, the longest name a CN can carry */
   const std::string max_cn_hostname =
         "hpc-ocs-qmaster.us-central1-a.c.thinking-pillar-4257123.internal";
   /** @brief A host name of usual length */
   const std::string short_hostname = "host1.example.com";

   /** @brief Directory for the files of the test, removed at the end */
   std::filesystem::path work_dir;

   /**
    * @brief Reads a whole file.
    * @param path the file, it is local to this host
    * @return the content, empty if the file cannot be read
    */
   std::string
   read_file(const std::filesystem::path &path) {
      std::ifstream in(path);
      std::stringstream content;
      content << in.rdbuf();
      return content.str();
   }

   /**
    * @brief Writes the certificate of a server context into a file, the trust anchor of a client.
    * @param server the server context
    * @param path the file to write
    * @return true if the file was written
    */
   bool
   write_cert(const OpenSSL::OpenSSLContext *server, const std::filesystem::path &path) {
      const std::optional<std::string> pem = server->get_cert();
      if (!pem) {
         return false;
      }
      std::ofstream out(path);
      out << *pem;
      return out.good();
   }

   /**
    * @brief Makes a file descriptor non-blocking.
    * @param fd the file descriptor
    */
   void
   set_non_blocking(int fd) {
      const int flags = fcntl(fd, F_GETFL, 0);
      fcntl(fd, F_SETFL, flags | O_NONBLOCK);
   }

   /**
    * @brief Does a TLS handshake between a server context and a client which checks a host name.
    *
    * Both ends run in this thread over a non-blocking socketpair, so every handshake step
    * returns when it has to wait for the other end.
    *
    * @param server the server context, it holds the certificate
    * @param checked_name the host name the client expects in the certificate
    * @param error error message of the failed side, empty when the handshake succeeded
    * @return true if both sides finished the handshake
    */
   bool
   handshake(OpenSSL::OpenSSLContext *server, const std::string &checked_name, std::string &error) {
      error.clear();
      const std::filesystem::path cert_file = work_dir / "trusted.pem";
      if (!write_cert(server, cert_file)) {
         error = "cannot write the certificate of the server";
         return false;
      }

      DSTRING_STATIC(error_dstr, 1024);
      OpenSSL::OpenSSLContext *client =
            OpenSSL::OpenSSLContext::create(false, cert_file, "", &error_dstr, false);
      if (client == nullptr) {
         error = sge_dstring_get_string(&error_dstr);
         return false;
      }

      int fds[2];
      if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
         error = "socketpair failed";
         delete client;
         return false;
      }
      set_non_blocking(fds[0]);
      set_non_blocking(fds[1]);

      bool ok = true;
      auto *server_conn = OpenSSL::OpenSSLConnection::create(server, &error_dstr);
      auto *client_conn = OpenSSL::OpenSSLConnection::create(client, &error_dstr);
      if (server_conn == nullptr || client_conn == nullptr) {
         ok = false;
      }
      if (ok) {
         ok = server_conn->set_fd(fds[0], &error_dstr) &&
              client_conn->set_fd(fds[1], &error_dstr) &&
              client_conn->set_server_name_for_sni(checked_name.c_str(), &error_dstr);
      }

      bool server_done = false;
      bool client_done = false;
      for (int step = 0; ok && step < 100 && !(server_done && client_done); step++) {
         if (!client_done) {
            auto result = client_conn->handshake(&error_dstr);
            if (result == OpenSSL::HandshakeResult::FAILED) {
               ok = false;
            }
            client_done = result == OpenSSL::HandshakeResult::DONE;
         }
         if (ok && !server_done) {
            auto result = server_conn->handshake(&error_dstr);
            if (result == OpenSSL::HandshakeResult::FAILED) {
               ok = false;
            }
            server_done = result == OpenSSL::HandshakeResult::DONE;
         }
      }
      if (ok && !(server_done && client_done)) {
         sge_dstring_copy_string(&error_dstr, "the handshake did not finish");
         ok = false;
      }
      if (!ok) {
         error = sge_dstring_get_string(&error_dstr);
      }

      delete client_conn;
      delete server_conn;
      close(fds[0]);
      close(fds[1]);
      delete client;
      return ok;
   }

   /**
    * @brief Creates a server context with an in-memory certificate for a host name, like qrsh.
    * @param hostname the qualified host name of the process
    * @param error the error message if the context cannot be created
    * @return the context, nullptr on error
    */
   OpenSSL::OpenSSLContext *
   create_memory_server(const std::string &hostname, std::string &error) {
      component_set_qualified_hostname(hostname.c_str());
      DSTRING_STATIC(error_dstr, 1024);
      OpenSSL::OpenSSLContext *server = OpenSSL::OpenSSLContext::create(&error_dstr);
      if (server == nullptr) {
         error = sge_dstring_get_string(&error_dstr);
      }
      return server;
   }

   /**
    * @brief Creates a server context which keeps certificate and key in files, like a daemon.
    * @param hostname the qualified host name of the process
    * @param error the error message if the context cannot be created
    * @return the context, nullptr on error
    */
   OpenSSL::OpenSSLContext *
   create_file_server(const std::string &hostname, std::string &error) {
      component_set_qualified_hostname(hostname.c_str());
      const std::string cert_path = (work_dir / "certs" / "qmaster.pem").string();
      const std::string key_path =
            (work_dir / "6444" / "default" / "private" / "qmaster.pem").string();
      DSTRING_STATIC(error_dstr, 1024);
      OpenSSL::OpenSSLContext *server =
            OpenSSL::OpenSSLContext::create(true, cert_path, key_path, &error_dstr, false);
      if (server == nullptr) {
         error = sge_dstring_get_string(&error_dstr);
      }
      return server;
   }

   /**
    * @brief Checks the handshake for a certificate created in memory for a host name.
    * @param hostname the host name of the server
    * @param id_ok CHECK id of the handshake with the right name
    * @param id_wrong CHECK id of the handshake with a wrong name
    */
   void
   check_memory_certificate(const std::string &hostname, int id_ok, int id_wrong) {
      std::string error;
      OpenSSL::OpenSSLContext *server = create_memory_server(hostname, error);
      if (server == nullptr) {
         printf("creating the server context for %s failed: %s\n", hostname.c_str(), error.c_str());
      }
      bool ok = server != nullptr && handshake(server, hostname, error);
      if (!ok) {
         printf("handshake checking %s: %s\n", hostname.c_str(), error.c_str());
      }
      CHECK(id_ok, "the client accepts the certificate with its host name", ok);

      ok = server != nullptr && !handshake(server, "other.example.com", error);
      CHECK(id_wrong, "the client refuses the certificate when it expects another host name", ok);
      delete server;
   }

} // namespace

/**
 * @brief A host name of 66 characters, too long for the CN (CS-3278)
 */
static void
test_long_hostname() {
   check_memory_certificate(long_hostname, 1, 2);
}

/**
 * @brief A host name of 64 characters, the CN limit
 */
static void
test_max_cn_hostname() {
   check_memory_certificate(max_cn_hostname, 10, 11);
}

/**
 * @brief A host name of usual length
 */
static void
test_short_hostname() {
   check_memory_certificate(short_hostname, 20, 21);
}

/**
 * @brief A daemon certificate on disk is kept for the same host name and created anew for another
 */
static void
test_file_certificate() {
   std::string error;
   const std::filesystem::path cert_path = work_dir / "certs" / "qmaster.pem";

   OpenSSL::OpenSSLContext *server = create_file_server(short_hostname, error);
   if (server == nullptr) {
      printf("creating the server context for %s failed: %s\n", short_hostname.c_str(),
             error.c_str());
   }
   const std::string first_cert = read_file(cert_path);
   CHECK(30, "a daemon creates its certificate file", server != nullptr && !first_cert.empty());
   delete server;

   server = create_file_server(short_hostname, error);
   if (server == nullptr) {
      printf("creating the server context for %s again failed: %s\n", short_hostname.c_str(),
             error.c_str());
   }
   CHECK(31, "the certificate file is kept when it carries the host name",
         server != nullptr && read_file(cert_path) == first_cert);
   delete server;

   server = create_file_server(long_hostname, error);
   if (server == nullptr) {
      printf("creating the server context for %s failed: %s\n", long_hostname.c_str(),
             error.c_str());
   }
   const std::string second_cert = read_file(cert_path);
   CHECK(32, "the certificate file is created anew when it does not carry the host name",
         server != nullptr && !second_cert.empty() && second_cert != first_cert);

   bool ok = server != nullptr && handshake(server, long_hostname, error);
   if (!ok) {
      printf("handshake checking %s: %s\n", long_hostname.c_str(), error.c_str());
   }
   CHECK(33, "the client accepts the new certificate file with the long host name", ok);
   delete server;
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_uti_openssl_hostname");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      return 1;
   }

   DSTRING_STATIC(error_dstr, 1024);
   if (!OpenSSL::initialize(&error_dstr)) {
      printf("cannot initialize OpenSSL: %s\n", sge_dstring_get_string(&error_dstr));
      return 1;
   }

   const char *tmp = getenv("TMPDIR");
   std::string templ =
         std::string(tmp != nullptr ? tmp : "/tmp") + "/test_uti_openssl_hostname.XXXXXX";
   if (mkdtemp(templ.data()) == nullptr) {
      printf("cannot create a temporary directory from %s\n", templ.c_str());
      return 1;
   }
   work_dir = templ;

   int ret = ocs::module_test::run(argc, argv, {
      {"TLSNAME-01", "a host name longer than 64 characters (CS-3278)",
       "the certificate carries a host name which does not fit into the CN",
       {"create a certificate in memory for a host name of 66 characters",
        "do a handshake with a client which checks this name",
        "do a handshake with a client which checks another name"},
       "the first handshake succeeds, the second one fails",
       {}, {1, 2}, test_long_hostname},
      {"TLSNAME-02", "a host name of 64 characters (CS-3278)",
       "the certificate carries a host name which just fits into the CN",
       {"create a certificate in memory for a host name of 64 characters",
        "do a handshake with a client which checks this name",
        "do a handshake with a client which checks another name"},
       "the first handshake succeeds, the second one fails",
       {}, {10, 11}, test_max_cn_hostname},
      {"TLSNAME-03", "a host name of usual length (CS-3278)",
       "the certificate carries a short host name",
       {"create a certificate in memory for a host name of 17 characters",
        "do a handshake with a client which checks this name",
        "do a handshake with a client which checks another name"},
       "the first handshake succeeds, the second one fails",
       {}, {20, 21}, test_short_hostname},
      {"TLSNAME-04", "a certificate file without the host name is created anew (CS-3278)",
       "a daemon keeps its certificate file while it carries the host name, else replaces it",
       {"create a file based server context for a short host name",
        "create it again for the same name", "create it again for a host name of 66 characters",
        "do a handshake with a client which checks the long name"},
       "the file is kept for the same name and replaced for the other one, the handshake succeeds",
       {}, {30, 31, 32, 33}, test_file_certificate},
   });

   std::error_code ec;
   std::filesystem::remove_all(work_dir, ec);
   OpenSSL::cleanup();
   return ret;
}
