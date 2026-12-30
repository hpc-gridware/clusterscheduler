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
 * Module test of the mail children (CS-3343, CS-3346, CS-3734).
 *
 * sge_send_mail() forks an intermediate child, which forks the mailer, writes the message to the
 * mailer's stdin and waits for the mailer for a limited time. In qmaster the mail is sent by a worker
 * thread, which blocks all signals, and SIGCHLD is ignored with SA_NOCLDWAIT. The test sets up the
 * same state - all signals blocked in every thread, SIGCHLD ignored - and sends from a thread:
 *
 *   - the mailer must start with no signal blocked and no signal ignored, as any program expects;
 *   - a mailer that reads the message and then hangs must be killed after the timeout;
 *   - a mailer that hangs without reading a message larger than a pipe holds must be killed after
 *     the timeout as well, and the intermediate child must not hang in writing the message.
 *   - a process the mailer started must be killed with the mailer after the timeout (CS-3346), but not
 *     one a mailer that finished in time left in the background.
 *
 * The arguments of the mailer are compared as a whole: the subject, the "--" which ends the options
 * (CS-3731), and the recipient. No real mail program is started and no mail is delivered.
 *
 * The user of the mailer (CS-3734) is tested as well: splitting the configured value in any case,
 * and, only when the test is started by root, that the mailer runs with nothing but the ids of the
 * user, that a hanging one is still killed, and that no mail is sent for an unknown user.
 *
 * The mailers are shell scripts in a temporary directory. The first one records the signal state a
 * command it starts gets (the shell passes on its inherited mask and ignored signals); the others
 * write their pid and the pid of the intermediate child (their parent) to a file, so the test can
 * watch both processes.
 */

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_uidgid.h"

#include "uti/ocs_strerror.h"

#include "mail.h"

#include "ocs_module_test.h"

/** @brief Seconds a mailer may run in this test */
static const int MAIL_TIMEOUT = 2;

/** @brief Seconds the test waits for a hanging mailer and its parent to be gone */
static const int GONE_WAIT = MAIL_TIMEOUT + 10;

/** @brief The temporary directory of the test's mailers and their output */
static std::string test_dir;

/** @brief Write a file
 * @param path the path of the file
 * @param content what to write
 * @param mode the permissions of the file
 * @return true on success
 */
static bool
ocs_test_write_file(const std::string &path, const std::string &content, const mode_t mode) {
   std::ofstream out(path, std::ios::trunc);
   out << content;
   out.close();
   return out.good() && chmod(path.c_str(), mode) == 0;
}

/** @brief Read a whole file
 * @param path the path of the file
 * @return the content, empty if the file cannot be read
 */
static std::string
ocs_test_read_file(const std::string &path) {
   std::ifstream in(path);
   std::stringstream content;
   content << in.rdbuf();
   return content.str();
}

/** @brief Wait until a file exists
 * @param path the path of the file
 * @param seconds how long to wait at most
 * @return true if the file exists
 */
