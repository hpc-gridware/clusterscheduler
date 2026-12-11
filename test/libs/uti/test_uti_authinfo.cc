/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2023-2026 HPC-Gridware GmbH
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
 * @brief Unit tests for authinfo in `libs/uti`
 */

/*
 * Tests for component_parse_auth_info() (the pre-auth GDI auth_info parser).
 *
 * The headline scenario is CS-2346: the supplementary-group count is read from
 * the client-controlled auth_info and sized an allocation with only a ">0"
 * guard - a huge count forced a multi-TB sge_malloc (DoS) and wrapped on 32-bit.
 * The fix caps the count at the OS maximum (sge_sysconf(SGE_SYSCONF_NGROUPS_MAX))
 * before allocating. The remaining cases cover the parser's other branches
 * (field parsing, malformed/short/over-long inputs) for coverage.
 */

#include <csignal>
#include <cstdio>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>
#include <string>
#include <vector>

#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_Encoder.h"

#include <sge_log.h>

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `PASS`/`FAIL` with the test's id and label and counts the failure, so
 * a run reports every problem rather than stopping at the first.
 *
 * @param id the test number, printed as `[Tnn]`
 * @param label what the check is about, printed on failure
 * @param expr the condition that must hold
 */
#define CHECK(id, label, expr) \
   do { \
      if (!(expr)) { \
         printf("FAIL  [T%02d] %s\n", (id), (label)); \
         ++s_fail; \
      } else { \
         printf("ok    [T%02d] %s\n", (id), (label)); \
      } \
   } while (0)

/** @brief Join auth_info fields with the 0xff separator the protocol uses. */
static std::string join_authinfo(const std::vector<std::string> &fields) {
   std::string s;
   for (size_t i = 0; i < fields.size(); ++i) {
      if (i != 0) {
         s.push_back(static_cast<char>(0xff));
      }
      s += fields[i];
   }
   return s;
}

/** @brief Result of a parse() call; @p grp must be sge_free()d by the caller. */
struct parse_result_t {
   bool ret;                ///< the call succeeded
   uid_t uid;               ///< the uid it decoded
   gid_t gid;               ///< the primary gid it decoded
   std::string user;        ///< the user name it decoded
   std::string group;       ///< the primary group name it decoded
   int amount;              ///< how many supplementary groups it decoded
   ocs_grp_elem_t *grp;     ///< those groups; the caller frees them
};

/** @brief Encode @p fields the way the client does and run component_parse_auth_info(). */
static parse_result_t parse(const std::vector<std::string> &fields) {
   std::string enc;
   ocs::Encoder::encode(join_authinfo(fields), enc);
   std::vector<char> buf(enc.begin(), enc.end());
   buf.push_back('\0');

   std::string err;
   char user[MAX_STRING_SIZE] = {};
   char group[MAX_STRING_SIZE] = {};
   parse_result_t r{};
   r.amount = -1;
   r.grp = nullptr;
   r.ret = component_parse_auth_info(err, buf.data(), &r.uid, user, sizeof(user),
                                     &r.gid, group, sizeof(group), &r.amount, &r.grp);
   r.user = user;
   r.group = group;
   return r;
}

/**
 * @brief Point SGE_ROOT at a throwaway cell whose bootstrap disables security.
 *
 * component_parse_auth_info() asks Bootstrap which security modes are active,
 * and Bootstrap reads that from $SGE_ROOT/$SGE_CELL/common/bootstrap on first
 * use. Without this the test would depend on whatever cluster it happens to run
 * in: with no SGE_ROOT at all Bootstrap calls sge_exit(1) because it cannot
 * resolve the file, and inside a cluster configured for munge it would take the
 * munge branch, which needs a munge daemon and a real credential -- neither has
 * anything to do with the parser under test.
 *
 * @param security_mode value of the bootstrap's security_mode entry
 *
 * @return the created directory, to be removed by the caller
 */
