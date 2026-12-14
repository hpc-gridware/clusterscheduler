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
 * @brief Module test for the expansion of a job path in the execution daemon (CS-3542)
 *
 * expand_path() expands the working directory and the -o/-e/-i paths of a job. A leading `~` was handled by
 * copying the user name with `strncpy(tmp, s + 1, t - s + 1)` into a stack buffer of 255 bytes, where `t` is
 * the first `/`. For `~` or `~user` without a `/` the pointer `t` was nullptr and the length huge, so the copy
 * ran far beyond the buffer and sge_execd crashed; a user name of 254 characters or more overflowed it, too.
 * The copy also took the `/` and one more character, so neither `~/` nor `~user/` was ever expanded: the
 * prefix was dropped and `~/x` became `/x`.
 *
 * The tests expand paths with `~`, `~/`, `~user`, `~user/`, a user name of 300 characters, an unknown user,
 * pseudo variables and paths without a tilde. The error logged for an unknown or too long user carries the name
 * only shortened to 32 characters and with control characters replaced, ocs_log_safe_name() is checked for
 * that directly; the log itself is not captured. The expected home directories come from the password database
 * of the host the test runs on: the job owner is the user running the test, the other user is root.
 */

#include <pwd.h>
#include <unistd.h>

#include <cstdio>
#include <string>
#include <vector>

#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"

#include "get_path.h"

// ---------------------------------------------------------------------------
// Test infrastructure
// ---------------------------------------------------------------------------

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `ok`/`FAIL` with the test's id and label and counts the failure, so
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

/** @brief A user name that no host of the lab has */
static constexpr const char *UNKNOWN_USER = "cs3542_no_such_user";

/** @brief The job id the tests pass to expand_path() */
static constexpr uint32_t JOB_ID = 17;

/** @brief The array task id the tests pass to expand_path() */
static constexpr uint32_t TASK_ID = 3;

/**
 * @brief Look up the home directory of a user in the password database
 * @param user the user name
 * @return the home directory, or the empty string if the user is unknown
 */
static std::string
home_of(const char *user) {
   struct passwd pw_struct;
   std::vector<char> buffer(get_pw_buffer_size());
   const struct passwd *pw = sge_getpwnam_r(user, &pw_struct, buffer.data(), buffer.size());
   return pw != nullptr && pw->pw_dir != nullptr ? pw->pw_dir : "";
}

/**
 * @brief Expand a path for a job of a user
 * @param in_path the path as the user gave it, or nullptr
 * @param owner the job owner
 * @param[out] ok receives what expand_path() returned
 * @return the expanded path
 */
static std::string
expand(const char *in_path, const char *owner, bool &ok) {
   std::string out = "left over from before";
   ok = expand_path(out, in_path, JOB_ID, TASK_ID, "myjob", owner, "myhost");
   return out;
}

/**
 * @brief Check that a path expands successfully to the expected result
 * @param id the test number
 * @param label what the check is about
 * @param in_path the path as the user gave it
 * @param owner the job owner
 * @param expected the expected expansion
 */
