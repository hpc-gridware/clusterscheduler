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
 * Module test of the mail children (CS-3343, CS-3346).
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

#include <sys/stat.h>
#include <unistd.h>

#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"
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
 * @param mailer path of the mailer
 * @param message the message
 */
static void
ocs_test_send_from_thread(const std::string &mailer, const std::string &message) {
   std::thread sender([&mailer, &message]() {
      sge_send_mail(mailer.c_str(), 1, "nobody", nullptr, "CS-3343 test", message.c_str());
   });
   sender.join();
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
   });

   std::error_code error;
   std::filesystem::remove_all(test_dir, error);
   DRETURN(ret);
}
