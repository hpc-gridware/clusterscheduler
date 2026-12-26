#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2024-2026 HPC-Gridware GmbH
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
 * @brief RBAC roles
 */

#include <functional>

#include "sge_c_gdi.h"
#include "uti/sge_monitor.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_RL.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_US.h"

/** @brief Check the references of a role to other objects
 *
 * The access lists named in `user_list` must exist, and every parent role must exist and differ from the role
 * itself; a cycle is not checked here (CS-2916).
 *
 * @param role the role or the request, RL
 * @param role_name the name of the role
 * @param alpp receives the reason of a failure
 * @param master_userset_list the access lists, US
 * @param role_exists tells whether a role of a name exists
 * @return true when every reference exists
 */
bool
role_verify_references(ocs::tom::ConstElement<ocs::tom::RL> role, const char *role_name,
                       ocs::tom::ListPtr<ocs::tom::AN> *alpp, ocs::tom::ConstList<ocs::tom::US> master_userset_list,
                       const std::function<bool(const char *)> &role_exists);

int
role_mod(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
         ocs::tom::Element<ocs::tom::RL> new_ep, ocs::tom::Element<ocs::tom::RL> ep, int add, const char *ruser,
         const char *rhost, gdi_object_t *object, ocs::gdi::Command cmd, ocs::gdi::SubCommand sub_command,
         monitoring_t *monitor);

int
role_spool(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ListPtr<ocs::tom::AN> *alpp,
           ocs::tom::ConstElement<ocs::tom::RL> ep, gdi_object_t *object);

int
role_success(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::Element<ocs::tom::RL> ep,
             ocs::tom::ConstElement<ocs::tom::RL> old_ep, gdi_object_t *object, ocs_gdi_post_processing *post,
             monitoring_t *monitor);

int
sge_del_role(ocs::gdi::Packet *packet, ocs::gdi::Task *task, ocs::tom::ConstElement<ocs::tom::RL> ep,
             ocs::tom::ListPtr<ocs::tom::AN> *alpp, char *ruser, char *rhost);