static bool
ocs_test_wait_for_file(const std::string &path, const int seconds) {
   const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
   while (access(path.c_str(), F_OK) != 0) {
      if (std::chrono::steady_clock::now() > end) {
         return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
   }
   return true;
}

/** @brief Tell whether a process has terminated
 *
 * A zombie counts as terminated: a killed mailer stays one until its parent is gone.
 *
 * @param pid the process
 * @return true if there is no such process or it is a zombie
 */
static bool
ocs_test_process_gone(const pid_t pid) {
   if (kill(pid, 0) != 0 && errno == ESRCH) {
      return true;
   }
   const std::string stat = ocs_test_read_file("/proc/" + std::to_string(pid) + "/stat");
   const size_t paren = stat.rfind(')');
   return paren != std::string::npos && paren + 2 < stat.size() && stat[paren + 2] == 'Z';
}

/** @brief Wait until a process has terminated
 * @param pid the process
 * @param seconds how long to wait at most
 * @return true if the process terminated in time
 */
static bool
ocs_test_wait_gone(const pid_t pid, const int seconds) {
   const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
   while (!ocs_test_process_gone(pid)) {
      if (std::chrono::steady_clock::now() > end) {
         return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
   }
   return true;
}

/** @brief Send a message from a new thread, as a qmaster worker thread does
 *
 * The thread inherits the mask of the main thread, which blocks all signals.
 *
 * @param mailer the mailer as it is configured, "[user@]path"
 * @param message the message
 * @return true if the mailer could be prepared and the message was handed to the mail children
 */
static bool
ocs_test_send_from_thread(const std::string &mailer, const std::string &message) {
   bool prepared = false;
   std::thread sender([&mailer, &message, &prepared]() {
      ocs_mailer prepared_mailer;
      prepared = ocs_mailer_prepare(mailer.c_str(), prepared_mailer);
      if (prepared) {
         sge_send_mail(prepared_mailer, 1, "nobody", nullptr, "CS-3343 test", message.c_str());
      }
   });
   sender.join();
   return prepared;
}

/** @brief Send a mail and return the arguments the mailer got
 * @param name a name for the files of this mail
 * @param has_subject whether the mailer takes a subject
 * @param user the user part of the recipient
 * @param host the host part of the recipient, or nullptr
 * @param subject the subject
 * @return the arguments, each as "<argument>" and a newline, empty if the mailer did not run
 */
static std::string
ocs_test_get_arguments(const std::string &name, const int has_subject, const char *user,
                       const char *host, const char *subject) {
   const std::string script = test_dir + "/mailer_" + name;
   const std::string args = test_dir + "/args_" + name;
   if (!ocs_test_write_file(script,
         "#!/bin/sh\n"
         "cat > /dev/null\n"
         "for a in \"$@\"; do printf '<%s>\\n' \"$a\"; done > " + args + ".tmp\n"
         "mv " + args + ".tmp " + args + "\n", 0755)) {
      return "";
   }
   std::thread sender([&]() {
      ocs_mailer mailer;
      if (ocs_mailer_prepare(script.c_str(), mailer)) {
         sge_send_mail(mailer, has_subject, user, host, subject, "message of the arguments test");
      }
   });
   sender.join();
   if (!ocs_test_wait_for_file(args, 10)) {
      return "";
   }
   std::string got = ocs_test_read_file(args);
   printf("   %s:\n%s", name.c_str(), got.c_str());
   return got;
}

/** @brief Read the pids a test mailer wrote: its own and the one of its parent, the intermediate child
 * @param path the file the mailer wrote
 * @param mailer_pid receives the pid of the mailer
 * @param child_pid receives the pid of the intermediate child
 * @return true if both pids were read
 */
static bool
ocs_test_read_pids(const std::string &path, pid_t &mailer_pid, pid_t &child_pid) {
   if (!ocs_test_wait_for_file(path, 10)) {
      return false;
   }
   std::istringstream in(ocs_test_read_file(path));
   long mailer = 0;
   long child = 0;
   in >> mailer >> child;
   mailer_pid = static_cast<pid_t>(mailer);
   child_pid = static_cast<pid_t>(child);
   return mailer > 1 && child > 1;
}

/** @brief Kill what a failed scenario left running
 *
 * Only called when a process was still there, so that no pid reused in the meantime is hit.
 *
 * @param mailer_pid the mailer, 0 if unknown
 * @param child_pid the intermediate child, 0 if unknown
 */
static void
ocs_test_kill_leftovers(const pid_t mailer_pid, const pid_t child_pid) {
   if (child_pid > 1 && !ocs_test_process_gone(child_pid)) {
      kill(child_pid, SIGKILL);
   }
   if (mailer_pid > 1 && !ocs_test_process_gone(mailer_pid)) {
      kill(mailer_pid, SIGKILL);
   }
}

/**
 * @brief The mailer starts with no signal blocked and none ignored, and gets the message
 * @return nothing; CHECK records the results
 */
static void
test_mailer_signal_state() {
   printf("\n--- MAIL: signal state of the mailer ---\n");
   if (access("/proc/self/status", R_OK) != 0) {
      ocs::module_test::unsupported("no /proc/<pid>/status on this host");
      return;
   }
   const std::string mailer = test_dir + "/mailer_state";
   const std::string state = test_dir + "/state";
   const std::string body = test_dir + "/body_state";
   const bool written = ocs_test_write_file(mailer,
         "#!/bin/sh\n"
         "grep -E '^Sig(Blk|Ign):' /proc/self/status > " + state + ".tmp\n"
         "cat > " + body + "\n"
         "mv " + state + ".tmp " + state + "\n", 0755);
   CHECK(1, "MAIL: the test mailer is written", written);

   ocs_test_send_from_thread(mailer, "message of the state test");

   const bool started = ocs_test_wait_for_file(state, 10);
   CHECK(2, "MAIL: the mailer ran", started);
   const std::string signals = ocs_test_read_file(state);
   printf("   mailer signal state:\n%s", signals.c_str());
   CHECK(3, "MAIL: the mailer starts with no signal blocked",
         signals.find("SigBlk:\t0000000000000000") != std::string::npos);
   CHECK(4, "MAIL: the mailer starts with no signal ignored",
         signals.find("SigIgn:\t0000000000000000") != std::string::npos);
   CHECK(5, "MAIL: the mailer got the message", ocs_test_read_file(body) == "message of the state test\n");
}

/**
 * @brief A mailer that reads the message and then hangs is killed after the timeout
 * @return nothing; CHECK records the results
 */
static void
test_mailer_hangs_after_reading() {
   printf("\n--- MAIL: a mailer hangs after reading the message ---\n");
   const std::string mailer = test_dir + "/mailer_hang_read";
   const std::string pids = test_dir + "/pids_hang_read";
   const bool written = ocs_test_write_file(mailer,
         "#!/bin/sh\n"
         "cat > /dev/null\n"
         "echo $$ $PPID > " + pids + ".tmp\n"
         "mv " + pids + ".tmp " + pids + "\n"
         "exec sleep 600\n", 0755);
   CHECK(11, "MAIL: the test mailer is written", written);

   const auto start = std::chrono::steady_clock::now();
   ocs_test_send_from_thread(mailer, "message of the hang test");

   pid_t mailer_pid = 0;
   pid_t child_pid = 0;
   const bool have_pids = ocs_test_read_pids(pids, mailer_pid, child_pid);
   CHECK(12, "MAIL: the mailer ran", have_pids);
   if (!have_pids) {
      return;
   }
   const bool mailer_gone = ocs_test_wait_gone(mailer_pid, GONE_WAIT);
   const bool child_gone = ocs_test_wait_gone(child_pid, GONE_WAIT);
   const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start);
   printf("   mailer %d, intermediate child %d, gone after %lld s\n", static_cast<int>(mailer_pid),
          static_cast<int>(child_pid), static_cast<long long>(seconds.count()));
   CHECK(13, "MAIL: the hanging mailer is killed after the timeout", mailer_gone);
   CHECK(14, "MAIL: the intermediate child terminates after the timeout", child_gone);
   if (!mailer_gone || !child_gone) {
      ocs_test_kill_leftovers(mailer_pid, child_pid);
   }
}

/**
 * @brief A mailer that hangs without reading a large message is killed after the timeout
 * @return nothing; CHECK records the results
 */
static void
test_mailer_hangs_without_reading() {
   printf("\n--- MAIL: a mailer hangs without reading a large message ---\n");
   const std::string mailer = test_dir + "/mailer_hang_noread";
   const std::string pids = test_dir + "/pids_hang_noread";
   const bool written = ocs_test_write_file(mailer,
         "#!/bin/sh\n"
         "echo $$ $PPID > " + pids + ".tmp\n"
         "mv " + pids + ".tmp " + pids + "\n"
         "exec sleep 600\n", 0755);
   CHECK(21, "MAIL: the test mailer is written", written);

   // far more than a pipe holds, so writing it blocks while the mailer does not read
   const std::string message(1024 * 1024, 'x');
   const auto start = std::chrono::steady_clock::now();
   ocs_test_send_from_thread(mailer, message);

   pid_t mailer_pid = 0;
   pid_t child_pid = 0;
   const bool have_pids = ocs_test_read_pids(pids, mailer_pid, child_pid);
   CHECK(22, "MAIL: the mailer ran", have_pids);
   if (!have_pids) {
      return;
   }
   const bool mailer_gone = ocs_test_wait_gone(mailer_pid, GONE_WAIT);
   const bool child_gone = ocs_test_wait_gone(child_pid, GONE_WAIT);
   const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start);
   printf("   mailer %d, intermediate child %d, gone after %lld s\n", static_cast<int>(mailer_pid),
          static_cast<int>(child_pid), static_cast<long long>(seconds.count()));
   CHECK(23, "MAIL: the mailer that does not read is killed after the timeout", mailer_gone);
   CHECK(24, "MAIL: the intermediate child does not hang in writing the message", child_gone);
   if (!mailer_gone || !child_gone) {
      ocs_test_kill_leftovers(mailer_pid, child_pid);
   }
}

