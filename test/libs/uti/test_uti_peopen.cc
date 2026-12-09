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

/*
 * Regression test for CS-2333:
 *   sge_peopen()/sge_peopen_r() drop the UID of a target user but never call
 *   setgid(), so the spawned command keeps the parent's primary GID (gid 0
 *   when the parent is root). This is reachable in qmaster via the server JSV
 *   fork (sge_jsv.cc passes a non-NULL user to sge_peopen_r()).
 *
 * The privileged user-switch path only runs when the test process is root.
 * When not root, or when no suitable non-root target user exists, the test
 * reports a skip and passes (so it is harmless under CTest in an unprivileged
 * build). Run as root (e.g. from the installed testsuite) it spawns "id" as
 * the target user and verifies both the uid and the *primary* gid: before the
 * fix the gid check fails with gid 0, after the fix it passes.
 *
 * Regression tests for CS-2356 and CS-3286 need no privileges and always run: a shell
 * path longer than the fixed argv[0] buffer, and the fork children of CS-3286: a shell
 * that cannot be exec'ed or a user that does not exist makes the call return -1, in the
 * calling process only. They replace the CS-2360 and CS-3130 checks of the child's error
 * messages, which the parent now logs itself.
 *
 * CS-3343: a command started from a thread that blocks all signals gets no blocked or ignored signal.
 *
 * CS-3417: sge_peclose() with a timeout reaps a child that exits at once without the former
 * 1 s pause, and still kills a child that outlives the timeout.
 *
 * CS-3433: with a user and an environment, the child of sge_peopen_r() set HOME, SHELL, USER and LOGNAME
 * from a passwd entry whose buffer was freed before fork(). Found by AddressSanitizer or valgrind.
 */

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <csignal>
#include <pwd.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/types.h>

#include "uti/sge_component.h"
#include "uti/sge_stdio.h"
#include "uti/sge_rmon_macros.h"
#include "uti/msg_utilib.h"

#include <sge_log.h>

#include "ocs_module_test.h"

/** @brief Select a usable non-root target user to switch to.
 *
 * An explicit user (argv[1] or TEST_PEOPEN_USER) takes precedence; otherwise
 * the passwd database is scanned for the first entry with a non-root uid and
 * a non-root primary gid.
 *
 * @param explicit_user  requested user name, or nullptr/empty to auto-scan
 * @param name_buf       buffer receiving the resolved user name
 * @param name_len       size of name_buf in bytes
 * @param uid            out: resolved user's uid
 * @param gid            out: resolved user's primary gid
 * @return true if a suitable user was found, false otherwise
 */
static bool
find_target_user(const char *explicit_user, char *name_buf, size_t name_len,
                 uid_t *uid, gid_t *gid) {
   if (explicit_user != nullptr && explicit_user[0] != '\0') {
      struct passwd *pw = getpwnam(explicit_user);
      if (pw == nullptr) {
         printf("requested user '%s' not found\n", explicit_user);
         return false;
      }
      if (pw->pw_uid == 0 || pw->pw_gid == 0) {
         printf("requested user '%s' must have non-root uid and primary gid\n", explicit_user);
         return false;
      }
      snprintf(name_buf, name_len, "%s", pw->pw_name);
      *uid = pw->pw_uid;
      *gid = pw->pw_gid;
      return true;
   }

   setpwent();
   struct passwd *pw;
   bool found = false;
   while ((pw = getpwent()) != nullptr) {
      if (pw->pw_uid != 0 && pw->pw_gid != 0) {
         snprintf(name_buf, name_len, "%s", pw->pw_name);
         *uid = pw->pw_uid;
         *gid = pw->pw_gid;
         found = true;
         break;
      }
   }
   endpwent();
   return found;
}

/** @brief Run "id <id_arg>" as @p user through the given peopen variant.
 *
 * @param use_r   true to use sge_peopen_r(), false to use sge_peopen()
 * @param user    target user the command should run as
 * @param id_arg  argument passed to id(1), e.g. "-u" or "-g"
 * @param result  out: numeric value printed by the command
 * @return true on successful spawn and read, false otherwise
 */
