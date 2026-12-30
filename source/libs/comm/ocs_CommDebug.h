#pragma once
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

/**
 * @file
 * @brief The debug switch of the commlib connection code
 *
 * One switch for ocs_ConnectionHandshake.cc, ocs_Connection.cc, ocs_Endpoint.cc and ocs_HostResolve.cc.
 */

/** @def CL_DO_COMMUNICATION_DEBUG
 * @brief Log every state transition of every connection
 *
 * Off by default; what it produces is only readable when chasing one
 * connection that will not complete its handshake.
 */
#define CL_DO_COMMUNICATION_DEBUG 0
