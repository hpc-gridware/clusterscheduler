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
 * cl_com_compare_hosts() tells host names apart which differ only in their last character, with
 * short host names (ignore_fqdn true) and with long host names (ignore_fqdn false), with and
 * without a default domain, and for names which do not fit into its static buffers.
 *
 * cl_com_compare_hosts() only compares names, no name service is involved.
 */

#include <cstdio>
#include <cstdlib>
#include <string>

#include "comm/cl_commlib.h"
#include "comm/cl_communication.h"

/** @brief Number of failed checks */
static int failures = 0;

/** @brief Record the result of a check
 * @param id    the number of the check
 * @param label what the check expects
 * @param ok    the result
 */
static void
check(int id, const char *label, bool ok) {
   printf("%s [T%02d] %s\n", ok ? "ok   " : "FAIL ", id, label);
   if (!ok) {
      failures++;
   }
}

#define CHECK(id, label, expr) check((id), (label), static_cast<bool>(expr))

/** @brief Tell whether the commlib considers two host names the same host
 * @param host1 the first host name
 * @param host2 the second host name
 * @return true if cl_com_compare_hosts() reports them as equal
 */
static bool
same_host(const char *host1, const char *host2) {
   return cl_com_compare_hosts(host1, host2) == CL_RETVAL_OK;
}

/**
 * @brief Short host names: the domain is ignored, the host part is compared completely
 * @return nothing; CHECK records the results
 */
static void
test_short() {
   printf("\n--- HCOMP: short host names ---\n");
   cl_com_set_resolve_method(CL_SHORT, nullptr);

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
   cl_com_set_resolve_method(CL_LONG, nullptr);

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
   cl_com_set_resolve_method(CL_LONG, const_cast<char *>("example.com"));

   CHECK(21, "HCOMP: node1 and node2 are different hosts", !same_host("node1", "node2"));
   CHECK(22, "HCOMP: node1.example.com and node1.example.cox are different hosts",
         !same_host("node1.example.com", "node1.example.cox"));
   CHECK(23, "HCOMP: node1 and node1.example.com are the same host",
         same_host("node1", "node1.example.com"));
   CHECK(24, "HCOMP: node1 and node1.other.org are different hosts",
         !same_host("node1", "node1.other.org"));
   CHECK(25, "HCOMP: node1.example.com and node2.example.com are different hosts",
         !same_host("node1.example.com", "node2.example.com"));

   cl_com_set_resolve_method(CL_SHORT, nullptr);
}

/**
 * @brief Names which do not fit into the static buffers of the compare are compared completely
 * @return nothing; CHECK records the results
 */
static void
test_long_names() {
   printf("\n--- HCOMP: names longer than the static buffers ---\n");
   cl_com_set_resolve_method(CL_LONG, nullptr);

   std::string base(600, 'a');
   std::string name1 = base + ".example.com";
   std::string name2 = base + ".example.cox";
   CHECK(31, "HCOMP: 612 character names differing in the last character are different hosts",
         !same_host(name1.c_str(), name2.c_str()));
   CHECK(32, "HCOMP: a 612 character name is the same host as itself",
         same_host(name1.c_str(), name1.c_str()));

   cl_com_set_resolve_method(CL_SHORT, nullptr);
}

/**
 * @brief Module-test entry point
 * @return 0 if all checks pass, 1 otherwise
 */
int main() {
   cl_com_setup_commlib(CL_NO_THREAD, CL_LOG_OFF, nullptr);

   test_short();
   test_long_no_domain();
   test_long_domain();
   test_long_names();

   cl_com_cleanup_commlib();

   if (failures > 0) {
      printf("\nFAIL - %d failure(s)\n", failures);
      return 1;
   }
   printf("\nall checks passed\n");
   return 0;
}
