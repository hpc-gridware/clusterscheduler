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
 * @brief Placing the job in a systemd scope, so the OS tracks and limits it
 */

#include <cstring>
#include <string>

#include "sgeobj/sge_conf.h"

#include "uti/ocs_Tokenizer.h"
#include "uti/ocs_parse_number.h"
#include "uti/sge_signal.h"
#include "uti/sge_string.h"
#include "uti/sge_time.h"
#include "uti/sge_uidgid.h"

#include "config_file.h"
#include "err_trace.h"
#include "ocs_shepherd_systemd.h"

#include "execution_states.h"


namespace ocs {
   // Without OCS_WITH_SYSTEMD there is no shepherd_systemd_init() body which could correct this
   // default, and all systemd operations (scope creation, signalling) are compiled out. Defaulting
   // to true would make callers take the systemd code path and silently skip their non-systemd
   // fallback, e.g. core binding would never be applied and jobs would only be signalled via kill().
#if defined(OCS_WITH_SYSTEMD)
   bool g_use_systemd = true;    ///< Whether the job is placed in a systemd scope; see the comment above
#else
   bool g_use_systemd = false;   ///< Whether the job is placed in a systemd scope; see the comment above
#endif
   ocs::uti::SystemdProperties_t g_systemd_properties;   ///< The properties the job's scope is created with

