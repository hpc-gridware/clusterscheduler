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
 * @brief Talking to systemd: running as a service, and scoping the shepherds
 */

#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>
#include <unistd.h>

#include "tom/ocs_Types.h"

#include "ocs_common_systemd.h"

#include "sgeobj/ocs_Job.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_usage.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_JAT.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JL.h"
#include "sgeobj/tom/ocs_tom_JO.h"
#include "sgeobj/tom/ocs_tom_PE.h"
#include "sgeobj/tom/ocs_tom_PET.h"
#include "sgeobj/tom/ocs_tom_UA.h"

#include "uti/msg_utilib.h"
#include "uti/ocs_Systemd.h"
#include "uti/ocs_parse_number.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_time.h"

#include "execd.h"
#include "ocs_execd_systemd.h"

#include "msg_execd.h"
#include "ptf.h"

// from ptf.cc
extern ocs::tom::ListData *ptf_jobs;

namespace ocs::execd {
#if defined(OCS_WITH_SYSTEMD)

   /*!
    * @brief How long may one systemd call of this execd take?
    *
    * The value comes from execd_params SYSTEMD_TIMEOUT and bounds every call made on a
    * connection, see Systemd::connect(). It is read for each connection, so a change of the
    * configuration takes effect with the next one.
    *
    * @return the timeout in microseconds
    */
   uint64_t
   systemd_call_timeout() {
      return sge_gmt32_to_gmt64(mconf_get_systemd_timeout());
   }

   /*!
    * @brief A feature of the systemd integration which depends on the systemd or cgroup version
    *
    * To add a feature with a version requirement, add an entry to systemd_features below.
    */
   struct SystemdFeature {
      // is the feature available with this systemd and cgroup version?
      bool (*available)(int systemd_version, int cgroup_version);
      // log at INFO level that the feature is not available, with the reason and the consequence
      void (*log_unavailable)(int systemd_version, int cgroup_version);
   };

   static const SystemdFeature systemd_features[] = {
      // OOMPolicy=kill on the job scope (CS-3020) and its Result=oom-kill (CS-3022)
      {[](int systemd_version, int cgroup_version) {
          return systemd_version >= 252 && cgroup_version == 2;
       },
       [](int systemd_version, int cgroup_version) {
          INFO(MSG_EXECD_SYSTEMD_NO_OOMPOLICY_II, systemd_version, cgroup_version);
       }},
      // MemoryHigh of the job scope from s_rss / s_vmem
      {[](int, int cgroup_version) {
          return cgroup_version == 2;
       },
       [](int, int cgroup_version) {
          INFO(MSG_EXECD_SYSTEMD_NO_MEMORYHIGH_I, cgroup_version);
       }},
      // AllowedCPUs of the job scope from the core binding
      {[](int, int cgroup_version) {
          return cgroup_version == 2;
       },
       [](int, int cgroup_version) {
          INFO(MSG_EXECD_SYSTEMD_NO_ALLOWEDCPUS_I, cgroup_version);
       }},
      // FreezeUnit / ThawUnit for suspending and resuming a job
      {[](int systemd_version, int cgroup_version) {
          return systemd_version >= 250 && cgroup_version == 2;
       },
       [](int systemd_version, int cgroup_version) {
          INFO(MSG_EXECD_SYSTEMD_NO_FREEZE_II, systemd_version, cgroup_version);
       }}
   };

   static constexpr size_t num_systemd_features = std::size(systemd_features);

   enum class SystemdFeatureState {
      unknown,       // not checked yet
      not_used,      // the jobs do not run under systemd control
      available,
      unavailable
   };

   static SystemdFeatureState systemd_feature_states[num_systemd_features] = {};

   /*!
    * @brief Log which features of the systemd integration are not available on this host.
    *
    * Checks the features in systemd_features against the systemd and cgroup version of the host.
    * For each feature which is not available, one INFO message with the reason and the
    * consequence is logged. Nothing is logged for an available feature, nor when the jobs do not
    * run under systemd control (ENABLE_SYSTEMD=false, or no systemd on the host).
    *
    * Called at startup, once the systemd integration is initialized, and whenever the
    * configuration has changed. A message is logged only when the result for a feature has
    * changed since the last call, e.g. when ENABLE_SYSTEMD has been switched on again.
    */
   void
   execd_check_systemd_features() {
      DENTER(TOP_LAYER);

      bool used = execd_use_systemd();
      int systemd_version = ocs::uti::Systemd::get_systemd_version();
      int cgroup_version = ocs::uti::Systemd::get_cgroup_version();

      // the messages are informational, but they shall show up with the default log level
      uint32_t old_ll = log_state_get_log_level();
      log_state_set_log_level(LOG_INFO);
      for (size_t i = 0; i < num_systemd_features; i++) {
         const SystemdFeature &feature = systemd_features[i];
         SystemdFeatureState state = SystemdFeatureState::not_used;
         if (used) {
            bool available = feature.available(systemd_version, cgroup_version);
            state = available ? SystemdFeatureState::available : SystemdFeatureState::unavailable;
         }
         if (state != systemd_feature_states[i]) {
            if (state == SystemdFeatureState::unavailable) {
               feature.log_unavailable(systemd_version, cgroup_version);
            }
            systemd_feature_states[i] = state;
         }
      }
      log_state_set_log_level(old_ll);

      DRETURN_VOID;
   }