static bool
run_id(bool use_r, const char *user, const char *id_arg, long *result) {
   char command[32];
   snprintf(command, sizeof(command), "id %s", id_arg);

   FILE *fp_in = nullptr;
   FILE *fp_out = nullptr;
   FILE *fp_err = nullptr;

   pid_t pid;
   if (use_r) {
      pid = sge_peopen_r("/bin/sh", 0, command, user, nullptr,
                         &fp_in, &fp_out, &fp_err, false);
   } else {
      pid = sge_peopen("/bin/sh", 0, command, user, nullptr,
                       &fp_in, &fp_out, &fp_err, false);
   }
   if (pid <= 0) {
      return false;
   }

   bool ok = false;
   char line[64];
   if (fp_out != nullptr && fgets(line, sizeof(line), fp_out) != nullptr) {
      *result = strtol(line, nullptr, 10);
      ok = true;
   }
   sge_peclose(pid, fp_in, fp_out, fp_err, nullptr);
   return ok;
}

/** @brief Verify one peopen variant drops to the target user's uid and gid.
 *
 * Spawns id(1) as @p user and checks the child runs with both the target uid
 * and the target primary gid. The gid check is the CS-2333 regression:
 * without setgid() the child keeps the parent's gid (0 when run as root).
 *
 * @param id        in/out: running check counter, incremented per assertion
 * @param use_r     true to exercise sge_peopen_r(), false for sge_peopen()
 * @param user      target user to switch to
 * @param want_uid  expected uid of the spawned child
 * @param want_gid  expected primary gid of the spawned child
 * @return nothing; CHECK records the results
 */
static void
check_variant(int *id, bool use_r, const char *user, uid_t want_uid, gid_t want_gid) {
   const char *tag = use_r ? "PEOPEN_R" : "PEOPEN";
   char label[128];

   long got_uid = -1;
   bool ran_uid = run_id(use_r, user, "-u", &got_uid);
   snprintf(label, sizeof(label), "%s: spawn 'id -u' -> ok", tag);
   CHECK(*id, label, ran_uid); (*id)++;
   snprintf(label, sizeof(label), "%s: child uid -> got %ld, expected %ld",
            tag, got_uid, (long) want_uid);
   CHECK(*id, label, ran_uid && got_uid == (long) want_uid); (*id)++;

   long got_gid = -1;
   bool ran_gid = run_id(use_r, user, "-g", &got_gid);
   snprintf(label, sizeof(label), "%s: spawn 'id -g' -> ok", tag);
   CHECK(*id, label, ran_gid); (*id)++;
   snprintf(label, sizeof(label),
            "%s: child primary gid -> got %ld, expected %ld (gid 0 == CS-2333)",
            tag, got_gid, (long) want_gid);
   CHECK(*id, label, ran_gid && got_gid == (long) want_gid); (*id)++;
}

/** @brief The target user of the user-switch checks, resolved once. */
struct Target {
   bool resolved = false;
   bool usable = false;
   std::string reason;
   char user[256] = "";
   uid_t uid = 0;
   gid_t gid = 0;
};

/** @brief Resolve the target user, or say why the user-switch path cannot run.
 *
 * Requires root. The user comes from the first test argument, else
 * TEST_PEOPEN_USER, else an auto-scan.
 *
 * @return the target; usable is false when the scenarios cannot run here
 */
static const Target &
target() {
   static Target t;
   if (t.resolved) {
      return t;
   }
   t.resolved = true;
   if (geteuid() != 0) {
      t.reason = "must run as root to exercise the user-switch path (CS-2333)";
      return t;
   }
   const auto &args = ocs::module_test::args();
   const char *requested_user = !args.empty() ? args[0].c_str() : getenv("TEST_PEOPEN_USER");
   if (!find_target_user(requested_user, t.user, sizeof(t.user), &t.uid, &t.gid)) {
      t.reason = "no non-root user with non-root primary group found (set TEST_PEOPEN_USER)";
      return t;
   }
   printf("target user=%s uid=%ld gid=%ld\n", t.user, (long) t.uid, (long) t.gid);
   t.usable = true;
   return t;
}

