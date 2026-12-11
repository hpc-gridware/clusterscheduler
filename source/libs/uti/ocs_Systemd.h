#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2025 HPC-Gridware GmbH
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
 * @brief Talking to systemd over D-Bus: slices, scopes and cgroup limits
 */

#include <cstdint>
#include <map>
#include <string>
#include <variant>
#include <vector>
#include <cstdint>


#if defined(OCS_WITH_SYSTEMD)
#include <systemd/sd-bus.h>
#endif

namespace ocs::uti {
   // we use it in the signature of a shepherd function - therefore, we need it outside OCS_WITH_SYSTEMD
   /// One device a cgroup may be granted access to: its path and the permissions
   using SystemdDevice_t =  std::pair<std::string, std::string>;
   /// The value of one systemd property, in any of the types systemd reports
   using SystemdProperty_t = std::variant<std::string, uint64_t, bool,
                                          std::vector<uint8_t>, std::vector<SystemdDevice_t>>;
   /// A set of systemd properties, keyed by property name
   using SystemdProperties_t = std::map<std::string, SystemdProperty_t>;

   // Also needed outside OCS_WITH_SYSTEMD: the configuration is validated against this
   // wherever the daemons are built, so that a cluster configuration stays portable
   // between a build with and one without the systemd integration.
   bool systemd_device_is_valid(const std::string &device);

#if defined(OCS_WITH_SYSTEMD)

   /// @cond   pointer types mirroring the libsystemd sd-bus ABI, resolved with dlsym at runtime
   using sd_bus_open_system_func_t = int (*)(sd_bus **bus);
   using sd_bus_unref_func_t = sd_bus *(*)(sd_bus *bus);
   using sd_bus_is_open_func_t = int (*)(sd_bus *bus);
   using sd_bus_get_fd_func_t = int (*)(sd_bus *bus);
   using sd_bus_call_method_func_t = int (*)(sd_bus *bus, const char *destination, const char *path,
      const char *interface, const char *member, sd_bus_error *ret_error, sd_bus_message **reply,
      const char *types, ...);
   using sd_bus_message_read_func_t = int (*)(sd_bus_message *m, const char *types, ...);
   using sd_bus_message_new_method_call_func_t = int (*)(sd_bus *bus, sd_bus_message **m,
      const char *destination, const char *path, const char *interface, const char *member);
   using sd_bus_message_unref_func_t = int *(*)(sd_bus_message *m);
   using sd_bus_message_append_func_t = int (*)(sd_bus_message *m, const char *types, ...);
   using sd_bus_message_append_array_func_t = int (*)(sd_bus_message *m, char type, const void *ptr, size_t size);
   using sd_bus_message_open_container_func_t = int (*)(sd_bus_message *m, int type, const char *types);
   using sd_bus_message_close_container_func_t = int (*)(sd_bus_message *m);
   using sd_bus_call_func_t = int (*)(sd_bus *bus, sd_bus_message *m, uint64_t usec, sd_bus_error *error, sd_bus_message **reply);
   using sd_bus_add_match_func_t = int (*)(sd_bus *bus, sd_bus_slot **slot, const char *match, sd_bus_message_handler_t callback, void *userdata);
   using sd_bus_match_signal_func_t = int (*)(sd_bus *bus, sd_bus_slot **slot, const char *path, const char *interface, const char *member, sd_bus_message_handler_t callback, void *userdata);
   using sd_bus_slot_unref_func_t = int (*)(sd_bus_slot *slot);
   using sd_bus_process_func_t = int (*)(sd_bus *bus, sd_bus_message **m);
   using sd_bus_wait_func_t = int (*)(sd_bus *bus, int timeout_usec);
   using sd_bus_message_get_sender_func_t = const char *(*)(sd_bus_message *m);
   using sd_bus_message_get_member_func_t = const char *(*)(sd_bus_message *m);
   using sd_bus_path_encode_func_t = int (*)(const char *prefix, const char *external_id, char **ret_path);
   using sd_bus_get_property_func_t = int (*)(sd_bus *bus, const char *destination, const char *path, const char *interface, const char *member, sd_bus_error *ret_error, sd_bus_message **reply, const char *type);
   using sd_bus_error_free_func_t = void (*)(sd_bus_error *error);
   using sd_bus_set_method_call_timeout_func_t = int (*)(sd_bus *bus, uint64_t usec);
   /// @endcond