/**
 * @brief The timeout also kills a process the mailer started, e.g. sendmail (CS-3346)
 * @return nothing; CHECK records the results
 */
static void
test_mailer_child_hangs() {
   printf("\n--- MAIL: a process started by the mailer hangs ---\n");
   const std::string mailer = test_dir + "/mailer_hang_child";
   const std::string pids = test_dir + "/pids_hang_child";
   const bool written = ocs_test_write_file(mailer,
         "#!/bin/sh\n"
         "cat > /dev/null\n"
         "sleep 600 &\n"
         "echo $$ $PPID $! > " + pids + ".tmp\n"
         "mv " + pids + ".tmp " + pids + "\n"
         "wait\n", 0755);
   CHECK(31, "MAIL: the test mailer is written", written);

   const auto start = std::chrono::steady_clock::now();
   ocs_test_send_from_thread(mailer, "message of the mailer child test");

   pid_t mailer_pid = 0;
   pid_t child_pid = 0;
   const bool have_pids = ocs_test_read_pids(pids, mailer_pid, child_pid);
   std::istringstream in(ocs_test_read_file(pids));
   long ignored = 0;
   long started = 0;
   in >> ignored >> ignored >> started;
   const auto started_pid = static_cast<pid_t>(started);
   CHECK(32, "MAIL: the mailer ran and started a process", have_pids && started_pid > 1);
   if (!have_pids || started_pid <= 1) {
      ocs_test_kill_leftovers(mailer_pid, child_pid);
      return;
   }
   const bool mailer_gone = ocs_test_wait_gone(mailer_pid, GONE_WAIT);
   const bool started_gone = ocs_test_wait_gone(started_pid, GONE_WAIT);
   const bool child_gone = ocs_test_wait_gone(child_pid, GONE_WAIT);
   const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start);
   printf("   mailer %d, its child %d, intermediate child %d, gone after %lld s: %s %s %s\n",
          static_cast<int>(mailer_pid), static_cast<int>(started_pid), static_cast<int>(child_pid),
          static_cast<long long>(seconds.count()), mailer_gone ? "yes" : "no", started_gone ? "yes" : "no",
          child_gone ? "yes" : "no");
   CHECK(33, "MAIL: the hanging mailer is killed after the timeout", mailer_gone);
   CHECK(34, "MAIL: the process the mailer started is killed after the timeout", started_gone);
   CHECK(35, "MAIL: the intermediate child terminates after the timeout", child_gone);
   if (!started_gone) {
      kill(started_pid, SIGKILL);
   }
   if (!mailer_gone || !child_gone) {
      ocs_test_kill_leftovers(mailer_pid, child_pid);
   }
}