/** @brief Run the checks of one peopen variant as a scenario, or skip it.
 * @param use_r    true for sge_peopen_r(), false for sge_peopen()
 * @param first_id the id of the scenario's first check
 * @return nothing; CHECK records the results
 */
static void
test_variant(bool use_r, int first_id) {
   printf(use_r ? "\n--- PEOPEN_R: qmaster server-JSV fork path ---\n"
                : "\n--- PEOPEN: generic user-switch path ---\n");
   const Target &t = target();
   if (!t.usable) {
      ocs::module_test::unsupported(t.reason);
      return;
   }
   int id = first_id;
   check_variant(&id, use_r, t.user, t.uid, t.gid);
}

/** @brief Spawn @p command under @p shell and read the first line of stdout and stderr.
 *
 * @param use_r    true for sge_peopen_r(), false for sge_peopen()
 * @param shell    shell to exec
 * @param command  command passed as `-c command`
 * @param out      out: first line of the child's stdout, without the newline
 * @param err      out: first line of the child's stderr, without the newline
 * @param user     user to run the command as, nullptr to stay the current one
 * @return true if the child could be spawned, false otherwise
 */
static bool
spawn_and_read(bool use_r, const char *shell, const char *command, std::string &out,
               std::string &err, const char *user = nullptr) {
   FILE *fp_in = nullptr;
   FILE *fp_out = nullptr;
   FILE *fp_err = nullptr;

   pid_t pid;
   if (use_r) {
      pid = sge_peopen_r(shell, 0, command, user, nullptr, &fp_in, &fp_out, &fp_err, false);
   } else {
      pid = sge_peopen(shell, 0, command, user, nullptr, &fp_in, &fp_out, &fp_err, false);
   }
   if (pid <= 0) {
      return false;
   }

   auto read_line = [](FILE *fp, std::string &line) {
      char buf[1024];
      line.clear();
      if (fp != nullptr && fgets(buf, sizeof(buf), fp) != nullptr) {
         line = buf;
         while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
            line.pop_back();
         }
      }
   };
   read_line(fp_out, out);
   read_line(fp_err, err);
   sge_peclose(pid, fp_in, fp_out, fp_err, nullptr);
   return true;
}

/** @brief CS-2356: a shell path longer than arg0[256] must not overflow the stack.
 *
 * The shell is /bin/sh spelled with 300 leading slashes, a valid path that is
 * longer than the fixed argv[0] buffer. Before the fix it was strcat'ed into
 * that buffer in the child; now argv[0] is truncated and the command runs.
 *
 * @param id     the id of the first check
 * @param use_r  true for sge_peopen_r(), false for sge_peopen()
 * @return nothing; CHECK records the results
 */
static void
test_long_shell_path(int id, bool use_r) {
   const char *tag = use_r ? "PEOPEN_R" : "PEOPEN";
   char label[128];
   const std::string shell = std::string(300, '/') + "bin/sh";
   std::string out;
   std::string err;

   const bool spawned = spawn_and_read(use_r, shell.c_str(), "echo cs2356", out, err);
   snprintf(label, sizeof(label), "%s: spawn with a %zu byte shell path -> ok", tag, shell.size());
   CHECK(id, label, spawned);
   snprintf(label, sizeof(label), "%s: child ran the command -> got \"%s\"", tag, out.c_str());
   CHECK(id + 1, label, spawned && out == "cs2356");
}