   /*!
    * @brief Initialize the Systemd integration for execd.
    * This function checks if Systemd integration is available and if the process is running as a Systemd service.
    * It initializes the Systemd library and logs the Systemd version and cgroup version.
    *
    * @return nothing
    */
   void execd_systemd_init() {
      // try to initialize the Systemd integration,
      // create an instance of Systemd and try to connect to the system bus,
      // figure out if we are running as Systemd service
      std::string error_text;
      if (ocs::uti::Systemd::initialize(ocs::uti::Systemd::execd_service_name, error_text)) {
         uint32_t old_ll = log_state_get_log_level();
         log_state_set_log_level(LOG_INFO);
         INFO(MSG_SYSTEMD_INITIALIZED_II, ocs::uti::Systemd::get_systemd_version(),
                                          ocs::uti::Systemd::get_cgroup_version());
         if (ocs::uti::Systemd::is_running_as_service()) {
            INFO(MSG_SYSTEMD_RUNNING_AS_SERVICE_S, ocs::uti::Systemd::execd_service_name);
         }
         log_state_set_log_level(old_ll);
      } else if (!error_text.empty()) {
         // initialize() fails without a reason when the cell has no slice name file
         WARNING(SFNMAX, error_text.c_str());
      }

      execd_check_systemd_features();
   }

   /*!
    * @brief Move the shepherd process to the Systemd scope.
    *
    * This function moves the shepherd process to the Systemd scope if sge_execd is running as a service.
    * Reason: When sge_execd is running as a service, shutting down the service would also kill all the
    * sge_shepherd processes, which is not desired. E.g., we want to be able to update the sge_execd
    * while we have running jobs (with their shepherds also staying alive).
    *
    * It connects to Systemd and attempts to move the shepherd process to the appropriate scope.
    *
    * It is called in the child of sge_execd between fork() and the exec of sge_shepherd. A lock
    * which another thread of sge_execd held at the time of the fork stays locked in the child for
    * ever (CS-3198), so this function takes none: the timeout is read before the fork, the
    * effective user is switched with seteuid() and setegid() instead of sge_switch2*(), and
    * nothing is logged, neither here nor by the Systemd object.
    *
    * @param call_timeout how long one systemd call may take in microseconds, read before the fork
    *        with systemd_call_timeout()
    * @param error_text receives the reason if the shepherd could not be moved, its content is replaced. The caller
    *        reserves its capacity before the fork, so that the usual texts are written without an allocation.
    * @return true on success or if sge_execd is not running as a service, false on failure
    */
   bool
   execd_move_shepherd_to_scope(uint64_t call_timeout, std::string &error_text) {
      DENTER(TOP_LAYER);
      bool ret = true;

      if (ocs::uti::Systemd::is_running_as_service()) {
         ocs::uti::Systemd systemd;
         systemd.set_quiet(true);

         // connect as root, we want to have write access
         uid_t euid = geteuid();
         gid_t egid = getegid();
         bool connected = false;
         if (seteuid(getuid()) == 0 && setegid(getgid()) == 0) {
            connected = systemd.connect(error_text, call_timeout);
         } else {
            error_text.clear();
            ocs::uti::sprintf_append(error_text, MSG_SYSTEM_SETEUIDFAILED_u, getuid());
         }
         if (setegid(egid) != 0 || seteuid(euid) != 0) {
            // the shepherd must not be started with the effective ids of root
            error_text.clear();
            ocs::uti::sprintf_append(error_text, MSG_SYSTEM_SETEUIDFAILED_u, euid);
            connected = false;
         }

         if (connected) {
            ret = systemd.move_shepherd_to_scope(getpid(), error_text);
         } else {
            ret = false;
         }
      }

      DRETURN(ret);
   }

