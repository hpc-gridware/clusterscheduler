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

/*
 * Module test of the host name compare of the commlib (CS-3287):
 * HostResolve::compare() tells host names apart which differ only in their last character, with
 * short host names (ignore_fqdn true) and with long host names (ignore_fqdn false), with and
 * without a default domain, and for names which do not fit into its static buffers.
 *
 * HostResolve::compare() only compares names, no name service is involved.
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"

#include "ocs_module_test.h"

/** @brief Tell whether the commlib considers two host names the same host
 * @param host1 the first host name
 * @param host2 the second host name
 * @return true if HostResolve::compare() reports them as equal
 */
static bool
same_host(const char *host1, const char *host2) {
   return ocs::comm::HostResolve::compare(host1, host2) == CL_RETVAL_OK;
}

/**
 * @brief Short host names: the domain is ignored, the host part is compared completely
 * @return nothing; CHECK records the results
 */
static void
test_short() {
   printf("\n--- HCOMP: short host names ---\n");
   ocs::comm::HostResolve::set_method(CL_SHORT, nullptr);

   CHECK(1, "HCOMP: node1 and node2 are different hosts", !same_host("node1", "node2"));
   CHECK(2, "HCOMP: node1 and node1.example.com are the same host",
         same_host("node1", "node1.example.com"));
   CHECK(3, "HCOMP: node1.example.com and node1.other.org are the same host",
         same_host("node1.example.com", "node1.other.org"));
   CHECK(4, "HCOMP: node1 and NODE1 are the same host", same_host("node1", "NODE1"));
}

/**
 * @brief Long host names without a default domain: the whole name is compared
 * @return nothing; CHECK records the results
 */
static void
test_long_no_domain() {
   printf("\n--- HCOMP: long host names, no default domain ---\n");
   ocs::comm::HostResolve::set_method(CL_LONG, nullptr);

   CHECK(11, "HCOMP: node1 and node2 are different hosts", !same_host("node1", "node2"));
   CHECK(12, "HCOMP: a.example.com and a.example.cox are different hosts",
         !same_host("a.example.com", "a.example.cox"));
   CHECK(13, "HCOMP: node1.example.com and node1.example.com are the same host",
         same_host("node1.example.com", "node1.example.com"));
   CHECK(14, "HCOMP: node1 and node1 are the same host", same_host("node1", "node1"));
   CHECK(15, "HCOMP: node1 and node1.example.com are different hosts",
         !same_host("node1", "node1.example.com"));
}

/**
 * @brief Long host names with a default domain: short names get the default domain
 * @return nothing; CHECK records the results
 */
static void
test_long_domain() {
   printf("\n--- HCOMP: long host names, default domain example.com ---\n");
   ocs::comm::HostResolve::set_method(CL_LONG, const_cast<char *>("example.com"));

   CHECK(21, "HCOMP: node1 and node2 are different hosts", !same_host("node1", "node2"));
   CHECK(22, "HCOMP: node1.example.com and node1.example.cox are different hosts",
         !same_host("node1.example.com", "node1.example.cox"));
   CHECK(23, "HCOMP: node1 and node1.example.com are the same host",
         same_host("node1", "node1.example.com"));
   CHECK(24, "HCOMP: node1 and node1.other.org are different hosts",
         !same_host("node1", "node1.other.org"));
   CHECK(25, "HCOMP: node1.example.com and node2.example.com are different hosts",
         !same_host("node1.example.com", "node2.example.com"));
   CHECK(26, "HCOMP: NODE1 and node1.EXAMPLE.com are the same host, the default domain ignoring case too",
         same_host("NODE1", "node1.EXAMPLE.com"));
   CHECK(27, "HCOMP: node1 and node1.example.co are different hosts",
         !same_host("node1", "node1.example.co"));
   // as long as node1.example.com, so that only the character in place of the dot can tell them apart
   CHECK(28, "HCOMP: node1 and node1Xexample.com are different hosts, the dot belongs to the domain suffix",
         !same_host("node1", "node1Xexample.com"));

   ocs::comm::HostResolve::set_method(CL_SHORT, nullptr);
}

/**
 * @brief Names which do not fit into the static buffers of the compare are compared completely
 * @return nothing; CHECK records the results
 */
static void
test_long_names() {
   printf("\n--- HCOMP: names longer than the static buffers ---\n");
   ocs::comm::HostResolve::set_method(CL_LONG, nullptr);

   std::string base(600, 'a');
   std::string name1 = base + ".example.com";
   std::string name2 = base + ".example.cox";
   CHECK(31, "HCOMP: 612 character names differing in the last character are different hosts",
         !same_host(name1.c_str(), name2.c_str()));
   CHECK(32, "HCOMP: a 612 character name is the same host as itself",
         same_host(name1.c_str(), name1.c_str()));

   ocs::comm::HostResolve::set_method(CL_SHORT, nullptr);
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   cl_com_setup_commlib(CL_NO_THREAD);

   int ret = ocs::module_test::run(argc, argv, {
      {"HCOMP-01", "compare short host names (CS-3287)",
       "with short host names only the host part is compared, but all of it",
       {"set the resolve method CL_SHORT", "compare host names"},
       "names which differ in the host part are different hosts, the domain does not matter",
       {}, {1, 2, 3, 4}, test_short},
      {"HCOMP-02", "compare long host names without a default domain (CS-3287)",
       "with long host names and no default domain the whole name is compared, also its last "
       "character",
       {"set the resolve method CL_LONG without a default domain", "compare host names"},
       "names which differ only in their last character are different hosts",
       {}, {11, 12, 13, 14, 15}, test_long_no_domain},
      {"HCOMP-03", "compare long host names with a default domain (CS-3287)",
       "with long host names a short name gets the default domain, the whole name is compared",
       {"set the resolve method CL_LONG with the default domain example.com",
        "compare host names"},
       "names which differ only in their last character are different hosts, a short name is "
       "the host in the default domain, also in another case; a name is the default domain's host only with the dot",
       {}, {21, 22, 23, 24, 25, 26, 27, 28}, test_long_domain},
      {"HCOMP-04", "compare host names longer than the static buffers (CS-3287)",
       "names which do not fit into the static buffers of HostResolve::compare() are compared "
       "completely as well",
       {"set the resolve method CL_LONG without a default domain",
        "compare names of 612 characters"},
       "names which differ only in their last character are different hosts",
       {}, {31, 32}, test_long_names},
   });

   cl_com_cleanup_commlib();
   return ret;
}