   /**
    * @brief Initialize the Systemd integration.
    *
    * This function checks if Systemd integration is enabled via the configuration
    * and initializes the Systemd library if it is enabled. It also checks if the
    * shepherd is running under Systemd control.
    *
    * @return nothing
    */
   void shepherd_systemd_init() {
#if defined (OCS_WITH_SYSTEMD)
      // we can enable/disable systemd integration via execd_param ENABLE_SYSTEMD
      const char *enable_systemd = get_conf_val("enable_systemd");
      if (enable_systemd == nullptr) {
         // execd didn't write config?
         g_use_systemd = false;
      } else {
         // strict (CS-3423): std::stoi() took "1x" as 1 and threw on a value that is no number
         if (int enable = 0; ocs::uti::parse_number(enable_systemd, enable)) {
            g_use_systemd = enable != 0;
         } else {
            shepherd_trace("enable_systemd \"%s\" is no number, systemd integration is disabled", enable_systemd);
            g_use_systemd = false;
         }
      }
      if (g_use_systemd) {
         // try to initialize the Systemd integration,
         // create an instance of Systemd and try to connect to the system bus,
         // figure out if we are running as Systemd service
         std::string error_text;
         if (ocs::uti::Systemd::initialize(ocs::uti::Systemd::shepherd_scope_name, error_text)) {
            shepherd_trace("initialized systemd library, systemd version %d, cgroups version %d",
                           ocs::uti::Systemd::get_systemd_version(), ocs::uti::Systemd::get_cgroup_version());
            if (ocs::uti::Systemd::is_running_as_service()) {
               // we are running under systemd control
               shepherd_trace("shepherd is running under systemd control in scope %s",
                              ocs::uti::Systemd::shepherd_scope_name);
            }
         } else {
            shepherd_trace("initializing systemd library failed: %s", error_text.c_str());
            g_use_systemd = false;
         }
      } else {
         shepherd_trace("systemd integration is disabled");
      }
#endif
   }

#if defined (OCS_WITH_SYSTEMD)
   /**
    * @brief Adds accounting settings to the systemd properties.
    *
    * This function sets CPU and Memory accounting properties for systemd.
    * If cgroup version 2 is used, it also enables IO accounting.
    *
    * @note The IO figures are not read for the `io` and `ioops` usage values. Those come from
    *       the PDC and count the characters a job read and wrote through its syscalls, while
    *       systemd counts block device bytes: nothing at all for a job writing to a shared
    *       filesystem, and the same bytes once per layer where a filesystem sits on a device
    *       mapper stack, because systemd sums every device of the cgroup's io.stat.
    *       IOAccounting is set nevertheless, so that an administrator sees the block device
    *       figures of a job in `systemctl show` and `systemd-cgtop`. It adds nothing on top
    *       of the io controller which the Delegate setting of the scope enables in any case,
    *       see CS-1389.
    * @note We might want to enable further accounting settings in the future,
    *       like IPAccounting, see CS-1390.
    */
   static void
   add_accounting_settings() {
      if (g_use_systemd) {
         // get usage collection mode from execd_params
         const char *usage_collection_str = get_conf_val("usage_collection");
         usage_collection_t usage_collection = USAGE_COLLECTION_DEFAULT;
         // strict (CS-3423): a value that is no number keeps the default; std::stoi() threw
         if (int mode = 0; usage_collection_str != nullptr) {
            if (ocs::uti::parse_number(usage_collection_str, mode)) {
               usage_collection = static_cast<usage_collection_t>(mode);
            } else {
               shepherd_trace("usage_collection \"%s\" is no number, the default is used", usage_collection_str);
            }
         }
         // we enable accounting settings only if we are using systemd for usage collection
         if (usage_collection == USAGE_COLLECTION_DEFAULT || usage_collection == USAGE_COLLECTION_HYBRID) {
            g_systemd_properties["CPUAccounting"] = true;
            g_systemd_properties["MemoryAccounting"] = true;
            if (ocs::uti::Systemd::get_cgroup_version() == 2) {
               g_systemd_properties["IOAccounting"] = true;
            }
         }
      }
   }

/** @brief What separates two entries in the `devices_allow` configuration */
#define DEVICES_DELIMITOR ";"
/** @brief What separates a device from its access mode in one entry */
#define DEVICES_MODE_SEPARATOR ':'
/** @brief The access mode assumed when an entry names none */
#define DEVICES_DEFAULT_MODE "r"
   /**
    * @brief Add the systemd properties DevicePolicy and DeviceAllow for the devices of `devices_allow`
    *
    * `devices_allow` is a list of entries "device[:mode]" separated by ";", mode one of "r", "w", "rw"
    * (CS-2462), "r" when an entry names none. A non-empty list switches DevicePolicy to "closed".
    * - DeviceAllow: array of structs of two strings, device name and access mode: a(ss)
    *   @todo have an execd_params for devices which shall always be allowed?
    * - DevicePolicy: "strict" - no devices allowed except what is specified in DeviceAllow;
    *   "closed" - like strict, but also allows /dev/null, /dev/zero, /dev/full, /dev/random, /dev/urandom;
    *   "auto" - allows all devices, unless DeviceAllow is set, then it behaves like closed (?)
    *   @todo have an execd_params for this?
    *
    * Does nothing unless systemd is used.
    */
   static void
   add_devices_allow() {
      if (g_use_systemd) {
         char *devices_allow = get_conf_val("devices_allow");
         if (devices_allow != nullptr && strlen(devices_allow) > 0) {
            // switch to closed device policy
            g_systemd_properties["DevicePolicy"] = "closed";
            std::vector<ocs::uti::SystemdDevice_t> devices;
            ocs::uti::SystemdDevice_t systemd_device{};
            for (const std::string_view device : ocs::uti::Tokens(devices_allow, DEVICES_DELIMITOR)) {
               // device is a string of the form "device_name:access_mode"
               // where access_mode can contain "r", "w", "rw" (CS-2462).
               const auto separator = device.find(DEVICES_MODE_SEPARATOR);
               if (separator == std::string_view::npos) {
                  shepherd_trace("no mode specified for device %.*s, using \"" DEVICES_DEFAULT_MODE "\" as default",
                                 static_cast<int>(device.size()), device.data());
                  systemd_device.second = DEVICES_DEFAULT_MODE; // default access mode
                  systemd_device.first = device;                // device name
               } else {
                  systemd_device.second = device.substr(separator + 1); // access mode, may be empty
                  systemd_device.first = device.substr(0, separator);   // device name
               }
               shepherd_trace("adding device %s with access mode %s to systemd properties DeviceAllow",
                              systemd_device.first.c_str(), systemd_device.second.c_str());
               devices.push_back(systemd_device);
            }
            g_systemd_properties["DeviceAllow"] = devices;
         }
      }
   }
#endif

