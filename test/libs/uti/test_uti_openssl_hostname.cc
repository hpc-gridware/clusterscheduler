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

#include <dlfcn.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "uti/ocs_OpenSSL.h"
#include "uti/sge_component.h"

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

      std::string ssl_error;
      OpenSSL::OpenSSLContext *client =
            OpenSSL::OpenSSLContext::create(false, cert_file, "", ssl_error, false);
      if (client == nullptr) {
         error = ssl_error.c_str();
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
      auto *server_conn = OpenSSL::OpenSSLConnection::create(server, ssl_error);
      auto *client_conn = OpenSSL::OpenSSLConnection::create(client, ssl_error);
      if (server_conn == nullptr || client_conn == nullptr) {
         ok = false;
      }
      if (ok) {
         ok = server_conn->set_fd(fds[0], ssl_error) &&
              client_conn->set_fd(fds[1], ssl_error) &&
              client_conn->set_server_name_for_sni(checked_name.c_str(), ssl_error);
      }

      bool server_done = false;
      bool client_done = false;
      for (int step = 0; ok && step < 100 && !(server_done && client_done); step++) {
         if (!client_done) {
            auto result = client_conn->handshake(ssl_error);
            if (result == OpenSSL::HandshakeResult::FAILED) {
               ok = false;
            }
            client_done = result == OpenSSL::HandshakeResult::DONE;
         }
         if (ok && !server_done) {
            auto result = server_conn->handshake(ssl_error);
            if (result == OpenSSL::HandshakeResult::FAILED) {
               ok = false;
            }
            server_done = result == OpenSSL::HandshakeResult::DONE;
         }
      }
      if (ok && !(server_done && client_done)) {
         ssl_error = "the handshake did not finish";
         ok = false;
      }
      if (!ok) {
         error = ssl_error.c_str();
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
      std::string ssl_error;
      OpenSSL::OpenSSLContext *server = OpenSSL::OpenSSLContext::create(ssl_error);
      if (server == nullptr) {
         error = ssl_error.c_str();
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
      std::string ssl_error;
      OpenSSL::OpenSSLContext *server =
            OpenSSL::OpenSSLContext::create(true, cert_path, key_path, ssl_error, false);
      if (server == nullptr) {
         error = ssl_error.c_str();
      }
      return server;
   }

   /**
    * @brief Writes a self-signed certificate of another installation, with an OU of a given length.
    *
    * The OU marks the installation a certificate belongs to (CS-2487). OpenSSL refuses an OU longer than
    * 64 characters when it converts the text, so the entry is set as a UTF8String directly - as a certificate
    * crafted by hand would carry it. The key of the certificate is thrown away, so it never matches the key of
    * the test's own installation.
    *
    * @param path the file to write
    * @param ou_length the length of the OU
    * @return true if the file was written
    */
   bool
   write_foreign_certificate(const std::filesystem::path &path, const std::size_t ou_length) {
      // the libssl the product loaded, searched in the product's order
      void *ssl = dlopen("libssl.so.4", RTLD_LAZY | RTLD_NOLOAD);
      if (ssl == nullptr) {
         ssl = dlopen("libssl.so.3", RTLD_LAZY | RTLD_NOLOAD);
      }
      if (ssl == nullptr) {
         printf("libssl is not loaded\n");
         return false;
      }
      const auto keygen = reinterpret_cast<decltype(&::EVP_PKEY_Q_keygen)>(dlsym(ssl, "EVP_PKEY_Q_keygen"));
      const auto x509_new = reinterpret_cast<decltype(&::X509_new)>(dlsym(ssl, "X509_new"));
      const auto x509_free = reinterpret_cast<decltype(&::X509_free)>(dlsym(ssl, "X509_free"));
      const auto pkey_free = reinterpret_cast<decltype(&::EVP_PKEY_free)>(dlsym(ssl, "EVP_PKEY_free"));
      const auto set_version = reinterpret_cast<decltype(&::X509_set_version)>(dlsym(ssl, "X509_set_version"));
      const auto get_serial =
            reinterpret_cast<decltype(&::X509_get_serialNumber)>(dlsym(ssl, "X509_get_serialNumber"));
      const auto integer_set = reinterpret_cast<decltype(&::ASN1_INTEGER_set)>(dlsym(ssl, "ASN1_INTEGER_set"));
      const auto not_before =
            reinterpret_cast<decltype(&::X509_getm_notBefore)>(dlsym(ssl, "X509_getm_notBefore"));
      const auto not_after = reinterpret_cast<decltype(&::X509_getm_notAfter)>(dlsym(ssl, "X509_getm_notAfter"));
      const auto gmtime_adj = reinterpret_cast<decltype(&::X509_gmtime_adj)>(dlsym(ssl, "X509_gmtime_adj"));
      const auto set_pubkey = reinterpret_cast<decltype(&::X509_set_pubkey)>(dlsym(ssl, "X509_set_pubkey"));
      const auto name_new = reinterpret_cast<decltype(&::X509_NAME_new)>(dlsym(ssl, "X509_NAME_new"));
      const auto name_free = reinterpret_cast<decltype(&::X509_NAME_free)>(dlsym(ssl, "X509_NAME_free"));
      const auto set_subject =
            reinterpret_cast<decltype(&::X509_set_subject_name)>(dlsym(ssl, "X509_set_subject_name"));
      const auto add_entry =
            reinterpret_cast<decltype(&::X509_NAME_add_entry_by_NID)>(dlsym(ssl, "X509_NAME_add_entry_by_NID"));
      const auto set_issuer = reinterpret_cast<decltype(&::X509_set_issuer_name)>(dlsym(ssl, "X509_set_issuer_name"));
      const auto sign = reinterpret_cast<decltype(&::X509_sign)>(dlsym(ssl, "X509_sign"));
      const auto sha256 = reinterpret_cast<decltype(&::EVP_sha256)>(dlsym(ssl, "EVP_sha256"));
      const auto write_pem = reinterpret_cast<decltype(&::PEM_write_X509)>(dlsym(ssl, "PEM_write_X509"));
      if (keygen == nullptr || x509_new == nullptr || x509_free == nullptr || pkey_free == nullptr ||
          set_version == nullptr || get_serial == nullptr || integer_set == nullptr || not_before == nullptr ||
          not_after == nullptr || gmtime_adj == nullptr || set_pubkey == nullptr || name_new == nullptr ||
          name_free == nullptr || set_subject == nullptr ||
          add_entry == nullptr || set_issuer == nullptr || sign == nullptr || sha256 == nullptr ||
          write_pem == nullptr) {
         printf("a function of libssl is missing\n");
         dlclose(ssl);
         return false;
      }

      bool ok = false;
      EVP_PKEY *pkey = keygen(nullptr, nullptr, "RSA", static_cast<size_t>(2048));
      X509 *cert = x509_new();
      X509_NAME *name = name_new();
      if (pkey != nullptr && cert != nullptr && name != nullptr) {
         const std::string ou(ou_length, 'f');
         // valid for two years, longer than the default certificate lifetime: the certificate needs no renewal,
         // so the product reaches the check whether the key belongs to it
         ok = set_version(cert, 2) == 1 && integer_set(get_serial(cert), 1) == 1 &&
              gmtime_adj(not_before(cert), 0) != nullptr &&
              gmtime_adj(not_after(cert), 2L * 365 * 86400) != nullptr &&
              set_pubkey(cert, pkey) == 1 &&
              add_entry(name, NID_organizationalUnitName, V_ASN1_UTF8STRING,
                        reinterpret_cast<const unsigned char *>(ou.c_str()), static_cast<int>(ou.size()), -1,
                        0) == 1 &&
              add_entry(name, NID_commonName, V_ASN1_UTF8STRING,
                        reinterpret_cast<const unsigned char *>(short_hostname.c_str()),
                        static_cast<int>(short_hostname.size()), -1, 0) == 1 &&
              set_subject(cert, name) == 1 && set_issuer(cert, name) == 1 && sign(cert, pkey, sha256()) > 0;
         if (ok) {
            FILE *fp = fopen(path.c_str(), "w");
            ok = fp != nullptr && write_pem(fp, cert) == 1;
            if (fp != nullptr) {
               ok = fclose(fp) == 0 && ok;
            }
         }
      }
      if (name != nullptr) {
         name_free(name);
      }
      if (cert != nullptr) {
         x509_free(cert);
      }
      if (pkey != nullptr) {
         pkey_free(pkey);
      }
      dlclose(ssl);
      return ok;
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
 * @brief Checks that a daemon refuses the certificate file of another installation and leaves it alone
 * @param ou_length the length of the OU of the foreign certificate
 * @param id_refused CHECK id: creating the context fails
 * @param id_kept CHECK id: the foreign certificate file is unchanged
 * @return nothing
 */
static void
check_foreign_certificate(const std::size_t ou_length, const int id_refused, const int id_kept) {
   std::string error;
   const std::filesystem::path cert_path = work_dir / "certs" / "qmaster.pem";

   // our own certificate and key
   OpenSSL::OpenSSLContext *server = create_file_server(short_hostname, error);
   delete server;

   const bool written = write_foreign_certificate(cert_path, ou_length);
   if (!written) {
      printf("cannot write a certificate with an OU of %zu characters\n", ou_length);
   }
   const std::string foreign_cert = read_file(cert_path);

   server = create_file_server(short_hostname, error);
   if (server != nullptr) {
      printf("the certificate with an OU of %zu characters was taken as our own\n", ou_length);
   } else {
      printf("refused: %s\n", error.c_str());
   }
   CHECK(id_refused, "a daemon refuses the certificate of another installation",
         written && !foreign_cert.empty() && server == nullptr);
   CHECK(id_kept, "the certificate file of the other installation is left unchanged",
         written && !foreign_cert.empty() && read_file(cert_path) == foreign_cert);
   delete server;

   // the next scenario starts with our own certificate again
   std::error_code ec;
   std::filesystem::remove(cert_path, ec);
}

/**
 * @brief The certificate of another installation with an OU of usual length is refused (CS-2487)
 * @return nothing
 */
static void
test_foreign_certificate() {
   check_foreign_certificate(100, 40, 41);
}

/**
 * @brief The certificate of another installation with an OU of 300 characters is refused as well (CS-3575)
 *
 * The OU was read into a buffer of 256 bytes; a longer one was dropped, the certificate looked unmarked, was taken
 * as ours and replaced together with the key when the keys did not match.
 *
 * @return nothing
 */
static void
test_foreign_certificate_long_ou() {
   check_foreign_certificate(300, 50, 51);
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

   std::string ssl_error;
   if (!OpenSSL::initialize(ssl_error)) {
      printf("cannot initialize OpenSSL: %s\n", ssl_error.c_str());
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
      {"TLSNAME-05", "the certificate file of another installation (CS-2487)",
       "a daemon does not take or replace a certificate whose OU names another installation",
       {"create a file based server context", "replace its certificate by one of another installation with an "
        "OU of 100 characters and another key", "create the server context again"},
       "creating the context fails, the certificate file is unchanged",
       {}, {40, 41}, test_foreign_certificate},
      {"TLSNAME-06", "the certificate file of another installation with a long OU (CS-3575)",
       "an OU of 256 characters and more marks a certificate of another installation as well",
       {"create a file based server context", "replace its certificate by one of another installation with an "
        "OU of 300 characters and another key", "create the server context again"},
       "creating the context fails, the certificate file is unchanged",
       {}, {50, 51}, test_foreign_certificate_long_ou},
   });

   std::error_code ec;
   std::filesystem::remove_all(work_dir, ec);
   OpenSSL::cleanup();
   return ret;
}