/**
 * @brief A process that a successful mailer left in the background is not killed (CS-3346)
 *
 * The counterpart of MAIL-04: a mail script that hands the message to a sendmail in the background and
 * exits must not lose the delivery when the timeout passes.
 *
 * @return nothing; CHECK records the results
 */
static void
test_mailer_background_survives() {
   printf("\n--- MAIL: a successful mailer leaves a process in the background ---\n");
   const std::string mailer = test_dir + "/mailer_background";
   const std::string pids = test_dir + "/pids_background";
   const bool written = ocs_test_write_file(mailer,
         "#!/bin/sh\n"
         "cat > /dev/null\n"
         "sleep 600 &\n"
         "echo $$ $PPID $! > " + pids + ".tmp\n"
         "mv " + pids + ".tmp " + pids + "\n"
         "exit 0\n", 0755);
   CHECK(41, "MAIL: the test mailer is written", written);

   ocs_test_send_from_thread(mailer, "message of the background test");

   pid_t mailer_pid = 0;
   pid_t child_pid = 0;
   const bool have_pids = ocs_test_read_pids(pids, mailer_pid, child_pid);
   std::istringstream in(ocs_test_read_file(pids));
   long ignored = 0;
   long started = 0;
   in >> ignored >> ignored >> started;
   const auto started_pid = static_cast<pid_t>(started);
   CHECK(42, "MAIL: the mailer ran and started a process", have_pids && started_pid > 1);
   if (!have_pids || started_pid <= 1) {
      return;
   }
   const bool child_gone = ocs_test_wait_gone(child_pid, GONE_WAIT);
   // well past the timeout: had the intermediate child killed the group, it would have done so by now
   std::this_thread::sleep_for(std::chrono::seconds(MAIL_TIMEOUT + 2));
   const bool started_runs = !ocs_test_process_gone(started_pid);
   printf("   mailer %d, its child %d, intermediate child %d: intermediate child gone %s, child runs %s\n",
          static_cast<int>(mailer_pid), static_cast<int>(started_pid), static_cast<int>(child_pid),
          child_gone ? "yes" : "no", started_runs ? "yes" : "no");
   CHECK(43, "MAIL: the intermediate child terminates after the mailer", child_gone);
   CHECK(44, "MAIL: the process the successful mailer left in the background still runs", started_runs);
   if (started_runs) {
      kill(started_pid, SIGKILL);
   }
   if (!child_gone) {
      ocs_test_kill_leftovers(0, child_pid);
   }
}

