#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *  
 *  Copyright 2024 HPC-Gridware GmbH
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

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "sgeobj/cull/sge_grantedres_GRU_L.h"

const char *
granted_res_get_id_string(std::string &buffer, const lList *resource_map_list);

lListElem *
gru_list_search(lList *granted_resources_list, const char *name, const char *host_name);

lList *
gru_list_for_host(const lList *granted_resources_list, const char *host_name);

/**
 * @brief decides whether a device of an RSMAP id is granted
 *
 * Called with the device path, the name of the RSMAP and the id that names the device; returns
 * false to leave the device out.
 */
using gru_device_filter = std::function<bool(const std::string &path, const char *rsmap_name,
                                             const char *id)>;

std::string
gru_merge_device_mode(const std::string &mode_a, const std::string &mode_b);

void
gru_list_add_devices(std::map<std::string, std::string> &device_modes, const lList *host_grants,
                     const gru_device_filter &accept = nullptr);

std::string
gru_explicit_device_mode(const std::string &mode);

std::string
gru_devices_to_string(const std::map<std::string, std::string> &device_modes, char separator,
                      bool explicit_mode);

/// the devices of a host: the host name and the map of device paths to access modes
using gru_host_devices = std::pair<std::string, std::map<std::string, std::string>>;

std::vector<gru_host_devices>
gru_list_get_devices(const lList *granted_resources_list,
                     const std::vector<std::string> &host_names);

std::string
gru_list_get_devices_string(const lList *granted_resources_list,
                            const std::vector<std::string> &host_names);