   /*!
    * @brief Store the Systemd slice name for a tightly integrated parallel job.
    *
    * This function stores the Systemd slice name in the JA task element if the job is a tightly integrated
    * parallel job (i.e., it has control slaves enabled).
    * If no slice name is provided, it builds one based on the job and task information.
    * This slice name is used at job end to delete the slice if no more tasks are running.
    *
    * This function is called
    * - when a job is made available on a slave host of a tightly integrated parallel job
    * - when the master task of a tightly integrated parallel job is started
    *
    * @param job The job element containing job information.
    * @param ja_task The JA task element where the slice name will be stored.
    * @param slice_name The name of the Systemd slice to store, or nullptr to build it automatically.
    * @return nothing
    */
   void
   execd_store_tight_pe_slice(const ocs::tom::ConstElement<ocs::tom::JB> job,
                              const ocs::tom::Element<ocs::tom::JAT> ja_task, const char *slice_name) {
      DENTER(TOP_LAYER);
      const auto pe = ja_task.get<JAT_pe_object>();
      if (pe != nullptr && pe.get<PE_control_slaves>()) {
         // tightly integrated parallel job, store the slice name
         if (slice_name != nullptr && *slice_name != '\0') {
            ja_task.set<JAT_systemd_slice>(slice_name);
         } else {
            // no slice name given, build it ourselves
            std::string systemd_slice;
            std::string systemd_scope;
            std::string error_text;
            if (ocs::Job::job_get_systemd_slice_and_scope(job, ja_task, nullptr, systemd_slice, systemd_scope,
                                                          error_text)) {
               ja_task.set<JAT_systemd_slice>(systemd_slice.c_str());
            }
         }
      }
      DRETURN_VOID;
   }

   /*!
    * @brief Delete the Systemd slice for a tightly integrated parallel job.
    *
    * This function deletes the Systemd slice for a tightly integrated parallel job.
    * It connects to Systemd and attempts to stop the specified slice.
    * If the slice is successfully stopped, it is removed from the system by systemd.
    *
    * @param slice The name of the Systemd slice to delete.
    * @return nothing
    */
   static void
   execd_delete_tight_pe_slice(const char *slice) {
      if (slice != nullptr) {
         ocs::uti::Systemd systemd;
         std::string error_text;
         // connect as root, we want to have write access
         sge_switch2start_user();
         bool connected = systemd.connect(error_text, systemd_call_timeout());
         sge_switch2admin_user();
         if (connected) {
            bool success = systemd.stop_unit(slice, error_text);
            if (!success) {
               WARNING(SFNMAX, error_text.c_str());
            }
         } else {
            // connect failed
            WARNING(SFNMAX, error_text.c_str());
         }
      }
   }

   /*!
    * @brief Delete the Systemd slice for a tightly integrated parallel job.
    *
    * This function is called when a tightly integrated parallel job is finished,
    * and there are no more pe tasks left in the job.
    * It checks if the job has a Systemd slice and deletes it if it exists.
    * It clears the slice name in the JA task element to ensure that deletion is not repeated.
    *
    * @param job_id The job ID of the job to check.
    * @param ja_task_id The JA task ID of the job to check.
    * @param pe_task_id The PE task ID, or nullptr if this is the master task.
    */
   void
   execd_delete_tight_pe_slice(const uint32_t job_id, const uint32_t ja_task_id, const char *pe_task_id) {
      DENTER(TOP_LAYER);
      // We might need to remove a systemd slice (in case this is the master task of a tightly integrated pe job).
      // Only if there are no more pe tasks left in the job.
      if (pe_task_id == nullptr) {
         bool enable_systemd = ocs::execd::execd_use_systemd();
         if (enable_systemd) {
            ocs::tom::Element<ocs::tom::JB> job;
            ocs::tom::Element<ocs::tom::JAT> ja_task;
            if (execd_get_job_ja_task(job_id, ja_task_id, &job, &ja_task, false)) {
               const char *slice = ja_task.get<JAT_systemd_slice>();
               // only if there is a job slice and it has not yet been deleted
               if (slice != nullptr) {
                  const ocs::tom::ConstElement<ocs::tom::PE> pe = ja_task.get<JAT_pe_object>();
                  // if it is tight integration and there are no running pe tasks left,
                  // we can delete the systemd slice
                  if (pe != nullptr && pe.get<PE_control_slaves>() &&
                      ja_task.get<JAT_task_list>().empty()) {
                     // tightly integrated parallel job, no more pe tasks left
                     execd_delete_tight_pe_slice(slice);
                     // make sure to delete the slice only once
                     ja_task.set<JAT_systemd_slice>(nullptr);
                  }
               }
            }
         }
      }
      DRETURN_VOID;
   }