/** @brief The user the tests start a mailer as */
static const char *const MAILER_USER = "nobody";

/** @brief The user whose effective uid the tests send with, as a daemon uses the admin user */
static const char *const ADMIN_USER = "daemon";

/** @brief Look up a user
 * @param name the name of the user
 * @param uid receives the uid
 * @param gid receives the primary group
 * @param home receives the home directory
 * @return true if the user exists
 */
static bool
ocs_test_get_user(const char *name, uid_t &uid, gid_t &gid, std::string &home) {
   struct passwd pw_struct{};
   std::vector<char> buffer(get_pw_buffer_size());
   const struct passwd *pw = sge_getpwnam_r(name, &pw_struct, buffer.data(), buffer.size());
   if (pw == nullptr) {
      return false;
   }
   uid = pw->pw_uid;
   gid = pw->pw_gid;
   home = pw->pw_dir;
   return true;
}

/** @brief Send a message with the ids of a daemon: real uid root, effective uid of another user
 * @param mailer the mailer as it is configured
 * @param message the message
 * @param admin_uid the effective uid to send with
 * @param admin_gid the effective gid to send with
 * @return true if the mailer could be prepared and the ids could be switched
 */
static bool
ocs_test_send_as_daemon(const std::string &mailer, const std::string &message,
                        const uid_t admin_uid, const gid_t admin_gid) {
   if (setegid(admin_gid) != 0 || seteuid(admin_uid) != 0) {
      return false;
   }
   const bool sent = ocs_test_send_from_thread(mailer, message);
   return seteuid(0) == 0 && setegid(0) == 0 && sent;
}

/**
 * @brief The configured mailer is split into the optional user and the path
 * @return nothing; CHECK records the results
 */
static void
test_mailer_split() {
   printf("\n--- MAIL: splitting the configured mailer ---\n");
   std::string user;
   std::string path;
   CHECK(51, "MAIL: a path has no user",
         ocs_mailer_split("/bin/mail", user, path) && user.empty() && path == "/bin/mail");
   CHECK(52, "MAIL: an @ in a path does not start a user",
         ocs_mailer_split("/opt/a@/mail", user, path) && user.empty() && path == "/opt/a@/mail");
   CHECK(53, "MAIL: user@path is split",
         ocs_mailer_split("mailuser@/bin/mail", user, path) && user == "mailuser" &&
         path == "/bin/mail");
   CHECK(54, "MAIL: the user may contain an @",
         ocs_mailer_split("joe@example.com@/bin/mail", user, path) && user == "joe@example.com" &&
         path == "/bin/mail");
   CHECK(55, "MAIL: an empty user is refused", !ocs_mailer_split("@/bin/mail", user, path));
   CHECK(56, "MAIL: a user with a relative path is refused",
         !ocs_mailer_split("mailuser@mail", user, path));
   CHECK(57, "MAIL: a user with a blank is refused",
         !ocs_mailer_split("mail user@/bin/mail", user, path));
   CHECK(58, "MAIL: an empty value is refused",
         !ocs_mailer_split("", user, path) && !ocs_mailer_split(nullptr, user, path));
}