   /**
    * @brief Moves the shepherd child process to the job scope.
    *
    * This function is used to move the shepherd child process (the job) to the job scope
    * in systemd. It should be called before switching to the job user, when we can still become
    * the start user (root).
    *
    * Runs in the child of sge_shepherd after the fork. sge_shepherd has a single thread, so no lock can be held
    * there by another thread, and the error text may allocate as libsystemd does.
    *
    * @param pid - The PID of the shepherd child process to move.
    * @return nothing
    *
    * @note This function is only applicable when systemd integration is enabled.
    */
   void
   move_shepherd_child_to_job_scope(pid_t pid) {
   // move the shepherd child to the job scope
   // we do this only for the job, not for prolog, epilog, pe_start, pe_stop
#if defined (OCS_WITH_SYSTEMD)
   if (g_use_systemd) {
      std::string error_text;

      add_accounting_settings();
      add_devices_allow();

      const uint64_t start_time = sge_get_gmt64();
      const char *slice = get_conf_val("systemd_slice");
      const char *scope = get_conf_val("systemd_scope");
      if (slice != nullptr && scope != nullptr) {
         ocs::uti::Systemd systemd;
         sge_switch2start_user();
         bool connected = systemd.connect(error_text);
         sge_switch2admin_user();
         if (connected) {
            shepherd_trace("moving shepherd child " pid_t_fmt " to job scope '%s' in slice '%s'", pid, scope, slice);
            bool scope_already_exists = false;
            bool success = systemd.create_scope_with_pid(scope, slice, g_systemd_properties, pid, scope_already_exists,
                                                         error_text);
            if (!success && scope_already_exists) {
               // A failed scope of an earlier job with the same id is still loaded, e.g. one which
               // ended before sge_execd reset failed job scopes. Reset it and try once more.
               // If the scope is active, the reset does nothing and creating it fails again.
               shepherd_trace("job scope '%s' already exists, resetting its failed state: %s",
                              scope, error_text.c_str());
               error_text.clear();
               systemd.reset_failed_unit(scope);
               success = systemd.create_scope_with_pid(scope, slice, g_systemd_properties, pid,
                                                       scope_already_exists, error_text);
            }
            if (success) {
               shepherd_trace("moving shepherd child took " sge_u64 " µs", sge_get_gmt64() - start_time);
            } else {
               shepherd_state = SSTATE_SYSTEMD_ERROR;
               shepherd_error(1, "moving shepherd child to job scope failed: %s", error_text.c_str());
            }
         } else {
            // we treat a connect-error as fatal, connecting worked before
            shepherd_state = SSTATE_SYSTEMD_ERROR;
            shepherd_error(1, "connecting to systemd failed: %s", error_text.c_str());
         }
      } else {
         shepherd_state = SSTATE_SYSTEMD_ERROR;
         shepherd_error(1, "systemd_slice and/or systemd_scope missing in config file, cannot move shepherd child to job scope");
      }
   }
#endif
}

   /**
    * @brief Waits until systemd has stopped the job scope.
    *
    * Called when the job has ended. When the OOM killer has killed a process of the job scope, or
    * the job has been killed via StopUnit, systemd stops the scope, and only then are its Result
    * and its failed state final. sge_execd reads the Result and resets the failed state when the
    * shepherd has exited. Waiting here instead of in sge_execd keeps sge_execd from being held up
    * when many jobs end at the same time.
    *
    * While the scope is deactivating, this waits for at most five seconds. A scope which is still
    * active is given 100 ms: systemd starts to stop it right after an OOM kill, but the scope of a
    * job whose processes outlive the job stays active. A scope which is gone, or cannot be queried,
    * is not waited for.
    *
    * When the job was killed by SIGKILL, e.g. by the OOM killer, start_child() does not stop the
    * scope via StopUnit: a StopUnit can race in systemd with the processing of the OOM event, the
    * scope then ends with Result=success and the OOM kill is lost (CS-3538). Such a scope is
    * stopped here, if it is still active after the wait.
    *
    * @param[in] stop_if_active stop the scope via StopUnit if it is still active after the wait
    * @return nothing
    *
    * @note This function is only applicable when systemd integration is enabled.
    */
   void
   shepherd_systemd_wait_for_job_scope_stopped(bool stop_if_active) {
#if defined (OCS_WITH_SYSTEMD)
      if (g_use_systemd) {
         const char *scope = get_conf_val("systemd_scope");
         if (scope == nullptr) {
            return;
         }
         ocs::uti::Systemd systemd;
         std::string error_text;
         sge_switch2start_user();
         bool connected = systemd.connect(error_text);
         sge_switch2admin_user();
         if (!connected) {
            shepherd_trace("cannot wait for job scope '%s' to stop: %s", scope, error_text.c_str());
            return;
         }

         constexpr uint64_t POLL_INTERVAL_US = 5000;
         constexpr uint64_t MAX_WAIT_DEACTIVATING_US = 5000000;
         constexpr uint64_t MAX_WAIT_ACTIVE_US = 100000;

         const uint64_t start = sge_get_gmt64();
         std::string state = "gone";
         std::string value;
         while (systemd.sd_bus_get_property("Unit", scope, "ActiveState", value, error_text)) {
            state = value;
            uint64_t max_wait;
            if (state == "deactivating") {
               max_wait = MAX_WAIT_DEACTIVATING_US;
            } else if (state == "active") {
               max_wait = MAX_WAIT_ACTIVE_US;
            } else {
               break;
            }
            if (sge_get_gmt64() - start >= max_wait) {
               break;
            }
            sge_usleep(static_cast<int>(POLL_INTERVAL_US));
         }
         shepherd_trace("job scope '%s' is %s after " sge_u64 " µs", scope, state.c_str(),
                        sge_get_gmt64() - start);
         if (stop_if_active && state == "active") {
            if (systemd.stop_unit(scope, error_text)) {
               shepherd_trace("stopped job scope '%s' which was still active", scope);
            } else {
               shepherd_trace("stopping job scope '%s' failed: %s", scope, error_text.c_str());
            }
         }
      }
#endif
   }