static void
check_expand(const int id, const char *label, const char *in_path, const char *owner, const std::string &expected) {
   bool ok = false;
   const std::string got = expand(in_path, owner, ok);
   if (!ok || got != expected) {
      printf("      [T%02d] in \"%s\": got \"%s\" (%s), expected \"%s\"\n", id, in_path, got.c_str(),
             ok ? "true" : "false", expected.c_str());
   }
   CHECK(id, label, ok && got == expected);
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

/**
 * @brief Run the tests
 *
 * The paths with a `/` after the user name come first: on the code before CS-3542 they report the wrong
 * expansion, the paths without a `/` after them crash it.
 *
 * @return 0 when every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   setvbuf(stdout, nullptr, _IONBF, 0);

   struct passwd me_struct;
   std::vector<char> me_buffer(get_pw_buffer_size());
   const struct passwd *me = ocs_getpwuid_r(getuid(), &me_struct, me_buffer, 1);
   if (me == nullptr || me->pw_name == nullptr) {
      printf("FAIL  the user running the test is not in the password database\n");
      return 1;
   }
   const std::string owner = me->pw_name;
   const std::string home = home_of(owner.c_str());
   const std::string root_home = home_of("root");
   if (home.empty() || root_home.empty()) {
      printf("FAIL  no home directory for %s or root\n", owner.c_str());
      return 1;
   }
   const char *o = owner.c_str();
   const std::string long_name(300, 'a');

   // a "/" after the user name
   check_expand(1, "~/ is the home directory of the job owner", "~/", o, home + "/");
   check_expand(2, "~/x is below the home directory of the job owner", "~/x", o, home + "/x");
   check_expand(3, "~root/x is below the home directory of root", "~root/x", o, root_home + "/x");
   check_expand(4, "~root/ is the home directory of root", "~root/", o, root_home + "/");
   check_expand(5, "an unknown user leaves the path as it is", "~cs3542_no_such_user/x", o,
                "~cs3542_no_such_user/x");
   check_expand(6, "a user name of 300 characters leaves the path as it is", ("~" + long_name + "/x").c_str(), o,
                "~" + long_name + "/x");
   check_expand(7, "pseudo variables after ~/ are expanded", "~/$JOB_ID.$TASK_ID", o, home + "/17.3");

   // no "/" after the user name
   check_expand(8, "~ is the home directory of the job owner", "~", o, home);
   check_expand(9, "~root is the home directory of root", "~root", o, root_home);
   check_expand(10, "an unknown user without / leaves the path as it is", "~cs3542_no_such_user", o,
                "~cs3542_no_such_user");
   check_expand(11, "a user name of 300 characters without / leaves the path as it is",
                ("~" + long_name).c_str(), o, "~" + long_name);

   // no tilde at the start
   check_expand(12, "an absolute path stays as it is", "/tmp/x", o, "/tmp/x");
   check_expand(13, "a ~ inside a path stays as it is", "rel/~root/x", o, "rel/~root/x");
   check_expand(14, "$HOME is the home directory of the job owner", "$HOME/x", o, home + "/x");
   check_expand(15, "$USER, $JOB_NAME and $HOSTNAME", "/a/$USER/$JOB_NAME/$HOSTNAME", o,
                "/a/" + owner + "/myjob/myhost");

   // the home directory of the job owner is needed but unknown
   {
      bool ok = true;
      expand("~/x", UNKNOWN_USER, ok);
      CHECK(16, "~/x fails if the job owner has no home directory", !ok);
      ok = true;
      expand("~", UNKNOWN_USER, ok);
      CHECK(17, "~ fails if the job owner has no home directory", !ok);
   }

   // no path at all
   {
      bool ok = false;
      const std::string got = expand(nullptr, o, ok);
      CHECK(18, "no path gives the empty string", ok && got.empty());
   }

   // a name with control characters is left as it is in the path
   check_expand(19, "a user name with a newline leaves the path as it is", "~a\nb/x", o, "~a\nb/x");

   // the user name as it is logged for an unknown or too long user
   CHECK(20, "a short name is logged as it is", ocs_log_safe_name("cs3542") == "cs3542");
   CHECK(21, "a newline in the name is logged as ?", ocs_log_safe_name("a\nb") == "a?b");
   CHECK(22, "CR, TAB, ESC and DEL are logged as ?",
         ocs_log_safe_name("\r\t\x1b[31m\x7f") == "???[31m?");
   CHECK(23, "a name of 32 characters is logged whole", ocs_log_safe_name(std::string(32, 'b')) ==
         std::string(32, 'b'));
   CHECK(24, "a name of 300 characters is cut to 32 and marked", ocs_log_safe_name(long_name) ==
         std::string(32, 'a') + "...");
   CHECK(25, "a cut name with a newline in the first 32 characters",
         ocs_log_safe_name("x\n" + long_name) == "x?" + std::string(30, 'a') + "...");

   CHECK(26, "a name is cut at a given length", ocs_log_safe_name("abcdef", 3) == "abc...");

   printf("\n%s: %d failure(s)\n", s_fail == 0 ? "PASSED" : "FAILED", s_fail);
   return s_fail == 0 ? 0 : 1;
}