/**
 * @brief The mailer runs with the ids, groups and environment of its user only
 * @return nothing; CHECK records the results
 */
static void
test_mailer_user() {
   printf("\n--- MAIL: the mailer is started as another user ---\n");
   uid_t uid, admin_uid;
   gid_t gid, admin_gid;
   std::string home, admin_home;
   if (getuid() != SGE_SUPERUSER_UID || access("/proc/self/status", R_OK) != 0 ||
       !ocs_test_get_user(MAILER_USER, uid, gid, home) ||
       !ocs_test_get_user(ADMIN_USER, admin_uid, admin_gid, admin_home)) {
      ocs::module_test::unsupported("needs root, /proc and the users nobody and daemon");
      return;
   }
   const std::string mailer = test_dir + "/mailer_user";
   const std::string state = test_dir + "/state_user";
   const bool written = ocs_test_write_file(mailer,
         "#!/bin/sh\n"
         "cat > /dev/null\n"
         "{ grep -E '^(Uid|Gid|Groups):' /proc/self/status | tr '\\t' ' '\n"
         "echo \"HOME=$HOME USER=$USER LOGNAME=$LOGNAME\"; } > " + state + ".tmp\n"
         "mv " + state + ".tmp " + state + "\n", 0755);
   CHECK(61, "MAIL: the test mailer is written", written);
   CHECK(62, "MAIL: the message is sent",
         ocs_test_send_as_daemon(std::string(MAILER_USER) + "@" + mailer, "message of the user",
                                 admin_uid, admin_gid));
   CHECK(63, "MAIL: the mailer ran", ocs_test_wait_for_file(state, 10));
   const std::string ids = ocs_test_read_file(state);
   printf("   mailer:\n%s", ids.c_str());

   // real, effective, saved and file system id
   const std::string u = " " + std::to_string(uid);
   const std::string g = " " + std::to_string(gid);
   CHECK(64, "MAIL: all uids are the ones of the user",
         ids.find("Uid:" + u + u + u + u + "\n") != std::string::npos);
   CHECK(65, "MAIL: all gids are the ones of the user",
         ids.find("Gid:" + g + g + g + g + "\n") != std::string::npos);
   const size_t groups = ids.find("Groups:");
   std::string group_list;
   if (groups != std::string::npos) {
      group_list = ids.substr(groups + 7, ids.find('\n', groups) - groups - 7);
   }
   std::istringstream in(group_list);
   bool has_root_group = groups == std::string::npos;
   long group;
   while (in >> group) {
      has_root_group = has_root_group || group == 0;
   }
   CHECK(66, "MAIL: the groups of root are given up", !has_root_group);
   CHECK(67, "MAIL: the environment is the one of the user",
         ids.find("HOME=" + home + " USER=" + MAILER_USER + " LOGNAME=" + MAILER_USER + "\n") !=
         std::string::npos);
}

/**
 * @brief A hanging mailer running as another user is killed after the timeout
 * @return nothing; CHECK records the results
 */
static void
test_mailer_user_hangs() {
   printf("\n--- MAIL: a mailer started as another user hangs ---\n");
   uid_t uid, admin_uid;
   gid_t gid, admin_gid;
   std::string home, admin_home;
   if (getuid() != SGE_SUPERUSER_UID || !ocs_test_get_user(MAILER_USER, uid, gid, home) ||
       !ocs_test_get_user(ADMIN_USER, admin_uid, admin_gid, admin_home)) {
      ocs::module_test::unsupported("needs root and the users nobody and daemon");
      return;
   }
   const std::string mailer = test_dir + "/mailer_user_hangs";
   const std::string pids = test_dir + "/pids_user_hangs";
   const bool written = ocs_test_write_file(mailer,
         "#!/bin/sh\n"
         "cat > /dev/null\n"
         "echo $$ $PPID > " + pids + ".tmp\n"
         "mv " + pids + ".tmp " + pids + "\n"
         "exec sleep 600\n", 0755);
   CHECK(71, "MAIL: the test mailer is written", written);
   CHECK(72, "MAIL: the message is sent",
         ocs_test_send_as_daemon(std::string(MAILER_USER) + "@" + mailer, "message of the hang",
                                 admin_uid, admin_gid));
   pid_t mailer_pid = 0;
   pid_t child_pid = 0;
   const bool have_pids = ocs_test_read_pids(pids, mailer_pid, child_pid);
   CHECK(73, "MAIL: the mailer ran", have_pids);
   if (!have_pids) {
      return;
   }
   const bool mailer_gone = ocs_test_wait_gone(mailer_pid, GONE_WAIT);
   const bool child_gone = ocs_test_wait_gone(child_pid, GONE_WAIT);
   CHECK(74, "MAIL: the hanging mailer is killed", mailer_gone);
   CHECK(75, "MAIL: the intermediate child terminates", child_gone);
   if (!mailer_gone || !child_gone) {
      ocs_test_kill_leftovers(mailer_pid, child_pid);
   }
}

