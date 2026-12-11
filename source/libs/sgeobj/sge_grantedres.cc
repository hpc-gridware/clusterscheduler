/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024,2026 HPC-Gridware GmbH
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
 * @brief The resources a scheduling decision granted
 *
 * @see sge_grantedres.h
 */

#include "sgeobj/ocs_GrantedResources.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "uti/sge.h"
#include "uti/sge_string.h"
#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"

#include "sge_grantedres.h"

/**
 * @brief print resource map ids to a string
 *
 * Every id is appended as often as its amount says, separated by blanks.
 *
 * @param buffer c++ std::string buffer the ids are appended to
 * @param resource_map_list resource map list (RESL), e.g. from CE or GRU; may be an empty handle
 *
 * @return pointer to the c string of @p buffer
 */
const char *
granted_res_get_id_string(std::string &buffer, const ocs::tom::ConstList<ocs::tom::RESL> resource_map_list) {
   DENTER(TOP_LAYER);

   for (const auto resl : resource_map_list) {
      const char *value = resl.get<RESL_value>();
      const uint32_t amount = resl.get<RESL_amount>();
      for (uint32_t i = 0; i < amount; ++i) {
         if (!buffer.empty()) {
            buffer += ' ';
         }
         buffer += value;
      }
   }

   DRETURN(buffer.c_str());
}

/**
 * @brief search a GRU element in a list
 *
 * A GRU Object is uniquely defined by resource name and host name.
 * We search the element with these two keys.
 *
 * @param granted_resources_list the granted resources (GRU), may be an empty handle
 * @param name the resource name
 * @param host_name the host name
 *
 * @return the GRU element if found, else an empty handle
 *
 * @todo we have no primary key and no hashes,
 *       but with big PE jobs could have a significant number of elements
 */
ocs::tom::ConstElement<ocs::tom::GRU>
gru_list_search(const ocs::tom::ConstList<ocs::tom::GRU> granted_resources_list, const char *name,
                const char *host_name) {
   // no DENTER: called per job/queue in the scheduler
   for (const auto gru : granted_resources_list) {
      if (sge_strnullcmp(gru.get<GRU_name>(), name) == 0 &&
          sge_hostcmp(gru.get<GRU_host>(), host_name) == 0) {
         return gru;
      }
   }

   return nullptr;
}

/**
 * @brief search a GRU element in a list, for a caller that changes it
 *
 * @param granted_resources_list the granted resources (GRU), may be an empty handle
 * @param name the resource name
 * @param host_name the host name
 *
 * @return the GRU element if found, else an empty handle
 *
 * @see gru_list_search(ocs::tom::ConstList<ocs::tom::GRU>, const char *, const char *)
 */
ocs::tom::Element<ocs::tom::GRU>
gru_list_search(const ocs::tom::List<ocs::tom::GRU> granted_resources_list, const char *name,
                const char *host_name) {
   // no DENTER: called per job/queue in the scheduler
   const ocs::tom::ConstElement<ocs::tom::GRU> gru =
         gru_list_search(static_cast<ocs::tom::ConstList<ocs::tom::GRU>>(granted_resources_list), name, host_name);

   return ocs::tom::Element<ocs::tom::GRU>::from_typed(const_cast<ocs::tom::ElementData *>(gru.raw()));
}

/**
 * @brief the granted resources of a job which apply on one host
 *
 * The granted resource list of a job holds the grants of all hosts it runs on, one entry per
 * resource and host, and qmaster sends the whole list to every execd. What the job sees on a
 * host - SGE_HGR_<name> and the devices it may access - has to come from that host's entries
 * only, otherwise a task on a slave host is handed the identifiers another host granted.
 *
 * Grants booked on the global host (GRU_host is SGE_GLOBAL_NAME), e.g. licence seats, belong to
 * the whole job and apply on every host. A resource can be configured both on the global host
 * and on some hosts, and then a job may hold it from the global host for one of its hosts and
 * from the host itself for another; on a host with a grant of its own, that one applies.
 *
 * @param granted_resources_list the granted resources of the job, JAT_granted_resources_list
 * @param host_name              the host
 * @return the owning handle on a new list holding copies of the entries of granted_resources_list
 *         which apply on host_name, in list order - an empty handle when there are none
 */