   /*!
    * @brief The cgroup directory that holds the per job slices of this cluster.
    *
    * Both cgroup hierarchies place the slices of a cluster below its toplevel slice,
    * v1 below a "systemd" subtree, v2 directly below the cgroup mount point.
    * The directory exists as long as the jobs slice does, which is from the start of
    * the first tightly integrated job until systemd releases the empty slice.
    *
    * @return the path, or an empty string when it cannot be built
    */
   static std::string
   execd_get_jobs_slice_path() {
      std::string slice_name = ocs::uti::Systemd::get_slice_name();
      if (slice_name.empty()) {
         return {};
      }

      std::string path{"/sys/fs/cgroup/"};
      if (ocs::uti::Systemd::get_cgroup_version() == 1) {
         path += "systemd/";
      }
      path += slice_name + ".slice/" + slice_name + "-jobs.slice";

      return path;
   }

   /*!
    * @brief Remove Systemd slices of tightly integrated jobs this execd no longer has.
    *
    * The slice of a tightly integrated parallel job is normally removed by
    * execd_delete_tight_pe_slice() when qmaster acknowledges the job exit. That
    * acknowledgement never arrives when the job ends while this execd is down -
    * qmaster then finishes the job on its own, and the slice is left behind on
    * every host that was not running at that moment. The same happens whenever the
    * acknowledgement is lost for any other reason.
    *
    * This is the safety net for those cases: it looks at the job slices that exist
    * in the cgroup hierarchy and stops the ones whose job is not in this execd's job
    * list. A slice can only be created after its job has been added to that list, so
    * a slice without a job is finished as far as this execd is concerned, and there
    * is no race with a job that is just starting.
    *
    * Called at startup and once per OLD_JOB_INTERVAL, next to clean_up_old_jobs().
    *
    * @return nothing
    */
   void
   execd_cleanup_stale_job_slices() {
      DENTER(TOP_LAYER);

      if (!execd_use_systemd()) {
         DRETURN_VOID;
      }

      std::string jobs_slice_path = execd_get_jobs_slice_path();
      if (jobs_slice_path.empty()) {
         DRETURN_VOID;
      }

      std::error_code ec;
      if (!std::filesystem::is_directory(jobs_slice_path, ec)) {
         // no tightly integrated job ran here yet, or the slice is already gone
         DRETURN_VOID;
      }

      // "<toplevel>-jobs-" + <job_id>[.<ja_task_id>] + ".slice"
      const std::string prefix = ocs::uti::Systemd::get_slice_name() + "-jobs-";
      const std::string suffix{".slice"};

      std::vector<std::string> stale_slices;
      for (const auto &entry : std::filesystem::directory_iterator(jobs_slice_path, ec)) {
         if (!entry.is_directory(ec)) {
            continue;
         }

         const std::string name = entry.path().filename().string();
         if (!name.starts_with(prefix) || !name.ends_with(suffix)) {
            continue;
         }

         // the ids between prefix and suffix, a sequential job has no ja_task id
         std::string ids = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
         // strict (CS-3423): "<job_id>" or "<job_id>.<ja_task_id>"; std::stoul() also took blanks, a sign and
         // text behind the task id, and a value beyond 32 bit was truncated
         uint32_t job_id = 0;
         uint32_t ja_task_id = 1;
         const std::string_view ids_view{ids};
         const size_t dot = ids_view.find('.');
         if (!ocs::uti::parse_number(ids_view.substr(0, dot), job_id) ||
             (dot != std::string_view::npos && !ocs::uti::parse_number(ids_view.substr(dot + 1), ja_task_id)) ||
             ids_view.find_first_of(" \t\n+") != std::string_view::npos) {
            continue;            // not a name we built
         }

         ocs::tom::Element<ocs::tom::JB> job;
         ocs::tom::Element<ocs::tom::JAT> ja_task;
         if (!execd_get_job_ja_task(job_id, ja_task_id, &job, &ja_task, true)) {
            stale_slices.push_back(name);
         }
      }

      if (stale_slices.empty()) {
         DRETURN_VOID;
      }

      std::string error_text;
      ocs::uti::Systemd systemd;
      // connect as root, we want to have write access
      sge_switch2start_user();
      bool connected = systemd.connect(error_text);
      sge_switch2admin_user();
      if (!connected) {
         WARNING(SFNMAX, error_text.c_str());
         DRETURN_VOID;
      }

      for (const auto &slice : stale_slices) {
         INFO(MSG_EXECD_SYSTEMD_REMOVING_STALE_JOB_SLICE_S, slice.c_str());
         if (!systemd.stop_unit(slice, error_text)) {
            WARNING(SFNMAX, error_text.c_str());
         }
      }

      DRETURN_VOID;
   }

