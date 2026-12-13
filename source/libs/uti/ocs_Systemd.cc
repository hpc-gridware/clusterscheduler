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
 * @brief Implementation of the systemd integration declared in ocs_Systemd.h
 */

#include <charconv>
#include <string>
#include <system_error>

#include "ocs_Systemd.h"
#include "uti/ocs_Alloc.h"
#include "uti/ocs_strerror.h"

namespace ocs::uti {
   /** @brief Whether systemd would accept a device for the DeviceAllow of a unit
    *
    * systemd takes either a device node or a pattern below `/dev`, or a device class
    * specifier beginning with `char-` or `block-`; it refuses anything else with
    * "DeviceAllow= requires device node or pattern". Whether the node exists does not
    * matter to it - a path which is not there simply allows nothing.
    *
    * A value systemd refuses makes the whole scope of a job fail to be created, so this
    * is checked when the configuration is written and again before the property is built.
    *
    * @param device one device of a `devices` characteristic, without its access mode
    * @return true when systemd would accept it
    */
   bool
   systemd_device_is_valid(const std::string &device) {
      // whitespace would make systemd read the remainder of the value as the access mode
      if (device.empty() || device.find_first_of(" \t") != std::string::npos) {
         return false;
      }

      // a device class specifier, e.g. "char-pts" or "block-*"
      if (device.starts_with("char-") || device.starts_with("block-")) {
         return true;
      }

      // a device node or a pattern below /dev. "/dev" itself is accepted by systemd,
      // "/dev/" with nothing behind it is not.
      return device == "/dev" || (device.starts_with("/dev/") && device.length() > 5);
   }
} // namespace ocs::uti

#if defined(OCS_WITH_SYSTEMD)
#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <dlfcn.h>
#include <sys/stat.h>
#include <system_error>

#include "sge_bootstrap_env.h"
#include "sge_log.h"
#include "sge_rmon_macros.h"
#include "sge_time.h"

#include "msg_utilib.h"
#include "ocs_Systemd.h"
#include "ocs_string_format.h"

namespace ocs::uti {
   static const int NUM_SD_BUS_RETRIES = 5; // Number of retries for sd_bus_* methods after EINTR
   static const int NUM_SCOPE_ATTEMPTS = 10;  // attempts to move a shepherd into an inactive scope
   static const int SCOPE_RETRY_DELAY_US = 20000; // delay between these attempts


   //================================================================================
   // static members
   void *ocs::uti::Systemd::lib_handle = nullptr;
   sd_bus_open_system_func_t Systemd::sd_bus_open_system_func = nullptr;
   sd_bus_unref_func_t Systemd::sd_bus_unref_func = nullptr;
   sd_bus_unref_func_t Systemd::sd_bus_flush_close_unref_func = nullptr;
   sd_bus_is_open_func_t Systemd::sd_bus_is_open_func = nullptr;
   sd_bus_get_fd_func_t Systemd::sd_bus_get_fd_func = nullptr;
   sd_bus_call_method_func_t Systemd::sd_bus_call_method_func = nullptr;
   sd_bus_message_read_func_t Systemd::sd_bus_message_read_func = nullptr;
   sd_bus_message_new_method_call_func_t Systemd::sd_bus_message_new_method_call_func = nullptr;
   sd_bus_message_unref_func_t Systemd::sd_bus_message_unref_func = nullptr;
   sd_bus_message_append_func_t Systemd::sd_bus_message_append_func = nullptr;
   sd_bus_message_append_array_func_t Systemd::sd_bus_message_append_array_func = nullptr;
   sd_bus_message_open_container_func_t Systemd::sd_bus_message_open_container_func = nullptr;
   sd_bus_message_close_container_func_t Systemd::sd_bus_message_close_container_func = nullptr;
   sd_bus_call_func_t Systemd::sd_bus_call_func = nullptr;
   sd_bus_add_match_func_t Systemd::sd_bus_add_match_func = nullptr;
   sd_bus_match_signal_func_t Systemd::sd_bus_match_signal_func = nullptr;
   sd_bus_slot_unref_func_t Systemd::sd_bus_slot_unref_func = nullptr;
   sd_bus_process_func_t Systemd::sd_bus_process_func = nullptr;
   sd_bus_wait_func_t Systemd::sd_bus_wait_func = nullptr;
   sd_bus_message_get_member_func_t Systemd::sd_bus_message_get_member_func = nullptr;
   sd_bus_message_get_sender_func_t Systemd::sd_bus_message_get_sender_func = nullptr;
   sd_bus_path_encode_func_t Systemd::sd_bus_path_encode_func = nullptr;
   sd_bus_get_property_func_t Systemd::sd_bus_get_property_func = nullptr;
   sd_bus_error_free_func_t Systemd::sd_bus_error_free_func = nullptr;
   sd_bus_set_method_call_timeout_func_t Systemd::sd_bus_set_method_call_timeout_func = nullptr;

   bool Systemd::running_as_service{false};
   int Systemd::cgroup_version{};
   int Systemd::systemd_version{};

   /**
    * @brief Name of the toplevel slice.
    *
    * A function-local static instead of a static data member. libuti is linked statically into
    * the executables and into the shared libraries they load (e.g. the spooling libraries). A
    * static data member with a destructor is defined in each of them; the executable's
    * definition interposes the others, but every module registers its destructor for it, so the
    * one object is destroyed several times at exit. A function-local static is constructed by
    * the copy of the function which runs, and only that copy registers its destructor.
    *
    * @return the slice name, empty when not running under systemd control
    */
   std::string &Systemd::slice_name() {
      static std::string name;
      return name;
   }

   /**
    * @brief Name of the service (or scope) this process runs in.
    *
    * A function-local static instead of a static data member, see slice_name().
    *
    * @return the service name, empty before initialize()
    */
   std::string &Systemd::service_name() {
      static std::string name;
      return name;
   }

   /**
    * @brief Properties which are not available on all OSes or systemd versions.
    *
    * Maps the property name to whether it is available. A function-local static instead of a
    * static data member, see slice_name().
    *
    * @return the properties checked so far
    */
   std::map<std::string, bool> &Systemd::unclear_properties() {
      static std::map<std::string, bool> properties;
      return properties;
   }

   /**
    * @brief Replace an error text with a formatted one, as sge_dstring_sprintf() did
    *
    * clear() keeps the capacity of @p error_text, so a caller which reserved enough before (e.g. the child of
    * sge_execd after fork(), see execd_move_shepherd_to_scope()) gets the text without an allocation.
    *
    * @param error_text the text to replace
    * @param format the printf format, e.g. a `MSG_...` text of the message catalogue
    * @param ... the arguments of @p format
    * @return nothing
    */
   static void
   set_error_text(std::string &error_text, const char *format, ...) __attribute__((format(printf, 2, 3)));

   static void
   set_error_text(std::string &error_text, const char *format, ...) {
      error_text.clear();
      va_list ap;
      va_start(ap, format);
      ocs::uti::vsprintf_append(error_text, format, ap);
      va_end(ap);
   }

   /**
    * @brief The message of a failed sd-bus call, for a `%s` in an error text
    *
    * The message of an sd_bus_error may be nullptr, e.g. when libsystemd ran out of memory filling it in, and a
    * nullptr must not be passed for a `%s`.
    *
    * @param error the error object the sd-bus call filled in
    * @param r the negative errno the call returned
    * @return the message of @p error, or the text of @p r when there is none
    */
   static const char *
   bus_error_text(const sd_bus_error &error, const int r) {
      return error.message != nullptr ? error.message : ocs_strerror(-r);
   }

   // @todo move somewhere else
   static std::string
   get_slice_file_name() {
      std::string ret = bootstrap_get_sge_root();
      ret += "/";
      ret += bootstrap_get_sge_cell();
      ret += "/common/slice_name";
      return ret;
   }

   // @todo move somewhere else
   // @todo add an error text for reporting errors?
   static bool
   read_one_line_file(const std::string &file_name, std::string &line) {
      bool ret = false;

      if (std::filesystem::exists(file_name)) {
         std::ifstream file(file_name);
         if (file.is_open()) {
            if (std::getline(file, line)) {
               ret = true;
            }
            file.close();
         }
      }

      return ret;
   }

   /*!
    * @brief Does a failed sd-bus call report that the property does not exist?
    *
    * A property which systemd does not implement and a unit which does not exist reach the
    * caller as the same negative errno, so the two can only be told apart by the D-Bus error
    * name, and only before the sd_bus_error is freed.
    *
    * An unimplemented property comes back as UnknownProperty - the message text mentions the
    * interface as well, because systemd cannot tell which of the two the caller got wrong, and
    * a wrong interface arrives under the same name on some versions. Either way the answer is
    * about the interface and holds for every unit. A unit which is not loaded comes back as
    * NoSuchUnit instead, and that says nothing about the property.
    *
    * @param error the error object the sd-bus call filled in
    * @return true if systemd reported an unknown property or an unknown interface
    */
   static bool
   is_unknown_property_error(const sd_bus_error *error) {
      return error->name != nullptr &&
             (strcmp(error->name, SD_BUS_ERROR_UNKNOWN_PROPERTY) == 0 ||
              strcmp(error->name, SD_BUS_ERROR_UNKNOWN_INTERFACE) == 0);
   }