ocs::tom::ListPtr<ocs::tom::GRU>
gru_list_for_host(const ocs::tom::ConstList<ocs::tom::GRU> granted_resources_list,
                  const char *host_name) {
   DENTER(TOP_LAYER);

   ocs::tom::ListPtr<ocs::tom::GRU> ret;
   for (const auto gru : granted_resources_list) {
      const char *gru_host = gru.get<GRU_host>();
      bool applies = sge_hostcmp(gru_host, host_name) == 0;

      // a global grant applies, unless this host holds the same resource itself
      if (!applies && sge_hostcmp(gru_host, SGE_GLOBAL_NAME) == 0) {
         const char *name = gru.get<GRU_name>();
         applies = true;
         for (const auto other : granted_resources_list) {
            if (sge_strnullcmp(other.get<GRU_name>(), name) == 0 &&
                sge_hostcmp(other.get<GRU_host>(), host_name) == 0) {
               applies = false;
               break;
            }
         }
      }

      if (applies) {
         if (!ret) {
            ret = ocs::tom::ListPtr<ocs::tom::GRU>::create("host granted resources");
         }
         ret->push_back(gru.clone());
      }
   }

   DRETURN(ret);
}

/**
 * @brief Merge two access modes of the same device to the widest one
 *
 * A mode is "r", "w", "rw" or empty. Empty means that the "devices" value names the device
 * without a mode, which grants read access: merged with "w" it gives "rw".
 *
 * @param mode_a the first mode
 * @param mode_b the second mode
 * @return the merged mode, empty only when both modes are empty
 */
std::string
gru_merge_device_mode(const std::string &mode_a, const std::string &mode_b) {
   DENTER(TOP_LAYER);

   if (mode_a.empty() && mode_b.empty()) {
      DRETURN("");
   }
   const bool read = mode_a.empty() || mode_b.empty() ||
                     mode_a.find('r') != std::string::npos || mode_b.find('r') != std::string::npos;
   const bool write = mode_a.find('w') != std::string::npos ||
                      mode_b.find('w') != std::string::npos;
   std::string ret;
   if (read) {
      ret += 'r';
   }
   if (write) {
      ret += 'w';
   }
   DRETURN(ret);
}

/**
 * @brief Add the devices of the granted RSMAP ids of one host to a device map
 *
 * Goes over the RSMAP entries of @p host_grants and adds the devices named in the "devices"
 * characteristic of each granted id. The value has the format path[:mode];path[:mode]... A path
 * that is in the map already gets the widest mode of both, see gru_merge_device_mode().
 *
 * @param device_modes the map of device paths to access modes to add to; a mode is empty when the
 *                     value names the device without a mode
 * @param host_grants  the granted resources that apply on the host, see gru_list_for_host(); may
 *                     be an empty handle
 * @param accept       called for each device, a device it returns false for is left out;
 *                     nullptr accepts all devices
 */
void
gru_list_add_devices(std::map<std::string, std::string> &device_modes,
                     const ocs::tom::ConstList<ocs::tom::GRU> host_grants,
                     const gru_device_filter &accept) {
   DENTER(TOP_LAYER);

   for (const auto gru : host_grants) {
      if (static_cast<ocs::GrantedResources::Type>(gru.get<GRU_type>()) !=
          ocs::GrantedResources::Type::GRU_RESOURCE_MAP_TYPE) {
         continue;
      }
      for (const auto resl : gru.get<GRU_resource_map_list>()) {
         const auto dev_prop = resl.get<RESL_properties>().find_first<CE_name>(LOAD_ATTR_DEVICES);
         if (!dev_prop) {
            continue;
         }
         const char *value = dev_prop.get<CE_stringval>();
         if (value == nullptr) {
            continue;
         }
         const std::string devices{value};
         std::string::size_type pos = 0;
         while (pos <= devices.size()) {
            std::string::size_type end = devices.find(';', pos);
            if (end == std::string::npos) {
               end = devices.size();
            }
            const std::string token = devices.substr(pos, end - pos);
            pos = end + 1;

            const std::string::size_type colon = token.find(':');
            const std::string path = token.substr(0, colon);
            const std::string mode = colon == std::string::npos ? "" : token.substr(colon + 1);
            if (path.empty()) {
               continue;
            }
            if (accept != nullptr && !accept(path, gru.get<GRU_name>(), resl.get<RESL_value>())) {
               continue;
            }
            auto it = device_modes.find(path);
            if (it == device_modes.end()) {
               device_modes[path] = mode;
            } else {
               it->second = gru_merge_device_mode(it->second, mode);
            }
         }
      }
   }

   DRETURN_VOID;
}