   /*!
    * @brief Read the peak memory usage of a job scope from its cgroup.
    *
    * For a systemd which does not provide MemoryPeak: the kernel keeps the high-water mark of the
    * memory usage of a cgroup in memory.max_usage_in_bytes (cgroup v1), or in memory.peak (cgroup
    * v2, Linux 5.19 and newer). Unlike a value polled from MemoryCurrent, it also contains peaks
    * between two polls.
    *
    * @param systemd The Systemd object used to interact with the Systemd bus.
    * @param scope The job scope.
    * @param peak Receives the peak memory usage in bytes.
    * @return true if the peak memory usage was read, false if it is not available.
    */
   static bool
   ptf_get_peak_memory_from_cgroup(ocs::uti::Systemd &systemd, const std::string &scope,
                                   double &peak) {
      DENTER(TOP_LAYER);

      std::string error_text;
      std::string cgroup;
      if (!systemd.sd_bus_get_property("Scope", scope, "ControlGroup", cgroup, error_text) ||
          cgroup.empty()) {
         DRETURN(false);
      }

      std::string path;
      if (ocs::uti::Systemd::get_cgroup_version() == 1) {
         path = "/sys/fs/cgroup/memory" + cgroup + "/memory.max_usage_in_bytes";
      } else {
         path = "/sys/fs/cgroup" + cgroup + "/memory.peak";
      }
      std::ifstream file(path);
      uint64_t value = 0;
      if (!(file >> value)) {
         DPRINTF("==> cannot read the peak memory usage of scope '%s' from %s\n", scope.c_str(),
                 path.c_str());
         DRETURN(false);
      }

      peak = static_cast<double>(value);
      DRETURN(true);
   }

   /*!
    * @brief Get one value from Systemd for a specific scope.
    *
    * This function retrieves one usage value from Systemd for a given scope and updates the usage_list.
    * A scaling factor can be applied to convert the value to the desired unit
    * (e.g., converting CPUUsageNSec from nanoseconds to seconds).
    *
    * @param systemd The Systemd object used to interact with the Systemd bus.
    * @param scope The scope for which the usage values are retrieved.
    * @param usage_list The list where the usage values will be stored.
    * @param property_str The property to retrieve from Systemd (e.g., "CPUUsageNSec").
    * @param usage_attr_str The attribute name in the usage_list (e.g., USAGE_ATTR_CPU).
    * @param factor The factor to convert the value (e.g., 1.0 / 1000000000.0 for nanoseconds to seconds).
    * @return nothing
    */
   static void
   ptf_get_usage_value_from_systemd(ocs::uti::Systemd &systemd, std::string &scope,
                                    const ocs::tom::List<ocs::tom::UA> usage_list, const char *property_str,
                                    const char *usage_attr_str, const double factor) {
      DENTER(TOP_LAYER);

      const auto usage_elem = usage_list.find_first<UA_name>(usage_attr_str);
      // the usage element must already exist in the usage_list, don't create a new one
      if (usage_elem != nullptr) {
         // Get the usage value from systemd
         std::string error_text;
         uint64_t value{};
         std::string property{property_str};
         if (systemd.sd_bus_get_property("Scope", scope, property, value, error_text)) {
            // Systemd uses UINT64_MAX as a sentinel for "no data" / "unlimited" on memory
            // properties (e.g. MemoryPeak on cgroup v1). Casting that to double rounds up
            // to 2^64 and would surface as a bogus maxrss / cpu value in the accounting.
            if (value == std::numeric_limits<uint64_t>::max()) {
               DPRINTF("==> systemd returned UINT64_MAX (no data) for %s in scope '%s', skipping\n",
                       property_str, scope.c_str());
            } else {
               double usage_value = value * factor;
               usage_elem.set<UA_value>(usage_value);
               DPRINTF("==> Updated usage %s for scope '%s': %f\n", usage_attr_str, scope.c_str(), usage_value);
            }
         } else if (systemd.get_error_class() == ocs::uti::Systemd::ErrorClass::unit_gone) {
            // the job ended between two polls - expected, and there is nothing left to read
            DPRINTF("==> systemd scope '%s' is gone, no %s to read\n", scope.c_str(), property_str);
         } else if (systemd.get_error_class() == ocs::uti::Systemd::ErrorClass::transport) {
            // the lost connection has been reported once already, with errno and bus state
            DPRINTF("==> no %s for scope '%s': the connection to systemd is gone\n", property_str, scope.c_str());
         } else if (systemd.get_error_class() == ocs::uti::Systemd::ErrorClass::timeout) {
            // the pass gives up and reports it, see ptf_get_usage_from_systemd()
            DPRINTF("==> no %s for scope '%s': systemd did not answer in time\n", property_str,
                    scope.c_str());
         } else {
            WARNING(MSG_CANNOT_TO_GET_PROPERTY_SSS, property.c_str(), scope.c_str(), error_text.c_str());
         }
      }

      DRETURN_VOID;
   }