   /**
    * @brief Open libsystemd and work out how this process is running
    *
    * Loads the systemd shared library and resolves the sd-bus entry points, then determines whether the
    * process is itself running as a systemd service, which cgroup version is in use and which systemd version.
    *
    * @param service_name_in name of the service this process runs as
    * @param[out] error_text receives the reason on failure, its content is replaced. It stays untouched when the
    *                        cell has no slice name file (false is returned then), and it may hold the text of a
    *                        failed query even when true is returned
    * @return true on success
    * @note This function should be called before using any other methods of the Systemd class.
    * @note Must be root when calling this function (in our daemons before switching to admin user).
    */
   bool
   Systemd::initialize(const std::string &service_name_in, std::string &error_text) {
      DENTER(TOP_LAYER);
      bool ret = true;

      if (std::filesystem::exists("/sys/fs/cgroup/systemd")) {
         // cgroup v1 is available
         cgroup_version = 1;
      } else if (std::filesystem::exists("/sys/fs/cgroup/system.slice")) {
         // cgroup v2 is available
         cgroup_version = 2;
      } else {
         set_error_text(error_text, SFNMAX, MSG_SYSTEMD_CANNOT_DETECT_CGROUP_VERSION);
         ret = false;
      }
      DPRINTF("==> cgroup version: %d\n", cgroup_version);

      // To use systemd, we need to be root (for writing operations)
      if (ret && getuid() != 0) {
         set_error_text(error_text, SFNMAX, MSG_SYSTEMD_NOT_ROOT);
         ret = false;
      }

      // initialize only once
      if (ret && lib_handle != nullptr) {
         set_error_text(error_text, SFNMAX, MSG_SYSTEMD_ALREADY_INITIALIZED);
         ret = false;
      }

      // Load the shared library and the required functions
      if (ret) {
         const char *libsystemd = "libsystemd.so.0";
         lib_handle = dlopen(libsystemd, RTLD_LAZY);
         if (lib_handle == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_OPEN_LIB_SS, libsystemd, dlerror());
            ret = false;
         }
      }