   // @brief Systemd class
   //
   /**
    * @brief Talks to systemd over the sd-bus API
    *
    * `libsystemd` is opened with `dlopen` at runtime rather than linked, so a
    * binary built with systemd support still starts on a host without it;
    * #is_systemd_available reports which case applies.
    *
    * The static half loads the library and answers questions about the
    * environment. An instance owns a connection to the system bus and is what
    * you make method calls through.
    *
    * Used to place the execd's jobs in their own systemd scopes, so that the
    * cgroup limits systemd enforces apply per job.
    */
   class Systemd {
      private:
         // static data
         // handle and function pointers of the libsystemd.so
         static void *lib_handle;
         static sd_bus_open_system_func_t sd_bus_open_system_func;
         static sd_bus_unref_func_t sd_bus_unref_func;
         static sd_bus_unref_func_t sd_bus_flush_close_unref_func;
         static sd_bus_is_open_func_t sd_bus_is_open_func;
         static sd_bus_get_fd_func_t sd_bus_get_fd_func;
         static sd_bus_call_method_func_t sd_bus_call_method_func;
         static sd_bus_message_read_func_t sd_bus_message_read_func;
         static sd_bus_message_new_method_call_func_t sd_bus_message_new_method_call_func;
         static sd_bus_message_unref_func_t sd_bus_message_unref_func;
         static sd_bus_message_append_func_t sd_bus_message_append_func;
         static sd_bus_message_append_array_func_t sd_bus_message_append_array_func;
         static sd_bus_message_open_container_func_t sd_bus_message_open_container_func;
         static sd_bus_message_close_container_func_t sd_bus_message_close_container_func;
         static sd_bus_call_func_t sd_bus_call_func;
         static sd_bus_add_match_func_t sd_bus_add_match_func;
         static sd_bus_match_signal_func_t sd_bus_match_signal_func;
         static sd_bus_slot_unref_func_t sd_bus_slot_unref_func;
         static sd_bus_process_func_t sd_bus_process_func;
         static sd_bus_wait_func_t sd_bus_wait_func;
         static sd_bus_message_get_sender_func_t sd_bus_message_get_sender_func;
         static sd_bus_message_get_member_func_t sd_bus_message_get_member_func;
         static sd_bus_path_encode_func_t sd_bus_path_encode_func;
         static sd_bus_get_property_func_t sd_bus_get_property_func;
         static sd_bus_error_free_func_t sd_bus_error_free_func;
         // optional, see initialize(): a libsystemd without it keeps the default timeout
         static sd_bus_set_method_call_timeout_func_t sd_bus_set_method_call_timeout_func;

         // name of toplevel slice (from $SGE_ROOT/$SGE_CELL/common/slice_name, when running under Systemd control)
         // accessors instead of static data members, see slice_name() in ocs_Systemd.cc
         static std::string &slice_name();
         static std::string &service_name();
         static bool running_as_service;
         static int cgroup_version;
         static int systemd_version;
         // properties that are not available on all OSes or Systemd versions
         static std::map<std::string, bool> &unclear_properties();

      public:
         // What a failed call ran into. Every method still returns bool; a caller which has to
         // tell the three situations apart asks get_error_class() after a method returned false.
         enum class ErrorClass {
            none,       // no call has failed yet
            unit_gone,  // the unit does not exist any more - the job ended, this is expected
            refused,    // the call was refused, by policy or for lack of privilege
            transport,  // the connection is dead, every further call on it is futile
            timeout,    // the bus did not answer in time - the connection is open, nobody replies
            other       // anything else
         };

         // constants
         /// What one call on a connection may take before it is given up on, in microseconds
         ///
         /// Every sd-bus call is synchronous, and in the execd they are made from the main loop,
         /// so this is also the time the daemon can be held up by one of them. libsystemd
         /// defaults to 25 seconds, which is longer than a daemon may spend on a whole usage
         /// pass. The execd overrides it from `execd_params` `SYSTEMD_TIMEOUT`, whose default
         /// must carry the same value, see #SYSTEMD_TIMEOUT_DEFAULT.
         static constexpr uint64_t DEFAULT_METHOD_CALL_TIMEOUT = 2 * 1000000;

