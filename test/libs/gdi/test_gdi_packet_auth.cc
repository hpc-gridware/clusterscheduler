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
 * @brief Module test for the identity of the sender a GDI packet takes from the pack buffer (CS-3576)
 */

#include <cstdio>
#include <cstring>
#include <string>

#include "uti/sge_string.h"

#include "cull/pack.h"

#include "gdi/ocs_gdi_Packet.h"

#include "ocs_module_test.h"

/**
 * @brief The identity of the sender comes from the pack buffer in full [T01-T02]
 *
 * User and group name of a request may be as long as the pack buffer holds them. Until CS-3576 the packet kept only
 * the first 127 characters, and that prefix was the key for the manager and owner checks.
 *
 * @return nothing; CHECK records the results
 */
static void
test_auth_info() {
   printf("\n--- identity of the sender (CS-3576) ---\n");
   sge_pack_buffer pb;
   memset(&pb, 0, sizeof(pb));
   const std::string user(200, 'u');
   const std::string group(200, 'g');
   pb.uid = 4711;
   pb.gid = 815;
   sge_strlcpy(pb.username, user.c_str(), sizeof(pb.username));
   sge_strlcpy(pb.groupname, group.c_str(), sizeof(pb.groupname));

   ocs::gdi::Packet packet;
   packet.take_auth_info(&pb);
   CHECK(1, "the packet carries uid and gid of the sender", packet.uid == 4711 && packet.gid == 815);
   CHECK(2, "the packet carries user and group name of 200 characters in full",
         packet.user == user && packet.group == group);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"GDIAUTH-01", "identity of the sender of a GDI request (CS-3576)",
       "a GDI packet takes uid, gid, user and group name of the sender from the pack buffer in full",
       {"fill a pack buffer with uid, gid and a user and a group name of 200 characters",
        "let a packet take the identity from it"},
       "the packet carries uid, gid and both names unchanged",
       {}, {1, 2}, test_auth_info},
   });
}