   /*!
    * @brief Get usage information from Systemd for all jobs, ja_tasks, and pe_tasks.
    *
    * This function retrieves usage information from Systemd for all jobs, ja_tasks, and pe_tasks
    * that are currently active. It updates the usage_list for each job with
    * CPU, memory, and optionally IO usage values.
    * @note There are a number of open issues here:
    *       - CS-1389: IO needs to be re-considered, as the values delivered by Systemd looked incorrect, at least
    *                  on certain OSes, possibly depending on the Systemd or the Cgroup version.
    *       - CS-1398: Re-evaluate how we handle MemoryPeak, as it is not available on all OSes and Systemd versions.
    * @note The function switches to the start user for the connect itself, so it can be called
    *       as the admin user.
    *
    * @return nothing
    */
   void
   ptf_get_usage_from_systemd() {
      DENTER(TOP_LAYER);

      // reused for every scope of the pass, every failing call replaces its content
      std::string error_text;

      // This function runs about once a second. A systemd which cannot be reached would cost
      // one warning per pass, 3600 lines an hour from every execd on the host, and every one of
      // them would say the same thing. Report the state instead: once when it breaks, once when
      // it works again. The same holds for a systemd which is there but does not answer.
      static bool connect_failure_reported = false;
      static bool no_answer_reported = false;

      // Initialize the systemd connection and retrieve usage information.
      // Connect as the start user, as the other systemd call sites do. Reading unit properties
      // works for any uid under the default bus policy, but the connection would be charged to
      // the admin user, and where several clusters run on one host under one admin account all
      // of their execd connections would count against that one uid's bus quota.
      ocs::uti::Systemd systemd;
      sge_switch2start_user();
      bool success = systemd.connect(error_text, systemd_call_timeout());
      sge_switch2admin_user();
      if (!success) {
         if (!connect_failure_reported) {
            connect_failure_reported = true;
            WARNING(MSG_EXECD_CANNOT_CONNECT_TO_SYSTEMD_S, error_text.c_str());
         }
      } else {
         if (connect_failure_reported) {
            connect_failure_reported = false;
            INFO(SFNMAX, MSG_EXECD_SYSTEMD_REACHABLE_AGAIN);
         }

         // Loop over all jobs, ja_tasks, and pe_tasks
         bool connection_lost = false;
         bool bus_stalled = false;
         // ptf_jobs belongs to ptf.cc
         for (const auto ptf_job : ocs::tom::List<ocs::tom::JL>(ptf_jobs)) {
            for (const auto os_job : ptf_job.get<JL_OS_job_list>()) {
               usage_collection_t usage_collection = static_cast<usage_collection_t>(os_job.get<JO_usage_collection>());
               const char *scope_str = os_job.get<JO_systemd_scope>();
               if (scope_str != nullptr) {
                  std::string scope{scope_str};
                  std::string state;
                  success = systemd.sd_bus_get_property("Unit", scope, "ActiveState", state, error_text);
                  if (success) {
                      if (state.compare("active") == 0) {
                        DPRINTF("==> Job is active in systemd scope %s\n", scope.c_str());
                        auto usage_list = os_job.get<JO_usage_list>();
                        if (!usage_list) {
                           os_job.set<JO_usage_list>(ptf_build_usage_list("usagelist", usage_collection));
                           usage_list = os_job.get<JO_usage_list>();
                        }
                        // from systemd we do *not* get vmem / maxvmem
                        ptf_get_usage_value_from_systemd(systemd, scope, usage_list, "CPUUsageNSec", USAGE_ATTR_CPU, 1.0 / 1000000000.0); // convert nanoseconds to seconds
                        ptf_get_usage_value_from_systemd(systemd, scope, usage_list, "MemoryCurrent", USAGE_ATTR_RSS, 1.0);

                        // maxrss - from Systemd if available or calculate from current RSS
                        if (systemd.has_property("MemoryPeak", scope)) {
                           // it is available
                           ptf_get_usage_value_from_systemd(systemd, scope, usage_list, "MemoryPeak", USAGE_ATTR_MAXRSS, 1.0);
                        } else {
                           // cgroup v1 or too old systemd version
                           // the peak from the cgroup if the kernel has it, else the maximum of
                           // the polled RSS - which misses peaks between two polls
                           const auto usage_elem = usage_list.find_first<UA_name>(USAGE_ATTR_RSS);
                           if (usage_elem != nullptr) {
                              double rss = usage_elem.get<UA_value>();
                              double peak = 0.0;
                              if (ptf_get_peak_memory_from_cgroup(systemd, scope, peak) &&
                                  peak > rss) {
                                 rss = peak;
                              }
                              const auto usage_elem = usage_list.find_first<UA_name>(USAGE_ATTR_MAXRSS);
                              if (rss > usage_elem.get<UA_value>()) {
                                 usage_elem.set<UA_value>(rss);
                                 DPRINTF("==> Updated MAXRSS for scope '%s': %f\n", scope.c_str(), rss);
                              }
                           }
                        }

                        // No io / ioops from systemd. Those values come from the PDC, which
                        // counts the characters a job read and wrote through its syscalls.
                        // Systemd reports block device bytes instead (IOReadBytes and
                        // IOWriteBytes, which exist on cgroup v2 only): nothing at all for a
                        // job writing to a shared filesystem, and the same bytes once per
                        // layer of a device mapper stack, because systemd sums every device
                        // of the cgroup's io.stat. See CS-1389.
                      } else {
                        DPRINTF("==> Job is not active in systemd scope %s, state: %s\n", scope.c_str(), state.c_str());
                     }
                  } else if (systemd.get_error_class() == ocs::uti::Systemd::ErrorClass::unit_gone) {
                     // the job ended between two polls - this is how a finished job looks here
                     DPRINTF("==> systemd scope %s is gone\n", scope.c_str());
                  } else if (systemd.get_error_class() == ocs::uti::Systemd::ErrorClass::transport) {
                     // the lost connection has been reported once already
                     DPRINTF("==> systemd scope %s unreadable: the connection is gone\n", scope.c_str());
                  } else if (systemd.get_error_class() == ocs::uti::Systemd::ErrorClass::timeout) {
                     // reported below, once for the pass
                     DPRINTF("==> systemd scope %s unreadable: no answer in time\n", scope.c_str());
                  } else {
                     WARNING(MSG_CANNOT_TO_GET_PROPERTY_SSS, "ActiveState", scope.c_str(), error_text.c_str());
                  }
               }

               // A dead connection cannot recover within this pass. Carrying on would produce one
               // warning per scope and no usage for any job at all, so stop here; the next pass
               // opens a new connection.
               if (!systemd.is_usable()) {
                  connection_lost = true;
                  break;
               }

               // A bus which has stopped answering looks healthy from here: the socket is open
               // and nothing was reset, so only the timeout of the call tells us. Every scope
               // still to come would cost another one of those, and they are paid in the execd
               // main loop - a pass over many scopes would hold up the whole daemon. Give up on
               // this pass as well and let the next one try again.
               if (systemd.get_error_class() == ocs::uti::Systemd::ErrorClass::timeout) {
                  bus_stalled = true;
                  break;
               }
            }
            if (connection_lost || bus_stalled) {
               break;
            }
         }

         if (bus_stalled) {
            if (!no_answer_reported) {
               no_answer_reported = true;
               WARNING(SFNMAX, MSG_EXECD_SYSTEMD_NO_ANSWER);
            }
         } else if (no_answer_reported) {
            no_answer_reported = false;
            INFO(SFNMAX, MSG_EXECD_SYSTEMD_ANSWERS_AGAIN);
         }

         // get slice and scope for the job/ja_task/pe_task
         // and retrieve the usage information
         //systemd.get_usage_from_systemd(slice, scope, error_text);
      }

      DRETURN_VOID;
   }