/** @brief Spawn through one peopen variant and check that it failed in the calling process only.
 *
 * Before CS-3286 a failed exec() made the child fall through into the parent's code path, so the
 * call returned a second time, in the child. The returning process compares its pid with the one
 * taken before the call; a child that returns from the call reports the failure and leaves at once.
 *
 * @param id     the id of the first check
 * @param use_r  true for sge_peopen_r(), false for sge_peopen()
 * @param shell  shell to exec
 * @param user   user to run the command as, nullptr to stay the current one
 * @param what   description of the failure for the labels
 * @return nothing; CHECK records the results
 */
static void
check_spawn_fails(const int id, const bool use_r, const char *shell, const char *user, const char *what) {
   const char *tag = use_r ? "PEOPEN_R" : "PEOPEN";
   char label[256];
   FILE *fp_in = nullptr;
   FILE *fp_out = nullptr;
   FILE *fp_err = nullptr;

   const pid_t me = getpid();
   const pid_t pid = use_r ? sge_peopen_r(shell, 0, "true", user, nullptr, &fp_in, &fp_out, &fp_err, false)
                           : sge_peopen(shell, 0, "true", user, nullptr, &fp_in, &fp_out, &fp_err, false);
   const pid_t returned_in = getpid();
   snprintf(label, sizeof(label), "%s: %s -> the call returns in the calling process only (pid %ld, got %ld)",
            tag, what, static_cast<long>(me), static_cast<long>(returned_in));
   CHECK(id, label, returned_in == me);
   if (returned_in != me) {
      fflush(stdout);
      _exit(1);
   }
   snprintf(label, sizeof(label), "%s: %s -> returns %ld, expected -1", tag, what, static_cast<long>(pid));
   CHECK(id + 1, label, pid == -1);
   if (pid > 0) {
      sge_peclose(pid, fp_in, fp_out, fp_err, nullptr);
   }
}

/** @brief CS-3286: sge_peopen() returns -1 when the shell cannot be exec'ed.
 *
 * The exec failure reaches the parent through the status pipe; the parent reaps the child and
 * returns -1 instead of a pid. (Before CS-3286 the child wrote a message to its stderr, whose
 * length CS-2360 had fixed, and the parent returned the pid.)
 *
 * @param id  the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_exec_failure(const int id) {
   check_spawn_fails(id, false, "/nonexistent/cs3286/sh", nullptr, "shell that does not exist");
}

/** @brief CS-3286: sge_peopen() looks the user up before fork() and returns -1 for an unknown user.
 *
 * Before CS-3286 the lookup ran in the child, which wrote the error to its stderr (CS-3130) and
 * exited with 1, while the parent returned the pid.
 *
 * @param id  the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_unknown_user(const int id) {
   check_spawn_fails(id, false, "/bin/sh", "cs3130_no_such_user", "user that does not exist");
}

/** @brief CS-3286: sge_peopen_r() returns -1 when the shell cannot be exec'ed, in the parent only.
 *
 * Before the fix the child fell through after the failed execlp() and returned 0 from the call,
 * which jsv_start() took for the pid of the JSV.
 *
 * @param id  the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_exec_failure_r(const int id) {
   check_spawn_fails(id, true, "/nonexistent/cs3286/sh", nullptr, "shell that does not exist");
}

/** @brief CS-3286: sge_peopen_r() returns -1 for a user that does not exist, without a child.
 *
 * The user is looked up before fork(), so no child is started.
 *
 * @param id  the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_unknown_user_r(const int id) {
   check_spawn_fails(id, true, "/bin/sh", "cs3286_no_such_user", "user that does not exist");
}

/** @brief CS-3286: a command started by sge_peopen_r() runs, and sge_peclose() gives its exit code.
 *
 * @param id  the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_exit_code_r(const int id) {
   char label[128];
   FILE *fp_in = nullptr;
   FILE *fp_out = nullptr;
   FILE *fp_err = nullptr;

   const pid_t pid = sge_peopen_r("/bin/sh", 0, "exit 3", nullptr, nullptr, &fp_in, &fp_out, &fp_err, false);
   snprintf(label, sizeof(label), "PEOPEN_R: spawn '/bin/sh -c \"exit 3\"' -> returns %ld, expected a pid",
            static_cast<long>(pid));
   CHECK(id, label, pid > 0);
   int exit_code = -2;
   if (pid > 0) {
      exit_code = sge_peclose(pid, fp_in, fp_out, fp_err, nullptr);
   }
   snprintf(label, sizeof(label), "PEOPEN_R: sge_peclose() exit code -> got %d, expected 3", exit_code);
   CHECK(id + 1, label, exit_code == 3);
}

/** @brief Read the signal state of a command started by one peopen variant from a thread that
 *         blocks all signals, in a process that ignores SIGUSR1
 *
 * @param use_r    true to use sge_peopen_r(), false for sge_peopen()
 * @param state    out: the SigBlk and SigIgn lines of the command's /proc/self/status
 * @return true if the command ran and its output was read
 */
