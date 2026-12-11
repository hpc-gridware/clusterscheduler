/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2025-2026 HPC-Gridware GmbH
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
 * @brief Implementation of the TLS support declared in ocs_OpenSSL.h
 *
 * Resolves the libssl entry points with `dlsym`, then builds contexts and
 * connections on top of them. Also generates a self-signed certificate and key
 * when none is present, which is why so much of this file is X509 handling
 * rather than transport code.
 */

#include <filesystem>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <system_error>
#include <sys/stat.h>
#include <dlfcn.h>
#include <libgen.h>

#include "uti/msg_utilib.h"
#include "uti/ocs_Bootstrap.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/sge_component.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_bootstrap_env.h"
#include "uti/sge_string.h"
#include "uti/ocs_strerror.h"

#include "ocs_OpenSSL.h"

#if defined(OCS_WITH_OPENSSL)

namespace ocs::uti {
   // static members
   void *OpenSSL::libssl_handle = nullptr;

   /**
    * @brief Name of the loaded libssl.
    *
    * A function-local static instead of a static data member. libuti is linked statically into
    * the executables and into the shared libraries they load (e.g. the spooling libraries). A
    * static data member with a destructor is defined in each of them; the executable's
    * definition interposes the others, but every module registers its destructor for it, so the
    * one object is destroyed several times at exit. A function-local static is constructed by
    * the copy of the function which runs, and only that copy registers its destructor.
    *
    * @return the name, empty while no libssl is loaded
    */
   std::string &OpenSSL::libssl_name() {
      static std::string name;
      return name;
   }

   /**
    * @brief OpenSSL version reported by the loaded libssl.
    *
    * A function-local static instead of a static data member, see libssl_name().
    *
    * @return the version, empty while no libssl is loaded
    */
   std::string &OpenSSL::libssl_version() {
      static std::string version;
      return version;
   }

   /**
    * @brief Contexts which are no longer used, but still have connections.
    *
    * A function-local static instead of a static data member, see OpenSSL::libssl_name().
    *
    * @return the contexts waiting to be deleted
    */
   std::vector<OpenSSL::OpenSSLContext *> &OpenSSL::OpenSSLContext::contexts_to_delete() {
      static std::vector<OpenSSLContext *> contexts;
      return contexts;
   }

   /**
    * @brief The mutex of the deletion list and of the connection counts of all contexts (CS-3467)
    *
    * Handles are destroyed and connections closed by different threads; the list and the counts are only used under
    * this mutex. Contexts are deleted after it is released.
    *
    * @return the mutex
    */
   std::mutex &OpenSSL::OpenSSLContext::deletion_mutex() {
      static std::mutex mutex;
      return mutex;
   }

   /**
    * @brief Take the contexts marked for deletion that no connection uses any more out of the deletion list
    * @param lock the caller's guard of deletion_mutex()
    * @return the contexts; the caller deletes them after releasing the mutex
    */
   std::vector<OpenSSL::OpenSSLContext *>
   OpenSSL::OpenSSLContext::take_unused_contexts([[maybe_unused]] const std::lock_guard<std::mutex> &lock) {
      std::vector<OpenSSLContext *> unused;
      std::vector<OpenSSLContext *> &marked = contexts_to_delete();
      for (auto it = marked.begin(); it != marked.end();) {
         if ((*it)->connection_count == 0) {
            unused.push_back(*it);
            it = marked.erase(it);
         } else {
            ++it;
         }
      }
      return unused;
   }

   /**
    * @brief Register one more connection using this context, under deletion_mutex()
    * @return nothing
    */
   void OpenSSL::OpenSSLContext::inc_connection_count() {
      const std::lock_guard<std::mutex> lock(deletion_mutex());
      ++connection_count;
   }

   /**
    * @brief Drop one connection under deletion_mutex(), then delete the marked contexts left without users
    * @return nothing
    */
   void OpenSSL::OpenSSLContext::dec_connection_count() {
      {
         const std::lock_guard<std::mutex> lock(deletion_mutex());
         --connection_count;
      }
      // another thread may delete this context from here on: only the static function is called, no member is used
      delete_no_longer_used_contexts();
   }

   ASN1_INTEGER_set_func_t OpenSSL::ASN1_INTEGER_set_func = nullptr;
   ASN1_STRING_get0_data_func_t OpenSSL::ASN1_STRING_get0_data_func = nullptr;
   ASN1_STRING_length_func_t OpenSSL::ASN1_STRING_length_func = nullptr;
   ASN1_TIME_diff_func_t OpenSSL::ASN1_TIME_diff_func = nullptr;
   BIO_free_func_t OpenSSL::BIO_free_func = nullptr;
   BIO_new_func_t OpenSSL::BIO_new_func = nullptr;
   BIO_number_written_func_t OpenSSL::BIO_number_written_func = nullptr;
   BIO_read_func_t OpenSSL::BIO_read_func = nullptr;
   BIO_s_mem_func_t OpenSSL::BIO_s_mem_func = nullptr;
   ERR_clear_error_func_t OpenSSL::ERR_clear_error_func = nullptr;
   ERR_get_error_func_t OpenSSL::ERR_get_error_func = nullptr;
   ERR_reason_error_string_func_t OpenSSL::ERR_reason_error_string_func = nullptr;
   EVP_PKEY_free_func_t OpenSSL::EVP_PKEY_free_func = nullptr;
   EVP_PKEY_Q_keygen_func_t OpenSSL::EVP_PKEY_Q_keygen_func = nullptr;
   EVP_sha256_func_t OpenSSL::EVP_sha256_func = nullptr;
   OPENSSL_init_ssl_func_t OpenSSL::OPENSSL_init_ssl_func = nullptr;
   OpenSSL_version_func_t OpenSSL::OpenSSL_version_func = nullptr;
   PEM_read_X509_func_t OpenSSL::PEM_read_X509_func = nullptr;
   PEM_read_PrivateKey_func_t OpenSSL::PEM_read_PrivateKey_func = nullptr;
   X509_check_private_key_func_t OpenSSL::X509_check_private_key_func = nullptr;
   X509_NAME_ENTRY_get_data_func_t OpenSSL::X509_NAME_ENTRY_get_data_func = nullptr;
   X509_NAME_get_entry_func_t OpenSSL::X509_NAME_get_entry_func = nullptr;
   X509_NAME_get_index_by_NID_func_t OpenSSL::X509_NAME_get_index_by_NID_func = nullptr;
   PEM_write_PrivateKey_func_t OpenSSL::PEM_write_PrivateKey_func = nullptr;
   PEM_write_X509_func_t OpenSSL::PEM_write_X509_func = nullptr;
   PEM_write_bio_X509_func_t OpenSSL::PEM_write_bio_X509_func = nullptr;
   SSL_CTX_free_func_t OpenSSL::SSL_CTX_free_func = nullptr;
   SSL_CTX_get0_certificate_func_t OpenSSL::SSL_CTX_get0_certificate_func = nullptr;
   SSL_CTX_load_verify_locations_func_t OpenSSL::SSL_CTX_load_verify_locations_func = nullptr;
   SSL_CTX_new_func_t OpenSSL::SSL_CTX_new_func = nullptr;
   SSL_CTX_set_verify_func_t OpenSSL::SSL_CTX_set_verify_func = nullptr;
   SSL_CTX_use_PrivateKey_file_func_t OpenSSL::SSL_CTX_use_PrivateKey_file_func = nullptr;
   SSL_CTX_use_PrivateKey_func_t OpenSSL::SSL_CTX_use_PrivateKey_func = nullptr;
   SSL_CTX_use_certificate_chain_file_func_t OpenSSL::SSL_CTX_use_certificate_chain_file_func = nullptr;
   SSL_CTX_use_certificate_func_t OpenSSL::SSL_CTX_use_certificate_func = nullptr;
   SSL_accept_func_t OpenSSL::SSL_accept_func = nullptr;
   SSL_connect_func_t OpenSSL::SSL_connect_func = nullptr;
   SSL_ctrl_func_t OpenSSL::SSL_ctrl_func = nullptr;
   SSL_free_func_t OpenSSL::SSL_free_func = nullptr;
   SSL_get_error_func_t OpenSSL::SSL_get_error_func = nullptr;
   SSL_is_init_finished_func_t OpenSSL::SSL_is_init_finished_func = nullptr;
   SSL_new_func_t OpenSSL::SSL_new_func = nullptr;
   SSL_read_func_t OpenSSL::SSL_read_func = nullptr;
#if OPENSSL_VERSION_MAJOR >= 4
   SSL_set1_dnsname_func_t OpenSSL::SSL_set1_dnsname_func = nullptr;
#else
   SSL_set1_host_func_t OpenSSL::SSL_set1_host_func = nullptr;
#endif
   SSL_set_fd_func_t OpenSSL::SSL_set_fd_func = nullptr;
   SSL_shutdown_func_t OpenSSL::SSL_shutdown_func = nullptr;
   SSL_write_func_t OpenSSL::SSL_write_func = nullptr;
   TLS_client_method_func_t OpenSSL::TLS_client_method_func = nullptr;
   TLS_server_method_func_t OpenSSL::TLS_server_method_func = nullptr;
   X509_NAME_add_entry_by_txt_func_t OpenSSL::X509_NAME_add_entry_by_txt_func = nullptr;
   X509_NAME_free_func_t OpenSSL::X509_NAME_free_func = nullptr;
   X509_NAME_new_func_t OpenSSL::X509_NAME_new_func = nullptr;
   X509_free_func_t OpenSSL::X509_free_func = nullptr;
   X509_get0_notAfter_func_t OpenSSL::X509_get0_notAfter_func = nullptr;
   X509_get_serialNumber_func_t OpenSSL::X509_get_serialNumber_func = nullptr;
   X509_get_subject_name_func_t OpenSSL::X509_get_subject_name_func = nullptr;
   X509_getm_notAfter_func_t OpenSSL::X509_getm_notAfter_func = nullptr;
   X509_getm_notBefore_func_t OpenSSL::X509_getm_notBefore_func = nullptr;
   X509_gmtime_adj_func_t OpenSSL::X509_gmtime_adj_func = nullptr;
   X509_new_func_t OpenSSL::X509_new_func = nullptr;
   X509_set_issuer_name_func_t OpenSSL::X509_set_issuer_name_func = nullptr;
   X509_set_pubkey_func_t OpenSSL::X509_set_pubkey_func = nullptr;
   X509_set_subject_name_func_t OpenSSL::X509_set_subject_name_func = nullptr;
   X509_set_version_func_t OpenSSL::X509_set_version_func = nullptr;
   X509_sign_func_t OpenSSL::X509_sign_func = nullptr;
   X509V3_EXT_nconf_nid_func_t OpenSSL::X509V3_EXT_nconf_nid_func = nullptr;
   X509V3_set_ctx_func_t OpenSSL::X509V3_set_ctx_func = nullptr;
   X509_EXTENSION_free_func_t OpenSSL::X509_EXTENSION_free_func = nullptr;
   X509_add_ext_func_t OpenSSL::X509_add_ext_func = nullptr;
   X509_check_host_func_t OpenSSL::X509_check_host_func = nullptr;

   /**
    * @brief Initializes the OpenSSL library by loading libssl and resolving all required functions.
    *
    * This function dynamically loads the OpenSSL shared library and resolves all necessary
    * function pointers for SSL/TLS operations. It can only be called once; later calls will
    * fail with an error.
    *
    * libssl.so.4 is preferred over libssl.so.3 (libssl.4.dylib and libssl.3.dylib on macOS).
    * When built with the OpenSSL 4 headers, only libssl.so.4 is loaded.
    * If one of them is already loaded into the process, e.g. by libpq, then this one is used,
    * so that the process does not hold two OpenSSL versions. The loaded library and the
    * OpenSSL version are stored for log_library_info().
    *
    * The function loads and resolves symbols for:
    * - ASN1 operations (time, integer handling)
    * - BIO operations (memory buffers, I/O)
    * - BIGNUM operations
    * - Error handling functions
    * - EVP (envelope) operations for keys and digests
    * - PEM file I/O
    * - key generation
    * - SSL/TLS context and connection operations
    * - X.509 certificate operations
    *
    * @param error_dstr Output parameter for error messages. Will be populated if initialization fails.
    *
    * @return true if initialization succeeded, false otherwise
    *
    * @note This function must be called before any other OpenSSL wrapper functions.
    * @note If initialization fails, all allocated resources are automatically cleaned up.
    * @see cleanup()
    */