         // literals, not std::string: an object with a destructor would be destroyed once per
         // module which carries libuti, see slice_name() in ocs_Systemd.cc
         /// Name of the systemd service the execd runs as
         static constexpr const char *execd_service_name = "execd.service";
         /// Name prefix of the systemd scope created for each job's shepherd
         static constexpr const char *shepherd_scope_name = "shepherds.scope";

         // static methods
         static bool initialize(const std::string &service_name_in, std::string &error_text);
         static bool is_systemd_available();  // we can load the systemd library and connect to systemd
         static bool is_running_as_service(); // the process is running as a systemd service
         /**
          * @brief The top level slice jobs are placed under
          * @return the slice name, read from the cell's `slice_name` file, or
          *         empty when not running under systemd control
          */
         static std::string get_slice_name() { return slice_name(); }
         /**
          * @brief Which cgroup hierarchy the host uses
          * @return 1 or 2, or 0 when it could not be determined
          */
         static int get_cgroup_version() { return cgroup_version; }
         /**
          * @brief The systemd version this host runs
          * @return the major version, or 0 when it could not be determined
          */
         static int get_systemd_version() { return systemd_version; }

      private:
         // instance data
         sd_bus *bus;
         int bus_fd;              // file descriptor of the connection, -1 if we could not get it
         uint64_t bus_fd_inode;   // inode bus_fd pointed to when we connected
         mutable ErrorClass error_class;  // what the last failed call ran into
         bool quiet;              // log nothing, see set_quiet()

         // instance methods
         void classify_error(int r, const std::string &error_text) const;
         bool bus_fd_is_ours() const;
         std::string bus_fd_target() const;
         bool sd_bus_method_s_o(const std::string &method, std::string &input, std::string &output,
                                std::string &error_text) const;
         bool sd_bus_method_u_o(const std::string &method, uint32_t input, std::string &output,
                                std::string &error_text) const;
         sd_bus_slot *sd_bus_wait_for_job_subscribe(const std::string &signal, std::string &error_text) const;
         void sd_bus_wait_for_job_unsubscribe(sd_bus_slot **slot) const;
         bool sd_bus_wait_for_job_completion(const std::string &job_path, std::string &error_text) const;
         bool move_shepherd_to_scope_once(const std::string &scope, const std::string &slice,
                                          pid_t pid, bool &scope_inactive,
                                          std::string &error_text) const;
      public:
         Systemd();
         ~Systemd();

         // an instance owns one sd_bus connection - copying it would unref the connection twice
         Systemd(const Systemd &) = delete;
         Systemd &operator=(const Systemd &) = delete;

         bool connect(std::string &error_text,
                      uint64_t method_call_timeout = DEFAULT_METHOD_CALL_TIMEOUT);
         bool connected() const;
         bool is_usable() const;
         ErrorClass get_error_class() const { return error_class; }

         // Log nothing, the errors are reported in the error_text arguments only. For a process
         // which must not take a lock, like the child of a fork() in a multi-threaded process.
         void set_quiet(bool q) { quiet = q; }

         bool move_shepherd_to_scope(pid_t pid, std::string &error_text) const;
         void reset_failed_unit(const std::string &unit) const;
         bool create_scope_with_pid(const std::string &scope, const std::string &slice,
                                    const SystemdProperties_t &properties, pid_t pid, bool &scope_already_exists,
                                    std::string &error_text) const;
         bool
         attach_pid_to_scope(const std::string &scope, pid_t pid, bool &scope_not_exists,
                             std::string &error_text) const;

         bool has_property(const std::string &property_name, const std::string &scope_name);
         bool sd_bus_get_property(const std::string &interface, const std::string &unit,
                                  const std::string &property, std::string &value,
                                  std::string &error_text, bool *property_unknown = nullptr) const;
         bool sd_bus_get_property(const std::string &interface, const std::string &unit,
                                  const std::string &property, uint64_t &value,
                                  std::string &error_text, bool *property_unknown = nullptr) const;

         bool stop_unit(const std::string &unit, std::string &error_text) const;
         bool freeze_unit(const std::string &unit, std::string &error_text) const;
         bool thaw_unit(const std::string &unit, std::string &error_text) const;
         bool signal_unit(const std::string &unit, int signal, bool only_main, std::string &error_text) const;
   };

#endif

}