static bool
ocs_test_child_signal_state(const bool use_r, std::string &state) {
   bool ok = false;
   std::thread spawner([use_r, &state, &ok]() {
      sigset_t all_signals;
      sigfillset(&all_signals);
      pthread_sigmask(SIG_SETMASK, &all_signals, nullptr);
      const char *command = "grep -E '^Sig(Blk|Ign):' /proc/self/status";
      FILE *fp_in = nullptr;
      FILE *fp_out = nullptr;
      FILE *fp_err = nullptr;
      const pid_t pid = use_r ? sge_peopen_r("/bin/sh", 0, command, nullptr, nullptr, &fp_in, &fp_out, &fp_err, true)
                              : sge_peopen("/bin/sh", 0, command, nullptr, nullptr, &fp_in, &fp_out, &fp_err, true);
      if (pid <= 0) {
         return;
      }
      char line[128];
      while (fp_out != nullptr && fgets(line, sizeof(line), fp_out) != nullptr) {
         state += line;
      }
      ok = sge_peclose(pid, fp_in, fp_out, fp_err, nullptr) == 0;
   });
   spawner.join();
   return ok;
}

/** @brief CS-3343: a command started by sge_peopen() or sge_peopen_r() gets no blocked or ignored signal
 *
 * qmaster threads block all signals and qmaster ignores signals; a child inherits the mask of the
 * forking thread and keeps ignored signals across exec(). SIGUSR1 is ignored here instead of SIGCHLD,
 * which sge_peclose() needs to reap the child.
 *
 * @param id  the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_child_signal_state(const int id) {
   if (access("/proc/self/status", R_OK) != 0) {
      ocs::module_test::unsupported("no /proc/<pid>/status on this host");
      return;
   }
   struct sigaction ignore_action {};
   struct sigaction old_action {};
   ignore_action.sa_handler = SIG_IGN;
   sigemptyset(&ignore_action.sa_mask);
   sigaction(SIGUSR1, &ignore_action, &old_action);

   for (const bool use_r : {false, true}) {
      const char *tag = use_r ? "PEOPEN_R" : "PEOPEN";
      std::string state;
      const bool ran = ocs_test_child_signal_state(use_r, state);
      printf("   %s child signal state:\n%s", tag, state.c_str());
      const int check_id = id + (use_r ? 2 : 0);
      char label[128];
      snprintf(label, sizeof(label), "%s: the command starts with no signal blocked", tag);
      CHECK(check_id, label, ran && state.find("SigBlk:\t0000000000000000") != std::string::npos);
      snprintf(label, sizeof(label), "%s: the command starts with no signal ignored", tag);
      CHECK(check_id + 1, label, ran && state.find("SigIgn:\t0000000000000000") != std::string::npos);
   }
   sigaction(SIGUSR1, &old_action, nullptr);
}

/** @brief Spawn @p command, close it with a timeout and measure how long sge_peclose() takes.
 *
 * @param command      command passed to /bin/sh -c
 * @param timeout_sec  timeout handed to sge_peclose(), in seconds
 * @param exit_code    out: return value of sge_peclose()
 * @param elapsed_ms   out: duration of the sge_peclose() call in milliseconds
 * @return true if the child could be spawned, false otherwise
 */
