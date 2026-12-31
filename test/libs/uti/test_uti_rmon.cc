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
 * @brief Module test of the debug tracing (rmon): every layer switched on, and balanced entry and exit records
 */

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

#include "uti/ocs_or_null.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdlib.h"
#include "uti/sge_time.h"

#include "ocs_module_test.h"

/**
 * @brief The traced part of the child: enter a traced main and call traced helpers of the BASIS layer
 *
 * Writing a trace message reads the thread name filter from the environment. That went through
 * sge_getenv(), which is traced itself, so the first trace message recursed until the stack overflowed.
 * The helpers called here are traced as well and write trace messages of their own.
 *
 * @return 0 when it got through
 */
static int
traced_child_main() {
   DENTER_MAIN(TOP_LAYER, "test_uti_rmon");

   const char *path = sge_getenv("PATH");
   std::string buffer = path != nullptr ? path : "";
   buffer.push_back(':');
   [[maybe_unused]] const std::string now = ocs_ctime64(sge_get_gmt64());
   DPRINTF("%s %s\n", now.c_str(), buffer.c_str());

   DRETURN(0);
}

/**
 * @brief Starting threads while tracing is on, and watching whether monitoring stays on (CS-3807)
 *
 * Each started thread asks for its thread name, which creates and initialises its thread-local component data.
 * An observer thread reads the process-wide monitoring switch the whole time.
 *
 * @return 0 when the observer never saw monitoring switched off and it is still on at the end, 1 otherwise
 */
static int
thread_start_child_main() {
   DENTER_MAIN(TOP_LAYER, "test_uti_rmon");

   constexpr int THREADS = 200;
   std::atomic<bool> stop{false};
   std::atomic<int> seen_off{0};
   std::thread observer([&stop, &seen_off] {
      while (!stop.load()) {
         if (rmon_is_enabled() == 0) {
            seen_off.fetch_add(1);
         }
      }
   });
   for (int i = 0; i < THREADS; ++i) {
      std::thread starter([] { [[maybe_unused]] const char *name = component_get_thread_name(); });
      starter.join();
   }
   stop.store(true);
   observer.join();

   DRETURN(seen_off.load() == 0 && rmon_is_enabled() != 0 ? 0 : 1);
}

/**
 * @brief Run a traced function in a child process with the given debug environment
 *
 * The trace output goes to /dev/null. A crash shows as a signal in the exit status.
 *
 * @param thread_name_pattern value for `SGE_DEBUG_THREAD_NAME_PATTERN`, or nullptr to leave it unset
 * @param child the function the child runs, traced_child_main() by default
 * @return true if the child exited with 0
 */