   /*!
    * @brief Check that systemd has stopped a job scope
    *
    * The Result of a job scope and its failed state are final only when systemd has stopped the
    * scope. sge_shepherd waits for that when the job has ended, see
    * ocs::shepherd_systemd_wait_for_job_scope_stopped(), so sge_execd checks it only once and
    * does not wait: many jobs can end at the same time.
    *
    * A scope which is still deactivating is logged at INFO level, e.g. after an error of
    * sge_shepherd: its Result is read before it is final, and it is reset before it has failed.
    * A scope which is still active is expected for a job whose processes outlive the job.
    *
    * @param systemd A connected systemd object
    * @param scope The name of the job scope, e.g. ocs8012.25.scope
    * @return nothing
    */
   static void
   execd_check_job_scope_stopped(const ocs::uti::Systemd &systemd, const char *scope) {
      DENTER(TOP_LAYER);

      std::string error_text;
      std::string state;
      if (systemd.sd_bus_get_property("Unit", scope, "ActiveState", state, error_text)) {
         DPRINTF("job scope %s is %s\n", scope, state.c_str());
         if (state == "deactivating") {
            INFO(MSG_EXECD_JOBSCOPENOTSTOPPED_SS, scope, state.c_str());
         }
      }

      DRETURN_VOID;
   }