/**
 * @brief The access mode a device is granted with
 *
 * A device named without a mode grants read access, see gru_merge_device_mode().
 *
 * @param mode the mode from the "devices" value, may be empty
 * @return the mode, "r" for an empty mode
 */
std::string
gru_explicit_device_mode(const std::string &mode) {
   DENTER(TOP_LAYER);
   DRETURN(mode.empty() ? std::string("r") : mode);
}

/**
 * @brief Write a device map as a string, sorted by path
 *
 * @param device_modes  the map of device paths to access modes, see gru_list_add_devices()
 * @param separator     the character between two devices
 * @param explicit_mode true: a device without a mode is written with "r", the mode it grants;
 *                      false: it is written without a mode
 * @return the devices as path[:mode] entries, empty when the map is empty
 */
std::string
gru_devices_to_string(const std::map<std::string, std::string> &device_modes, char separator,
                      bool explicit_mode) {
   DENTER(TOP_LAYER);

   std::string ret;
   for (const auto &[path, mode] : device_modes) {
      if (!ret.empty()) {
         ret += separator;
      }
      ret += path;
      if (explicit_mode) {
         ret += ':';
         ret += gru_explicit_device_mode(mode);
      } else if (!mode.empty()) {
         ret += ':';
         ret += mode;
      }
   }

   DRETURN(ret);
}

/**
 * @brief The devices a job may access on its hosts
 *
 * For each host the devices of the RSMAP ids granted there (see gru_list_for_host()), merged to
 * the widest mode per path and sorted by path - the devices sge_execd allows the job on that
 * host.
 *
 * @param granted_resources_list the granted resources of the job, JAT_granted_resources_list
 * @param host_names             the hosts of the job, in the order they shall be returned
 * @return the hosts with their devices in the order of @p host_names, a host without devices is
 *         left out; a mode is empty when the "devices" value names the device without a mode
 */
std::vector<gru_host_devices>
gru_list_get_devices(const ocs::tom::ConstList<ocs::tom::GRU> granted_resources_list,
                     const std::vector<std::string> &host_names) {
   DENTER(TOP_LAYER);

   std::vector<gru_host_devices> ret;
   for (const auto &host : host_names) {
      const auto host_grants = gru_list_for_host(granted_resources_list, host.c_str());
      std::map<std::string, std::string> device_modes;
      gru_list_add_devices(device_modes, *host_grants);
      if (!device_modes.empty()) {
         ret.emplace_back(host, std::move(device_modes));
      }
   }

   DRETURN(ret);
}

/**
 * @brief The devices a job may access on its hosts, as shown by qstat -j
 *
 * The devices of gru_list_get_devices() in the format host=(path:mode path:mode),host=(...);
 * every device has its mode, a host without devices is left out.
 *
 * @param granted_resources_list the granted resources of the job, JAT_granted_resources_list
 * @param host_names             the hosts of the job, in the order they shall be shown
 * @return the devices, empty when the job has none
 */
std::string
gru_list_get_devices_string(const ocs::tom::ConstList<ocs::tom::GRU> granted_resources_list,
                            const std::vector<std::string> &host_names) {
   DENTER(TOP_LAYER);

   std::string ret;
   const auto host_devices = gru_list_get_devices(granted_resources_list, host_names);
   for (const auto &[host, device_modes] : host_devices) {
      if (!ret.empty()) {
         ret += ',';
      }
      ret += host;
      ret += "=(";
      ret += gru_devices_to_string(device_modes, ' ', true);
      ret += ')';
   }

   DRETURN(ret);
}