static bool
run_traced_child(const char *thread_name_pattern, int (*child)() = traced_child_main) {
   const pid_t pid = fork();
   if (pid < 0) {
      perror("fork");
      return false;
   }
   if (pid == 0) {
      const int devnull = open("/dev/null", O_WRONLY);
      if (devnull >= 0) {
         dup2(devnull, STDOUT_FILENO);
         dup2(devnull, STDERR_FILENO);
         close(devnull);
      }
      setenv("SGE_DEBUG_LEVEL", "3 3 3 3 3 3 3 3", 1);
      setenv("SGE_ND", "1", 1);
      if (thread_name_pattern != nullptr) {
         setenv("SGE_DEBUG_THREAD_NAME_PATTERN", thread_name_pattern, 1);
      } else {
         unsetenv("SGE_DEBUG_THREAD_NAME_PATTERN");
      }
      _exit(child());
   }

   int status = 0;
   if (waitpid(pid, &status, 0) != pid) {
      perror("waitpid");
      return false;
   }
   if (WIFSIGNALED(status)) {
      printf("   child was killed by signal %d\n", WTERMSIG(status));
   }
   return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/**
 * @brief Trace every layer, without and with a thread name filter (CS-3159)
 */
static void
test_trace_all_layers() {
   CHECK(1, "a traced program with every layer switched on runs to its end", run_traced_child(nullptr));
   CHECK(2, "the same with a thread name filter set", run_traced_child("*"));
}

/**
 * @brief Traced function with three return paths
 *
 * @param i selects the return path
 * @return 1, 2 or 3
 */
static int
rmon_t_multi_return(const int i) {
   DENTER(TOP_LAYER);
   if (i == 0) {
      DRETURN(1);
   }
   if (i == 1) {
      DRETURN(2);
   }
   DRETURN(3);
}

/**
 * @brief Traced void function with an early return
 *
 * @param early true to take the early return
 */
static void
rmon_t_void(const bool early) {
   DENTER(TOP_LAYER);
   if (early) {
      DRETURN_VOID;
   }
   DPRINTF("late return\n");
   DRETURN_VOID;
}

/**
 * @brief Traced void function that ends without DRETURN_VOID; the exit is written all the same
 */
static void
rmon_t_fall_off() {
   DENTER(TOP_LAYER);
   DPRINTF("no DRETURN_VOID\n");
}

/**
 * @brief Traced function that leaves through an exception
 *
 * @return nothing, it always throws
 */
static int
rmon_t_throw() {
   DENTER(TOP_LAYER);
   throw std::runtime_error("leave through an exception");
}

/**
 * @brief Traced function of the `_` variant, without the thread name
 *
 * @param i selects the return path
 * @return @p i plus 1 or plus 2
 */
static int
rmon_t_underscore(const int i) {
   DENTER_(TOP_LAYER);
   if (i == 0) {
      DRETURN_(i + 1);
   }
   DRETURN_(i + 2);
}

/**
 * @brief Traced function whose return expression calls another traced function
 *
 * @return the value of rmon_t_multi_return(2)
 */
static int
rmon_t_outer() {
   DENTER(TOP_LAYER);
   DRETURN(rmon_t_multi_return(2));
}

/**
 * @brief Traced function entered with tracing on that switches monitoring off before it returns
 *
 * The exit has to be written all the same, or the trace would be unbalanced.
 */
static void
rmon_t_switch_off() {
   DENTER(TOP_LAYER);
   rmon_disable();
   DRETURN_VOID;
}

/**
 * @brief Traced function entered with monitoring off that switches it on before it returns
 *
 * Neither entry nor exit may be written.
 */
static void
rmon_t_switch_on() {
   DENTER(TOP_LAYER);
   rmon_enable();
   DRETURN_VOID;
}

/// source lines of rmon_t_lines(), set when it runs; the parent calls it too, untraced, to learn them
static int s_line_denter = 0;
static int s_line_if = 0;
static int s_line_else = 0;

/**
 * @brief Traced function with a DRETURN as the body of an `if` and of an `else`, and a plain return
 *
 * The line numbers are taken relative to __LINE__, so the layout of the function body must not change.
 *
 * @param i 0 takes the `if`, 1 the `else`, any other value the plain return
 * @return 10, 11 or 12
 */
static int
rmon_t_lines(const int i) {
   DENTER(TOP_LAYER); s_line_denter = __LINE__;
   s_line_if = __LINE__ + 3;
   s_line_else = __LINE__ + 4;
   if (i == 0)
      DRETURN(10);
   else if (i == 1)
      DRETURN(11);
   return 12;
}

/**
 * @brief The traced part of the balance check, run in a child process
 *
 * @return 0 when it got through
 */
static int
balanced_child_main() {
   DENTER_MAIN(TOP_LAYER, "test_uti_rmon_balance");
   int sum = 0;
   for (int i = 0; i < 3; ++i) {
      sum += rmon_t_multi_return(i);
   }
   rmon_t_void(true);
   rmon_t_void(false);
   rmon_t_fall_off();
   try {
      sum += rmon_t_throw();
   } catch (const std::runtime_error &) {
      sum += 10;
   }
   sum += rmon_t_underscore(0) + rmon_t_underscore(1);
   sum += rmon_t_outer();
   sum += rmon_t_lines(0) + rmon_t_lines(1) + rmon_t_lines(2);
   rmon_t_switch_off();
   rmon_t_switch_on();
   DRETURN(sum == 1 + 2 + 3 + 10 + 1 + 3 + 3 + 10 + 11 + 12 ? 0 : 1);
}

/// how often an argument of a DPRINTF_LAYER message was evaluated
static int s_layer_evaluations = 0;

/**
 * @brief An argument of a DPRINTF_LAYER message that counts its evaluations
 *
 * @return the text "counted"
 */
static const char *
counted_argument() {
   ++s_layer_evaluations;
   return "counted";
}

/// the messages the hook of layer_child_main() received, as "<layer>:<message>"
static std::vector<std::string> s_hooked;

/**
 * @brief Hook of rmon_set_message_hook() for layer_child_main()
 *
 * @param layer the layer of the message
 * @param message the formatted message
 */
static void
layer_hook(const int layer, const char *const message) {
   s_hooked.push_back(std::to_string(layer) + ":" + message);
}

/**
 * @brief Write DPRINTF_LAYER messages on two layers, then through the hook, run in a child process (CS-3534)
 *
 * Exits with 0 only if the arguments were evaluated for the written messages alone and the hook got exactly
 * the messages written while it was set.
 *
 * @return 0 when everything went as expected
 */
static int
layer_child_main() {
   DENTER_MAIN(TOP_LAYER, "test_uti_rmon_layer");
   const char *no_text = nullptr;
   DPRINTF_LAYER(COMMD_LAYER, "commd message %s %d", counted_argument(), 5);
   DPRINTF_LAYER(COMMT_LAYER, "commt message %s", counted_argument());
   DPRINTF_LAYER(COMMD_LAYER, "commd with newline\n");
   DPRINTF_LAYER(COMMD_LAYER, "commd null %s", ocs::uti::or_null(no_text));
   if (s_layer_evaluations != 1) {
      DRETURN(1); // only the COMMD message is written, see the SGE_DEBUG_LEVEL of test_layer_messages()
   }
   rmon_enable_layer(COMMT_LAYER, INFOPRINT);
   DPRINTF_LAYER(COMMT_LAYER, "commt enabled");
   rmon_set_message_hook(layer_hook);
   DPRINTF_LAYER(COMMT_LAYER, "hooked %d", 7);
   DPRINTF_LAYER(PACK_LAYER, "not hooked, the layer is off");
   rmon_set_message_hook(nullptr);
   DPRINTF_LAYER(COMMD_LAYER, "after the hook");
   const bool hooked_ok = s_hooked.size() == 1 && s_hooked[0] == std::to_string(COMMT_LAYER) + ":hooked 7";
   DRETURN(hooked_ok ? 0 : 2);
}

/**
 * @brief Run balanced_child_main() in a child process and return the lines of its trace
 *
 * @param debug_level value for `SGE_DEBUG_LEVEL`, or nullptr to leave it unset
 * @param lines receives the lines of the trace output
 * @param child the traced function the child runs, balanced_child_main() by default
 * @return true if the child exited with 0 and its trace file could be read
 */
static bool
run_balanced_child(const char *debug_level, std::vector<std::string> &lines, int (*child)() = balanced_child_main) {
   char path[] = "/tmp/test_uti_rmon_XXXXXX";
   const int fd = mkstemp(path);
   if (fd < 0) {
      perror("mkstemp");
      return false;
   }
   close(fd);

   const pid_t pid = fork();
   if (pid < 0) {
      perror("fork");
      unlink(path);
      return false;
   }
   if (pid == 0) {
      if (debug_level != nullptr) {
         setenv("SGE_DEBUG_LEVEL", debug_level, 1);
      } else {
         unsetenv("SGE_DEBUG_LEVEL");
      }
      setenv("SGE_DEBUG_TARGET", path, 1);
      setenv("SGE_ND", "1", 1);
      unsetenv("SGE_DEBUG_THREAD_NAME_PATTERN");
      _exit(child());
   }

   int status = 0;
   const bool waited = waitpid(pid, &status, 0) == pid;
   std::ifstream in(path);
   for (std::string line; std::getline(in, line);) {
      lines.push_back(line);
   }
   unlink(path);
   if (!waited) {
      perror("waitpid");
      return false;
   }
   if (WIFSIGNALED(status)) {
      printf("   child was killed by signal %d\n", WTERMSIG(status));
   }
   return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/**
 * @brief Count the trace lines that contain a text
 *
 * @param lines the trace
 * @param text the text to look for
 * @return the number of lines containing @p text
 */
static int
count_lines(const std::vector<std::string> &lines, const std::string &text) {
   int n = 0;
   for (const auto &line : lines) {
      if (line.find(text) != std::string::npos) {
         ++n;
      }
   }
   return n;
}

/**
 * @brief Index of the first trace line that contains a text
 *
 * @param lines the trace
 * @param text the text to look for
 * @return the index, or -1 if no line contains @p text
 */
static int
first_line(const std::vector<std::string> &lines, const std::string &text) {
   for (size_t i = 0; i < lines.size(); ++i) {
      if (lines[i].find(text) != std::string::npos) {
         return static_cast<int>(i);
      }
   }
   return -1;
}

/**
 * @brief Check that a function wrote the expected number of entries and as many exits
 *
 * @param lines the trace
 * @param func the function name
 * @param expected the number of calls whose entry and exit have to be in the trace
 * @return true if both counts equal @p expected
 */
static bool
balanced(const std::vector<std::string> &lines, const std::string &func, const int expected) {
   const int enter = count_lines(lines, "--> " + func + "() {");
   const int exit = count_lines(lines, "<-- " + func + "() ");
   if (enter != expected || exit != expected) {
      printf("   %s: %d entries, %d exits, expected %d of each\n", func.c_str(), enter, exit, expected);
      return false;
   }
   return true;
}

/**
 * @brief Count the exit records of a function that name a given line
 *
 * @param lines the trace
 * @param func the function name
 * @param line the source line the exit has to name
 * @return the number of such exit records
 */
static int
exits_at(const std::vector<std::string> &lines, const std::string &func, const int line) {
   const std::string head = "<-- " + func + "() ";
   const std::string tail = " " + std::to_string(line) + " }";
   int n = 0;
   for (const auto &l : lines) {
      if (l.find(head) != std::string::npos && l.size() >= tail.size() &&
          l.compare(l.size() - tail.size(), tail.size(), tail) == 0) {
         ++n;
      }
   }
   return n;
}

/**
 * @brief Entry and exit records stay balanced on every way out of a function (CS-3533)
 */
static void
test_trace_balanced() {
   std::vector<std::string> lines;
   const bool ok = run_balanced_child("1 0 0 0 0 0 0 0", lines);
   CHECK(3, "the traced child exits with 0", ok);
   CHECK(4, "three return paths and the call from rmon_t_outer write four entries and four exits",
         balanced(lines, "rmon_t_multi_return", 4));
   CHECK(5, "an early and a late DRETURN_VOID write two entries and two exits", balanced(lines, "rmon_t_void", 2));
   CHECK(6, "a void function without DRETURN_VOID writes its exit", balanced(lines, "rmon_t_fall_off", 1));
   CHECK(7, "a function left through an exception writes its exit", balanced(lines, "rmon_t_throw", 1));
   CHECK(8, "DENTER_ and DRETURN_ write two entries and two exits", balanced(lines, "rmon_t_underscore", 2));
   CHECK(9, "a function that switches monitoring off still writes its exit", balanced(lines, "rmon_t_switch_off", 1));
   CHECK(10, "a function entered with monitoring off writes neither entry nor exit",
         balanced(lines, "rmon_t_switch_on", 0));
   CHECK(11, "DENTER_MAIN writes the program name on entry and the function name on exit",
         count_lines(lines, "--> test_uti_rmon_balance() {") == 1 &&
         count_lines(lines, "<-- balanced_child_main() ") == 1);
   const int outer_enter = first_line(lines, "--> rmon_t_outer() {");
   const int outer_exit = first_line(lines, "<-- rmon_t_outer() ");
   int last_inner_exit = -1;
   for (size_t i = 0; i < lines.size(); ++i) {
      if (lines[i].find("<-- rmon_t_multi_return() ") != std::string::npos) {
         last_inner_exit = static_cast<int>(i);
      }
   }
   CHECK(12, "the exit is written after the return expression was evaluated",
         balanced(lines, "rmon_t_outer", 1) && outer_enter >= 0 && outer_enter < last_inner_exit &&
         last_inner_exit < outer_exit);
   rmon_t_lines(0); // untraced in this process, sets the line numbers to compare with
   CHECK(17, "the exit after a DRETURN as the body of an if names the line of that DRETURN",
         balanced(lines, "rmon_t_lines", 3) && exits_at(lines, "rmon_t_lines", s_line_if) == 1);
   CHECK(18, "the exit after a DRETURN as the body of an else names the line of that DRETURN",
         exits_at(lines, "rmon_t_lines", s_line_else) == 1);
   CHECK(19, "the exit after a plain return names the line of the DENTER",
         exits_at(lines, "rmon_t_lines", s_line_denter) == 1);
}

/**
 * @brief Nothing is written while tracing is off (CS-3533)
 */
static void
test_trace_off() {
   std::vector<std::string> unset;
   CHECK(13, "without SGE_DEBUG_LEVEL the child exits with 0", run_balanced_child(nullptr, unset));
   CHECK(14, "without SGE_DEBUG_LEVEL nothing is written", unset.empty());
   std::vector<std::string> info_only;
   CHECK(15, "with only INFOPRINT on the child exits with 0", run_balanced_child("2 0 0 0 0 0 0 0", info_only));
   CHECK(16, "with only INFOPRINT on no entry and no exit is written",
         count_lines(info_only, "--> ") == 0 && count_lines(info_only, "<-- ") == 0 &&
         count_lines(info_only, "late return") == 1);
}

/**
 * @brief DPRINTF_LAYER writes on the layers that have INFOPRINT on, with the function name, and through a hook
 *        (CS-3534)
 */
static void
test_layer_messages() {
   std::vector<std::string> lines;
   CHECK(20, "the child with only INFOPRINT on the COMMD layer exits with 0",
         run_balanced_child("0 0 0 0 0 2 0 0", lines, layer_child_main));
   CHECK(21, "a message of a layer with INFOPRINT on is written with the calling function in front",
         count_lines(lines, "layer_child_main: commd message counted 5") == 1);
   CHECK(22, "a message of a layer with INFOPRINT off is not written and its arguments are not evaluated",
         count_lines(lines, "commt message") == 0);
   CHECK(23, "a message ending in a newline gets no second one, a nullptr through or_null() prints (null)",
         count_lines(lines, "layer_child_main: commd with newline") == 1 &&
         count_lines(lines, "layer_child_main: commd null (null)") == 1 &&
         std::ranges::none_of(lines, [](const std::string &line) { return line.empty(); }));
   CHECK(24, "rmon_enable_layer() switches on a layer at run time",
         count_lines(lines, "layer_child_main: commt enabled") == 1);
   CHECK(25, "a message that went to the hook is not written, after the hook is removed it is written again",
         count_lines(lines, "hooked") == 0 && count_lines(lines, "not hooked") == 0 &&
         count_lines(lines, "layer_child_main: after the hook") == 1);
}

/**
 * @brief A starting thread does not switch monitoring off for the other threads (CS-3807)
 * @return nothing
 */
static void
test_thread_start_keeps_monitoring() {
   CHECK(26, "while 200 threads initialise their component data, another thread always sees monitoring on",
         run_traced_child(nullptr, thread_start_child_main));
}

/**
 * @brief Module-test entry point; runs the scenarios through the shared frame
 * @param argc argument count, see ocs_module_test.h for the frame's options
 * @param argv argument vector
 * @return 0 if all checks pass, 1 otherwise, 2 on a usage error
 */
int main(int argc, char *argv[]) {
   return ocs::module_test::run(argc, argv, {
      {"RMON-01", "debug tracing of every layer (CS-3159)",
       "a program traced with SGE_DEBUG_LEVEL \"3 3 3 3 3 3 3 3\" does not recurse in the trace output",
       {"run a traced main that calls traced BASIS layer helpers, in a child process",
        "do the same with SGE_DEBUG_THREAD_NAME_PATTERN set"},
       "both children exit with 0",
       {}, {1, 2}, test_trace_all_layers},
      {"RMON-02", "balanced trace records (CS-3533)",
       "DENTER writes the exit through a scope object on every way out of the function",
       {"run traced functions with several returns, an exception, the `_` variants and a switch of monitoring",
        "in a child process with TRACE on for the top layer, and read its trace file"},
       "every function has as many exits as entries, the exit follows the return expression and names the line "
       "of the DRETURN, or of the DENTER after a plain return",
       {}, {3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 17, 18, 19}, test_trace_balanced},
      {"RMON-03", "no trace records while tracing is off (CS-3533)",
       "DENTER and DRETURN write nothing unless TRACE is on for the layer",
       {"run the same child without SGE_DEBUG_LEVEL and with only INFOPRINT on"},
       "the trace file has no entries and no exits",
       {}, {13, 14, 15, 16}, test_trace_off},
      {"RMON-04", "debug messages of a given layer (CS-3534)",
       "DPRINTF_LAYER writes only for a layer with INFOPRINT on, names the function and can go to a hook",
       {"run a child with INFOPRINT on for the COMMD layer, which writes on COMMD and COMMT",
        "switch on COMMT with rmon_enable_layer(), then set and remove a message hook"},
       "only the messages of switched on layers are written, once each and with one newline; a hooked message "
       "goes only to the hook",
       {}, {20, 21, 22, 23, 24, 25}, test_layer_messages},
      {"RMON-05", "thread start keeps monitoring on (CS-3807)",
       "initialising the thread-local component data of a new thread does not touch the process-wide switch",
       {"in a traced child process start 200 threads one after the other, each asks for its thread name",
        "an observer thread reads rmon_is_enabled() all the time"},
       "the observer never sees monitoring off and it is still on at the end",
       {}, {26}, test_thread_start_keeps_monitoring},
   });
}