      // load the functions
      const char *func;
      if (ret) {
         func = "sd_bus_open_system";
         sd_bus_open_system_func = reinterpret_cast<sd_bus_open_system_func_t>(dlsym(lib_handle, func));
         if (sd_bus_open_system_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         // we need both ways of dropping a connection: sd_bus_flush_close_unref() for one which is
         // still open, sd_bus_unref() for one which is broken - see the destructor
         func = "sd_bus_unref";
         sd_bus_unref_func = reinterpret_cast<sd_bus_unref_func_t>(dlsym(lib_handle, func));
         if (sd_bus_unref_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_flush_close_unref";
         sd_bus_flush_close_unref_func =
               reinterpret_cast<sd_bus_unref_func_t>(dlsym(lib_handle, func));
         if (sd_bus_flush_close_unref_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_is_open";
         sd_bus_is_open_func = reinterpret_cast<sd_bus_is_open_func_t>(dlsym(lib_handle, func));
         if (sd_bus_is_open_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_get_fd";
         sd_bus_get_fd_func = reinterpret_cast<sd_bus_get_fd_func_t>(dlsym(lib_handle, func));
         if (sd_bus_get_fd_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_call_method";
         sd_bus_call_method_func = reinterpret_cast<sd_bus_call_method_func_t>(dlsym(lib_handle, func));
         if (sd_bus_call_method_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_message_read";
         sd_bus_message_read_func = reinterpret_cast<sd_bus_message_read_func_t>(dlsym(lib_handle, func));
         if (sd_bus_message_read_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }

      if (ret) {
         func = "sd_bus_message_new_method_call";
         sd_bus_message_new_method_call_func = reinterpret_cast<sd_bus_message_new_method_call_func_t>(dlsym(lib_handle, func));
         if (sd_bus_message_new_method_call_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_message_unref";
         sd_bus_message_unref_func = reinterpret_cast<sd_bus_message_unref_func_t>(dlsym(lib_handle, func));
         if (sd_bus_message_unref_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_message_append";
         sd_bus_message_append_func = reinterpret_cast<sd_bus_message_append_func_t>(dlsym(lib_handle, func));
         if (sd_bus_message_append_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_message_append_array";
         sd_bus_message_append_array_func = reinterpret_cast<sd_bus_message_append_array_func_t>(dlsym(lib_handle, func));
         if (sd_bus_message_append_array_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_message_open_container";
         sd_bus_message_open_container_func = reinterpret_cast<sd_bus_message_open_container_func_t>(dlsym(lib_handle, func));
         if (sd_bus_message_open_container_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_message_close_container";
         sd_bus_message_close_container_func = reinterpret_cast<sd_bus_message_close_container_func_t>(dlsym(lib_handle, func));
         if (sd_bus_message_close_container_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_call";
         sd_bus_call_func = reinterpret_cast<sd_bus_call_func_t>(dlsym(lib_handle, func));
         if (sd_bus_call_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_add_match";
         sd_bus_add_match_func = reinterpret_cast<sd_bus_add_match_func_t>(dlsym(lib_handle, func));
         if (sd_bus_add_match_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_match_signal";
         sd_bus_match_signal_func = reinterpret_cast<sd_bus_match_signal_func_t>(dlsym(lib_handle, func));
         if (sd_bus_match_signal_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_slot_unref";
         sd_bus_slot_unref_func = reinterpret_cast<sd_bus_slot_unref_func_t>(dlsym(lib_handle, func));
         if (sd_bus_slot_unref_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_process";
         sd_bus_process_func = reinterpret_cast<sd_bus_process_func_t>(dlsym(lib_handle, func));
         if (sd_bus_process_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_wait";
         sd_bus_wait_func = reinterpret_cast<sd_bus_wait_func_t>(dlsym(lib_handle, func));
         if (sd_bus_wait_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_message_get_sender";
         sd_bus_message_get_sender_func = reinterpret_cast<sd_bus_message_get_sender_func_t>(dlsym(lib_handle, func));
         if (sd_bus_message_get_sender_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_message_get_member";
         sd_bus_message_get_member_func = reinterpret_cast<sd_bus_message_get_member_func_t>(dlsym(lib_handle, func));
         if (sd_bus_message_get_member_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_path_encode";
         sd_bus_path_encode_func = reinterpret_cast<sd_bus_path_encode_func_t>(dlsym(lib_handle, func));
         if (sd_bus_path_encode_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_get_property";
         sd_bus_get_property_func = reinterpret_cast<sd_bus_get_property_func_t>(dlsym(lib_handle, func));
         if (sd_bus_get_property_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         func = "sd_bus_error_free";
         sd_bus_error_free_func = reinterpret_cast<sd_bus_error_free_func_t>(dlsym(lib_handle, func));
         if (sd_bus_error_free_func == nullptr) {
            set_error_text(error_text, MSG_SYSTEMD_LOAD_FUNC_SS, func, dlerror());
            ret = false;
         }
      }
      if (ret) {
         // Optional, and the only one which is: sd_bus_set_method_call_timeout() is in libsystemd
         // from version 246 on, and in the Red Hat 8 backport of 239. Where it is missing, the
         // connection keeps libsystemd's 25 second default - worse than what connect() asks for,
         // but no reason to refuse the systemd integration altogether.
         func = "sd_bus_set_method_call_timeout";
         sd_bus_set_method_call_timeout_func =
               reinterpret_cast<sd_bus_set_method_call_timeout_func_t>(dlsym(lib_handle, func));
         if (sd_bus_set_method_call_timeout_func == nullptr) {
            DPRINTF("the systemd library has no %s, keeping its default method call timeout", func);
         }
      }

      if (ret) {
         // We will need the slice name for the service name, read it once.
         // If we have a slice name, we can figure out if we are running as a service.
         service_name() = service_name_in;
         std::string slice_file_name = get_slice_file_name();
         ret = read_one_line_file(slice_file_name, slice_name());
         if (ret) {
            // build service name, e.g. "ocs6444-execd.service"
            std::string full_service_name = slice_name() + "-" + service_name();
            // get unit path of service
            Systemd systemd;
            if (systemd.connect(error_text)) {
               // get systemd version
               std::string systemd_version_str;
               systemd.sd_bus_get_property("Manager", "", "Version", systemd_version_str, error_text);
               // Prefix (CS-3423): the property is e.g. "252.38-1.el9" or "255 (255.4-1ubuntu8)", only the leading
               // number is the version. std::stoi() threw when there was none and ended the daemon; the version
               // stays 0 then.
               const char *const first = systemd_version_str.data();
               const char *const last = first + systemd_version_str.size();
               if (int version = 0; std::from_chars(first, last, version).ec == std::errc{}) {
                  systemd_version = version;
               }
               DPRINTF("systemd version: %d", systemd_version);

               std::string service_unit_path;
               bool have_service_unit = systemd.sd_bus_method_s_o("GetUnit", full_service_name, service_unit_path,
                                                                  error_text);
               if (have_service_unit) {
                  DPRINTF("have_service_unit: %s", service_unit_path.c_str());
                  // get the unit path of this process
                  std::string pid_unit_path;
                  bool have_pid_unit = systemd.sd_bus_method_u_o("GetUnitByPID", getpid(), pid_unit_path, error_text);
                  // compare both unit paths, if they are equal then we are running as service
                  if (have_pid_unit) {
                     DPRINTF("have_pid_unit: %s", pid_unit_path.c_str());
                     if (service_unit_path.compare(pid_unit_path) == 0) {
                        running_as_service = true;
                        DPRINTF("we are running as systemd service: %s", service_unit_path.c_str());
                     }
                  } else {
                     DPRINTF("could not get unit path for pid %d: %s", getpid(), error_text.c_str());
                     // this is OK, we might not be running as a service
                  }
               } else {
                  DPRINTF("could not get unit path for service %s: %s", full_service_name.c_str(), error_text.c_str());
                  // this is OK, we might not be running as a service
               }
            } else {
               DPRINTF("cannot connect to systemd: %s", error_text.c_str());
               ret = false;
            }
         } else {
            DPRINTF("slice name file " SFQ "does not exist or is not readable", slice_file_name.c_str());
         }
      }

      // if we could not load the library or the functions,
      // or we cannot connect to the systemd,
      // then close the library
      if (!ret && lib_handle != nullptr) {
         dlclose(lib_handle);
         lib_handle = nullptr;
      }

      DPRINTF("Systemd::initialize() returning %d\n", ret);
      return ret;
   }

   /*!
    * @brief Check if systemd is available
    *
    * This function checks if the systemd library is loaded and available for use.
    * It returns true if the library is loaded, otherwise false.
    *
    * @return true if systemd is available, false otherwise
    */
   bool
   Systemd::is_systemd_available() {
      // Check if systemd is available
      return lib_handle != nullptr;
   }

   /*!
    * @brief Check if we are running as a systemd service
    *
    * This function checks if the current process is running as a systemd service.
    * It returns true if the process is running as a service, otherwise false.
    *
    * @return true if running as a service, false otherwise
    */
   bool
   Systemd::is_running_as_service() {
      return running_as_service;
   }

   /*!
    * @brief Check if a property is available for a given scope
    *
    * This function checks if a specific property is available for a given scope.
    * It caches the result to avoid repeated checks for the same property.
    * We test on a job scope (of the first job running after sge_execd starts). So far all jobs
    * have the same accounting settings, so we can cache the result.
    *
    * Only an answer which is about the property is remembered. The scope we probe belongs to a
    * job and can end while we are asking about it, and a unit which is gone answers in a way
    * that looks exactly like an unavailable property. Caching that would switch the property
    * off for every job until the execd is restarted, so such an answer is dropped instead.
    *
    * @param property_name The name of the property to check
    * @param scope_name The name of the job scope to check the property against
    * @return true if the property is available, false otherwise
    */
   bool
   Systemd::has_property(const std::string &property_name, const std::string &scope_name) {
      DENTER(TOP_LAYER);

      // Check if the property is already cached
      bool ret = false;
      if (unclear_properties().contains(property_name)) {
         ret = unclear_properties()[property_name];
      } else {
         // we do not yet know if this property is available
         uint64_t value;
         std::string error_text;
         bool property_unknown = false;
         if (sd_bus_get_property("Scope", scope_name, property_name, value, error_text,
                                 &property_unknown)) {
            // Some properties (e.g. MemoryPeak on cgroup v1) exist on the bus but return
            // UINT64_MAX to signal "no data". Treat that as "not really available" so we
            // fall back to the alternative code path instead of caching a bogus value.
            if (value == std::numeric_limits<uint64_t>::max()) {
               // A scope which has ended gives the same answer for every counter: systemd
               // creates a stub unit for the object path we ask about and the stub has no
               // cgroup to read. Only remember the answer while the scope is still active.
               std::string state;
               if (sd_bus_get_property("Unit", scope_name, "ActiveState", state, error_text) &&
                   state.compare("active") == 0) {
                  DPRINTF("property %s is reported by systemd but returns UINT64_MAX (no data)",
                          property_name.c_str());
                  unclear_properties()[property_name] = false;
               } else {
                  DPRINTF("property %s returned UINT64_MAX for scope %s, which is not active - "
                          "the answer is about the scope, not about the property",
                          property_name.c_str(), scope_name.c_str());
               }
            } else {
               DPRINTF("property %s is reported by systemd", property_name.c_str());
               unclear_properties()[property_name] = true;
               ret = true;
            }
         } else if (property_unknown) {
            DPRINTF("property %s is not reported by systemd", property_name.c_str());
            unclear_properties()[property_name] = false;
         } else {
            DPRINTF("retrieving property %s for scope %s failed: %s",
                    property_name.c_str(), scope_name.c_str(), error_text.c_str());
            DPRINTF("we do not know if it would be available or not, so we assume it is unclear");
         }
      }

      DRETURN(ret);
   }

   //================================================================================
   // instance methods

   /*!
    * @brief Constructor for the Systemd class
    *
    * This constructor initializes the Systemd object and sets the bus pointer to nullptr.
    */
   Systemd::Systemd()
      : bus(nullptr), bus_fd(-1), bus_fd_inode(0), error_class(ErrorClass::none), quiet(false) {
   }

   /*!
    * @brief Classify the return code of a failed sd-bus call
    *
    * The raw return code is the only place where the three situations behind a failure can still
    * be told apart, and it is visible here and nowhere else. Callers get the result through
    * get_error_class() and can then decide whether to carry on, to report, or to give up.
    *
    * A transport failure is sticky: the connection stays unusable until a new one is opened. It
    * is reported once, with the bus state, so that a recurrence can be diagnosed from the
    * messages file; the calls which follow it are failed without touching the socket.
    *
    * @param r the negative errno an sd-bus function returned
    * @param error_text the message the caller has already built for this failure, used in the log
    * @return nothing
    */
   void
   Systemd::classify_error(int r, const std::string &error_text) const {
      if (error_class == ErrorClass::transport) {
         // The connection is already known to be gone. A later error code cannot change that,
         // and it is also what keeps the message below to one per lost connection.
         return;
      }

      switch (-r) {
         case ECONNRESET:
         case ENOTCONN:
         case EPIPE:
         case ESHUTDOWN:
         // The connection also counts as gone when its file descriptor is not a socket of ours
         // any more, which is what CS-2552 is about: another part of the process closed the
         // number and something else may own it now. Talking to that is worse than futile.
         case EBADF:
         case ENOTSOCK:
            error_class = ErrorClass::transport;
            if (!quiet) {
               ERROR(MSG_SYSTEMD_CONNECTION_LOST_SISI, error_text.c_str(), r,
                     ocs_strerror(-r), bus != nullptr ? sd_bus_is_open_func(bus) : -1);
            }
            break;
         case ETIMEDOUT:
            // The bus is there, the socket is open, but nothing answered within the timeout
            // which connect() set. Every further call in this pass would cost the same wait,
            // so the caller is expected to give up for now and try again later.
            error_class = ErrorClass::timeout;
            break;
         case ENOENT:
            error_class = ErrorClass::unit_gone;
            break;
         case EACCES:
         case EPERM:
            error_class = ErrorClass::refused;
            break;
         default:
            error_class = ErrorClass::other;
            break;
      }
   }

   /*!
    * @brief Is the file descriptor of the connection still the one we got when we connected?
    *
    * libsystemd owns the file descriptor of a connection and closes it when the connection is
    * dropped. If another part of the process closed it in the meantime, libsystemd aborts the
    * whole process in an assertion in its safe_close(). And if the number has been reused for an
    * unrelated file or socket by then, libsystemd would close that one instead.
    *
    * Both cases are detected by comparing the inode the file descriptor points to with the one it
    * pointed to when we connected.
    *
    * @return true if the file descriptor is still ours, or if we have none to check
    */
   bool
   Systemd::bus_fd_is_ours() const {
      DENTER(TOP_LAYER);

      if (bus_fd < 0) {
         // we never got a file descriptor - there is nothing we could verify
         DRETURN(true);
      }

      struct stat st{};
      if (fstat(bus_fd, &st) != 0) {
         DRETURN(false);
      }

      DRETURN(static_cast<uint64_t>(st.st_ino) == bus_fd_inode);
   }

   /*!
    * @brief What the file descriptor of the connection refers to now
    *
    * Used when reporting a file descriptor which has been closed by someone else: what the number
    * has been reused for usually points at the code which closed it.
    *
    * @return the target of /proc/self/fd/<file descriptor>, or "unknown" if it cannot be read
    */
   std::string
   Systemd::bus_fd_target() const {
      DENTER(TOP_LAYER);
      std::string ret{"unknown"};

      if (bus_fd >= 0) {
         std::string link{"/proc/self/fd/"};
         link += std::to_string(bus_fd);

         std::error_code ec;
         std::filesystem::path target = std::filesystem::read_symlink(link, ec);
         if (!ec) {
            ret = target.string();
         }
      }

      DRETURN(ret);
   }

   /*!
    * @brief Destructor for the Systemd class
    *
    * Drops the reference to the bus connection, if there is one.
    *
    * A connection whose file descriptor has been closed by someone else is not dropped at all,
    * see bus_fd_is_ours().
    *
    * A connection which is still open is flushed and closed, so that messages which have not been
    * written yet still get delivered. A connection which is no longer open is only unreferenced:
    * flushing it would do I/O on a dead socket without being able to deliver anything.
    * sd_bus_is_open() also reports an error for a connection which was created in a different
    * process, e.g. in a child after fork(), which again means: do not do any I/O on it.
    */
   Systemd::~Systemd() {
      if (bus != nullptr) {
         if (!bus_fd_is_ours()) {
            // Dropping the connection makes libsystemd close the file descriptor, and it aborts
            // the process when that fails. Leak the connection object instead: a small leak in a
            // rare case is better than a dead daemon. The error message tells us that we have a
            // bug somewhere else - whoever closed the file descriptor did not own it.
            if (!quiet) {
               ERROR(MSG_SYSTEMD_BUS_FD_CLOSED_IS, bus_fd, bus_fd_target().c_str());
            }
         } else if (sd_bus_is_open_func(bus) > 0) {
            sd_bus_flush_close_unref_func(bus);
         } else {
            sd_bus_unref_func(bus);
         }
         bus = nullptr;
      }
   }

   /*!
    * @brief Connect to the systemd bus
    *
    * This function attempts to connect to the systemd bus using the sd_bus_open_system_func.
    * If the connection is successful, it returns true. If there is an error, it sets
    * error_text to an appropriate error message and returns false.
    *
    * @param error_text receives the reason on failure, its content is replaced
    * @param method_call_timeout How long one call on this connection may take, in microseconds.
    *        Zero leaves libsystemd's own default in place, see DEFAULT_METHOD_CALL_TIMEOUT.
    * @return true if the connection was successful, false otherwise
    */
   bool
   Systemd::connect(std::string &error_text, uint64_t method_call_timeout) {
      bool ret = true;

      error_class = ErrorClass::none;

      int r = sd_bus_open_system_func(&bus);
      if (r < 0) {
         set_error_text(error_text, MSG_SYSTEMD_CANNOT_CONNECT_IS, r, ocs_strerror(-r));
         ret = false;
      } else {
         // remember the file descriptor and the socket it points to, see bus_fd_is_ours()
         struct stat st{};
         bus_fd = sd_bus_get_fd_func(bus);
         if (bus_fd >= 0 && fstat(bus_fd, &st) == 0) {
            bus_fd_inode = st.st_ino;
         } else {
            bus_fd = -1;
         }

         // Bound every call which will be made on this connection. The call can only fail on
         // an invalid argument, and a connection with libsystemd's own timeout is still a usable
         // one, so the result is not checked. The function is missing in an old libsystemd, see
         // initialize(), and a caller may ask for no bound at all by passing zero.
         if (method_call_timeout > 0 && sd_bus_set_method_call_timeout_func != nullptr) {
            sd_bus_set_method_call_timeout_func(bus, method_call_timeout);
         }
      }

      return ret;
   }

   /*!
    * @brief Check if the systemd bus is connected
    *
    * This function checks if the bus pointer is not nullptr, indicating that a connection
    * to the systemd bus has been established.
    *
    * @return true if connected to the systemd bus, false otherwise
    */
   bool
   Systemd::connected() const {
      return bus != nullptr;
   }

   /*!
    * @brief Can this connection still be used?
    *
    * connected() only says that we once got a bus object; it stays true after the connection has
    * been reset. This asks systemd itself, and it also honours a transport failure we have
    * already seen, so that the calls after a lost connection fail without touching the socket.
    *
    * @return true if a call on this connection still has a chance of succeeding
    */
   bool
   Systemd::is_usable() const {
      if (bus == nullptr || error_class == ErrorClass::transport) {
         return false;
      }

      return sd_bus_is_open_func(bus) > 0;
   }

   /*!
    * @brief Call a systemd method with a string input and get an object output
    *
    * This function calls a systemd method with a string input and retrieves an object output.
    * An object is represented as a string in this context, which is the path to the object.
    * It handles retries in case of EINTR errors and returns true if the call was successful,
    * otherwise it sets error_text to an appropriate error message.
    *
    * @param method The name of the systemd method to call
    * @param input The input string to pass to the method
    * @param output A reference to a string where the output will be stored
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the method call was successful, false otherwise
    */
   bool
   Systemd::sd_bus_method_s_o(const std::string &method, std::string &input, std::string &output,
                              std::string &error_text) const {
      bool ret = true;

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error().
      if (!is_usable()) {
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         return false;
      }

      bool retry_on_interrupt = true;        // retry on EINTR
      int retries = 0;
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         sd_bus_error error = SD_BUS_ERROR_NULL;
         sd_bus_message *m = nullptr;
         int r = sd_bus_call_method_func(bus, "org.freedesktop.systemd1",  // service to contact
                                  "/org/freedesktop/systemd1",          // object path
                                  "org.freedesktop.systemd1.Manager",   // interface name
                                  method.c_str(),                       // method name
                                  &error,                               // object to return error in
                                  &m,                                   // return message on success
                                  "s",                                  // input signature
                                  input.c_str());                       // first argument
         if (r < 0) {
            if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, method.c_str(), input.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         } else {
            const char *result = nullptr;
            r = sd_bus_message_read_func(m, "o", &result);
            if (r < 0) {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_READ_RESULT_SISS, method.c_str(), r, ocs_strerror(-r));
               ret = false;
            } else {
               if (result == nullptr) {
                  set_error_text(error_text, MSG_SYSTEMD_EMPTY_RESULT_S, method.c_str());
                  ret = false;
               } else {
                  output = result;
               }
            }
         }
         sd_bus_error_free_func(&error);
         sd_bus_message_unref_func(m);
      }

      return ret;
   }

   /*!
    * @brief Call a systemd method with a uint32_t input and get an object output
    *
    * This function calls a systemd method with a uint32_t input and retrieves an object output.
    * An object is represented as a string in this context, which is the path to the object.
    * It handles retries in case of EINTR errors and returns true if the call was successful,
    * otherwise it sets error_text to an appropriate error message.
    *
    * @param method The name of the systemd method to call
    * @param input The input uint32_t to pass to the method
    * @param output A reference to a string where the output will be stored
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the method call was successful, false otherwise
    */
   bool
   Systemd::sd_bus_method_u_o(const std::string &method, uint32_t input, std::string &output,
                              std::string &error_text) const {
      bool ret = true;

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error().
      if (!is_usable()) {
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         return false;
      }

      bool retry_on_interrupt = true;        // retry on EINTR
      int retries = 0;
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         sd_bus_error error = SD_BUS_ERROR_NULL;
         sd_bus_message *m = nullptr;
         int r = sd_bus_call_method_func(bus, "org.freedesktop.systemd1",  // service to contact
                                  "/org/freedesktop/systemd1",          // object path
                                  "org.freedesktop.systemd1.Manager",   // interface name
                                  method.c_str(),                       // method name
                                  &error,                               // object to return error in
                                  &m,                                   // return message on success
                                  "u",                                  // input signature
                                 input);                                // first argument
         if (r < 0) {
            if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, method.c_str(), std::to_string(input).c_str(),
                              r, bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         } else {
            const char *result = nullptr;
            r = sd_bus_message_read_func(m, "o", &result);
            if (r < 0) {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_READ_RESULT_SISS, method.c_str(), r, ocs_strerror(-r));
               ret = false;
            } else {
               if (result == nullptr) {
                  set_error_text(error_text, MSG_SYSTEMD_EMPTY_RESULT_S, method.c_str());
                  ret = false;
               } else {
                  output = result;
               }
            }
         }
         sd_bus_error_free_func(&error);
         sd_bus_message_unref_func(m);
      }

      return ret;
   }

   /*!
    * @brief Move a shepherd process to a systemd scope
    *
    * This function moves a shepherd process identified by its PID to a systemd scope.
    * It first checks if the scope exists, and if not, it creates it. If the scope already
    * exists, it attaches the shepherd process to it. It handles retries in case of EINTR errors
    * and returns true if the operation was successful, otherwise it sets error_text to an
    * appropriate error message.
    *
    * systemd stops the scope as soon as its last shepherd has exited. Until systemd has
    * unloaded it, the scope still exists but is inactive: attaching to it is refused, and so is
    * creating it again. That usually lasts only a few milliseconds, but a scope that ended as
    * failed stays loaded until its failed state is reset. In that case the failed state is reset
    * and the whole sequence is repeated, up to NUM_SCOPE_ATTEMPTS times.
    *
    * @param pid The PID of the shepherd process to move
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the operation was successful, false otherwise
    */
   bool
   Systemd::move_shepherd_to_scope(pid_t pid, std::string &error_text) const {
      DENTER(TOP_LAYER);

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error(). move_shepherd_to_scope_once() calls GetUnit
      // itself, it does not only go through the guarded helpers.
      if (!is_usable()) {
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         DRETURN(false);
      }

      std::string full_scope_name = slice_name() + "-" + "shepherds.scope";
      std::string full_slice_name = slice_name() + ".slice";

      bool ret = false;
      for (int attempt = 0; attempt < NUM_SCOPE_ATTEMPTS; attempt++) {
         if (attempt > 0) {
            DPRINTF("Systemd::move_shepherd_to_scope: scope is inactive, attempt %d\n",
                    attempt + 1);
            error_text.clear();
            reset_failed_unit(full_scope_name);
            usleep(SCOPE_RETRY_DELAY_US);
         }
         bool scope_inactive = false;
         ret = move_shepherd_to_scope_once(full_scope_name, full_slice_name, pid, scope_inactive,
                                           error_text);
         if (ret || !scope_inactive || !is_usable()) {
            break;
         }
      }

      DRETURN(ret);
   }

   /*!
    * @brief Move a shepherd process to a systemd scope, single attempt
    *
    * Looks the scope up with GetUnit, attaches the shepherd to it if it exists and creates it
    * otherwise. Handles the races with other shepherds and with systemd removing the scope.
    *
    * @param scope The name of the shepherds scope
    * @param slice The name of the slice the scope is created in
    * @param pid The PID of the shepherd process to move
    * @param scope_inactive Set to true if the attempt failed only because the scope exists but is
    *                       not active (being stopped or failed), so that a new attempt can succeed
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the operation was successful, false otherwise
    */
   bool
   Systemd::move_shepherd_to_scope_once(const std::string &scope, const std::string &slice,
                                        pid_t pid, bool &scope_inactive,
                                        std::string &error_text) const {
      DENTER(TOP_LAYER);

      bool ret = true;
      bool create = false;
      const std::string &full_scope_name = scope;
      const std::string &full_slice_name = slice;
      scope_inactive = false;

      bool retry_on_interrupt = true;        // retry on EINTR
      int retries = 0;
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         DPRINTF("Systemd::move_shepherd_to_scope: Calling GetUnit\n");
         sd_bus_message *m = nullptr;
         sd_bus_error error = SD_BUS_ERROR_NULL;
         // search the unit (full_scope_name)
         // if it does not exist, then call StartTransientUnit
         // if it exists, then call AttachProcessesToUnit
         // if AttachProcessesToUnit fails with -2 (ENOENT), we might have run into a race condition:
         //    the unit was removed just between GetUnit and AttachProcessesToUnit.
         //    then call StartTransientUnit which will re-create the unit
         int r = sd_bus_call_method_func(bus, "org.freedesktop.systemd1",  // service to contact
                                     "/org/freedesktop/systemd1",          // object path
                                     "org.freedesktop.systemd1.Manager",   // interface name
                                     "GetUnit",                            // method name
                                     &error,                               // object to return error in
                                     &m,                                   // return message on success
                                     "s",                                  // input signature
                                     full_scope_name.c_str());             // input argument
         if (r < 0) {
            // ENOENT (-2): scope does not exist
            if (-r == ENOENT) {
               DPRINTF("Systemd::move_shepherd_to_scope: scope does not exist, create it\n");
               create = true;
            } else if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "GetUnit", full_scope_name.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         }

         sd_bus_error_free_func(&error);
         sd_bus_message_unref_func(m);
      }

#if 0
      // Enable for debugging the situation, that the scope did not exist, according to GetUnit,
      // but when we try to create it, it suddenly exists.
      // This can happen if sge_execd forks multiple shepherds in short succession,
      // they all see that the unit does not exist, but only one of them can create it, the others fail.
      // Submit an array job to the test host, and you should see the DPRINTF output below.
      srand(pid);
      int microsecs = rand() % 1000000;
      DPRINTF("===> sleeping for %d µsec, then %s shepherd scope %s", microsecs, create ? "creating" : "attaching to", full_scope_name.c_str());
      usleep(microsecs);
#endif

      // the scope exists, we can attach the shepherd to it
      if (ret && !create) {
         DPRINTF("Systemd::move_shepherd_to_scope: calling AttachProcessesToUnit\n");
         bool scope_not_exists = false;
         ret = attach_pid_to_scope(full_scope_name, pid, scope_not_exists, error_text);
         if (!ret && scope_not_exists) {
            // The scope vanished between GetUnit and AttachProcessesToUnit, or systemd is
            // stopping it: we have to create it again.

            // Clear the error text as we handle the error.
            error_text.clear();
            DPRINTF("Systemd::move_shepherd_to_scope: scope no longer exists, calling StartTransientUnit\n");
            ret = true;
            create = true;
         }
      }

      if (ret && create) {
         DPRINTF("Systemd::move_shepherd_to_scope: calling create_scope_with_pid\n");
         SystemdProperties_t properties;
         bool scope_already_exists = false;
         ret = create_scope_with_pid(full_scope_name, full_slice_name, properties, pid, scope_already_exists,
                                     error_text);
         if (!ret) {
            if (scope_already_exists) {
               // The scope already exists, someone (another shepherd) created it in the meantime.
               // We can try to attach the pid to the existing scope.
               DPRINTF("===> Scope already exists, while GetUnit called earlier said it didn't exist.");

               // Clear the error text as we handle the error.
               error_text.clear();

               bool scope_not_exists = false;
               ret = attach_pid_to_scope(full_scope_name, pid, scope_not_exists, error_text);
               // The scope exists but cannot be attached to: systemd is stopping it, or it ended
               // as failed. The caller resets it and tries again.
               scope_inactive = !ret && scope_not_exists;
            }
         }
      }

      DRETURN(ret);
   }

   /*!
    * @brief Reset the failed state of a unit
    *
    * Calls ResetFailedUnit. A failed transient unit is unloaded by this. Errors are ignored: the
    * unit might not be failed, or it might already be gone.
    *
    * @param unit The name of the unit
    */
   void
   Systemd::reset_failed_unit(const std::string &unit) const {
      DENTER(TOP_LAYER);

      sd_bus_message *m = nullptr;
      sd_bus_error error = SD_BUS_ERROR_NULL;
      int r = sd_bus_call_method_func(bus, "org.freedesktop.systemd1", // service to contact
                                      "/org/freedesktop/systemd1",         // object path
                                      "org.freedesktop.systemd1.Manager",  // interface name
                                      "ResetFailedUnit",                   // method name
                                      &error,                              // returned error
                                      &m,                                  // reply on success
                                      "s",                                 // input signature
                                      unit.c_str());                       // input argument
      DPRINTF("Systemd::reset_failed_unit: ResetFailedUnit(%s) returned %d\n", unit.c_str(), r);
      sd_bus_message_unref_func(m);
      sd_bus_error_free_func(&error);

      DRETURN_VOID;
   }

   /*!
    * @brief Attach a PID to a systemd scope
    *
    * This function attaches a given PID to a specified systemd scope.
    * If the operation fails as the scope does not exist, it sets the scope_not_exists flag to true and
    * returns false. It handles retries in case of EINTR errors and returns true
    * if the operation was successful, otherwise it sets error_text to an
    * appropriate error message.
    *
    * Background for the scope_not_exists flag: We can run into race conditions:
    * - We call GetUnit to check if the scope exists.
    * - If it exists, we call AttachProcessesToUnit to attach the PID to the scope.
    * - But between GetUnit and AttachProcessesToUnit, the scope might have been removed,
    *   or systemd might be stopping it. The flag is set in both cases.
    *
    * @param scope The name of the systemd scope to attach the PID to
    * @param pid The PID to attach to the scope
    * @param scope_not_exists A reference to a boolean that will be set to true if the scope does not exist
    *                         or is not active
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the operation was successful, false otherwise
    */
   bool
   Systemd::attach_pid_to_scope(const std::string &scope, pid_t pid, bool &scope_not_exists,
                                std::string &error_text) const {
      DENTER(TOP_LAYER);

      bool ret = true;
      scope_not_exists = false;

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error().
      if (!is_usable()) {
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         DRETURN(false);
      }

      DPRINTF("Systemd::attach_pid_to_scope: calling AttachProcessesToUnit\n");
      sd_bus_message *m = nullptr;
      sd_bus_error error = SD_BUS_ERROR_NULL;
      bool retry_on_interrupt = true;        // retry on EINTR
      int retries = 0;
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         int r = sd_bus_call_method_func(bus, "org.freedesktop.systemd1",  // service to contact
                                  "/org/freedesktop/systemd1",          // object path
                                  "org.freedesktop.systemd1.Manager",   // interface name
                                  "AttachProcessesToUnit",              // method name
                                  &error,                               // object to return error in
                                  &m,                                   // return message on success
                                  "ssau",                               // input signature
                                  scope.c_str(),                        //    -> scope
                                  "",                                   //    -> subcgroup
                                  1, pid);                              // array containing one pid
         if (r < 0) {
            // A scope that systemd is stopping, or that ended as failed, still exists but refuses
            // new processes with InvalidArgs ("Unit is not active, refusing").
            bool inactive = -r == EINVAL && error.name != nullptr &&
                            strcmp(error.name, SD_BUS_ERROR_INVALID_ARGS) == 0;
            if (-r == ENOENT || inactive) {
               scope_not_exists = true;
               DPRINTF("Systemd::attach_pid_to_scope: scope does not exist or is not active\n");
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "AttachProcessesToUnit", scope.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               ret = false;
            } else if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "AttachProcessesToUnit", scope.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         }

         sd_bus_message_unref_func(m);
         sd_bus_error_free_func(&error);
      }

      DRETURN(ret);
   }

   /*!
    * @brief Create a systemd scope with a given PID
    *
    * This function creates a systemd scope with the specified name and slice,
    * and attaches the given PID to it. It also sets properties for the scope.
    * If the scope already exists, it sets the scope_already_exists flag to true
    * and returns false.
    * It handles retries in case of EINTR errors and returns true if the operation
    * was successful, otherwise it sets error_text to an appropriate error message.
    *
    * Background for the scope_already_exists flag: We can run into race conditions:
    * - We call GetUnit to check if the scope exists.
    * - If it does not exist, we call this function to create it.
    * - But between GetUnit and StartTransientUnit, the scope might have been created by another process,
    *   e.g., a second execd child (sge_shepherd) having been forked and calling move_shepherd_to_scope().
    *
    * @param scope The name of the systemd scope to create
    * @param slice The name of the systemd slice to use
    * @param properties A map of properties to set for the scope
    * @param pid The PID to attach to the scope
    * @param scope_already_exists A reference to a boolean that will be set to true if the scope already exists
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the operation was successful, false otherwise
    */
   bool
   Systemd::create_scope_with_pid(const std::string &scope, const std::string &slice,
                                  const SystemdProperties_t &properties, pid_t pid, bool &scope_already_exists,
                                  std::string &error_text) const {
      DENTER(TOP_LAYER);

      bool ret = true;

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error().
      if (!is_usable()) {
         scope_already_exists = false;
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         DRETURN(false);
      }

      DPRINTF("Systemd::move_shepherd_to_scope: calling StartTransientUnit\n");

      // StartTransientUnit will start a systemd job, we have to wait for it to finish
      // @todo AI claims that this is only needed with systemd version >= 239, but is this correct?
      //          from man page: sd_bus_wait() was added in version 240.
      //          but older shared libs have it already - so with which version shall we start to use it?
      sd_bus_slot *slot = nullptr;
      if (systemd_version >= 240) {
         slot = sd_bus_wait_for_job_subscribe("JobRemoved", error_text);
         if (slot == nullptr) {
            ret = false;
         }
      }

      sd_bus_message *m = nullptr;
      int r;
      if (ret) {
         // build the method step by step as we add arrays
         r = sd_bus_message_new_method_call_func(bus, &m,
                 "org.freedesktop.systemd1",          // service to contact
                 "/org/freedesktop/systemd1",         // object path
                 "org.freedesktop.systemd1.Manager",  // interface name
                 "StartTransientUnit");       // method name
         if (r < 0) {
            set_error_text(error_text, MSG_SYSTEMD_CANNOT_CREATE_MESSAGE_CALL_SIS, "StartTransientUnit", r,
                           ocs_strerror(-r));
            ret = false;
         }
      }

      if (ret) {
         r = sd_bus_message_append_func(m, "ss", scope.c_str(), "fail");
         if (r < 0) {
            set_error_text(error_text, MSG_SYSTEMD_CANNOT_APPEND_TO_MESSAGE_SSIS, "name and mode", "StartTransientUnit",
                           r, ocs_strerror(-r));
            ret = false;
         }
      }

      // we add an array of properties (which are of type struct containing a string and a variant)
      if (ret) {
         r = sd_bus_message_open_container_func(m, SD_BUS_TYPE_ARRAY, "(sv)");
         if (r < 0) {
            set_error_text(error_text, MSG_SYSTEMD_CANNOT_OPEN_CONTAINER_SSIS, "properties", "StartTransientUnit", r,
                           ocs_strerror(-r));
            ret = false;
         }
      }

      if (ret) {
         r = sd_bus_message_append_func(m, "(sv)", "Delegate", "b", 1);
         if (r < 0) {
            set_error_text(error_text, MSG_SYSTEMD_CANNOT_APPEND_PROPERTY_SSIS, "Delegate", "StartTransientUnit", r,
                           ocs_strerror(-r));
            ret = false;
         }
      }
      if (ret) {
         r = sd_bus_message_append_func(m, "(sv)", "Slice", "s", slice.c_str());
         if (r < 0) {
            set_error_text(error_text, MSG_SYSTEMD_CANNOT_APPEND_PROPERTY_SSIS, "Slice", "StartTransientUnit", r,
                           ocs_strerror(-r));
            ret = false;
         }
      }
      if (ret) {
         r = sd_bus_message_append_func(m, "(sv)", "PIDs", "au", 1, pid);
         if (r < 0) {
            set_error_text(error_text, MSG_SYSTEMD_CANNOT_APPEND_PROPERTY_SSIS, "PIDs", "StartTransientUnit", r,
                           ocs_strerror(-r));
            ret = false;
         }
      }

      // add properties, e.g. "MemoryMax" or "IOReadBandwidthMax
      // @todo need to catch bad_variant_access exception? Not really needed here, as we know the types, but to be on the safe side?
      if (ret && properties.size() > 0) {
         for (auto const& [key, value] : properties) {
            if (ret) {
               // open the struct (sv)
               r = sd_bus_message_open_container_func(m, SD_BUS_TYPE_STRUCT, "sv");
               if (r < 0) {
                  set_error_text(error_text, MSG_SYSTEMD_CANNOT_OPEN_CONTAINER_SSIS, "one property struct",
                                 "StartTransientUnit", r, ocs_strerror(-r));
                  ret = false;
               }
               if (ret) {
                  r = sd_bus_message_append_func(m, "s", key.c_str());
                  if (r < 0) {
                     set_error_text(error_text, MSG_SYSTEMD_CANNOT_APPEND_PROPERTY_SSIS, "one property key",
                                    "StartTransientUnit", r, ocs_strerror(-r));
                     ret = false;
                  }
               }
               if (ret) {
                  switch (value.index()) {
                     case 0: // std::string
                        r = sd_bus_message_open_container_func(m, SD_BUS_TYPE_VARIANT, "s");
                        break;
                     case 1: // uint64_t
                        r = sd_bus_message_open_container_func(m, SD_BUS_TYPE_VARIANT, "t");
                        break;
                     case 2: // bool
                        r = sd_bus_message_open_container_func(m, SD_BUS_TYPE_VARIANT, "b");
                        break;
                     case 3: // std::vector<uint8_t>
                        r = sd_bus_message_open_container_func(m, SD_BUS_TYPE_VARIANT, "ay");
                        break;
                     case 4: // SystemdDevice_t (struct of two strings, device and mode)
                        r = sd_bus_message_open_container_func(m, SD_BUS_TYPE_VARIANT, "a(ss)");
                        break;
                     default:
                        r = -EINVAL; // invalid type
                        break;
                  }
                  if (r < 0) {
                     set_error_text(error_text, MSG_SYSTEMD_CANNOT_OPEN_CONTAINER_SSIS, "one property variant",
                                    "StartTransientUnit", r, ocs_strerror(-r));
                     ret = false;
                  }
               }
               if (ret) {
                  switch (value.index()) {
                     case 0: // std::string
                        r = sd_bus_message_append_func(m, "s", std::get<std::string>(value).c_str());
                        break;
                     case 1: // uint64_t
                        r = sd_bus_message_append_func(m, "t", std::get<uint64_t>(value));
                        break;
                     case 2: // bool
                        r = sd_bus_message_append_func(m, "b", std::get<bool>(value) ? 1 : 0);
                        break;
                     case 3: // std::vector<uint8_t>
                        {
                           // adding the vector<uint8_t> as an array
                           std::vector bits = std::get<std::vector<uint8_t>>(value);
                           r = sd_bus_message_append_array_func(m, 'y', bits.data(), bits.size());
                        }
                        break;
                     case 4:
                        {
                           std::vector<SystemdDevice_t> devices = std::get<std::vector<SystemdDevice_t>>(value);
                           // adding the vector<SystemdDevice_t> as an array of structs (ss)
                           r = sd_bus_message_open_container_func(m, SD_BUS_TYPE_ARRAY, "(ss)");
                           if (r >= 0) {
                              for (auto const& device : devices) {
                                 // append each device as a struct (ss)
                                 r = sd_bus_message_append_func(m, "(ss)", device.first.c_str(), device.second.c_str());
                                 if (r < 0) {
                                    break;
                                 }
                              }
                           }
                           if (r >= 0) {
                              // close the array of structs
                              r = sd_bus_message_close_container_func(m);
                           }
                        }
                        break;
                     default:
                        // cannot really happen
                        r = -EINVAL; // invalid type
                        break;
                  }
                  if (r < 0) {
                     set_error_text(error_text, MSG_SYSTEMD_CANNOT_APPEND_PROPERTY_SSIS, key.c_str(),
                                    "StartTransientUnit", r, ocs_strerror(-r));
                     ret = false;
                  }
               }

               if (ret) {
                  r = sd_bus_message_close_container_func(m);
                  if (r < 0) {
                     set_error_text(error_text, MSG_SYSTEMD_CANNOT_CLOSE_CONTAINER_SSIS, "one property variant",
                                    "StartTransientUnit", r, ocs_strerror(-r));
                     ret = false;
                  }
               }
               if (ret) {
                  r = sd_bus_message_close_container_func(m);
                  if (r < 0) {
                     set_error_text(error_text, MSG_SYSTEMD_CANNOT_CLOSE_CONTAINER_SSIS, "one property struct",
                                    "StartTransientUnit", r, ocs_strerror(-r));
                     ret = false;
                  }
               }
            }
         } // loop over properties
      }

      if (ret) {
         r = sd_bus_message_close_container_func(m);
         if (r < 0) {
            set_error_text(error_text, MSG_SYSTEMD_CANNOT_CLOSE_CONTAINER_SSIS, "properties", "StartTransientUnit", r,
                           ocs_strerror(-r));
            ret = false;
         }
      }
      if (ret) {
         r = sd_bus_message_open_container_func(m, SD_BUS_TYPE_ARRAY, "(sa(sv))");
         if (r < 0) {
            set_error_text(error_text, MSG_SYSTEMD_CANNOT_OPEN_CONTAINER_SSIS, "aux", "StartTransientUnit", r,
                           ocs_strerror(-r));
            ret = false;
         }
      }
      if (ret) {
         r = sd_bus_message_close_container_func(m);
         if (r < 0) {
            set_error_text(error_text, MSG_SYSTEMD_CANNOT_CLOSE_CONTAINER_SSIS, "aux", "StartTransientUnit", r,
                           ocs_strerror(-r));
            ret = false;
         }
      }
      bool retry_on_interrupt = true;        // retry on EINTR
      int retries = 0;
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         sd_bus_message *reply = nullptr;
         sd_bus_error error = SD_BUS_ERROR_NULL;
         r = sd_bus_call_func(bus, m, 0, &error, &reply);
         DPRINTF("===> StartTransientUnit returned %d", r);
         if (r < 0) {
            if (-r == EEXIST) {
               scope_already_exists = true;
               DPRINTF("Systemd::attach_pid_to_scope: scope does not exist\n");
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "StartTransientUnit", scope.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               ret = false;
            } else if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "StartTransientUnit", scope.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         } else {
            const char *job = nullptr;
            r = sd_bus_message_read_func(reply, "o", &job);
            if (r < 0) {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_READ_RESULT_SISS, "StartTransientUnit", r,
                              ocs_strerror(-r));
               ret = false;
            } else {
               if (job == nullptr) {
                  set_error_text(error_text, MSG_SYSTEMD_EMPTY_RESULT_S, "StartTransientUnit");
                  ret = false;
               } else {
                  // wait for the job to finish
                  if (slot != nullptr) {
                     ret = sd_bus_wait_for_job_completion(job, error_text);
                     sd_bus_wait_for_job_unsubscribe(&slot);
                  }
               }
            }
         }
         sd_bus_message_unref_func(reply);
         sd_bus_error_free_func(&error);
      }

      sd_bus_message_unref_func(m);

      DRETURN(ret);
   }

   /*!
    * @brief Wait for a systemd job signal
    *
    * This function subscribes to a systemd job signal, allowing the caller to wait for
    * specific job events, such as JobRemoved. It returns a pointer to the sd_bus_slot
    * that can be used to receive the signals.
    *
    * @param signal The name of the signal to subscribe to (e.g., "JobRemoved")
    * @param error_text receives the reason on failure, its content is replaced
    * @return A pointer to the sd_bus_slot for the subscribed signal, or nullptr on failure
    */
   sd_bus_slot *
   Systemd::sd_bus_wait_for_job_subscribe(const std::string &signal, std::string &error_text) const {
      DENTER(TOP_LAYER);

      // add match for JobRemoved signal
      sd_bus_slot *slot = nullptr;
      std::string match_rule = "type='signal',interface='org.freedesktop.systemd1.Manager',member='" + signal + "'";
      int r = sd_bus_add_match_func(bus, &slot, match_rule.c_str(), nullptr, nullptr);
      // @todo should also work but doesn't
      // int r = sd_bus_match_signal_func(bus, &slot, nullptr, nullptr, "JobRemoved", nullptr, nullptr);
      if (r < 0) {
         set_error_text(error_text, SFN ": adding match func " SFQ " failed: error %d: " SFN, __func__,
                        match_rule.c_str(), r, ocs_strerror(-r));
      }

      DRETURN(slot);
   }

   /*!
    * @brief Unsubscribe from a systemd job signal
    *
    * This function unsubscribes from a systemd job signal by releasing the match pattern
    * associated with the sd_bus_slot. It sets the slot pointer to nullptr after unreferencing it.
    *
    * @param slot A pointer to the sd_bus_slot to unsubscribe from
    */
   void
   Systemd::sd_bus_wait_for_job_unsubscribe(sd_bus_slot **slot) const {
      // release the match pattern
      sd_bus_slot_unref_func(*slot);
      slot = nullptr;
   }

   /*!
    * @brief Wait for a systemd job to complete
    *
    * This function waits for a specific systemd job to complete by processing bus messages
    * and checking for the JobRemoved signal. It returns true if the job was completed successfully,
    * otherwise it sets error_text to an appropriate error message.
    * It waits with a 5s timeout for the job to complete, if it times out it returns an error.
    * @note we might want to adjust the timeout based on experience, or make it configurable.
    *
    * @param job_path The path of the job to wait for completion
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the job was completed successfully, false otherwise
    */
   bool
   Systemd::sd_bus_wait_for_job_completion(const std::string &job_path, std::string &error_text) const {
      DENTER(TOP_LAYER);
      DPRINTF("==> sd_bus_wait_for_job_completion(%s)", job_path.c_str());

      bool ret = true;

      // Wait for the job to finish.
      // @todo What is an appropriate timeout?
      //       1 second was not enough in some cases, so we use 5 seconds.
      //       Make it configurable?
      uint64_t timeout = sge_get_gmt64() + 5000000; // 5 second timeout
      while (ret == true) {
         if (sge_get_gmt64() > timeout) {
            set_error_text(error_text, SFN ": timeout waiting for completion of job " SFN, __func__, job_path.c_str());
            ret = false;
            break;
         }

         // wait for the next signal
         sd_bus_message *m = nullptr;
         int r = sd_bus_process_func(bus, &m);
         DPRINTF("sd_bus_process_func(bus, &m) returned %d", r);
         if (r < 0) {
            if (-r != EINTR) {
               // We ignore EINTR, as we might get it, e.g., when sge_execd gets a SIGCHILD from an exiting sge_shepherd.
               set_error_text(error_text, SFN ": processing bus failed: error %d: " SFN, __func__, r, ocs_strerror(-r));
               classify_error(r, error_text);
               ret = false;
            }
         } else {
            // 0 means we need to wait before calling sd_bus_process again
            if (r == 0) {
               // we wait with timeout
               // sd_bus_wait() returns 0 on timeout, not an error, final timeout handled above
               // does it actually make sense to use a timeout < our final timeout? We use 100ms for now.
               r = sd_bus_wait_func(bus, 100000);
               DPRINTF("sd_bus_wait_func(bus, nullptr) returned %d", r);
               if (r < 0) {
                  set_error_text(error_text, SFN ": waiting for bus failed: error %d: " SFN, __func__, r,
                                 ocs_strerror(-r));
                  classify_error(r, error_text);
                  ret = false;
               }
               // do the next sd_bus_process call
               sd_bus_message_unref_func(m);
               continue;
            }
         }

         // sd_bus_process read signal
         if (ret && m != nullptr) {
            if (strcmp(sd_bus_message_get_member_func(m), "JobRemoved") == 0) {
               DPRINTF("got JobRemoved signal");
               const char *completed_job_path = nullptr;
               // message contains for a signal:
               // `u`: job id, e.g. `1234`
               // `o`: job path, e.g. `/org/freedesktop/systemd1/job/1234`
               // `s`: status, e.g. `"done"`
               r = sd_bus_message_read_func(m, "uos", nullptr, &completed_job_path, nullptr);
               DPRINTF("sd_bus_message_read_func(m, \"uos\", &completed_job_path) returned %d", r);
               if (r < 0) {
                  set_error_text(error_text, SFN ": reading job path failed: error %d: " SFN, __func__, r,
                                 ocs_strerror(-r));
                  ret = false;
               } else {
                  DPRINTF("completed_job_path = %s", completed_job_path);
                  if (job_path.compare(completed_job_path) == 0) {
                     sd_bus_message_unref_func(m);
                     break; // job done
                  }
               }
            }
         }

         sd_bus_message_unref_func(m);
      }

      DRETURN(ret);
   }

   /*!
    * @brief Get a string property from a systemd unit
    *
    * This function retrieves a property from a specified systemd unit.
    * It handles retries in case of EINTR errors and returns true if the operation was successful,
    * otherwise it sets error_text to an appropriate error message.
    *
    * @param interface The interface of the systemd unit (e.g., "Unit" or "Scope")
    * @param unit The name of the systemd unit to query
    * @param property The name of the property to retrieve
    * @param value A reference to a string where the property value will be stored
    * @param error_text receives the reason on failure, its content is replaced
    * @param[out] property_unknown set to true when systemd does not implement the property,
    *        so the caller can tell that from a failed query; may be nullptr
    * @return true if the operation was successful, false otherwise
    */
   bool
   Systemd::sd_bus_get_property(const std::string &interface, const std::string &unit,
                                const std::string &property, std::string &value,
                                std::string &error_text, bool *property_unknown) const {
      DENTER(TOP_LAYER);

      bool ret = true;

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error().
      if (!is_usable()) {
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         DRETURN(false);
      }

      // encode the object path; sd_bus_path_encode() allocates it with malloc(), it is released with free()
      ocs::uti::c_ptr<char> encoded_path;
      const char *path = "/org/freedesktop/systemd1";
      if (!unit.empty()) {
         char *raw_path = nullptr;
         int r = sd_bus_path_encode_func("/org/freedesktop/systemd1/unit", unit.c_str(), &raw_path);
         encoded_path.reset(raw_path);
         path = encoded_path.get();
         if (r < 0) {
            set_error_text(error_text, MSG_SYSTEMD_CANNOT_ENCODE_PATH_SIS, unit.c_str(), r, ocs_strerror(-r));
            ret = false;
         }
      }

      int retries = 0;
      bool retry_on_interrupt = true;        // retry on EINTR
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         sd_bus_message *m = nullptr;
         sd_bus_error error = SD_BUS_ERROR_NULL;
         std::string full_interface = "org.freedesktop.systemd1." + interface; // e.g. "org.freedesktop.systemd1.Unit"
         int r = sd_bus_get_property_func(bus, "org.freedesktop.systemd1",     // service to contact
                                      path,                                    // object path
                                      full_interface.c_str(),                  // interface name
                                      property.c_str(),                        // property name
                                      &error,                                  // object to return error in
                                      &m,                                      // return message on success
                                      "s");                               // type signature
         if (r < 0) {
            DPRINTF("sd_bus_get_property(%s, %s, %s) returned %d: %s", interface.c_str(), unit.c_str(),
                    property.c_str(), r, bus_error_text(error, r));
            if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               if (property_unknown != nullptr && is_unknown_property_error(&error)) {
                  *property_unknown = true; // systemd does not implement this property
               }
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "sd_bus_get_property", property.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         } else {
            char *result = nullptr;
            r = sd_bus_message_read_func(m, "s", &result);
            if (r < 0) {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_READ_PROPERTY_RESULT_SIS, property.c_str(), r,
                              ocs_strerror(-r));
               value.clear();
               ret = false;
            } else {
               value = result;
            }
         }
         sd_bus_message_unref_func(m);
         sd_bus_error_free_func(&error);
      }

      DRETURN(ret);
   }

   /*!
    * @brief Get an integer property from a systemd unit
    *
    * This function retrieves a property from a specified systemd unit.
    * It handles retries in case of EINTR errors and returns true if the operation was successful,
    * otherwise it sets error_text to an appropriate error message.
    *
    * @param interface The interface of the systemd unit (e.g., "Unit" or "Scope")
    * @param unit The name of the systemd unit to query
    * @param property The name of the property to retrieve
    * @param value A reference to a uint64_t where the property value will be stored
    * @param error_text receives the reason on failure, its content is replaced
    * @param[out] property_unknown set to true when systemd does not implement the property,
    *        so the caller can tell that from a failed query; may be nullptr
    * @return true if the operation was successful, false otherwise
    */
   bool
   Systemd::sd_bus_get_property(const std::string &interface, const std::string &unit,
                                const std::string &property, uint64_t &value,
                                std::string &error_text, bool *property_unknown) const {
      DENTER(TOP_LAYER);

      bool ret = true;

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error().
      if (!is_usable()) {
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         DRETURN(false);
      }

      // encode the object path; sd_bus_path_encode() allocates it with malloc(), it is released with free()
      char *raw_path = nullptr;
      int r = sd_bus_path_encode_func("/org/freedesktop/systemd1/unit", unit.c_str(), &raw_path);
      const ocs::uti::c_ptr<char> path{raw_path};
      if (r < 0) {
         set_error_text(error_text, MSG_SYSTEMD_CANNOT_ENCODE_PATH_SIS, unit.c_str(), r, ocs_strerror(-r));
         ret = false;
      }

      bool retry_on_interrupt = true;        // retry on EINTR
      int retries = 0;
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         sd_bus_message *m = nullptr;
         sd_bus_error error = SD_BUS_ERROR_NULL;
         std::string full_interface = "org.freedesktop.systemd1." + interface;   // e.g. "org.freedesktop.systemd1.Unit"
         r = sd_bus_get_property_func(bus, "org.freedesktop.systemd1",           // service to contact
                                      path.get(),                                // object path
                                      full_interface.c_str(),                    // interface name
                                      property.c_str(),                          // property name
                                      &error,                                    // object to return error in
                                      &m,                                        // return message on success
                                      "t");                                 // type signature
         if (r < 0) {
            DPRINTF("sd_bus_get_property(%s, %s, %s) returned %d: %s", interface.c_str(), unit.c_str(),
                    property.c_str(), r, bus_error_text(error, r));
            if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               if (property_unknown != nullptr && is_unknown_property_error(&error)) {
                  *property_unknown = true; // systemd does not implement this property
               }
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "sd_bus_get_property", property.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         } else {
            uint64_t result{};
            r = sd_bus_message_read_func(m, "t", &result);
            if (r < 0) {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_READ_PROPERTY_RESULT_SIS, property.c_str(), r,
                              ocs_strerror(-r));
               value = 0;
               ret = false;
            } else {
               value = result;
            }
         }
         sd_bus_message_unref_func(m);
         sd_bus_error_free_func(&error);
      }

      DRETURN(ret);
   }

   /*!
    * @brief Stop a systemd unit
    *
    * This function stops a specified systemd unit by calling the StopUnit method.
    * It handles retries in case of EINTR errors and returns true if the operation was successful,
    * otherwise it sets error_text to an appropriate error message.
    *
    * @param unit The name of the systemd unit to stop
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the operation was successful, false otherwise
    */
   bool
   Systemd::stop_unit(const std::string &unit, std::string &error_text) const {
      bool ret = true;

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error().
      if (!is_usable()) {
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         return false;
      }

      bool retry_on_interrupt = true;        // retry on EINTR
      int retries = 0;
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         sd_bus_error error = SD_BUS_ERROR_NULL;
         int r = sd_bus_call_method_func(bus, "org.freedesktop.systemd1",   // service to contact
                                      "/org/freedesktop/systemd1",          // object path
                                      "org.freedesktop.systemd1.Manager",   // interface name
                                      "StopUnit",                           // method name
                                      &error,                               // object to return error in
                                      nullptr,                              // return message on success (not needed)
                                                                            // sge_shepherd waits for the stopped scope itself
                                      "ss",                                 // input signature
                                      unit.c_str(),                         // first argument (unit name)
                                      "replace");                           // second argument (mode)
         // If the unit does not exist, we get -2 (ENOENT) which is OK
         if (r < 0 && -r != ENOENT) {
            if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "StopUnit", unit.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         }
         sd_bus_error_free_func(&error);
      }

      return ret;
   }

   /*!
    * @brief Freeze (suspend) a systemd unit
    *
    * This function stops a specified systemd unit by calling the StopUnit method.
    * It handles retries in case of EINTR errors and returns true if the operation was successful,
    * otherwise it sets error_text to an appropriate error message.
    *
    * @param unit The name of the systemd unit to stop
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the operation was successful, false otherwise
    */
   bool
   Systemd::freeze_unit(const std::string &unit, std::string &error_text) const {
      bool ret = true;

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error().
      if (!is_usable()) {
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         return false;
      }

      bool retry_on_interrupt = true;        // retry on EINTR
      int retries = 0;
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         sd_bus_error error = SD_BUS_ERROR_NULL;
         int r = sd_bus_call_method_func(bus, "org.freedesktop.systemd1",   // service to contact
                                      "/org/freedesktop/systemd1",          // object path
                                      "org.freedesktop.systemd1.Manager",   // interface name
                                      "FreezeUnit",                         // method name
                                      &error,                               // object to return error in
                                      nullptr,                              // return message on success (not needed)
                                      "s",                                  // input signature
                                      unit.c_str());                        // first argument (unit name)
         if (r < 0) {
            if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "FreezeUnit", unit.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         }

         sd_bus_error_free_func(&error);
      }

      return ret;
   }

   /*!
    * @brief Thaw (unsuspend) a systemd unit
    *
    * This function thaws (unsuspends) a specified systemd unit by calling the ThawUnit method.
    * It handles retries in case of EINTR errors and returns true if the operation was successful,
    * otherwise it sets error_text to an appropriate error message.
    *
    * @param unit The name of the systemd unit to thaw
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the operation was successful, false otherwise
    */
   bool
   Systemd::thaw_unit(const std::string &unit, std::string &error_text) const {
      bool ret = true;

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error().
      if (!is_usable()) {
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         return false;
      }

      bool retry_on_interrupt = true;        // retry on EINTR
      int retries = 0;
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         sd_bus_error error = SD_BUS_ERROR_NULL;
         int r = sd_bus_call_method_func(bus, "org.freedesktop.systemd1",   // service to contact
                                      "/org/freedesktop/systemd1",          // object path
                                      "org.freedesktop.systemd1.Manager",   // interface name
                                      "ThawUnit",                           // method name
                                      &error,                               // object to return error in
                                      nullptr,                              // return message on success (not needed)
                                      "s",                                  // input signature
                                      unit.c_str());                        // first argument (unit name)
         if (r < 0) {
            if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "ThawUnit", unit.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         }

         sd_bus_error_free_func(&error);
      }

      return ret;
   }

   /*!
    * @brief Send a signal to a systemd unit
    *
    * This function sends a signal to a specified systemd unit by calling the KillUnit method.
    * It handles retries in case of EINTR errors and returns true if the operation was successful,
    * otherwise it sets error_text to an appropriate error message.
    *
    * It uses the KillUnit method of the systemd Manager interface to send a signal to the unit.
    * Depending on the `only_main` parameter, it can signal either the main process of the unit
    * or all processes associated with the unit.
    *
    * @param unit The name of the systemd unit to signal
    * @param signal The signal number to send (e.g., SIGTERM)
    * @param only_main If true, only the main process of the unit will be signaled
    * @param error_text receives the reason on failure, its content is replaced
    * @return true if the operation was successful, false otherwise
    */
   bool
   Systemd::signal_unit(const std::string &unit, int signal, bool only_main, std::string &error_text) const {
      bool ret = true;

      // Once the connection is gone every further call on it is futile. Fail here, without
      // touching the socket, see classify_error().
      if (!is_usable()) {
         error_text = MSG_SYSTEMD_CONNECTION_DEAD;
         return false;
      }

      bool retry_on_interrupt = true;        // retry on EINTR
      int retries = 0;
      while (ret && retry_on_interrupt) {
         retry_on_interrupt = false;
         sd_bus_error error = SD_BUS_ERROR_NULL;
         int r = sd_bus_call_method_func(bus, "org.freedesktop.systemd1",   // service to contact
                                      "/org/freedesktop/systemd1",          // object path
                                      "org.freedesktop.systemd1.Manager",   // interface name
                                      "KillUnit",                           // method name
                                      &error,                               // object to return error in
                                      nullptr,                              // return message on success (not needed)
                                      "ssi",                                // input signature
                                      unit.c_str(),                         // first argument (unit name)
                                      only_main ? "main" : "all",           // second argument (mode)
                                      signal);                              // third argument (signal number)
         if (r < 0) {
            if (-r == EINTR && retries++ < NUM_SD_BUS_RETRIES) {
               retry_on_interrupt = true;
            } else {
               set_error_text(error_text, MSG_SYSTEMD_CANNOT_CALL_SSIS, "SignalUnit", unit.c_str(), r,
                              bus_error_text(error, r));
               classify_error(r, error_text);
               if (retries > 0) {
                  ocs::uti::sprintf_append(error_text, MSG_SYSTEMD_AFTER_RETRIES_I, retries);
               }
               ret = false;
            }
         }
         sd_bus_error_free_func(&error);
      }

      return ret;
   }

} // namespace
#endif