/**
 * @brief An unknown user: root sends no mail, any other user ignores the user of the mailer
 * @return nothing; CHECK records the results
 */
static void
test_mailer_unknown_user() {
   printf("\n--- MAIL: the user of the mailer does not exist ---\n");
   const std::string mailer = test_dir + "/mailer_unknown";
   const std::string ran = test_dir + "/ran_unknown";
   const bool written = ocs_test_write_file(mailer,
         "#!/bin/sh\n"
         "cat > /dev/null\n"
         ": > " + ran + "\n", 0755);
   CHECK(81, "MAIL: the test mailer is written", written);
   const bool sent = ocs_test_send_from_thread("cs3734_no_such_user@" + mailer, "message");
   if (getuid() == SGE_SUPERUSER_UID) {
      CHECK(82, "MAIL: started by root, no mail is sent", !sent && !ocs_test_wait_for_file(ran, 3));
   } else {
      CHECK(82, "MAIL: not started by root, the user is ignored",
            sent && ocs_test_wait_for_file(ran, 10));
   }
}

/**
 * @brief The mailer gets exactly the subject, the end of the options and the recipient
 * @return nothing; CHECK records the results
 */
static void
test_mailer_arguments() {
   printf("\n--- MAIL: the arguments of the mailer ---\n");
   CHECK(91, "MAIL: subject, -- and a recipient without a host",
         ocs_test_get_arguments("user", 1, "jane", nullptr, "Job 1 (a job)  Started") ==
         "<-s>\n<Job 1 (a job)  Started>\n<-->\n<jane>\n");
   CHECK(92, "MAIL: subject, -- and a recipient with a host",
         ocs_test_get_arguments("host", 1, "jane.doe", "example.com", "Subject") ==
         "<-s>\n<Subject>\n<-->\n<jane.doe@example.com>\n");
   CHECK(93, "MAIL: a mailer without a subject gets -- and the recipient only",
         ocs_test_get_arguments("no_subject", 0, "jane", nullptr, "Subject") == "<-->\n<jane>\n");
   CHECK(94, "MAIL: a subject and a recipient like an option stay in their places",
         ocs_test_get_arguments("option", 1, "-x", nullptr, "-y $HOME `id`") ==
         "<-s>\n<-y $HOME `id`>\n<-->\n<-x>\n");
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame.
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   DENTER_MAIN(TOP_LAYER, "test_common_mail");

   // the signal state of qmaster: SIGCHLD ignored without zombies, all signals blocked in every thread
   struct sigaction ignore_children{};
   ignore_children.sa_handler = SIG_IGN;
   sigemptyset(&ignore_children.sa_mask);
   ignore_children.sa_flags = SA_NOCLDWAIT;
   sigaction(SIGCHLD, &ignore_children, nullptr);
   sigset_t all_signals;
   sigfillset(&all_signals);
   pthread_sigmask(SIG_SETMASK, &all_signals, nullptr);

   char dir_template[] = "/tmp/test_common_mail.XXXXXX";
   if (mkdtemp(dir_template) == nullptr) {
      printf("cannot create a temporary directory: %s\n", ocs_strerror(errno));
      DRETURN(1);
   }
   test_dir = dir_template;
   if (getuid() == SGE_SUPERUSER_UID) {
      // the mailer started as another user writes its files here
      chmod(dir_template, 01777);
   }
   ocs_mail_set_timeout(MAIL_TIMEOUT);

   int ret = ocs::module_test::run(argc, argv, {
      {"MAIL-01", "signal state of the mailer (CS-3343)",
       "a mailer started by a thread that blocks all signals, in a process that ignores SIGCHLD, starts with "
       "no signal blocked and no signal ignored",
       {"block all signals and ignore SIGCHLD, as qmaster does", "send a mail from a thread through a mailer "
        "that records its signal state from /proc"},
       "SigBlk and SigIgn of the mailer are 0, the mailer got the message",
       {}, {1, 2, 3, 4, 5}, test_mailer_signal_state},
      {"MAIL-02", "a mailer hangs after reading the message (CS-3343)",
       "a mailer that does not finish is killed after the timeout, and the intermediate child terminates",
       {"send a mail through a mailer that reads the message and then sleeps",
        "wait for the mailer and its parent to be gone"},
       "both processes are gone shortly after the timeout",
       {}, {11, 12, 13, 14}, test_mailer_hangs_after_reading},
      {"MAIL-03", "a mailer hangs without reading a large message (CS-3343)",
       "the timeout also covers writing the message: a mailer that does not read is killed, and the "
       "intermediate child does not hang in write()",
       {"send a mail of 1 MiB through a mailer that sleeps without reading",
        "wait for the mailer and its parent to be gone"},
       "both processes are gone shortly after the timeout",
       {}, {21, 22, 23, 24}, test_mailer_hangs_without_reading},
      {"MAIL-04", "a process started by the mailer hangs (CS-3346)",
       "the timeout kills the mailer's whole process group: a process the mailer started, as a mail script "
       "starts sendmail, does not keep running",
       {"send a mail through a mailer script that starts a sleeping process and waits for it",
        "wait for the mailer, the process it started and the intermediate child to be gone"},
       "all three processes are gone shortly after the timeout",
       {}, {31, 32, 33, 34, 35}, test_mailer_child_hangs},
      {"MAIL-05", "a successful mailer leaves a process in the background (CS-3346)",
       "the timeout kills nothing a mailer that finished in time left running, as a mail script that starts "
       "sendmail in the background",
       {"send a mail through a mailer script that starts a sleeping process in the background and exits 0",
        "wait until the intermediate child is gone and the timeout has passed"},
       "the background process still runs",
       {}, {41, 42, 43, 44}, test_mailer_background_survives},
      {"MAIL-06", "splitting the configured mailer (CS-3734)",
       "the value [user@]path is split into user and path, a value of another form is refused",
       {"split values with and without a user, and malformed ones"},
       "user and path are correct, malformed values are refused",
       {}, {51, 52, 53, 54, 55, 56, 57, 58}, test_mailer_split},
      {"MAIL-07", "the mailer is started as another user (CS-3734)",
       "a process with the real uid root and the effective uid of another user, as a daemon, "
       "starts the mailer with nothing but the ids of the configured user",
       {"send a mail through a mailer configured as nobody@path that records its ids and "
        "environment"},
       "all uids and gids are the ones of the user, the groups of root are gone, HOME, USER "
       "and LOGNAME match",
       {}, {61, 62, 63, 64, 65, 66, 67}, test_mailer_user},
      {"MAIL-08", "a mailer started as another user hangs (CS-3734)",
       "the timeout also works for a mailer running as another user",
       {"send a mail through a mailer configured as nobody@path that sleeps",
        "wait for the mailer and its parent to be gone"},
       "both processes are gone shortly after the timeout",
       {}, {71, 72, 73, 74, 75}, test_mailer_user_hangs},
      {"MAIL-09", "the user of the mailer does not exist (CS-3734)",
       "a daemon started by root does not fall back to its own ids, any other daemon ignores "
       "the user",
       {"send a mail through a mailer configured with an unknown user"},
       "as root the mailer is not started, otherwise it is",
       {}, {81, 82}, test_mailer_unknown_user},
      {"MAIL-10", "the arguments of the mailer (CS-3731, CS-3734)",
       "the mailer is called with -s, the subject, -- and the recipient, each as one argument",
       {"send mails through a mailer that records its arguments: with and without a host, without "
        "a subject, and with a subject and a recipient that look like options"},
       "the recorded arguments are the expected ones, in this order and with nothing added",
       {}, {91, 92, 93, 94}, test_mailer_arguments},
   });

   std::error_code error;
   std::filesystem::remove_all(test_dir, error);
   DRETURN(ret);
}