   /**
    * @brief Adds the CPU binding to the systemd properties.
    *
    * Fills in a vector of uint8_t with the CPU mask as bits and adds it to
    * the systemd properties under the key "AllowedCPUs".
    *
    * systemd applies AllowedCPUs only with cgroup v2. With cgroup v1 the property is
    * accepted but has no effect, so the binding is left to the caller.
    *
    * @param cpuset - cpuset from hwloc which contains the CPU binding (logical cpus).
    * @return true if the binding was added to the systemd properties,
    *         false if the caller has to bind the process itself
    */
#if defined(OCS_HWLOC)
   bool
   add_binding_to_systemd_properties(const hwloc_const_bitmap_t cpuset) {
      bool ret = false;
#if defined (OCS_WITH_SYSTEMD)
      if (g_use_systemd && ocs::uti::Systemd::get_cgroup_version() == 2) {
         unsigned i;

         // create a vector of uint8_t containing the CPU mask as bits
         std::vector<uint8_t> cpu_mask(hwloc_bitmap_last(cpuset) / 8 + 1, 0);
         hwloc_bitmap_foreach_begin(i, cpuset) {
            shepherd_trace("adding CPU %d to AllowedCPUs", i);
            cpu_mask[i/8] |= 1 << (i % 8);
         }
         hwloc_bitmap_foreach_end();

         g_systemd_properties["AllowedCPUs"] = cpu_mask;
         ret = true;
      }
#endif
      return ret;
   }
#endif

   /**
    * @brief Signals a job in the systemd scope.
    *
    * This function sends a signal to the job running in the systemd scope.
    * It handles different signals like SIGKILL, SIGSTOP, and SIGCONT and uses the appropriate systemd methods.
    * It differentiates between signaling the entire job scope or just the main process of the job.
    *
    * @param signal - The signal to send to the job.
    * @param only_main - If true, only the main process of the job is signaled.
    * @return true if systemd accepted the request, false otherwise. A freeze
    *         of a scope which does not exist yet (the job child moves itself
    *         into it right after the fork) fails here - the caller retries,
    *         see deliver_signal_or_method_with_retry() in shepherd.cc.
    */
   bool shepherd_systemd_signal_job(int signal, bool only_main) {
#if defined(OCS_WITH_SYSTEMD)
      // Signaling via systemd
      //   - Need the scope name
      //   - StopUnit, when the job shall be killed
      //      - Mode should probably be "replace", in case we get multiple kill signals from execd
      //      - It will return a job! Need to wait for it to finish.
      //   - KillUnit, for arbitrary signals
      //      - attrib "who" should be "all" to kill all processes in the scope
      //   - FreezeUnit, for suspending the job
      //   - ThawUnit, for resuming the job
      ocs::uti::Systemd systemd;
      // called from the main loop of sge_shepherd, never from its signal handler, which only records the signal
      std::string error_text;
      sge_switch2start_user();
      bool connected = systemd.connect(error_text);
      sge_switch2admin_user();
      if (connected) {
         const char *scope = get_conf_val("systemd_scope");
         bool success;

         switch (signal) {
            case SIGKILL:
               success = systemd.stop_unit(scope, error_text);
               break;
            case SIGSTOP:
               if (systemd.get_systemd_version() >= 250 && systemd.get_cgroup_version() == 2) {
                  // systemd 250+ supports freeze/thaw for cgroup v2
                  success = systemd.freeze_unit(scope, error_text);
               } else {
                  // use KillUnit for older versions or cgroup v1
                  success = systemd.signal_unit(scope, signal, only_main, error_text);
               }
               break;
            case SIGCONT:
               if (systemd.get_systemd_version() >= 250 && systemd.get_cgroup_version() == 2) {
                  // systemd 250+ supports freeze/thaw for cgroup v2
                  success = systemd.thaw_unit(scope, error_text);
               } else {
                  // use KillUnit for older versions or cgroup v1
                  success = systemd.signal_unit(scope, signal, only_main, error_text);
               }
               break;
            default:
               success = systemd.signal_unit(scope, signal, only_main, error_text);
               break;
         }

         if (!success) {
            shepherd_trace("signalling job in systemd scope '%s' failed: %s", scope, error_text.c_str());
         } else {
            shepherd_trace("signalled job in systemd scope '%s' with signal %s", scope,  sge_sys_sig2str(signal));
         }
         return success;
      } else {
         // error, but do not exit shepherd - signals are repeated, next time might work
         shepherd_error(0, "connecting to systemd failed: %s", error_text.c_str());
         return false;
      }
#else
      return false;
#endif
   }
} // namespace ocs