   // static methods
   bool OpenSSL::initialize(dstring *error_dstr) {
      DENTER(TOP_LAYER);

      bool ret = true;

      // initialize only once
      if (ret && libssl_handle != nullptr) {
         sge_dstring_sprintf(error_dstr, SFNMAX, MSG_OPENSSL_ALREADY_INITIALIZED);
         ret = false;
      }

      // Load the shared library and the required functions
      const char *libssl = nullptr;
      if (ret) {
         // built with the OpenSSL 4 headers, we might use functions which OpenSSL 3 does not have
#if OPENSSL_VERSION_MAJOR >= 4
#if defined(DARWIN)
         const char *libssl_names[] = {"libssl.4.dylib"};
#else
         const char *libssl_names[] = {"libssl.so.4"};
#endif
#else
#if defined(DARWIN)
         const char *libssl_names[] = {"libssl.4.dylib", "libssl.3.dylib"};
#else
         const char *libssl_names[] = {"libssl.so.4", "libssl.so.3"};
#endif
#endif
         // use a libssl which is already loaded into the process
         for (const char *name : libssl_names) {
            libssl_handle = dlopen(name, RTLD_LAZY | RTLD_NOLOAD);
            if (libssl_handle != nullptr) {
               libssl = name;
               break;
            }
         }

         // otherwise load the newest one which is installed
         if (libssl_handle == nullptr) {
            std::string names;
            std::string errors;
            for (const char *name : libssl_names) {
               libssl_handle = dlopen(name, RTLD_LAZY);
               if (libssl_handle != nullptr) {
                  libssl = name;
                  break;
               }
               if (!names.empty()) {
                  names += ", ";
                  errors += "; ";
               }
               names += name;
               errors += dlerror();
            }
            if (libssl_handle == nullptr) {
               sge_dstring_sprintf(error_dstr, MSG_OPENSSL_OPEN_LIB_SS, names.c_str(),
                                   errors.c_str());
               ret = false;
            }
         }
      }

      // load the functions
      const char *func;
      if (ret) {
         func = "ASN1_INTEGER_set";
         ASN1_INTEGER_set_func = reinterpret_cast<ASN1_INTEGER_set_func_t>(dlsym(libssl_handle, func));
         if (ASN1_INTEGER_set_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "ASN1_STRING_get0_data";
         ASN1_STRING_get0_data_func =
               reinterpret_cast<ASN1_STRING_get0_data_func_t>(dlsym(libssl_handle, func));
         if (ASN1_STRING_get0_data_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "ASN1_STRING_length";
         ASN1_STRING_length_func =
               reinterpret_cast<ASN1_STRING_length_func_t>(dlsym(libssl_handle, func));
         if (ASN1_STRING_length_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "ASN1_TIME_diff";
         ASN1_TIME_diff_func = reinterpret_cast<ASN1_TIME_diff_func_t>(dlsym(libssl_handle, func));
         if (ASN1_TIME_diff_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "BIO_free";
         BIO_free_func = reinterpret_cast<BIO_free_func_t>(dlsym(libssl_handle, func));
         if (BIO_free_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "BIO_new";
         BIO_new_func = reinterpret_cast<BIO_new_func_t>(dlsym(libssl_handle, func));
         if (BIO_new_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "BIO_number_written";
         BIO_number_written_func = reinterpret_cast<BIO_number_written_func_t>(dlsym(libssl_handle, func));
         if (BIO_number_written_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "BIO_read";
         BIO_read_func = reinterpret_cast<BIO_read_func_t>(dlsym(libssl_handle, func));
         if (BIO_read_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "BIO_s_mem";
         BIO_s_mem_func = reinterpret_cast<BIO_s_mem_func_t>(dlsym(libssl_handle, func));
         if (BIO_s_mem_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "ERR_clear_error";
         ERR_clear_error_func = reinterpret_cast<ERR_clear_error_func_t>(dlsym(libssl_handle, func));
         if (ERR_clear_error_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "ERR_get_error";
         ERR_get_error_func = reinterpret_cast<ERR_get_error_func_t>(dlsym(libssl_handle, func));
         if (ERR_get_error_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "ERR_reason_error_string";
         ERR_reason_error_string_func = reinterpret_cast<ERR_reason_error_string_func_t>(dlsym(libssl_handle, func));
         if (ERR_reason_error_string_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "EVP_PKEY_free";
         EVP_PKEY_free_func = reinterpret_cast<EVP_PKEY_free_func_t>(dlsym(libssl_handle, func));
         if (EVP_PKEY_free_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "EVP_PKEY_Q_keygen";
         EVP_PKEY_Q_keygen_func =
               reinterpret_cast<EVP_PKEY_Q_keygen_func_t>(dlsym(libssl_handle, func));
         if (EVP_PKEY_Q_keygen_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "EVP_sha256";
         EVP_sha256_func = reinterpret_cast<EVP_sha256_func_t>(dlsym(libssl_handle, func));
         if (EVP_sha256_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "OPENSSL_init_ssl";
         OPENSSL_init_ssl_func = reinterpret_cast<OPENSSL_init_ssl_func_t>(dlsym(libssl_handle, func));
         if (OPENSSL_init_ssl_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "OpenSSL_version";
         OpenSSL_version_func =
               reinterpret_cast<OpenSSL_version_func_t>(dlsym(libssl_handle, func));
         if (OpenSSL_version_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "PEM_read_X509";
         PEM_read_X509_func = reinterpret_cast<PEM_read_X509_func_t>(dlsym(libssl_handle, func));
         if (PEM_read_X509_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "PEM_read_PrivateKey";
         PEM_read_PrivateKey_func = reinterpret_cast<PEM_read_PrivateKey_func_t>(dlsym(libssl_handle, func));
         if (PEM_read_PrivateKey_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_check_private_key";
         X509_check_private_key_func = reinterpret_cast<X509_check_private_key_func_t>(dlsym(libssl_handle, func));
         if (X509_check_private_key_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_NAME_ENTRY_get_data";
         X509_NAME_ENTRY_get_data_func =
               reinterpret_cast<X509_NAME_ENTRY_get_data_func_t>(dlsym(libssl_handle, func));
         if (X509_NAME_ENTRY_get_data_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_NAME_get_entry";
         X509_NAME_get_entry_func =
               reinterpret_cast<X509_NAME_get_entry_func_t>(dlsym(libssl_handle, func));
         if (X509_NAME_get_entry_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_NAME_get_index_by_NID";
         X509_NAME_get_index_by_NID_func =
               reinterpret_cast<X509_NAME_get_index_by_NID_func_t>(dlsym(libssl_handle, func));
         if (X509_NAME_get_index_by_NID_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "PEM_write_PrivateKey";
         PEM_write_PrivateKey_func = reinterpret_cast<PEM_write_PrivateKey_func_t>(dlsym(libssl_handle, func));
         if (PEM_write_PrivateKey_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "PEM_write_X509";
         PEM_write_X509_func = reinterpret_cast<PEM_write_X509_func_t>(dlsym(libssl_handle, func));
         if (PEM_write_X509_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "PEM_write_bio_X509";
         PEM_write_bio_X509_func = reinterpret_cast<PEM_write_bio_X509_func_t>(dlsym(libssl_handle, func));
         if (PEM_write_bio_X509_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_CTX_free";
         SSL_CTX_free_func = reinterpret_cast<SSL_CTX_free_func_t>(dlsym(libssl_handle, func));
         if (SSL_CTX_free_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_CTX_get0_certificate";
         SSL_CTX_get0_certificate_func = reinterpret_cast<SSL_CTX_get0_certificate_func_t>(dlsym(libssl_handle, func));
         if (SSL_CTX_get0_certificate_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_CTX_load_verify_locations";
         SSL_CTX_load_verify_locations_func = reinterpret_cast<SSL_CTX_load_verify_locations_func_t>(dlsym(libssl_handle, func));
         if (SSL_CTX_load_verify_locations_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_CTX_new";
         SSL_CTX_new_func = reinterpret_cast<SSL_CTX_new_func_t>(dlsym(libssl_handle, func));
         if (SSL_CTX_new_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_CTX_set_verify";
         SSL_CTX_set_verify_func = reinterpret_cast<SSL_CTX_set_verify_func_t>(dlsym(libssl_handle, func));
         if (SSL_CTX_set_verify_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_CTX_use_certificate";
         SSL_CTX_use_certificate_func = reinterpret_cast<SSL_CTX_use_certificate_func_t>(dlsym(libssl_handle, func));
         if (SSL_CTX_use_certificate_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_CTX_use_certificate_chain_file";
         SSL_CTX_use_certificate_chain_file_func = reinterpret_cast<SSL_CTX_use_certificate_chain_file_func_t>(dlsym(libssl_handle, func));
         if (SSL_CTX_use_certificate_chain_file_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_CTX_use_PrivateKey";
         SSL_CTX_use_PrivateKey_func = reinterpret_cast<SSL_CTX_use_PrivateKey_func_t>(dlsym(libssl_handle, func));
         if (SSL_CTX_use_PrivateKey_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_CTX_use_PrivateKey_file";
         SSL_CTX_use_PrivateKey_file_func = reinterpret_cast<SSL_CTX_use_PrivateKey_file_func_t>(dlsym(libssl_handle, func));
         if (SSL_CTX_use_PrivateKey_file_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_accept";
         SSL_accept_func = reinterpret_cast<SSL_accept_func_t>(dlsym(libssl_handle, func));
         if (SSL_accept_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_connect";
         SSL_connect_func = reinterpret_cast<SSL_connect_func_t>(dlsym(libssl_handle, func));
         if (SSL_connect_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_ctrl";
         SSL_ctrl_func = reinterpret_cast<SSL_ctrl_func_t>(dlsym(libssl_handle, func));
         if (SSL_ctrl_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_free";
         SSL_free_func = reinterpret_cast<SSL_free_func_t>(dlsym(libssl_handle, func));
         if (SSL_free_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_get_error";
         SSL_get_error_func = reinterpret_cast<SSL_get_error_func_t>(dlsym(libssl_handle, func));
         if (SSL_get_error_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_is_init_finished";
         SSL_is_init_finished_func =
            reinterpret_cast<SSL_is_init_finished_func_t>(dlsym(libssl_handle, func));
         if (SSL_is_init_finished_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_new";
         SSL_new_func = reinterpret_cast<SSL_new_func_t>(dlsym(libssl_handle, func));
         if (SSL_new_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_read";
         SSL_read_func = reinterpret_cast<SSL_read_func_t>(dlsym(libssl_handle, func));
         if (SSL_read_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
#if OPENSSL_VERSION_MAJOR >= 4
      if (ret) {
         func = "SSL_set1_dnsname";
         SSL_set1_dnsname_func =
               reinterpret_cast<SSL_set1_dnsname_func_t>(dlsym(libssl_handle, func));
         if (SSL_set1_dnsname_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
#else
      if (ret) {
         func = "SSL_set1_host";
         SSL_set1_host_func = reinterpret_cast<SSL_set1_host_func_t>(dlsym(libssl_handle, func));
         if (SSL_set1_host_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
#endif
      if (ret) {
         func = "SSL_set_fd";
         SSL_set_fd_func = reinterpret_cast<SSL_set_fd_func_t>(dlsym(libssl_handle, func));
         if (SSL_set_fd_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_shutdown";
         SSL_shutdown_func = reinterpret_cast<SSL_shutdown_func_t>(dlsym(libssl_handle, func));
         if (SSL_shutdown_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "SSL_write";
         SSL_write_func = reinterpret_cast<SSL_write_func_t>(dlsym(libssl_handle, func));
         if (SSL_write_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "TLS_client_method";
         TLS_client_method_func = reinterpret_cast<TLS_client_method_func_t>(dlsym(libssl_handle, func));
         if (TLS_client_method_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "TLS_server_method";
         TLS_server_method_func = reinterpret_cast<TLS_server_method_func_t>(dlsym(libssl_handle, func));
         if (TLS_server_method_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_free";
         X509_free_func = reinterpret_cast<X509_free_func_t>(dlsym(libssl_handle, func));
         if (X509_free_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_get0_notAfter";
         X509_get0_notAfter_func = reinterpret_cast<X509_get0_notAfter_func_t>(dlsym(libssl_handle, func));
         if (X509_get0_notAfter_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_get_serialNumber";
         X509_get_serialNumber_func = reinterpret_cast<X509_get_serialNumber_func_t>(dlsym(libssl_handle, func));
         if (X509_get_serialNumber_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_get_subject_name";
         X509_get_subject_name_func = reinterpret_cast<X509_get_subject_name_func_t>(dlsym(libssl_handle, func));
         if (X509_get_subject_name_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_getm_notAfter";
         X509_getm_notAfter_func = reinterpret_cast<X509_getm_notAfter_func_t>(dlsym(libssl_handle, func));
         if (X509_getm_notAfter_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_getm_notBefore";
         X509_getm_notBefore_func = reinterpret_cast<X509_getm_notBefore_func_t>(dlsym(libssl_handle, func));
         if (X509_getm_notBefore_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_gmtime_adj";
         X509_gmtime_adj_func = reinterpret_cast<X509_gmtime_adj_func_t>(dlsym(libssl_handle, func));
         if (X509_gmtime_adj_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_NAME_add_entry_by_txt";
         X509_NAME_add_entry_by_txt_func = reinterpret_cast<X509_NAME_add_entry_by_txt_func_t>(dlsym(libssl_handle, func));
         if (X509_NAME_add_entry_by_txt_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_NAME_free";
         X509_NAME_free_func = reinterpret_cast<X509_NAME_free_func_t>(dlsym(libssl_handle, func));
         if (X509_NAME_free_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_NAME_new";
         X509_NAME_new_func = reinterpret_cast<X509_NAME_new_func_t>(dlsym(libssl_handle, func));
         if (X509_NAME_new_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_new";
         X509_new_func = reinterpret_cast<X509_new_func_t>(dlsym(libssl_handle, func));
         if (X509_new_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_set_issuer_name";
         X509_set_issuer_name_func = reinterpret_cast<X509_set_issuer_name_func_t>(dlsym(libssl_handle, func));
         if (X509_set_issuer_name_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_set_pubkey";
         X509_set_pubkey_func = reinterpret_cast<X509_set_pubkey_func_t>(dlsym(libssl_handle, func));
         if (X509_set_pubkey_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_set_subject_name";
         X509_set_subject_name_func =
               reinterpret_cast<X509_set_subject_name_func_t>(dlsym(libssl_handle, func));
         if (X509_set_subject_name_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_set_version";
         X509_set_version_func = reinterpret_cast<X509_set_version_func_t>(dlsym(libssl_handle, func));
         if (X509_set_version_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_sign";
         X509_sign_func = reinterpret_cast<X509_sign_func_t>(dlsym(libssl_handle, func));
         if (X509_sign_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509V3_EXT_nconf_nid";
         X509V3_EXT_nconf_nid_func =
               reinterpret_cast<X509V3_EXT_nconf_nid_func_t>(dlsym(libssl_handle, func));
         if (X509V3_EXT_nconf_nid_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509V3_set_ctx";
         X509V3_set_ctx_func = reinterpret_cast<X509V3_set_ctx_func_t>(dlsym(libssl_handle, func));
         if (X509V3_set_ctx_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_EXTENSION_free";
         X509_EXTENSION_free_func =
               reinterpret_cast<X509_EXTENSION_free_func_t>(dlsym(libssl_handle, func));
         if (X509_EXTENSION_free_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_add_ext";
         X509_add_ext_func = reinterpret_cast<X509_add_ext_func_t>(dlsym(libssl_handle, func));
         if (X509_add_ext_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "X509_check_host";
         X509_check_host_func =
               reinterpret_cast<X509_check_host_func_t>(dlsym(libssl_handle, func));
         if (X509_check_host_func == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }

      if (ret) {
         // this should actually not be necessary unless we want to change the default settings
         if (!OPENSSL_init_ssl_func(0, nullptr)) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_INIT_FAILED);
            ret = false;
         }
      }

      if (ret) {
         libssl_name() = libssl;
         libssl_version() = OpenSSL_version_func(OPENSSL_VERSION);
         DPRINTF("loaded %s, %s\n", libssl_name().c_str(), libssl_version().c_str());
      }

      // if the initialization failed, free everything again
      if (!ret) {
         cleanup();
      }

      DRETURN(ret);
   }

   /**
    * @brief Cleans up and unloads the OpenSSL library.
    *
    * This function closes the dynamically loaded libssl shared library handle
    * and sets it to nullptr. After calling this function, no OpenSSL operations
    * can be performed until initialize() is called again.
    *
    * @see initialize()
    */
   void OpenSSL::cleanup() {
      DENTER(TOP_LAYER);
      // close the library
      if (libssl_handle != nullptr) {
         dlclose(libssl_handle);
         libssl_handle = nullptr;
      }
      libssl_name().clear();
      libssl_version().clear();
      DRETURN_VOID;
   }

   /**
    * @brief Logs the loaded libssl and the OpenSSL version.
    *
    * Daemons call this function once at startup, when their messages file is set. The library
    * is loaded before the daemon knows its messages file and its configured loglevel, therefore
    * initialize() cannot log it. The message is logged independent of the configured loglevel.
    * If OpenSSL is not initialized, nothing is logged.
    *
    * @see initialize()
    */
   void OpenSSL::log_library_info() {
      DENTER(TOP_LAYER);
      if (libssl_handle != nullptr) {
         int old_ll = log_state_get_log_level();
         log_state_set_log_level(LOG_INFO);
         INFO(MSG_OPENSSL_LOADED_LIB_SS, libssl_name().c_str(), libssl_version().c_str());
         log_state_set_log_level(old_ll);
      }
      DRETURN_VOID;
   }

   /**
    * @brief Get OpenSSL error message
    *
    * Retrieves the currently valid OpenSSL error via ERR_get_error() and the corresponding error
    * message. If the error message is nullptr (there was no error reported by OpenSSL?),
    * then return a static string.
    *
    * @return the OpenSSL error message or "not an OpenSSL error"
    */
   const char *OpenSSL::get_error_message() {
      const char *ret = ERR_reason_error_string_func(ERR_get_error_func());
      if (ret == nullptr) {
         ret = "not an OpenSSL error";
      }
      return ret;
   }

   /**
    * @brief Constructs the filesystem path for storing an SSL certificate.
    *
    * This function builds the path where an SSL certificate should be stored based on
    * whether it's for a daemon or a user process. The path format depends on the home_dir parameter:
    *
    * - For daemons (home_dir == nullptr):
    *   $SGE_ROOT/$SGE_CELL/common/certs/component_hostname.pem
    *
    * - For user processes we currently generate certificates and key on the fly and only in memory.
    *   Once we implement CS-1576 cache the per-user certificate used by qrsh for the IJS connection,
    *   we will store certificates and keys in the user's homedirectory, in directories below a
    *   `.ocs` directory, e.g., $HOME/.ocs/certs/component_hostname.pem
    *
    * @param cert_path Output parameter that will contain the constructed path
    * @param home_dir Home directory for user certificates, or nullptr for daemon certificates
    * @param hostname The hostname to include in the certificate filename
    * @param comp_name The component name (e.g., "qmaster", "execd") to include in the filename
    *
    * @return true if the path was successfully constructed, false if required parameters are nullptr
    *
    * @note The actual directory may not exist yet; this function only constructs the path string.
    * @see build_key_path()
    */
#define PER_USER_AND_HOST_CERTS
   /**
    * @brief Build the path a component's certificate is stored at
    *
    * @param[out] cert_path receives the path
    * @param home_dir the user's home directory, or nullptr for a daemon
    * @param hostname host name to embed in the file name
    * @param comp_name component name to embed in the file name, e.g. `qmaster`
    * @return true when a path could be built
    */
   bool OpenSSL::build_cert_path(std::string &cert_path, const char *home_dir, const char *hostname, const char *comp_name) {
      DENTER(TOP_LAYER);
      bool ret = true;
      // need info
      // -> daemon or user certificate?
      //    -> daemon: $SGE_ROOT/$SGE_CELL/common/certs/hostname.pem
      //    -> with CS-1576: user: $HOME/.ocs/certs/hostname.pem OR $HOME/.ocs/certs/cert.pem
      if (hostname == nullptr || comp_name == nullptr) {
         // @todo use error_dstr
         ret = false;
      } else {
         if (home_dir == nullptr) {
            cert_path = std::string(bootstrap_get_sge_root()) + "/" + std::string(bootstrap_get_sge_cell()) +
               std::string("/common/certs/") + std::string(comp_name) + std::string("_") + std::string(hostname) + std::string(".pem");
         } else {
#if defined(PER_USER_AND_HOST_CERTS)
            cert_path = std::string(home_dir) + std::string("/.ocs/certs/") + std::string(comp_name) + std::string("_") +
               std::string(hostname) + std::string(".pem");
#else
            cert_path = std::string(home_dir) + std::string("/.ocs/certs/") + std::string(comp_name) + std::string(".pem");
#endif
         }
      }
      DRETURN(ret);
   }
   /**
    * @brief Constructs the filesystem path for storing an SSL private key.
    *
    * This function builds the path where an SSL private key should be stored based on
    * whether it's for a daemon or a user process. The path format depends on the home_dir parameter:
    *
    * - For daemons (home_dir == nullptr):
    *   `/var/lib/ocs/<port>/<cell>/private/component_hostname.pem`
    *   If port is 0, it's omitted from the path.
    *
    * - For user processes we currently generate the certificates and keys on the fly and only in memory.
    *   Once we implement CS-1576 cache the per-user certificate used by qrsh for the IJS connection,
    *   we will store certificates and keys in the user's homedirectory, in directories below a
    *   `.ocs` directory, e.g., $HOME/.ocs/private/component_hostname.pem
    *
    * @param key_path Output parameter that will contain the constructed path
    * @param home_dir Home directory for user keys, or nullptr for daemon keys
    * @param hostname The hostname to include in the key filename
    * @param port Port number to include in the path (daemon only), or 0 to omit
    * @param comp_name The component name (e.g., "qmaster", "execd") to include in the filename
    *
    * @return true if a path was successfully constructed, false if required parameters are nullptr
    *
    * @note Private keys are stored in directories with restricted permissions (700).
    * @see build_cert_path()
    */
   bool OpenSSL::build_key_path(std::string &key_path, const char *home_dir, const char *hostname, uint32_t port, const char *comp_name) {
      DENTER(TOP_LAYER);
      bool ret = true;
      // -> daemon or user key?
      //    -> daemon: /var/lib/ocs/<port>/<cell>/private/component_hostname.pem
      //    -> with CS-1576: user: $HOME/.ocs/private/hostname.pem OR $HOME/.ocs/private/key.pem
      if (hostname == nullptr || comp_name == nullptr) {
         // @todo use error_dstr
         ret = false;
      } else {
         if (home_dir == nullptr) {
            // Port AND cell: the port alone does not identify an installation.
            // Two installations on the same host that use the same port - a
            // side-by-side upgrade after the switch over, or a cluster that was
            // reinstalled into a different cell - would otherwise share this
            // file, and the one that did not write it fails to start with
            // "key values mismatch". The predecessor stored below
            // /var/sgeCA/port<port>/<cell> for exactly this reason; the cell
            // was lost when the path was reworked for TLS. See CS-2487.
            key_path = std::string("/var/lib/ocs/");
            if (port != 0) {
               key_path += std::to_string(port) + std::string("/");
            }
            key_path += std::string(bootstrap_get_sge_cell());
            key_path += std::string("/private/") + std::string(comp_name) + std::string("_") + std::string(hostname) + std::string(".pem");
         } else {
#if defined(PER_USER_AND_HOST_CERTS)
            key_path = std::string(home_dir) + std::string("/.ocs/private/") + std::string(comp_name) + std::string("_") + std::string(hostname) + std::string(".pem");
#else
            key_path = std::string(home_dir) + std::string("/.ocs/private/") + std::string(comp_name) + std::string(".pem");
#endif
         }
      }
      DRETURN(ret);
   }

   /**
    * @brief Verifies that certificate and key directories exist, creating them if necessary.
    *
    * This function checks for the existence of directories needed for storing certificates
    * and private keys. If they don't exist, it creates them with appropriate permissions:
    * - Certificate directory: mode 755 (rwxr-xr-x)
    * - Private key directory: mode 700 (rwx------)
    *
    * The function handles user switching appropriately:
    * - For daemon processes, switches between root and admin user as needed
    * - Certificate directories may require admin user permissions (SGE_ROOT might be on NFS)
    * - Key directories require root permissions (/var/lib/ocs)
    *
    * @param switch_user If true, perform user switching between root and admin user
    * @param called_as_root True if the calling process is running as root
    * @param error_dstr Output parameter for error messages
    * @param created_dirs Output parameter, set to true if any directories were created
    *
    * @return true if directories exist or were successfully created, false on error
    */
   bool OpenSSL::OpenSSLContext::verify_create_directories(bool switch_user, bool called_as_root, dstring *error_dstr, bool &created_dirs) const {
      DENTER(TOP_LAYER);
      bool ret = true;

      if (ret) {
         // @todo CS-1530 can we prevent multiple processes from creating the directories?
         //       probably not, but we shouldn't fail on EEXISTS
         std::filesystem::path cert_dir = cert_path.parent_path();
         if (!std::filesystem::exists(cert_dir)) {
            // need to switch to admin user if we are root
            // SGE_ROOT might be on a filesystem where root has no write permissions
            if (switch_user && called_as_root) {
               sge_switch2admin_user();
            }
            std::error_code ec;
            if (!std::filesystem::create_directories(cert_dir, ec)) {
               sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_CREATE_CERT_DIR_SS, cert_dir.c_str(), ec.message().c_str());
               ret = false;
            } else {
               // chmod 755
               std::filesystem::permissions(cert_dir, std::filesystem::perms::owner_all |
                                            std::filesystem::perms::group_read | std::filesystem::perms::group_exec |
                                            std::filesystem::perms::others_read | std::filesystem::perms::others_exec,
                                            ec);
               if (ec) {
                  sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_PERM_CERT_DIR_SS, cert_dir.c_str(), ec.message().c_str());
                  ret = false;
               } else {
                  created_dirs = true;
               }
            }
            if (switch_user && called_as_root) {
               sge_switch2start_user();
            }
         }
      }
      if (ret) {
         // for the key file we need to be root
         // if we are admin user right now, switch to start user (root)
         if (switch_user && !called_as_root) {
            sge_switch2start_user();
         }
         std::filesystem::path key_dir = key_path.parent_path();
         if (!std::filesystem::exists(key_dir)) {
            std::error_code ec;
            if (!std::filesystem::create_directories(key_dir, ec)) {
               sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_CREATE_KEY_DIR_SS, key_dir.c_str(), ec.message().c_str());
               ret = false;
            } else {
               // chmod 700
               std::filesystem::permissions(key_dir, std::filesystem::perms::owner_all, ec);
               if (ec) {
                  sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_PERM_KEY_DIR_SS, key_dir.c_str(), ec.message().c_str());
                  ret = false;
               } else {
                  created_dirs = true;
               }
            }
         }
         if (switch_user && !called_as_root) {
            sge_switch2admin_user();
         }
      }

      DRETURN(ret);
   }

   /**
    * @brief Checks if certificate recreation is required based on the stored renewal time.
    *
    * This is a lightweight check that compares the stored renewal_time against the
    * current time. The renewal_time is typically set when a certificate is created
    * or read, indicating when the certificate should be renewed (usually when 75%
    * of its lifetime has passed).
    *
    * @return true if the certificate has expired or should be renewed, false otherwise
    *
    * @note This version does not read the certificate file; it only checks cached renewal time.
    * @see certificate_recreate_required(dstring*)
    */
   /**
    * @brief "<port>/<cell>" of this installation, taken from the key path.
    *
    * build_key_path() writes /var/lib/ocs/<port>/<cell>/private/<file>, so the
    * two directories above "private" name the installation. Deriving it here
    * keeps the port out of the constructors and the commlib call sites.
    */
   /**
    * @brief "<port>/<cell>" of this installation, derived from the key path.
    *
    * Goes into the certificate as OU, so a certificate says which
    * installation it belongs to. See CS-2487. Empty for contexts that keep
    * certificate and key in memory only.
    */
   std::string OpenSSL::OpenSSLContext::installation_tag() const {
      if (key_path.empty()) {
         // certificate and key are kept in memory only (qrsh)
         return {};
      }
      const std::filesystem::path private_dir = key_path.parent_path();   // .../private
      const std::filesystem::path cell_dir = private_dir.parent_path();   // .../<cell>
      const std::filesystem::path port_dir = cell_dir.parent_path();      // .../<port>
      if (cell_dir.empty() || port_dir.empty()) {
         return {};
      }
      return port_dir.filename().string() + "/" + cell_dir.filename().string();
   }

   /**
    * @brief Has the certificate expired, or is it about to?
    * @return true when the certificate needs replacing
    */
   bool OpenSSL::OpenSSLContext::certificate_recreate_required() const {
      DENTER(TOP_LAYER);

      bool ret = false;

      uint64_t now = sge_get_gmt64();
      if (renewal_time <= now) {
         // The certificate has expired.
         DPRINTF("the certificate has expired / is about to expire\n");
         ret = true;
      }

      DRETURN(ret);
   }

   /**
    * @brief was the client certificate for this context updated?
    *
    * Compares the timestamp of the client certificate used in this context (if it is a client context)
    * against an earlier read timestamp - if it changed, then return true.
    *
    * @return true if the cert file was updated, else false
    */
   bool OpenSSL::OpenSSLContext::is_cert_file_updated() {
      DENTER(TOP_LAYER);
      bool ret = false;

      // we check the public cert file only if we are client
      if (!is_server) {
         // check if the file timestamp of the certificate is newer than before
         try {
            auto certificate_time = std::filesystem::last_write_time(cert_path);
            if (certificate_time > client_certificate_time) {
               DPRINTF("certificate file %s has been updated");
               client_certificate_time = certificate_time;
               ret = true;
            }
         } catch (const std::filesystem::filesystem_error &e) {
            DPRINTF("reading last_write_time of %s failed: %s", cert_path.c_str(), e.what());
         }
      }

      DRETURN(ret);
   }

   /**
    * @brief Checks if certificate recreation is required by reading and analyzing the certificate file.
    *
    * This function performs a thorough check by:
    * 1. Opening and reading the certificate file from disk
    * 2. Parsing the X.509 certificate
    * 3. Calculating the time remaining until expiration
    * 4. Determining if renewal is needed (when less than 25% of lifetime remains)
    *
    * If the certificate file cannot be read or parsed, or if calculations fail,
    * the function returns true (indicating recreation is needed) and populates
    * the error_dstr with diagnostic information.
    *
    * @param error_dstr Output parameter for error/diagnostic messages
    *
    * @return true if the certificate should be recreated, false if it's still valid
    *
    * @note Sets the renewal_time member variable when a valid certificate is found.
    * @note Returns true (needs recreation) on any error reading or parsing the certificate.
    * @see certificate_recreate_required()
    * @todo do this only if it is a server context?
    */
   bool OpenSSL::OpenSSLContext::certificate_recreate_required(dstring *error_dstr) {
      DENTER(TOP_LAYER);
      bool ret = false;
      bool ok = true;
      X509 *cert = nullptr;

      // Re-evaluated on every call: the context may be checked again later (a
      // renewal), and a verdict from an earlier call must not outlive its cause.
      cert_of_other_installation = false;

      // Try to open the certificate file.
      FILE *fp = fopen(cert_path.c_str(), "r");
      if (fp == nullptr) {
         sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_OPEN_CERT_FILE_SS, cert_path.c_str(), ocs_strerror(errno));
         ok = false;
         ret = true; // We cannot read the cert file, so try to recreate it.
      }

      if (ok) {
         // Read the certificate into memory.
         cert = PEM_read_X509_func(fp, nullptr, nullptr, nullptr);
         fclose(fp);
         if (cert == nullptr) {
            // @todo Do this and the following functions set some error code? No info in the man page!
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_READ_CERT_FILE_S, cert_path.c_str());
            // We could not read the certificate file - nothing else to do here and try to re-create it.
            ok = false;
            ret = true;
         }
      }

      // Calculate if the certificate has already expired or will expire soon.
      int days_left, secs_left;
      if (ok) {
         // Get the expiration date/time.
         const ASN1_TIME *notAfter = X509_get0_notAfter_func(cert);

         // Diff between notAfter and current time.
         // ==> If from or to is nullptr, the current time is used.
         if (ASN1_TIME_diff_func(&days_left, &secs_left, nullptr, notAfter) != 1) {
            sge_dstring_sprintf(error_dstr, SFNMAX, MSG_OPENSSL_CANNOT_CALC_DIFF_TIME);
            // We cannot calculate the diff?
            // Nothing else to be done here, re-create the certificate.
            ok = false;
            ret = true;
         }
      }

      if (ok) {
         if (days_left < 0 || secs_left < 0) {
            // The certificate has already expired - re-create it.
            DPRINTF("certificate_recreate_required: the certificate has already expired, re-creating it\n");
            ret = true;
         } else {
            int sec_total = days_left * 86400 + secs_left;
            int certificate_lifetime = ocs::Bootstrap::get_cert_lifetime();
            uint64_t now = sge_get_gmt64();

            // Renew when only 25% of the lifetime is left.
            renewal_time = sge_get_gmt64() + sge_gmt32_to_gmt64(sec_total - certificate_lifetime / 4);
            if (renewal_time <= now) {
               DPRINTF("certificate_recreate will be done - more than 75% of the certificate lifetime have expired\n");
               ret = true;
            }
         }
      }

      // Whose certificate is this?
      //
      // The OU carries "<port>/<cell>" of the installation that created it. A
      // certificate of a different installation must not be touched -- that
      // installation may be running with it right now -- and we cannot use it
      // either, because our key does not match it. Answering this before the key
      // is even looked at also covers the case that our key is missing.
      char cert_tag[256] = {};
      const std::string tag = installation_tag();
      if (ok && !tag.empty()) {
         const X509_NAME *subject = X509_get_subject_name_func(cert);
         int pos = X509_NAME_get_index_by_NID_func(subject, NID_organizationalUnitName, -1);
         if (pos >= 0) {
            const X509_NAME_ENTRY *entry = X509_NAME_get_entry_func(subject, pos);
            const ASN1_STRING *data = X509_NAME_ENTRY_get_data_func(entry);
            int len = ASN1_STRING_length_func(data);
            if (len > 0 && static_cast<size_t>(len) < sizeof(cert_tag)) {
               memcpy(cert_tag, ASN1_STRING_get0_data_func(data), len);
            }
         }
         if (cert_tag[0] != '\0' && tag != cert_tag) {
            cert_of_other_installation = true;
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CERT_KEY_MISMATCH_SSS, cert_path.c_str(),
                                key_path.c_str(), cert_tag);
            ok = false;
         }
      }

      // Does the certificate carry our host name?
      //
      // Certificates created before CS-3278 have no host name at all when it is longer than
      // 64 characters, and no client accepts them. They are not expired, so without this check
      // they would be used until the end of their lifetime. This also covers a host which got
      // a new name.
      if (ok && !ret) {
         const char *hostname = component_get_qualified_hostname();
         if (hostname != nullptr && X509_check_host_func(cert, hostname, 0, 0, nullptr) != 1) {
            INFO(MSG_OPENSSL_CERT_WITHOUT_HOSTNAME_SS, cert_path.c_str(), hostname);
            ret = true;
         }
      }

      // Is the private key there at all?
      //
      // An installation from before the key path carried the cell keeps its key
      // in the old place, so after an upgrade the certificate is here and the
      // key is not. That is not a reason to fail -- the certificate is ours (a
      // foreign one was rejected above) -- but a reason to create the pair
      // anew. Distinguish "not there" from "cannot look": during renewal we run
      // as the admin user and /var/lib/ocs is root only, and a permission error
      // must not be read as a missing file.
      if (ok && !ret && !key_path.empty()) {
         std::error_code ec;
         const bool key_exists = std::filesystem::exists(key_path, ec);
         if (!ec && !key_exists) {
            DPRINTF("private key %s is missing - re-creating certificate and key\n", key_path.c_str());
            ret = true;
         }
      }

      // Does the private key on disk belong to this certificate?
      //
      // Not asking this was the actual defect of CS-2487: a valid, unexpired
      // certificate paired with a foreign key passed this check, and the
      // mismatch became fatal later, when OpenSSL loaded the pair ("key values
      // mismatch"), aborting the daemon start.
      //
      // Only checked when the key is readable. During renewal we run as the
      // admin user and cannot read /var/lib/ocs - reporting a mismatch there
      // would make us regenerate on every renewal.
      if (ok && !ret && !key_path.empty()) {
         FILE *key_fp = fopen(key_path.c_str(), "r");
         if (key_fp != nullptr) {
            EVP_PKEY *pkey = PEM_read_PrivateKey_func(key_fp, nullptr, nullptr, nullptr);
            fclose(key_fp);
            if (pkey != nullptr) {
               if (X509_check_private_key_func(cert, pkey) != 1) {
                  // The certificate is ours: a foreign OU was rejected above,
                  // and a certificate without an OU predates the marker and
                  // lies in OUR cell -- another installation has its own cell.
                  // So re-create both. Refusing here instead would leave an
                  // upgrade stuck on a key some earlier attempt left behind,
                  // and only an administrator could get it going again.
                  if (tag.empty() || cert_tag[0] == '\0' || tag == cert_tag) {
                     DPRINTF("certificate and key do not match, both belong to %s - re-creating them\n", cert_tag);
                     ret = true;
                  } else {
                     // Unmarked certificate: fail, do not touch it.
                     cert_of_other_installation = true;
                     sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CERT_KEY_MISMATCH_SSS, cert_path.c_str(),
                                         key_path.c_str(), cert_tag[0] == '\0' ? "unknown" : cert_tag);
                  }
               }
               EVP_PKEY_free_func(pkey);
            }
         }
      }

      // Clean up.
      if (cert != nullptr) {
         X509_free_func(cert);
         cert = nullptr;
      }

      DRETURN(ret);
   }

   /**
    * @brief Creates the self-signed certificate of this context.
    *
    * The certificate names the host twice:
    * - in a subjectAltName (DNS) extension: clients check the host name with SSL_set1_host() or
    *   SSL_set1_dnsname(), which use the subjectAltName when there is one; it has no length limit
    * - in the CN, but only if the name fits: X.509 limits the CN to 64 characters, and OpenSSL
    *   refuses a longer one (CS-3278)
    *
    * The OU carries the installation tag, see installation_tag().
    * When the subject stays empty (a long host name and no installation tag), the subjectAltName
    * is marked critical, as RFC 5280 requires.
    *
    * @param pkey The key of the certificate, it also signs the certificate.
    * @param start_offset Offset of the start of the validity from now, in seconds.
    * @param lifetime Offset of the end of the validity from now, in seconds.
    * @param error_dstr Output parameter for the error message.
    *
    * @return The certificate, or nullptr on error. The caller frees it with X509_free_func().
    */
   X509 *OpenSSL::OpenSSLContext::create_certificate(EVP_PKEY *pkey, int start_offset, int lifetime,
                                                     dstring *error_dstr) const {
      DENTER(TOP_LAYER);

      const char *hostname = component_get_qualified_hostname();
      // the OpenSSL call which failed, nullptr as long as all went fine
      const char *failed = nullptr;

      ERR_clear_error_func();

      if (hostname == nullptr || hostname[0] == '\0') {
         hostname = "";
         failed = "component_get_qualified_hostname";
      }

      X509 *x509 = nullptr;
      if (failed == nullptr) {
         x509 = X509_new_func();
         if (x509 == nullptr) {
            failed = "X509_new";
         }
      }
      if (failed == nullptr && X509_set_version_func(x509, X509_VERSION_3) != 1) {
         failed = "X509_set_version";
      }
      if (failed == nullptr && ASN1_INTEGER_set_func(X509_get_serialNumber_func(x509), 1) != 1) {
         failed = "ASN1_INTEGER_set";
      }
      if (failed == nullptr &&
          X509_gmtime_adj_func(X509_getm_notBefore_func(x509), start_offset) == nullptr) {
         failed = "X509_gmtime_adj";
      }
      if (failed == nullptr &&
          X509_gmtime_adj_func(X509_getm_notAfter_func(x509), lifetime) == nullptr) {
         failed = "X509_gmtime_adj";
      }
      if (failed == nullptr && X509_set_pubkey_func(x509, pkey) != 1) {
         failed = "X509_set_pubkey";
      }

      // Build the name, it is the subject and the issuer of the self-signed certificate.
      bool empty_name = true;
      if (failed == nullptr) {
         X509_NAME *name = X509_NAME_new_func();
         if (name == nullptr) {
            failed = "X509_NAME_new";
         }
         if (failed == nullptr && strlen(hostname) <= ub_common_name) {
            const auto *cn = reinterpret_cast<const unsigned char *>(hostname);
            if (X509_NAME_add_entry_by_txt_func(name, "CN", MBSTRING_ASC, cn, -1, -1, 0) != 1) {
               failed = "X509_NAME_add_entry_by_txt(CN)";
            } else {
               empty_name = false;
            }
         }
         // Which installation does this certificate belong to? The host name is checked by the
         // clients, so the installation goes into the OU. It lets a daemon tell "my key does not
         // match my certificate" from "this certificate belongs to a different installation,
         // do not touch it". See CS-2487.
         const std::string tag = installation_tag();
         if (failed == nullptr && !tag.empty()) {
            const auto *ou = reinterpret_cast<const unsigned char *>(tag.c_str());
            if (X509_NAME_add_entry_by_txt_func(name, "OU", MBSTRING_ASC, ou, -1, -1, 0) != 1) {
               failed = "X509_NAME_add_entry_by_txt(OU)";
            } else {
               empty_name = false;
            }
         }
         if (failed == nullptr && X509_set_subject_name_func(x509, name) != 1) {
            failed = "X509_set_subject_name";
         }
         if (failed == nullptr && X509_set_issuer_name_func(x509, name) != 1) {
            failed = "X509_set_issuer_name";
         }
         if (name != nullptr) {
            X509_NAME_free_func(name);
         }
      }

      // The host name as subjectAltName.
      if (failed == nullptr) {
         X509V3_CTX ext_ctx{};
         X509V3_set_ctx_func(&ext_ctx, x509, x509, nullptr, nullptr, 0);
         std::string san = empty_name ? "critical,DNS:" : "DNS:";
         san += hostname;
         X509_EXTENSION *ext =
               X509V3_EXT_nconf_nid_func(nullptr, &ext_ctx, NID_subject_alt_name, san.c_str());
         if (ext == nullptr) {
            failed = "X509V3_EXT_nconf_nid(subjectAltName)";
         } else {
            if (X509_add_ext_func(x509, ext, -1) != 1) {
               failed = "X509_add_ext(subjectAltName)";
            }
            X509_EXTENSION_free_func(ext);
         }
      }

      if (failed == nullptr && X509_sign_func(x509, pkey, EVP_sha256_func()) <= 0) {
         failed = "X509_sign";
      }

      if (failed != nullptr) {
         sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_CREATE_CERT_SSS, hostname, failed,
                             get_error_message());
         if (x509 != nullptr) {
            X509_free_func(x509);
            x509 = nullptr;
         }
      }

      DRETURN(x509);
   }

   /**
    * @brief Configures an SSL_CTX for server-side operation with certificate and private key.
    *
    * This function handles the complete setup of an SSL server context:
    * 1. Creates the necessary directories for certificates and keys (if file-based)
    * 2. Checks if existing certificates need renewal
    * 3. Generates a new RSA key pair and self-signed X.509 certificate if needed
    * 4. Writes certificate and key to files (if file-based) or uses them from memory
    * 5. Configures the SSL_CTX with the certificate and private key
    *
    * Certificate generation details:
    * - 2048-bit RSA key with exponent RSA_F4
    * - X.509 v3 certificate
    * - Self-signed with SHA-256 signature
    * - qualified hostname as subjectAltName and, if it fits, as Common Name (CN),
    *   see create_certificate()
    * - Lifetime configurable via bootstrap_get_cert_lifetime()
    * - Renewal scheduled at 75% of lifetime
    *
    * User switching for daemons:
    * - Switches to admin user for writing certificates (can be on NFS)
    * - Switches to root for writing private keys (/var/lib/ocs)
    *
    * @param error_dstr Output parameter for error messages
    * @param is_recreate Is this the re-creation of an existing certificate?
    *
    * @return true if server context was successfully configured, false on error
    *
    * @note The EVP_PKEY and X509 objects are safely freed after being added to SSL_CTX
    *       (SSL_CTX internally increments their reference counts).
    * @note For user processes (qrsh), certificates are not stored on disk.
    */
   bool OpenSSL::OpenSSLContext::configure_server_context(dstring *error_dstr, bool is_recreate) {
      DENTER(TOP_LAYER);

      bool ret = true;

      // When we are starting as root and creating a daemon certificate
      // in $SGE_ROOT/$SGE_CELL/common/certs and /var/lib/ocs/<port>/<cell>/private,
      // we need to be root to write the key.
      // But as root we might not be able to create directories or files in $SGE_ROOT,
      // so we need to switch to admin user.
      // When we are renewing certificates during qmaster/execd run time, we are the admin user,
      // so we need to switch to the start user (root) for writing the key and back to the admin user
      // to write the cert file.
      // OTOH when running qrsh as root, we write the certificate and key in $HOME/.ocs
      // and need to be root to write there.
      int component = component_get_component_id();
      bool switch_user = (component == QMASTER || component == EXECD);
      bool called_as_root = geteuid() == SGE_SUPERUSER_UID;

      // Do we store certificate and key on file? For daemons: yes, for qrsh: no.
      bool file_based = !cert_path.empty() && !key_path.empty();
      // Do we have to initialize the SSL_CTX from files, or can we initialize it from memory?
      bool file_read_required = file_based;

      // If it is not file-based, we need to create the certificate in any case.
      // Also when we shall explicitly re-create it.
      bool create_certificate_and_key = !file_based || is_recreate;

      if (file_based) {
         // If the certificate or the key directory not yet exist, create them.
         // In this case we have to create the certificate and key.
         bool created_dirs = false;
         ret = verify_create_directories(switch_user, called_as_root, error_dstr, created_dirs);
         // Only a missing CERTIFICATE means we have to create one. Deciding this
         // from "a directory had to be created" was wrong as soon as the key path
         // became installation specific (CS-2487): the key directory is new for
         // every port and cell, so a daemon started with a foreign port would
         // take this shortcut and overwrite the certificate of the installation
         // that owns the cell -- while that installation is running.
         if (ret && !std::filesystem::exists(cert_path)) {
            create_certificate_and_key = true;
         }
      }

      // We already have the directories and possibly the certificate + key,
      // check if they really exist and have not yet expired or are about to expire.
      if (ret && !create_certificate_and_key) {
         const bool recreate = certificate_recreate_required(error_dstr);
         if (cert_of_other_installation) {
            // error_dstr names both files and the owning installation
            ret = false;
         } else if (recreate) {
            if (sge_dstring_strlen(error_dstr) > 0) {
               // When there were errors we renew the certificate
               // no way to report this except some debug output.
               DPRINTF("checking certificate lifetime had errors: %s\n", sge_dstring_get_string(error_dstr));
            }
            create_certificate_and_key = true;
         }
      }

      // So far all was OK, but we have to create the certificates.
      // Create the RSA key first, EVP_RSA_gen(2048) is a macro for this EVP_PKEY_Q_keygen() call.
      EVP_PKEY *pkey = nullptr;
      if (ret && create_certificate_and_key) {
         ERR_clear_error_func();
         pkey = EVP_PKEY_Q_keygen_func(nullptr, nullptr, "RSA", static_cast<size_t>(2048));
         if (pkey == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_CREATE_KEY_S, get_error_message());
            ret = false;
         }
      }
      if (ret && create_certificate_and_key) {
         int certificate_lifetime = ocs::Bootstrap::get_cert_lifetime();
         int certificate_start_offset = ocs::Bootstrap::get_cert_start_offset();
         DPRINTF("creating certificate with lifetime %d and a start offset of %d\n",
                 certificate_lifetime, certificate_start_offset);

         X509 *x509 =
               create_certificate(pkey, certificate_start_offset, certificate_lifetime, error_dstr);
         if (x509 == nullptr) {
            ret = false;
         }

         if (ret && file_based) {
            // we need to be root to be able to write in the key directory
            DPRINTF("=====> switch_user: %d, called_as_root: %d\n", switch_user, called_as_root);
            if (switch_user && !called_as_root) {
               DPRINTF("  --> switching to start user\n");
               sge_switch2start_user();
            }
            // @todo CS-1530 need to lock the directory? Otherwise multiple processes might try to create the certificate at the same time
            // The block further up sets 0700 on the key directory, but only in the case where
            // it created it. A directory that was already there keeps whatever mode it has,
            // and nothing used to look at it - that was the unstated precondition behind the
            // old comment "the key directory is only readable/writable by root or the user
            // himself".
            //
            // With the key file created 0600 below, its content is safe even under a 0755
            // directory, so read access is not what has to be refused. Write access is: in a
            // directory others may write to, the key file can be removed and replaced, or
            // pre-created as a symlink so that this write lands wherever someone else chose.
            // Refuse rather than produce a key we cannot vouch for. Existing permissions are
            // deliberately NOT changed here - silently widening or narrowing a directory an
            // administrator set up is worse than saying no.
            const std::string key_dir_str = key_path.parent_path().string();
            struct stat key_dir_st{};
            if (stat(key_dir_str.c_str(), &key_dir_st) != 0) {
               sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_STAT_KEY_DIR_SS, key_dir_str.c_str(), ocs_strerror(errno));
               DPRINTF(SFNMAX "\n", sge_dstring_get_string(error_dstr));
               ret = false;
            } else if ((key_dir_st.st_mode & (S_IWGRP | S_IWOTH)) != 0) {
               const char *who = (key_dir_st.st_mode & S_IWOTH) != 0 ? "others" : "the group";
               sge_dstring_sprintf(error_dstr, MSG_OPENSSL_KEY_DIR_WRITABLE_SS, key_dir_str.c_str(), who);
               DPRINTF(SFNMAX "\n", sge_dstring_get_string(error_dstr));
               ret = false;
            }

            DPRINTF("writing key to file %s\n", key_path.c_str());
            FILE *f = nullptr;
            if (ret) {
               f = fopen(key_path.c_str(), "wb");
            }
            if (ret && f == nullptr) {
               sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_OPEN_KEY_FILE_SS, key_path.c_str(),
                                   ocs_strerror(errno));
               DPRINTF(SFNMAX "\n", sge_dstring_get_string(error_dstr));
               ret = false;
            } else if (ret) {
               // Restrict the file BEFORE any key material goes into it. fopen() creates it
               // with the process umask - typically 0644 - and the chmod that used to sit
               // after the write ran only once PEM_write_PrivateKey() and fclose() were done.
               // The window was therefore not "very short": it covered writing the private
               // key itself. It stayed harmless only because the key directory is normally
               // 0700 - a precondition the check above now verifies instead of assuming.
               //
               // fchmod() acts on the descriptor rather than the path, which also removes the
               // symlink swap a path based chmod invites in a directory we do not control.
               if (fchmod(fileno(f), S_IRUSR | S_IWUSR) != 0) {
                  sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_PERM_KEY_FILE_SS, key_path.c_str(), ocs_strerror(errno));
                  DPRINTF(SFNMAX "\n", sge_dstring_get_string(error_dstr));
                  fclose(f);
                  ret = false;
               } else {
                  PEM_write_PrivateKey_func(f, pkey, nullptr, nullptr, 0, nullptr, nullptr);
                  fclose(f);
               }
            }
            if (switch_user && !called_as_root) {
               DPRINTF("  --> switching to admin user\n");
               sge_switch2admin_user();
            }

            // need to switch to admin user if we are root
            // SGE_ROOT might be on a filesystem where root has no write permissions
            // only write the certificate if we could successfully write the key file
            if (ret) {
               if (switch_user && called_as_root) {
                  DPRINTF("  --> switching to admin user\n");
                  sge_switch2admin_user();
               }
               // @todo error handling!!
               DPRINTF("writing certificate to file %s\n", cert_path.c_str());
               f = fopen(cert_path.c_str(), "wb");
               if (f == nullptr) {
                  sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_OPEN_CERT_FILE_SS, cert_path.c_str(), ocs_strerror(errno));
                  DPRINTF(SFNMAX "\n", sge_dstring_get_string(error_dstr));
                  ret = false;
               } else {
                  PEM_write_X509_func(f, x509);
                  fclose(f);
                  chmod(cert_path.c_str(), S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH); // cert file should be readable by everyone
               }
               if (switch_user && called_as_root) {
                  DPRINTF("  --> switching to start user\n");
                  sge_switch2start_user();
               }
            }
         }

         // We have the certificate in memory, initialize ssl_ctx from memory.
         file_read_required = false;

         // clear previously occurred but not yet fetched errors
         ERR_clear_error_func();

         if (ret) {
            if (SSL_CTX_use_certificate_func(ssl_ctx, x509) <= 0) {
               sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_USE_CERT_X509_S, get_error_message());
               ret = false;
            }
         }
         if (ret) {
            if (SSL_CTX_use_PrivateKey_func(ssl_ctx, pkey) <= 0) {
               sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_USE_KEY_PKEY_S, get_error_message());
               ret = false;
            }
         }

         if (ret) {
            // We renew when more than 75 percent of the lifetime have passed.
            renewal_time = sge_get_gmt64() + sge_gmt32_to_gmt64(certificate_lifetime - certificate_lifetime / 4);
         }

         if (x509 != nullptr) {
            X509_free_func(x509);
         }
      }
      if (pkey != nullptr) {
         EVP_PKEY_free_func(pkey);
      }

      // If we have the certificates in files.
      // If we didn't pass them from memory above (after creating a new cert), pass them to the SSL_CTX via paths.
      if (ret && file_based && file_read_required) {
         // clear previously occurred but not yet fetched errors
         ERR_clear_error_func();

         if (ret) {
            // We can read this file, as admin user and as root.
            if (SSL_CTX_use_certificate_chain_file_func(ssl_ctx, cert_path.c_str()) <= 0) {
               sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_USE_CERT_FILE_SS, cert_path.c_str(),
                                   get_error_message());
               ret = false;
            }
         }

         if (ret) {
            // We need to be root to read this file!
            if (switch_user && !called_as_root) {
               DPRINTF("  --> switching to start user\n");
               sge_switch2start_user();
            }
            if (SSL_CTX_use_PrivateKey_file_func(ssl_ctx, key_path.c_str(), SSL_FILETYPE_PEM) <= 0) {
               sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_USE_KEY_FILE_SS, key_path.c_str(),
                                   get_error_message());
               ret = false;
            }
            if (switch_user && !called_as_root) {
               DPRINTF("  --> switching to admin user\n");
               sge_switch2admin_user();
            }
         }
      }

      DRETURN(ret);
   }

   /**
    * @brief Configures an SSL_CTX for client-side operation with certificate verification.
    *
    * This function sets up an SSL client context for secure connections:
    * - If cert_path is empty: Disables certificate verification (SSL_VERIFY_NONE) (an option but not used)
    * - If cert_path is provided: Enables peer verification (SSL_VERIFY_PEER) and
    *   loads the trusted certificate from the specified location
    *
    * When verification is enabled, the client will:
    * - Abort the handshake if the server's certificate cannot be verified
    * - Use the specified certificate as the trust anchor (typically a self-signed cert)
    *
    * @param error_dstr Output parameter for error messages
    *
    * @return true if client context was successfully configured, false on error
    */
   bool OpenSSL::OpenSSLContext::configure_client_context(dstring *error_dstr) {
      DENTER(TOP_LAYER);
      bool ret = true;

      if (cert_path.empty()) {
         sge_dstring_sprintf(error_dstr, SFNMAX, MSG_OPENSSL_EMPTY_CERT_PATH);
         ret = false;
         // We could instead disable certificate verification by setting the verify-func SSL_VERIFY_NONE.
         // SSL_CTX_set_verify_func(ssl_ctx, SSL_VERIFY_NONE, nullptr);
      } else {
         // clear previously occurred but not yet fetched errors
         ERR_clear_error_func();

         /*
          * Configure the client to abort the handshake if certificate verification
          * fails
          */
         SSL_CTX_set_verify_func(ssl_ctx, SSL_VERIFY_PEER, nullptr);
         /*
          * In a real application you would probably just use the default system certificate trust store and call:
          *     SSL_CTX_set_default_verify_paths(ctx);
          * In this demo though we are using a self-signed certificate, so the client must trust it directly.
          */
         if (!SSL_CTX_load_verify_locations_func(ssl_ctx, cert_path.c_str(), nullptr)) {
            sge_dstring_sprintf(error_dstr, MSG_OPENSSL_CANNOT_USE_CERT_FILE_SS, cert_path.c_str(),
                                get_error_message());
            ret = false;
         }
      }

      // When the certificate is OK, remember the time stamp of the file.
      // We want to know when it gets updated, @see is_cert_file_updated().
      if (ret) {
         try {
            client_certificate_time = std::filesystem::last_write_time(cert_path);
         } catch (const std::filesystem::filesystem_error &e) {
            DPRINTF("reading last_write_time of %s failed: %s", cert_path.c_str(), e.what());
         }
      }

      DRETURN(ret);
   }

   /**
    * @brief Destructor for OpenSSLContext. Frees the SSL_CTX if no connections reference it.
    *
    * The destructor performs safe cleanup:
    * - If connection_count is 0: Frees the SSL_CTX immediately
    * - If connection_count > 0: Keeps the SSL_CTX allocated to prevent crashes
    *   (results in a small memory leak, but prevents use-after-free)
    *
    * Contexts with active connections should be marked for deletion using
    * mark_context_for_deletion(), which will defer actual deletion until all
    * connections are closed.
    *
    * @note This defensive approach prevents crashes at the cost of occasional small memory leaks.
    * @see mark_context_for_deletion()
    * @see delete_no_longer_used_contexts()
    */
   OpenSSL::OpenSSLContext::~OpenSSLContext() {
      DENTER(TOP_LAYER);
      // If there are still connections referencing this object, we do not free the ssl_ctx.
      // Better have a small (seldom) leak than a crash.
      if (connection_count == 0) {
         // free the SSL context
         if (ssl_ctx != nullptr) {
            SSL_CTX_free_func(ssl_ctx);
            ssl_ctx = nullptr;
         }
      } else {
         DPRINTF("===> Destructor for an OpenSSLContext which is still referenced %d times\n", connection_count);
      }
      DRETURN_VOID;
   }

   /**
    * @brief Marks an OpenSSLContext for deferred deletion when it's safe to do so.
    *
    * This function handles safe deletion of contexts that may still have active connections:
    * - If connection_count is 0: Deletes the context immediately
    * - If connection_count > 0: Adds the context to a deletion queue for later cleanup
    *
    * Deferred deletion prevents crashes when contexts need to be replaced (e.g., during
    * certificate renewal) while connections are still using them. The actual deletion
    * occurs when delete_no_longer_used_contexts() is called and all connections are closed.
    *
    * @param context Pointer to the OpenSSLContext to be deleted (must not be nullptr)
    *
    * @note This is the preferred way to delete contexts that may have active connections.
    * @see delete_no_longer_used_contexts()
    */
   void OpenSSL::OpenSSLContext::mark_context_for_deletion(OpenSSLContext *context) {
      DENTER(TOP_LAYER);
      bool unused;
      {
         // the count and the list under one mutex, so that a connection closed meanwhile cannot miss the context
         const std::lock_guard<std::mutex> lock(deletion_mutex());
         unused = context->connection_count == 0;
         if (!unused) {
            contexts_to_delete().push_back(context);
         }
      }
      if (unused) {
         delete context;
      }
      DRETURN_VOID;
   }

   /**
    * @brief Deletes contexts marked for deletion that no longer have active connections.
    *
    * This function iterates through the contexts_to_delete vector and deletes
    * any contexts whose connection_count has reached zero. Contexts with active
    * connections remain in the vector for future cleanup attempts.
    *
    * This function should be called periodically (e.g., during event processing)
    * to clean up contexts that were marked for deletion but couldn't be deleted
    * immediately due to active connections.
    *
    * @note This function is safe to call at any time, even if no contexts are pending deletion.
    * @see mark_context_for_deletion()
    */
   void OpenSSL::OpenSSLContext::delete_no_longer_used_contexts() {
      DENTER(TOP_LAYER);
      // taken out under the mutex, deleted after it is released (CS-3467)
      std::vector<OpenSSLContext *> unused;
      {
         const std::lock_guard<std::mutex> lock(deletion_mutex());
         unused = take_unused_contexts(lock);
      }
      for (const OpenSSLContext *context : unused) {
         DPRINTF("Deleting unused OpenSSLContext\n");
         delete context;
      }
      DRETURN_VOID;
   }

      /**
       * @brief Creates an OpenSSLContext for server mode without file-based certificate storage.
       *
       * This is a convenience factory method that creates a server context with certificates
       * stored only in memory (not written to files). This is typically used for temporary
       * client connections like qrsh where persistent certificate storage is not needed.
       *
       * @param error_dstr Output parameter for error messages
       *
       * @return Pointer to newly created OpenSSLContext, or nullptr on error
       *
       * @note Caller is responsible for deleting the returned context.
       * @note Certificates are generated in memory and not persisted to disk.
       * @see create(bool, std::string&, std::string&, dstring*)
       */
      // Not really required but explicitly marks the case that certificate and key are not stored in files
      OpenSSL::OpenSSLContext * OpenSSL::OpenSSLContext::create(dstring *error_dstr) {
         DENTER(TOP_LAYER);
         OpenSSLContext *ret{nullptr};

         std::string cert_path{};
         std::string key_path{};
         ret = create(true, cert_path, key_path, error_dstr, false);

         DRETURN(ret);
      }

      /**
       * @brief Creates a new OpenSSLContext with the same configuration as an existing one.
       *
       * This factory method creates a new context that uses the same certificate and key paths
       * as the source context. This is useful when refreshing certificates - the new context
       * will check for updated certificates and create new ones if needed.
       *
       * @param source Pointer to the existing OpenSSLContext to copy configuration from
       * @param error_dstr Output parameter for error messages
       * @param is_recreate Is this the re-create of an existing certificate?
       *
       * @return Pointer to newly created OpenSSLContext, or nullptr on error
       *
       * @note Only the configuration (paths, server/client mode) is copied, not the SSL_CTX itself.
       * @note Caller is responsible for deleting the returned context.
       * @see create(bool, std::string&, std::string&, dstring*)
       */
      OpenSSL::OpenSSLContext * OpenSSL::OpenSSLContext::create(const OpenSSLContext *source, dstring *error_dstr, bool is_recreate) {
         DENTER(TOP_LAYER);
         OpenSSLContext *ret{nullptr};

         std::string cert_path{source->cert_path};
         std::string key_path{source->key_path};
         ret = create(source->is_server, cert_path, key_path, error_dstr, is_recreate);

         DRETURN(ret);
      }

      /**
       * @brief Creates and fully configures an OpenSSLContext for server or client operation.
       *
       * This is the main factory method for creating SSL contexts. It:
       * 1. Creates an SSL_CTX using the appropriate method (server or client)
       * 2. Constructs an OpenSSLContext wrapper object
       * 3. Configures the context (generates/loads certificates for server, sets up verification for client)
       *
       * For server contexts:
       * - If paths are empty: Creates in-memory certificates
       * - If paths are provided: Creates/loads certificates from files
       * - Automatically generates new certificates if needed
       *
       * For client contexts:
       * - If cert_path is empty: Disables certificate verification
       * - If cert_path is provided: Enables peer verification with the specified CA cert
       *
       * @param is_server true for server context, false for client context
       * @param cert_path Path to certificate file (may be empty for in-memory certs)
       * @param key_path Path to private key file (may be empty for in-memory keys)
       * @param error_dstr Output parameter for error messages
       * @param is_recreate Is this the re-create of an existing certificate?
       *
       * @return Pointer to newly created and configured OpenSSLContext, or nullptr on error
       *
       * @note This is the most flexible create method - others delegate to this one.
       * @note Caller is responsible for deleting the returned context.
       */
      OpenSSL::OpenSSLContext * OpenSSL::OpenSSLContext::create(bool is_server, const std::string &cert_path, const std::string &key_path, dstring *error_dstr, bool is_recreate) {
      DENTER(TOP_LAYER);
      OpenSSLContext *ret{nullptr};

      bool ok = true;

      // clear previously occurred but not yet fetched errors
      ERR_clear_error_func();

      // prepare object parameters
      SSL_CTX *ssl_ctx = nullptr;
      if (ok) {
         const SSL_METHOD *method;
         if (is_server) {
            method = TLS_server_method_func();
         } else {
            method = TLS_client_method_func();
         }
         ssl_ctx = SSL_CTX_new_func(method);
         if (ssl_ctx == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_CANNOT_CREATE_SSL_CONTEXT_S, get_error_message());
            ok = false;
         }
      }

      // create object
      if (ok) {
         ret = new OpenSSLContext(is_server, ssl_ctx, cert_path, key_path);
      }

      // configure the SSL context
      if (ok) {
         if (is_server) {
            ok = ret->configure_server_context(error_dstr, is_recreate);
         } else {
            ok = ret->configure_client_context(error_dstr);
         }
      }

      // if something failed, free the object again and return nullptr
      if (!ok && ret != nullptr) {
         delete ret;
         ret = nullptr;
      }

      DRETURN(ret);
   }

   /**
    * @brief Retrieves the certificate from the SSL context in PEM format.
    *
    * This function extracts the certificate from the SSL_CTX and converts it to
    * PEM-encoded format as a null-terminated string. The certificate can be sent
    * to clients or used for verification purposes.
    *
    * The function:
    * 1. Gets the X.509 certificate from the SSL_CTX
    * 2. Creates a memory BIO
    * 3. Writes the certificate to the BIO in PEM format
    * 4. Reads the PEM data into a string
    *
    * @return the PEM-encoded certificate, or std::nullopt if the context has no certificate or it cannot be
    *         written as PEM
    * @throws std::bad_alloc if the memory BIO or the string cannot be allocated
    */
   std::optional<std::string> OpenSSL::OpenSSLContext::get_cert() const {
      DENTER(TOP_LAYER);

      X509 *cert = SSL_CTX_get0_certificate_func(ssl_ctx);
      if (cert == nullptr) {
         DRETURN(std::nullopt);
      }

      /// Releases a BIO through the dynamically loaded BIO_free()
      struct bio_deleter {
         /** @brief Free the BIO
          * @param bio the BIO to free, never nullptr when called by std::unique_ptr
          */
         void operator()(BIO *bio) const { OpenSSL::BIO_free_func(bio); }
      };
      const std::unique_ptr<BIO, bio_deleter> bio{BIO_new_func(BIO_s_mem_func())};
      if (bio == nullptr) {
         // a memory BIO only fails to come into existence when there is no memory
         throw std::bad_alloc();
      }

      std::optional<std::string> ret;
      if (PEM_write_bio_X509_func(bio.get(), cert) > 0) {
         const size_t size = BIO_number_written_func(bio.get());
         std::string pem(size, '\0');
         const int read = BIO_read_func(bio.get(), pem.data(), static_cast<int>(size));
         // keep only what was read, like the former zero filled C string did up to its first '\0'
         pem.resize(read > 0 ? static_cast<size_t>(read) : 0);
         ret = std::move(pem);
      }

      DRETURN(ret);
   }

   /**
    * @brief Creates a new SSL connection object associated with the given context.
    *
    * This factory method creates an OpenSSLConnection wrapper around an SSL object.
    * The connection inherits its configuration (server/client mode, certificates) from
    * the provided context.
    *
    * The function:
    * 1. Creates a new SSL object from the context's SSL_CTX
    * 2. Configures SSL_MODE_AUTO_RETRY (auto-restart interrupted handshakes on blocking sockets)
    * 3. Configures SSL_MODE_ENABLE_PARTIAL_WRITE (allow partial writes)
    * 4. Wraps the SSL object in an OpenSSLConnection
    * 5. Increments the context's connection reference count
    *
    * @param context Pointer to the OpenSSLContext to create the connection from
    * @param error_dstr Output parameter for error messages
    *
    * @return Pointer to newly created OpenSSLConnection, or nullptr on error
    *
    * @note Caller is responsible for deleting the returned connection.
    * @note The connection maintains a reference to the context, preventing premature deletion.
    * @note SSL_MODE_ENABLE_PARTIAL_WRITE allows writing data in chunks for better performance.
    */
   OpenSSL::OpenSSLConnection *OpenSSL::OpenSSLConnection::create(OpenSSLContext *context, dstring *error_dstr) {
      DENTER(TOP_LAYER);
      OpenSSLConnection *ret{nullptr};

      bool ok = true;
      bool is_server = context->get_is_server();

      // clear previously occurred but not yet fetched errors
      ERR_clear_error_func();

      // initialize the SSL connection
      SSL *ssl = nullptr;
      if (ok) {
         ssl = OpenSSL::SSL_new_func(context->get_SSL_CTX());
         if (ssl == nullptr) {
            sge_dstring_sprintf(error_dstr, MSG_CANNOT_CREATE_SSL_S, OpenSSL::get_error_message());
            ok = false;
         }
      }
      if (ok) {
         // Make sure that protocol handshakes are automatically restarted when interrupted.
         // This does *not* mean that they are *always* restarted. On a non-blocking file handle we still see
         // the error codes SSL_ERROR_WANT_*
         // and have to restart the operations ourselves.
         // Macro: SSL_set_mode(ssl, SSL_MODE_AUTO_RETRY);
         SSL_ctrl_func(ssl,SSL_CTRL_MODE, SSL_MODE_AUTO_RETRY,nullptr);
      }
      if (ok) {
         // Allow partial write operations:
         // SSL_MODE_ENABLE_PARTIAL_WRITE
         //   Allow SSL_write_ex(...,  n,  &r)  to  return with 0 < r < n (i.e., report success when just a single record has been
         //   written). This works in a similar way for SSL_write(). When not set (the default), SSL_write_ex() or SSL_write() will
         //   only report success once the complete chunk was written. Once SSL_write_ex() or  SSL_write() returns successful, r
         //   bytes have been written and the next call to SSL_write_ex() or SSL_write() must only send the n-r bytes left,
         //   imitating the behaviour of write().
         // Macro: SSL_set_mode(ssl_ctx, SSL_MODE_ENABLE_PARTIAL_WRITE);
         SSL_ctrl_func(ssl, SSL_CTRL_MODE, SSL_MODE_ENABLE_PARTIAL_WRITE, nullptr);
      }

      if (ok) {
         ret = new OpenSSLConnection(context, is_server, ssl);
      } else {
         SSL_free_func(ssl);
         ssl = nullptr;
      }

      DRETURN(ret);
   }

   /**
    * @brief Destructor for OpenSSLConnection. Shuts down SSL connection and frees resources.
    *
    * The destructor performs proper cleanup:
    * 1. Sends a close_notify via SSL_shutdown() if the TLS session is established and saw no
    *    fatal error
    * 2. Frees the SSL object
    * 3. Decrements the associated context's connection reference count
    *
    * Decrementing the context's connection count may trigger deferred deletion
    * of the context if it was marked for deletion and this was the last connection.
    *
    * @note SSL_shutdown may send a close_notify alert to the peer.
    * @note The underlying socket file descriptor is not closed by this destructor.
    * @see OpenSSLContext::mark_context_for_deletion()
    */

   OpenSSL::OpenSSLConnection::~OpenSSLConnection() {
      DENTER(TOP_LAYER);
      if (ssl != nullptr) {
         // SSL_shutdown() sends a close_notify; it is only valid on an established TLS session
         // which did not see a fatal error, see the SSL_shutdown(3) man page
         if (!fatal_error && SSL_is_init_finished_func(ssl) == 1) {
            SSL_shutdown_func(ssl);
         }
         SSL_free_func(ssl);
      }
      if (context != nullptr) {
         context->dec_connection_count();
      }
      DRETURN_VOID;
   }

   /**
    * @brief Records an error of an SSL operation which ends the TLS session.
    *
    * After SSL_ERROR_SYSCALL or SSL_ERROR_SSL, SSL_shutdown() must not be called, see the
    * SSL_shutdown(3) man page. The destructor checks the flag set here.
    *
    * @param err the result of SSL_get_error() for the failed operation
    */
   void OpenSSL::OpenSSLConnection::note_error(int err) {
      DENTER(TOP_LAYER);
      if (err == SSL_ERROR_SYSCALL || err == SSL_ERROR_SSL) {
         fatal_error = true;
      }
      DRETURN_VOID;
   }

   /**
    * @brief Associates the SSL connection with a file descriptor (socket).
    *
    * This function binds the SSL connection to an already-established socket file descriptor.
    * After calling this function, SSL operations (read, write, accept, connect) will use
    * this socket for network I/O.
    *
    * @param new_fd The socket file descriptor to associate with this connection
    * @param error_dstr Output parameter for error messages
    *
    * @return true if the fd was successfully set, false on error
    *
    * @note This must be called before performing any SSL handshake or I/O operations.
    * @note The socket should already be connected (for client) or accepted (for server).
    * @note The SSL connection does not take ownership of the file descriptor.
    */
   bool OpenSSL::OpenSSLConnection::set_fd(int new_fd, dstring *error_dstr) {
      DENTER(TOP_LAYER);
      // clear previously occurred but not yet fetched errors
      ERR_clear_error_func();

      bool ret = ssl != nullptr;
      if (ret) {
         fd = new_fd;
      }
      if (ret) {
         if (!SSL_set_fd_func(ssl, fd)) {
            sge_dstring_sprintf(error_dstr, MSG_CANNOT_SET_FD_S, get_error_message());
            ret = false;
         }
      }
      DRETURN(ret);
   }

   /**
    * @brief Reads application data from the SSL connection.
    *
    * This function reads decrypted application data from the SSL connection into
    * the provided buffer. It handles SSL protocol operations transparently.
    *
    * Return value semantics:
    * - Positive value: Number of bytes successfully read
    * - 0: No application data was read (maybe due to SSL protocol data being processed)
    * - -1: Error occurred (error_dstr is populated)
    *
    * When SSL_read returns SSL_ERROR_WANT_READ or SSL_ERROR_WANT_WRITE:
    * - The socket became ready due to SSL protocol data (not application data)
    * - The function returns 0 (no application data available yet)
    * - Caller should try reading again when the socket becomes ready
    *
    * @param buffer Buffer to store read data
    * @param max_len Maximum number of bytes to read
    * @param error_dstr Output parameter for error messages
    *
    * @return Number of bytes read (> 0), 0 if no data available, or -1 on error
    *
    * @note On non-blocking sockets, returning 0 is normal and not an error.
    * @note SSL protocol data is handled transparently (does not appear in the buffer).
    */
   int OpenSSL::OpenSSLConnection::read(char *buffer, size_t max_len, dstring *error_dstr) {
      DENTER(TOP_LAYER);

      DPRINTF("OpenSSLConnection::read()\n");
      int ret;

      // clear previously occurred but not yet fetched errors
      ERR_clear_error_func();

      int read_ret = SSL_read_func(ssl, buffer, static_cast<int>(max_len));
      if (read_ret > 0) {
         // we actually read some data without errors
         ret = read_ret;
      } else {
         int err = SSL_get_error_func(ssl, read_ret);
         if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
            DPRINTF("  --> got %s\n", err == SSL_ERROR_WANT_READ ? "SSL_ERROR_WANT_READ" : "SSL_ERROR_WANT_WRITE");
            // We return 0, meaning we didn't read any application data.
            // The socked became ready for reading due to SSL protocol data,
            // this has been parsed, either there will be more protocol data (when the socked becomes ready to
            // read again in commlib, or there is no more data.
            // The fact that SSL_read() returns SSL_ERROR_WANT_READ is somewhat misleading in this case.
            ret = 0;
         } else {
            sge_dstring_sprintf(error_dstr, MSG_CANNOT_READ_DS, err, get_error_message());
            note_error(err);
            ret = -1;
         }
      }

      DRETURN(ret);
   }

   /**
    * @brief Writes application data to the SSL connection.
    *
    * This function encrypts and writes application data to the SSL connection.
    * With SSL_MODE_ENABLE_PARTIAL_WRITE enabled, it may write fewer bytes than requested.
    *
    * Return value semantics:
    * - Positive value: Number of bytes successfully written
    * - 0: No data was written (operation needs to be retried)
    * - -1: Error occurred (error_dstr is populated)
    *
    * When SSL_write returns SSL_ERROR_WANT_READ or SSL_ERROR_WANT_WRITE:
    * - Sets the repeat_write flag to true
    * - Returns 0 to indicate retry is needed
    * - Caller must call write() again with the same parameters when socket is ready
    *
    * @param buffer Buffer containing data to write
    * @param len Number of bytes to write
    * @param error_dstr Output parameter for error messages
    *
    * @return Number of bytes written (> 0), 0 if retry needed, or -1 on error
    *
    * @note With partial writes enabled, may write less than len bytes (but never 0).
    * @note When repeat_write is true, the same write must be retried (SSL requirement).
    * @note The repeat_write flag can be checked via needs_repeat_write().
    */
   int OpenSSL::OpenSSLConnection::write(char *buffer, size_t len, dstring *error_dstr) {
      DENTER(TOP_LAYER);

      int ret;
      DPRINTF("OpenSSLConnection::write()\n");

      // clear previously occurred but not yet fetched errors
      ERR_clear_error_func();

      // clear repeat_write - we expect the write operation to finish
      repeat_write = false;
      int write_ret = SSL_write_func(ssl, buffer, static_cast<int>(len));
      if (write_ret > 0) {
         // we actually wrote some data without errors
         ret = write_ret;
      } else {
         int err = SSL_get_error_func(ssl, write_ret);
         if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
            DPRINTF("  --> got %s\n", err == SSL_ERROR_WANT_READ ? "SSL_ERROR_WANT_READ" : "SSL_ERROR_WANT_WRITE");
            // We need to repeat the write() call, even if our file descriptor becomes ready to read.
            repeat_write = true;
            ret = 0;
         } else {
            sge_dstring_sprintf(error_dstr, MSG_CANNOT_WRITE_DS, err, get_error_message());
            note_error(err);
            ret = -1;
         }
      }

      // if we get here, an error occurred
      DRETURN(ret);
   }

   /**
    * @brief Performs one step of the TLS handshake on a non-blocking socket.
    *
    * Calls SSL_accept() on a server-side connection, SSL_connect() on a client-side connection.
    * The function does not wait: when the handshake needs more data from the peer, or cannot
    * send its data yet, it returns and the caller calls it again when the socket is ready.
    * commlib drives the handshake this way from its poll loop, so a peer which does not
    * proceed with the handshake does not block the daemon.
    *
    * This function must be called after:
    * - TCP accept() or connect() has completed
    * - set_fd() has been called to associate the socket
    * - (client side, optional) set_server_name_for_sni() has been called for SNI support
    *
    * @param error_dstr Output parameter for error messages
    *
    * @return HandshakeResult::DONE when the TLS session is established,
    *         HandshakeResult::WANT_READ or HandshakeResult::WANT_WRITE when the function
    *         must be called again once the socket is readable or writable,
    *         HandshakeResult::FAILED on error, the reason is in error_dstr
    */
   OpenSSL::HandshakeResult OpenSSL::OpenSSLConnection::handshake(dstring *error_dstr) {
      DENTER(TOP_LAYER);

      if (ssl == nullptr) {
         DRETURN(HandshakeResult::FAILED);
      }

      // clear previously occurred but not yet fetched errors
      ERR_clear_error_func();

      HandshakeResult ret = HandshakeResult::DONE;
      int handshake_ret = is_server ? SSL_accept_func(ssl) : SSL_connect_func(ssl);
      if (handshake_ret <= 0) {
         int err = SSL_get_error_func(ssl, handshake_ret);
         switch (err) {
            case SSL_ERROR_WANT_READ:
            case SSL_ERROR_WANT_ACCEPT:
            case SSL_ERROR_WANT_CONNECT:
               ret = HandshakeResult::WANT_READ;
               break;
            case SSL_ERROR_WANT_WRITE:
               ret = HandshakeResult::WANT_WRITE;
               break;
            default:
               if (is_server) {
                  sge_dstring_sprintf(error_dstr, MSG_CANNOT_ACCEPT_DS, err, get_error_message());
               } else {
                  sge_dstring_sprintf(error_dstr, MSG_CANNOT_CONNECT_DS, err, get_error_message());
               }
               note_error(err);
               ret = HandshakeResult::FAILED;
               break;
         }
         DPRINTF("  --> handshake step returned SSL error %d\n", err);
      }

      DRETURN(ret);
   }

   /**
    * @brief Configures Server Name Indication (SNI) for client-side connection.
    *
    * This function sets the server hostname for SNI extension in the TLS ClientHello.
    * SNI allows the client to indicate which hostname it's attempting to connect to,
    * enabling the server to present the appropriate certificate.
    *
    * The function:
    * 1. Sets the TLS extension hostname (for SNI)
    * 2. Configures hostname verification (for certificate validation)
    *
    * This function must be called before the client side handshake(), to take effect.
    *
    * @param server_name The hostname of the server to connect to (for SNI and verification)
    * @param error_dstr Output parameter for error messages
    *
    * @return true if SNI was successfully configured, false on error
    *
    * @note Can only be called on client-side connections (is_server must be false).
    * @note Must be called before the first handshake() call to be included in the handshake.
    * @note The hostname is used both for SNI and for certificate hostname verification.
    */
   bool OpenSSL::OpenSSLConnection::set_server_name_for_sni(const char *server_name, dstring *error_dstr) const {
      DENTER(TOP_LAYER);
      bool ret = ssl != nullptr;

      // SNI and the hostname check belong to the client side. Returning true here without
      // doing anything would be worse than it looks: SSL_set1_host() below is the only
      // thing that enables certificate hostname verification for this connection. The
      // context sets SSL_VERIFY_PEER, but that validates the certificate *chain* only, and
      // SSL_get_verify_result() is never consulted - so a silent no-op would leave the
      // handshake accepting any certificate signed by the cluster CA, one issued for a
      // different host included.
      if (ret) {
         if (is_server) {
            sge_dstring_copy_string(error_dstr, MSG_SSL_SNI_CALLED_ON_SERVER);
            ret = false;
         }
      }

      if (ret) {
         // clear previously occurred but not yet fetched errors
         ERR_clear_error_func();

         // Set hostname for SNI
         // Macro: SSL_set_tlsext_host_name(s, name)
         SSL_ctrl_func(ssl, SSL_CTRL_SET_TLSEXT_HOSTNAME, TLSEXT_NAMETYPE_host_name, (void *)server_name);
         // Configure server hostname check. SSL_set1_dnsname() replaces SSL_set1_host() in
         // OpenSSL 4, OpenSSL 3 does not have it.
#if OPENSSL_VERSION_MAJOR >= 4
         if (!SSL_set1_dnsname_func(ssl, server_name)) {
#else
         if (!SSL_set1_host_func(ssl, server_name)) {
#endif
            sge_dstring_sprintf(error_dstr, MSG_CANNOT_SET_SERVERNAME_S, get_error_message());
            ret = false;
         }
      }

      DRETURN(ret);
   }

} // namespace ocs::uti

#endif