static bool
peclose_timed(const char *command, const time_t timeout_sec, int &exit_code, long &elapsed_ms) {
   FILE *fp_in = nullptr;
   FILE *fp_out = nullptr;
   FILE *fp_err = nullptr;

   const pid_t pid = sge_peopen("/bin/sh", 0, command, nullptr, nullptr, &fp_in, &fp_out, &fp_err, false);
   if (pid <= 0) {
      return false;
   }
   struct timeval timeout{};
   timeout.tv_sec = timeout_sec;
   const auto start = std::chrono::steady_clock::now();
   exit_code = sge_peclose(pid, fp_in, fp_out, fp_err, &timeout);
   elapsed_ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() - start).count());
   return true;
}

/** @brief CS-3417: sge_peclose() reaps a child that exits on end of input without waiting a second.
 *
 * The child waits for its stdin to close, like a JSV after QUIT, so it is still alive when
 * sge_peclose() looks for the first time. The former implementation slept a full second then.
 *
 * @param id  the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_peclose_fast_exit(const int id) {
   char label[128];
   int exit_code = -2;
   long elapsed_ms = -1;

   const bool spawned = peclose_timed("read line; exit 3", 5, exit_code, elapsed_ms);
   CHECK(id, "PEOPEN: spawn a child that exits at the end of its input -> ok", spawned);
   snprintf(label, sizeof(label), "PEOPEN: sge_peclose() exit code -> got %d, expected 3", exit_code);
   CHECK(id + 1, label, spawned && exit_code == 3);
   snprintf(label, sizeof(label), "PEOPEN: sge_peclose() took %ld ms, expected less than 800 ms", elapsed_ms);
   CHECK(id + 2, label, spawned && elapsed_ms >= 0 && elapsed_ms < 800);
}

/** @brief CS-3417: sge_peclose() still kills a child that does not exit when the timeout has passed.
 *
 * @param id  the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_peclose_timeout_kill(const int id) {
   char label[128];
   int exit_code = -2;
   long elapsed_ms = -1;

   const bool spawned = peclose_timed("exec sleep 30", 1, exit_code, elapsed_ms);
   CHECK(id, "PEOPEN: spawn a child that does not exit -> ok", spawned);
   snprintf(label, sizeof(label), "PEOPEN: sge_peclose() exit code -> got %d, expected -1 (killed)",
            exit_code);
   CHECK(id + 1, label, spawned && exit_code == -1);
   snprintf(label, sizeof(label), "PEOPEN: sge_peclose() took %ld ms, expected 1000 to 5000 ms", elapsed_ms);
   CHECK(id + 2, label, spawned && elapsed_ms >= 1000 && elapsed_ms < 5000);
}

/** @brief CS-3433: sge_peopen_r() with a user and an environment gives the child the user's HOME, SHELL,
 *         USER and LOGNAME.
 *
 * The user is the effective user of the test, so no privileges are needed and no switch is made. The values
 * reached the child from a freed passwd buffer before the fix; the check compares them, the proof of the
 * use-after-free is a run under AddressSanitizer or valgrind.
 *
 * @param id  the id of the first check
 * @return nothing; CHECK records the results
 */