static std::string setup_private_bootstrap(const char *security_mode = "none") {
   char tmpl[] = "/tmp/test_uti_authinfo_XXXXXX";
   const char *root = mkdtemp(tmpl);
   if (root == nullptr) {
      return {};
   }
   const std::string common = std::string(root) + "/default/common";
   if (sge_mkdir(common.c_str(), 0755, false, true) != 0) {
      return {};
   }
   FILE *fp = fopen((common + "/bootstrap").c_str(), "w");
   if (fp == nullptr) {
      return {};
   }
   // the nine entries Bootstrap requires, security deliberately off
   fprintf(fp, "admin_user        none\n");
   fprintf(fp, "default_domain    none\n");
   fprintf(fp, "ignore_fqdn       true\n");
   fprintf(fp, "spooling_method   classic\n");
   fprintf(fp, "spooling_lib      libspoolc\n");
   fprintf(fp, "spooling_params   %s/default/spool\n", root);
   fprintf(fp, "binary_path       %s/bin\n", root);
   fprintf(fp, "qmaster_spool_dir %s/default/spool/qmaster\n", root);
   fprintf(fp, "security_mode     %s\n", security_mode);
   fclose(fp);

   sge_setenv("SGE_ROOT", root);
   sge_setenv("SGE_CELL", "default");
   return root;
}

/**
 * @brief CS-2484: munge configured, but libmunge not loaded
 *
 * Runs in a child process because Bootstrap caches its settings on first use
 * and this case needs a bootstrap with security_mode munge. The child never
 * calls Munge::initialize(), so the munge function pointers stay null.
 * component_parse_auth_info() and component_get_auth_info() must report an
 * error instead of calling through them. The encode side runs under the
 * component mutex, and logging there deadlocked the thread (and the early
 * return never released the mutex), so an alarm turns a hang into a failure.
 *
 * @return true if the child exited normally and both calls reported the error
 */
static bool check_munge_not_loaded() {
#if defined(OCS_WITH_MUNGE)
   const pid_t pid = fork();
   if (pid < 0) {
      return false;
   }
   if (pid == 0) {
      const std::string root = setup_private_bootstrap("munge");
      if (root.empty()) {
         _exit(2);
      }
      component_set_daemonized(true);
      alarm(30);
      const parse_result_t r = parse({"1001", "2002", "testuser", "testgroup", "0"});
      char *encoded = component_get_auth_info();
      // a second call proves the first one released the component mutex
      char *encoded_again = component_get_auth_info();
      alarm(0);
      ocs_rmdir(root.c_str());
      const bool ok = !r.ret && encoded == nullptr && encoded_again == nullptr;
      sge_free(&encoded);
      sge_free(&encoded_again);
      _exit(ok ? 0 : 1);
   }
   int status = 0;
   if (waitpid(pid, &status, 0) != pid) {
      return false;
   }
   if (WIFSIGNALED(status)) {
      printf("      child terminated by signal %d\n", WTERMSIG(status));
   }
   return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#else
   printf("      skipped: built without OCS_WITH_MUNGE\n");
   return true;
#endif
}

/// set by failing_get_groups(), so the child can tell that the failing read was reached
static bool failing_get_groups_called = false;

/**
 * @brief A replacement for ocs_get_groups() that fails, as getgroups() can (CS-3498)
 *
 * @param[out] amount receives 0
 * @param[out] grp_array receives nullptr
 * @param[out] err_str receives the reason
 * @return always false
 */
static bool failing_get_groups(int *amount, ocs_grp_elem_t **grp_array, std::string &err_str) {
   failing_get_groups_called = true;
   *amount = 0;
   *grp_array = nullptr;
   err_str = "getgroups() failed.";
   return false;
}

/**
 * @brief CS-3498: a failing read of the supplementary groups does not deadlock the thread
 *
 * The groups are read under the component mutex. The error was logged there, and sge_log() locks the same
 * non-recursive mutex for the host name, so the thread hung for ever: a client on its first GDI request, a daemon
 * on its first internal one. Runs in a child process, as the groups are read once per process, and an alarm turns
 * a hang into a failure.
 *
 * @param through_auth_info true to read the groups through component_get_auth_info(), the path of every pack
 *                          buffer with sender information; false for component_get_supplementray_groups()
 * @return true if the child reached the failing read and came back from it
 */