   /*!
    * @brief Finish the job scope of a job or pe task which has ended.
    *
    * Checks that systemd has stopped the job scope, see execd_check_job_scope_stopped(),
    * reads the Result of the job scope, then resets its failed state.
    *
    * With OOMPolicy=kill systemd stops the job scope when the OOM killer has killed one of its
    * processes, and keeps the scope loaded in the failed state with Result=oom-kill.
    * A scope which ended in another way has a different Result, or it is gone already.
    *
    * A failed scope stays loaded until its failed state is reset. Without the reset the failed
    * scopes pile up in systemd, and a later job with the same job id cannot create its scope.
    * The reset is done when the job has ended and its epilog has run, so that the epilog can
    * still query the scope. Errors of the reset are ignored, e.g. a scope which ended
    * successfully has been unloaded by systemd already.
    *
    * @param scope The name of the job scope, e.g. ocs8012.25.scope, may be nullptr.
    * @return true if the job scope ended with Result=oom-kill, false otherwise or on error.
    */
   bool
   execd_finish_job_scope(const char *scope) {
      DENTER(TOP_LAYER);

      bool ret = false;
      if (scope != nullptr && execd_use_systemd()) {
         ocs::uti::Systemd systemd;
         std::string error_text;
         // connect as the start user, as the other systemd call sites do
         sge_switch2start_user();
         bool connected = systemd.connect(error_text, systemd_call_timeout());
         sge_switch2admin_user();
         if (connected) {
            // the Result is final only when systemd has stopped the scope
            execd_check_job_scope_stopped(systemd, scope);

            std::string result;
            if (systemd.sd_bus_get_property("Scope", scope, "Result", result, error_text)) {
               DPRINTF("Result of job scope %s is %s\n", scope, result.c_str());
               ret = result == "oom-kill";

               // the scope is still loaded, unload it if it has failed
               systemd.reset_failed_unit(scope);
            } else {
               // a scope which ended successfully is usually gone already
               DPRINTF("cannot get the Result of job scope %s: %s\n", scope, error_text.c_str());
            }
         } else {
            WARNING(SFNMAX, error_text.c_str());
         }
      }

      DRETURN(ret);
   }

#endif
   /*!
    * @brief Check if execd should use Systemd.
    *
    * This function checks if Systemd integration is available and
    * if Systemd support is enabled in the global/local configuration.
    * It returns true if Systemd is available and enabled, otherwise false.
    *
    * @return true if Systemd is used by execd, false otherwise.
    */
   bool
   execd_use_systemd() {
#if defined OCS_WITH_SYSTEMD
      return ocs::uti::Systemd::is_systemd_available() && mconf_get_enable_systemd();
#else
      return false;
#endif
   }

   /*!
    * @brief Check if execd should use PDC for usage collection.
    *
    * This function checks the configuration to determine if PDC should be used for usage collection.
    * It returns true if PDC is enabled or hybrid mode is configured, otherwise false.
    *
    * @return true if PDC is used for usage collection, false otherwise.
    */
   bool
   execd_use_pdc_for_usage_collection() {
      return ocs::common::use_pdc_for_usage_collection(mconf_get_usage_collection());
   }

   /*!
    * @brief Check if execd should use Systemd for usage collection.
    *
    * This function checks the configuration to determine if Systemd should be used for usage collection.
    * It returns true if Systemd is enabled and available, and usage collection is not set to NONE or PDC.
    *
    * @return true if Systemd is used for usage collection, false otherwise.
    */
   bool
   execd_use_systemd_for_usage_collection() {
      bool ret = false;

      // When using systemd is enabled and the binaries are compiled with systemd support,
      // we use systemd for usage collection.
      // Except when we explicitly disabled it in execd_params USAGE_COLLECTION.
#if defined(OCS_WITH_SYSTEMD)
      if (ocs::execd::execd_use_systemd()) {
         ret = true;
         usage_collection_t uc = mconf_get_usage_collection();
         if (uc == USAGE_COLLECTION_NONE || uc == USAGE_COLLECTION_PDC) {
            ret = false; // we do not use systemd for usage collection
         }
      }
#endif

      return ret;
   }

   /*!
    * @brief Check if execd is in hybrid usage collection mode.
    *
    * This function checks the configuration to determine if execd is in hybrid usage collection mode.
    * Hybrid mode means that both PDC and Systemd are used for usage collection.
    * It returns true if hybrid mode is enabled, otherwise false.
    *
    * @return true if execd is in hybrid usage collection mode, false otherwise.
    */
   bool
   execd_is_hybrid_usage_collection() {
      bool hybrid_mode = mconf_get_usage_collection() == USAGE_COLLECTION_HYBRID;

   #if defined(OCS_WITH_SYSTEMD)
         hybrid_mode &= ocs::execd::execd_use_systemd();
   #endif

         return hybrid_mode;
      }
}