static void
test_user_env_r(const int id) {
   char label[512];
   const struct passwd *self = getpwuid(geteuid());
   std::string expected;
   std::string name;
   if (self != nullptr) {
      name = self->pw_name;
      expected = std::string(self->pw_dir) + ":" + self->pw_shell + ":" + self->pw_name + ":" + self->pw_name + "\n";
   }
   char env_entry[] = "CS3433_MARK=1";
   char *env[] = {env_entry, nullptr};
   FILE *fp_in = nullptr;
   FILE *fp_out = nullptr;
   FILE *fp_err = nullptr;
   const pid_t pid = sge_peopen_r("/bin/sh", 0, "echo \"$HOME:$SHELL:$USER:$LOGNAME\"", name.c_str(), env,
                                  &fp_in, &fp_out, &fp_err, false);
   snprintf(label, sizeof(label), "PEOPEN_R: spawn with user %s and an environment -> returns %ld, expected a pid",
            name.c_str(), static_cast<long>(pid));
   CHECK(id, label, self != nullptr && pid > 0);
   std::string output;
   int exit_code = -2;
   if (pid > 0) {
      char line[1024];
      while (fp_out != nullptr && fgets(line, sizeof(line), fp_out) != nullptr) {
         output += line;
      }
      exit_code = sge_peclose(pid, fp_in, fp_out, fp_err, nullptr);
   }
   snprintf(label, sizeof(label),
            "PEOPEN_R: HOME:SHELL:USER:LOGNAME of the child -> got \"%.100s\", expected \"%.100s\"",
            output.c_str(), expected.c_str());
   CHECK(id + 1, label, !expected.empty() && output == expected);
   snprintf(label, sizeof(label), "PEOPEN_R: sge_peclose() exit code -> got %d, expected 0", exit_code);
   CHECK(id + 2, label, exit_code == 0);
}