static bool check_groups_error_does_not_deadlock(const bool through_auth_info) {
   const pid_t pid = fork();
   if (pid < 0) {
      return false;
   }
   if (pid == 0) {
      const std::string root = setup_private_bootstrap();
      if (root.empty()) {
         _exit(2);
      }
      component_set_daemonized(true);
      ocs_component_set_get_groups_func(failing_get_groups);
      alarm(30);
      if (through_auth_info) {
         char *encoded = component_get_auth_info();
         sge_free(&encoded);
      } else {
         int amount = -1;
         ocs_grp_elem_t *grp_array = nullptr;
         component_get_supplementray_groups(&amount, &grp_array);
      }
      // a second call proves the first one released the component mutex
      int amount = -1;
      ocs_grp_elem_t *grp_array = nullptr;
      component_get_supplementray_groups(&amount, &grp_array);
      alarm(0);
      ocs_rmdir(root.c_str());
      _exit(failing_get_groups_called && amount == 0 ? 0 : 1);
   }
   int status = 0;
   if (waitpid(pid, &status, 0) != pid) {
      return false;
   }
   if (WIFSIGNALED(status)) {
      printf("      child terminated by signal %d (%s)\n", WTERMSIG(status),
             WTERMSIG(status) == SIGALRM ? "deadlock, killed by the alarm" : "crash");
   }
   return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/**
 * @brief Run the checks of this module test
 * @return 0 if every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_authinfo");
   int id = 1;

   printf("\n--- AUTHINFO: munge configured but not loaded (CS-2484) ---\n");
   CHECK(id++, "parse and encode report an error instead of calling a null munge pointer",
         check_munge_not_loaded());

   printf("\n--- AUTHINFO: a failing read of the supplementary groups (CS-3498) ---\n");
   CHECK(id++, "component_get_supplementray_groups() returns when getgroups() fails",
         check_groups_error_does_not_deadlock(false));
   CHECK(id++, "component_get_auth_info() returns when getgroups() fails",
         check_groups_error_does_not_deadlock(true));

   // Must happen before anything asks Bootstrap anything -- it caches on first use.
   const std::string private_root = setup_private_bootstrap();
   if (private_root.empty()) {
      printf("FAIL  cannot create a private bootstrap below /tmp\n");
      return 1;
   }

   // suppress ERROR-level sge_log output from the parse helper
   component_set_daemonized(true);

   const uint32_t cap = sge_sysconf(SGE_SYSCONF_NGROUPS_MAX);
   printf("NGROUPS_MAX cap = %u\n", cap);

   printf("\n--- AUTHINFO: valid input ---\n");
   {
      // uid | gid | user | group | amount | gid1 | name1 | gid2 | name2
      parse_result_t r = parse({"1001", "2002", "testuser", "testgroup", "2", "100", "grpA", "200", "grpB"});
      CHECK(id++, "valid auth_info accepted", r.ret);
      CHECK(id++, "uid/gid parsed", r.uid == 1001 && r.gid == 2002);
      CHECK(id++, "user/group parsed", r.user == "testuser" && r.group == "testgroup");
      CHECK(id++, "amount == 2", r.amount == 2);
      CHECK(id++, "supplementary groups parsed",
            r.grp != nullptr &&
            r.grp[0].id == 100 && strcmp(r.grp[0].name, "grpA") == 0 &&
            r.grp[1].id == 200 && strcmp(r.grp[1].name, "grpB") == 0);
      sge_free(&r.grp);
   }
   {
      // amount == 0: valid request with no supplementary groups, no allocation
      parse_result_t r = parse({"0", "0", "root", "root", "0"});
      CHECK(id++, "amount 0 accepted, no group array", r.ret && r.amount == 0 && r.grp == nullptr);
      sge_free(&r.grp);
   }

   printf("\n--- AUTHINFO: group count above NGROUPS_MAX cap (CS-2346) ---\n");
   {
      // amount = cap+1 WITH that many matching gid/name tokens, so the request is
      // well-formed: WITHOUT the cap it would be accepted (forcing the oversized
      // allocation); WITH the cap it is rejected before allocating. (red->green:
      // pre-fix ret == true, post-fix ret == false.)
      const uint64_t over = static_cast<uint64_t>(cap) + 1;
      std::vector<std::string> fields = {"0", "0", "testuser", "testgroup", std::to_string(over)};
      fields.reserve(5 + over * 2);
      for (uint64_t i = 0; i < over; ++i) {
         fields.emplace_back("1");   // supplementary gid
         fields.emplace_back("g");   // supplementary group name
      }
      parse_result_t r = parse(fields);
      CHECK(id++, "over-cap count rejected (would be accepted without the cap)", !r.ret);
      CHECK(id++, "no group array retained for rejected count", r.grp == nullptr);
      sge_free(&r.grp);
   }

   printf("\n--- AUTHINFO: malformed / inconsistent input rejected ---\n");
   {
      parse_result_t r = parse({"notauid", "0", "u", "g", "0"});
      CHECK(id++, "non-numeric uid rejected", !r.ret);
      sge_free(&r.grp);
   }
   {
      parse_result_t r = parse({"0", "notagid", "u", "g", "0"});
      CHECK(id++, "non-numeric gid rejected", !r.ret);
      sge_free(&r.grp);
   }
   {
      // too few tokens (no count field) -> "old client" rejection
      parse_result_t r = parse({"0", "0", "u"});
      CHECK(id++, "too few tokens rejected", !r.ret);
      sge_free(&r.grp);
   }
   {
      // declared count (3) does not match the supplied group tokens (2 pairs)
      parse_result_t r = parse({"0", "0", "u", "g", "3", "10", "a", "20", "b"});
      CHECK(id++, "count larger than supplied groups rejected", !r.ret);
      sge_free(&r.grp);
   }
   {
      // more group tokens than the declared count (1) -> "too many IDs"
      parse_result_t r = parse({"0", "0", "u", "g", "1", "10", "a", "20", "b"});
      CHECK(id++, "more groups than declared count rejected", !r.ret);
      sge_free(&r.grp);
   }
   {
      // non-numeric supplementary gid in the group list
      parse_result_t r = parse({"0", "0", "u", "g", "1", "notagid", "a"});
      CHECK(id++, "non-numeric supplementary gid rejected", !r.ret);
      sge_free(&r.grp);
   }

   printf("\n--- AUTHINFO: trailing text and overflow in the numbers (CS-3423) ---\n");
   {
      parse_result_t r = parse({"1001x", "0", "u", "g", "0"});
      CHECK(id++, "uid with trailing text rejected", !r.ret);
      sge_free(&r.grp);
   }
   {
      parse_result_t r = parse({"0", "2002 7", "u", "g", "0"});
      CHECK(id++, "gid with trailing text rejected", !r.ret);
      sge_free(&r.grp);
   }
   {
      parse_result_t r = parse({"4294967296", "0", "u", "g", "0"});
      CHECK(id++, "uid out of range rejected", !r.ret);
      sge_free(&r.grp);
   }
   {
      parse_result_t r = parse({"0", "0", "u", "g", "1abc", "10", "a"});
      CHECK(id++, "group count with trailing text rejected", !r.ret && r.grp == nullptr);
      sge_free(&r.grp);
   }
   {
      parse_result_t r = parse({"0", "0", "u", "g", "99999999999", "10", "a"});
      CHECK(id++, "group count out of range rejected", !r.ret && r.grp == nullptr);
      sge_free(&r.grp);
   }
   {
      parse_result_t r = parse({"0", "0", "u", "g", "1", "10;", "a"});
      CHECK(id++, "supplementary gid with trailing text rejected", !r.ret);
      sge_free(&r.grp);
   }

   ocs_rmdir(private_root.c_str());

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