/** @brief Module test entry point for CS-2333, CS-2356, CS-3286, CS-3343, CS-3417 and CS-3433 (sge_peopen*).
 *
 * PEOPEN-01/02 require root to exercise the user-switch path; the first test
 * argument optionally names the target user. Without root or a suitable user
 * these two scenarios are unsupported. PEOPEN-03 to PEOPEN-12 need no privileges.
 *
 * @param argc  argument count, see ocs_module_test.h for the frame's options
 * @param argv  argument vector
 * @return 0 on success or skip, 1 if any check failed, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_uti_peopen");

   // suppress ERROR-level sge_log output from the spawn helpers
   component_set_daemonized(true);

   int ret = ocs::module_test::run(argc, argv, {
      {"PEOPEN-01", "sge_peopen_r() switches uid and primary gid (CS-2333)",
       "a command spawned by sge_peopen_r() for a target user, as the qmaster server JSV does, "
       "runs with the user's uid and primary gid, not with the parent's gid 0",
       {"resolve a non-root target user with a non-root primary group",
        "spawn 'id -u' and 'id -g' as that user through sge_peopen_r()"},
       "both commands run, and print the target's uid and primary gid",
       {}, {1, 2, 3, 4}, [] { test_variant(true, 1); }},
      {"PEOPEN-02", "sge_peopen() switches uid and primary gid (CS-2333)",
       "a command spawned by sge_peopen() for a target user runs with the user's uid and primary "
       "gid",
       {"resolve the target user", "spawn 'id -u' and 'id -g' as that user through sge_peopen()"},
       "both commands run, and print the target's uid and primary gid",
       {}, {5, 6, 7, 8}, [] { test_variant(false, 5); }},
      {"PEOPEN-03", "a shell path longer than argv[0]'s buffer is truncated (CS-2356)",
       "sge_peopen() and sge_peopen_r() build argv[0] bounded, so a shell path longer than the "
       "fixed 256 byte buffer neither overflows the child's stack nor stops the command",
       {"spawn 'echo' under /bin/sh spelled with 300 leading slashes, through both variants"},
       "both spawns succeed and the command's output arrives",
       {}, {9, 10, 11, 12}, [] { test_long_shell_path(9, false); test_long_shell_path(11, true); }},
      {"PEOPEN-04", "sge_peopen() returns -1 if the shell cannot be exec'ed (CS-3286)",
       "a failed exec() reaches the parent through the status pipe; the parent reaps the child and "
       "returns -1, and the child does not return from the call (formerly the CS-2360 message check)",
       {"spawn through sge_peopen() with a shell that does not exist"},
       "the call returns -1, in the calling process only",
       {}, {13, 14}, [] { test_exec_failure(13); }},
      {"PEOPEN-05", "sge_peopen() returns -1 for a user that does not exist (CS-3286)",
       "the user is looked up before fork(), so an unknown user is an error of the call and no child "
       "is started (formerly the CS-3130 check of the child's message)",
       {"spawn through sge_peopen() for a user that does not exist"},
       "the call returns -1, in the calling process only",
       {}, {15, 16}, [] { test_unknown_user(15); }},
      {"PEOPEN-06", "the command gets no blocked or ignored signal (CS-3343)",
       "a command started by sge_peopen() or sge_peopen_r() from a thread that blocks all signals, in a "
       "process that ignores a signal, starts with no signal blocked and none ignored",
       {"ignore SIGUSR1", "from a thread that blocks all signals, start a command that records its signal "
        "state from /proc through both variants"},
       "SigBlk and SigIgn of both commands are 0",
       {}, {17, 18, 19, 20}, [] { test_child_signal_state(17); }},
      {"PEOPEN-07", "sge_peclose() reaps a child that exits at once without a 1 s pause (CS-3417)",
       "with a timeout, sge_peclose() polls the child in short steps, so a child that exits when its "
       "input is closed, like a JSV after QUIT, costs milliseconds and not a full second",
       {"spawn 'read line; exit 3' through sge_peopen()", "close it with sge_peclose() and a 5 s timeout"},
       "sge_peclose() returns the exit code 3 in less than 800 ms",
       {}, {21, 22, 23}, [] { test_peclose_fast_exit(21); }},
      {"PEOPEN-08", "sge_peclose() kills a child that outlives the timeout (CS-3417)",
       "a child that does not exit is killed with SIGKILL once the timeout has passed",
       {"spawn 'exec sleep 30' through sge_peopen()", "close it with sge_peclose() and a 1 s timeout"},
       "sge_peclose() returns -1 after about one second",
       {}, {24, 25, 26}, [] { test_peclose_timeout_kill(24); }},
      {"PEOPEN-09", "sge_peopen_r() returns -1 if the shell cannot be exec'ed (CS-3286)",
       "after a failed execlp() the child of sge_peopen_r() leaves through _exit() and reports the "
       "failure through the status pipe; it does not fall through into the parent's code and return 0",
       {"take getpid()", "spawn through sge_peopen_r() with a shell that does not exist",
        "compare getpid() in the returning process"},
       "the call returns -1, and only the calling process returns from it",
       {}, {27, 28}, [] { test_exec_failure_r(27); }},
      {"PEOPEN-10", "sge_peopen_r() runs a command and sge_peclose() gives its exit code (CS-3286)",
       "with the status pipe in place a successful exec() still returns the pid at once",
       {"spawn '/bin/sh -c \"exit 3\"' through sge_peopen_r()", "close it with sge_peclose()"},
       "the call returns a pid, sge_peclose() returns 3",
       {}, {29, 30}, [] { test_exit_code_r(29); }},
      {"PEOPEN-11", "sge_peopen_r() returns -1 for a user that does not exist (CS-3286)",
       "the user is looked up before fork(), so an unknown user is an error of the call and no child "
       "is started",
       {"spawn through sge_peopen_r() for a user that does not exist"},
       "the call returns -1, in the calling process only",
       {}, {31, 32}, [] { test_unknown_user_r(31); }},
      {"PEOPEN-12", "sge_peopen_r() with a user and an environment sets the user's variables (CS-3433)",
       "the child sets HOME, SHELL, USER and LOGNAME from copies of the passwd entry, not from its buffer, "
       "which is freed before fork()",
       {"spawn 'echo $HOME:$SHELL:$USER:$LOGNAME' through sge_peopen_r() for the effective user, with an "
        "environment", "close it with sge_peclose()"},
       "the output matches the passwd entry of the user, the exit code is 0; clean under AddressSanitizer",
       {}, {33, 34, 35}, [] { test_user_env_r(33); }},
   });
   DRETURN(ret);
}
