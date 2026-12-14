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
 * @brief Unit tests for the JSV protocol handling in `libs/sgeobj`
 *
 * CS-3138: the message of a `RESULT STATE REJECT` / `REJECT_WAIT` line and the lines a JSV script writes
 * to stderr are text from the script. They were passed as the format of a printf-style function, so a
 * message containing a conversion specification was undefined behaviour - inside sge_qmaster for a
 * server JSV. The tests feed jsv_do_communication() such lines through files that stand in for the
 * pipes of a JSV script and check that the answer carries the text unchanged. Only `%%` and `%d` are
 * used: they show the text being interpreted as a format without crashing the unfixed code.
 *
 * CS-3208: every line of the script was read with `fscanf("%[^\n]\n")` into a fixed stack buffer of 10000
 * characters, so a longer line overflowed the buffer. The tests send lines of 20000 characters on stdout and
 * stderr and check that they arrive complete, and that empty lines and indentation are still skipped.
 *
 * CS-3139: the handlers of the protocol commands called strcmp() on tokens that are missing from an incomplete
 * line (`SEND`, `LOG`, `ENV ADD`, ...), which crashed qmaster (server JSV) or the client (client JSV). Each
 * such line is fed in a child process, so a crash is reported as a failure of that line instead of ending
 * the test.
 *
 * CS-3136, CS-3137, CS-3142, CS-3143: PARAM c_occasion set the checkpoint interval, the start time and the
 * deadline were sent with the month off by one, CMDARG<n> was lost for a job without arguments or for n equal
 * to the number of arguments, and a priority or binding amount that is not a number was taken as 0.
 *
 * CS-3218: the checkpoint interval was sent to the JSV as a time but parsed back as a date.
 *
 * CS-3220: a CMDARG index without an upper bound made the receiver create billions of arguments.
 *
 * CS-2194: -suspend_remote is a job attribute that is sent to the JSV and can be changed by it.
 *
 * CS-3421: `ENV ADD` / `ENV MOD` with an empty value, which the JSV libraries send as `ENV ADD NAME `, was taken
 * for a line without a value and the job was rejected. The variable has to be set to the empty string.
 *
 * CS-3415: qmaster discards what a JSV wrote before START and the PARAM, ENV and RESULT lines before STARTED,
 * and reads the answer of a job up to its RESULT line also after rejecting one of its lines. The answer is
 * therefore written to a pipe only after START arrived, and starts with STARTED.
 *
 * CS-3535: of several JSVs of one context only the first got the parts of a new URL, and a URL with an error
 * was stored, and jsv_do_verify() ignored that the update failed. CS-3536: a client JSV with a user was accepted, and an '@' inside the path split off a user.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <csignal>
#include <ctime>
#include <future>
#include <initializer_list>
#include <optional>
#include <string>
#include <thread>

#include <fcntl.h>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_JB.h"
#include "sgeobj/tom/ocs_tom_JSV.h"
#include "sgeobj/tom/ocs_tom_CF.h"
#include "sgeobj/tom/ocs_tom_CONF.h"
#include "uti/ocs_ProgName.h"
#include "uti/sge.h"
#include "uti/sge_time.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_ckpt.h"
#include "sgeobj/sge_jsv.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_jsv_script.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "ocs_test_model.h"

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

/**
 * @brief Create a temporary file holding some text, positioned at its start
 * @param text the content of the file
 * @return the open file, nullptr on error
 */
static FILE *
make_stream(const char *text) {
   FILE *fp = tmpfile();
   if (fp != nullptr) {
      fputs(text, fp);
      rewind(fp);
   }
   return fp;
}

/**
 * @brief Run one JSV conversation and return the text of the first error answer
 *
 * The JSV's stdin and stdout are pipes served by two threads that stand in for a script: one reads what
 * jsv_do_communication() sends, the other writes STARTED and the given lines once START has arrived, as a
 * script does (CS-3415). Its stderr is a temporary file with the given lines.
 *
 * @param out the lines the "script" writes to stdout after STARTED; a leading STARTED line is not repeated
 * @param err the lines the "script" writes to stderr
 * @param accepted set to the JSV_accept state after the conversation
 * @param job the job the PARAM lines modify (JSV_new_job), nullptr for none
 * @param errors set to the number of error answers, if not nullptr
 * @param context the context of the JSV, JSV_CONTEXT_CLIENT or a qmaster thread name for a server JSV
 * @param old_job the job the STARTED line sends the parameters of (JSV_old_job), nullptr for a job of
 *                user "user" and group "group"
 * @param sent receives what was sent to the JSV, if not nullptr
 * @return the text of the first error answer, "<none>" if there was none
 */
static std::string
communicate(const char *out, const char *err, bool *accepted, ocs::tom::ElementData *job = nullptr,
            int *errors = nullptr, const char *context = JSV_CONTEXT_CLIENT, ocs::tom::ElementData *old_job = nullptr,
            std::string *sent = nullptr) {
   auto jsv = ocs::tom::ElementPtr<ocs::tom::JSV>::create();
   jsv->set<JSV_name>("test");
   jsv->set<JSV_context>(context);
   jsv->set<JSV_command>("/no/such/jsv");
   jsv->set<JSV_pid>("-1");

   auto default_old_job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   default_old_job->set<JB_owner>("user");
   default_old_job->set<JB_group>("group");

   int in_fds[2];
   int out_fds[2];
   if (pipe(in_fds) != 0 || pipe(out_fds) != 0) {
      printf("cannot create the pipes of the test JSV\n");
      exit(1);
   }
   fcntl(out_fds[0], F_SETFL, O_NONBLOCK);
   FILE *fp_in = fdopen(in_fds[1], "w");
   FILE *fp_out = fdopen(out_fds[0], "r");
   FILE *fp_err = make_stream(err);
   if (fp_in == nullptr || fp_out == nullptr || fp_err == nullptr) {
      printf("cannot open the streams of the test JSV\n");
      exit(1);
   }

   const std::string answer = strncmp(out, "STARTED\n", 8) == 0 ? std::string(out) : "STARTED\n" + std::string(out);
   std::promise<void> start_seen;
   std::future<void> start_arrived = start_seen.get_future();
   std::string received;
   std::thread reader([&received, &start_seen, fd = in_fds[0]] {
      bool seen = false;
      char buffer[4096];
      ssize_t n;
      while ((n = read(fd, buffer, sizeof(buffer))) > 0 || (n < 0 && errno == EINTR)) {
         if (n > 0) {
            received.append(buffer, n);
         }
         if (!seen && received.find("START\n") != std::string::npos) {
            seen = true;
            start_seen.set_value();
         }
      }
      if (!seen) {
         start_seen.set_value();
      }
      close(fd);
   });
   std::thread writer([&answer, &start_arrived, fd = out_fds[1]] {
      start_arrived.wait();
      size_t done = 0;
      while (done < answer.size()) {
         const ssize_t n = write(fd, answer.data() + done, answer.size() - done);
         if (n > 0) {
            done += n;
         } else if (n < 0 && errno != EINTR) {
            // the conversation ended before the whole answer was read
            break;
         }
      }
      close(fd);
   });

   jsv->set<JSV_in>(fp_in);
   jsv->set<JSV_out>(fp_out);
   jsv->set<JSV_err>(fp_err);
   jsv->set<JSV_new_job>(job);
   jsv->set<JSV_old_job>(old_job != nullptr ? old_job : default_old_job.get().raw());

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   jsv_do_communication(*jsv, &alp);
   *accepted = jsv->get<JSV_accept>();

   std::string text = "<none>";
   int error_count = 0;
   if (alp) {
      for (const auto answer_line : *alp) {
         if (answer_line.get<AN_quality>() == ANSWER_QUALITY_ERROR) {
            if (error_count++ == 0) {
               text = answer_line.get<AN_text>() != nullptr ? answer_line.get<AN_text>() : "";
            }
         }
      }
   }
   if (errors != nullptr) {
      *errors = error_count;
   }

   jsv->set<JSV_in>(nullptr);
   jsv->set<JSV_out>(nullptr);
   jsv->set<JSV_err>(nullptr);
   jsv->set<JSV_new_job>(nullptr);
   jsv->set<JSV_old_job>(nullptr);
   // the reader ends with the end of the input, the writer at the latest when nobody reads any more
   fclose(fp_in);
   reader.join();
   fclose(fp_out);
   writer.join();
   fclose(fp_err);
   if (sent != nullptr) {
      *sent = received;
   }
   return text;
}

// ---------------------------------------------------------------------------
// jsv_do_communication()
// ---------------------------------------------------------------------------

/**
 * @brief The message of a rejecting RESULT line reaches the answer unchanged (CS-3138)
 */
static void
test_reject_message() {
   printf("\n--- RESULT STATE REJECT / REJECT_WAIT ---\n");
   bool accepted = true;

   std::string text = communicate("RESULT STATE REJECT 100%% done %d\n", "", &accepted);
   printf("      answer: \"%s\"\n", text.c_str());
   CHECK(1, "REJECT: the job is not accepted", !accepted);
   CHECK(2, "REJECT: the message is not used as a format", text == "100%% done %d");

   accepted = true;
   text = communicate("RESULT STATE REJECT_WAIT try again at 50%% %d\n", "", &accepted);
   printf("      answer: \"%s\"\n", text.c_str());
   CHECK(3, "REJECT_WAIT: the job is not accepted", !accepted);
   CHECK(4, "REJECT_WAIT: the message is not used as a format", text == "try again at 50%% %d");

   accepted = true;
   text = communicate("RESULT STATE REJECT\n", "", &accepted);
   CHECK(5, "REJECT without a message: the default message", text == MSG_JSV_REJECTED);

   accepted = false;
   text = communicate("RESULT STATE ACCEPT\n", "", &accepted);
   CHECK(6, "ACCEPT: the job is accepted without an error", accepted && text == "<none>");
}

/**
 * @brief A line the script writes to stderr reaches the answer unchanged (CS-3138)
 */
static void
test_stderr_line() {
   printf("\n--- stderr of the JSV ---\n");
   bool accepted = true;

   const std::string text = communicate("RESULT STATE ACCEPT\n", "error at 50%% %d\n", &accepted);
   printf("      answer: \"%s\"\n", text.c_str());
   CHECK(7, "a stderr line rejects the job", !accepted);
   CHECK(8, "the stderr line is not used as a format", text.find("error at 50%% %d") != std::string::npos);
}

/**
 * @brief A text of 'length' characters that shows where it was cut
 * @param length the number of characters
 * @return "0123456789" repeated, ending with "END"
 */
static std::string
long_text(const size_t length) {
   std::string text;
   while (text.size() < length - 3) {
      text.push_back(static_cast<char>('0' + text.size() % 10));
   }
   return text + "END";
}

/**
 * @brief Lines longer than the former 10000 character buffer arrive complete (CS-3208)
 */
static void
test_long_lines() {
   printf("\n--- lines longer than 10000 characters ---\n");
   const std::string message = long_text(20000);
   bool accepted = true;

   std::string text = communicate(("RESULT STATE REJECT " + message + "\n").c_str(), "", &accepted);
   printf("      answer: %zu characters\n", text.size());
   CHECK(9, "long REJECT: the job is not accepted", !accepted);
   CHECK(10, "long REJECT: the message arrives complete", text == message);

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   accepted = false;
   text = communicate(("PARAM A " + message + "\nRESULT STATE ACCEPT\n").c_str(), "", &accepted, job.get().raw());
   const char *account = job->get<JB_account>();
   CHECK(11, "long PARAM: the job is accepted without an error", accepted && text == "<none>");
   CHECK(12, "long PARAM: the value arrives complete", account != nullptr && message == account);

   accepted = true;
   int errors = 0;
   text = communicate("RESULT STATE ACCEPT\n", (message + "\n").c_str(), &accepted, nullptr, &errors);
   printf("      answer: %zu characters, %d error answer(s)\n", text.size(), errors);
   CHECK(13, "long stderr line: the job is rejected", !accepted);
   // the answer is the error log message, which the log buffer cuts to its size
   CHECK(14, "long stderr line: the line is read as one line",
         errors == 1 && text.find(message.substr(0, 4000)) != std::string::npos);
}

/**
 * @brief Empty lines and leading whitespace between the lines are skipped as before (CS-3208)
 */
static void
test_line_separation() {
   printf("\n--- empty lines and whitespace ---\n");
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   bool accepted = false;

   std::string text = communicate("\n\n  PARAM A acct\n\n \t\n   PARAM N name\n\nRESULT STATE ACCEPT\n\n", "",
                                  &accepted, job.get().raw());
   const char *account = job->get<JB_account>();
   const char *name = job->get<JB_job_name>();
   CHECK(15, "empty lines: the job is accepted without an error", accepted && text == "<none>");
   CHECK(16, "empty lines: both PARAM lines are applied",
         account != nullptr && strcmp(account, "acct") == 0 && name != nullptr && strcmp(name, "name") == 0);

   accepted = true;
   text = communicate("RESULT STATE ACCEPT\n", "\n\n  first error\n", &accepted);
   CHECK(17, "empty lines on stderr: the error line is read",
         !accepted && text.find("first error") != std::string::npos);
}

/**
 * @brief Feed one incomplete line in a child process and check the answer (CS-3139)
 *
 * The child runs the conversation and exits with 0 if the answer is as expected. A crash of the child,
 * the defect of the unfixed code, is reported with its signal.
 *
 * @param id the test number
 * @param out the lines the "script" writes to stdout
 * @param context the context of the JSV, JSV_CONTEXT_CLIENT or a qmaster thread name for a server JSV
 * @param expect_accepted whether the job has to be accepted
 * @param expect_text the expected text of the first error answer, "<none>" for none
 */
static void
check_incomplete_line(const int id, const char *out, const char *context, const bool expect_accepted,
                      const std::string &expect_text) {
   std::string label = "\"";
   for (const char *p = out; *p != '\0'; ++p) {
      label += (*p == '\n') ? std::string("\\n") : std::string(1, *p);
   }
   label += std::string("\" (") + context + ")";

   fflush(stdout);
   const pid_t pid = fork();
   if (pid == 0) {
      bool accepted = !expect_accepted;
      auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
      const std::string text = communicate(out, "", &accepted, job.get().raw(), nullptr, context);
      printf("      %s: answer \"%s\", %s\n", label.c_str(), text.c_str(), accepted ? "accepted" : "rejected");
      fflush(stdout);
      _exit(accepted == expect_accepted && text == expect_text ? 0 : 1);
   }

   int status = 0;
   if (pid < 0 || waitpid(pid, &status, 0) != pid) {
      printf("cannot run the child process of the test\n");
      exit(1);
   }
   if (WIFSIGNALED(status)) {
      printf("      %s: crashed with signal %d\n", label.c_str(), WTERMSIG(status));
   }
   CHECK(id, label.c_str(), WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

/**
 * @brief Incomplete protocol lines are answered as an error and do not crash (CS-3139)
 */
static void
test_incomplete_lines() {
   printf("\n--- incomplete protocol lines ---\n");
   const auto client = JSV_CONTEXT_CLIENT;
   // in qmaster the context is the name of the thread
   const auto server = "worker";
   const std::string send_error = std::string("got \"\" as object for SEND command");
   const std::string env_error = "\"ENV <null> <null> <null>\" is invalid\n";
   const std::string env_add_error = "\"ENV ADD <null> <null>\" is invalid\n";

   // SEND without the subcommand is rejected like an unknown subcommand
   check_incomplete_line(18, "SEND\n", client, false, send_error);
   check_incomplete_line(19, "SEND\n", server, false, send_error);
   // LOG without the level is logged like an unknown level, the conversation goes on
   check_incomplete_line(20, "LOG\nRESULT STATE ACCEPT\n", server, true, "<none>");
   check_incomplete_line(21, "LOG\nRESULT STATE ACCEPT\n", client, true, "<none>");
   // ENV without the modification or the variable is invalid
   check_incomplete_line(22, "ENV\n", client, false, env_error);
   check_incomplete_line(23, "ENV ADD\n", client, false, env_add_error);
   check_incomplete_line(24, "ENV MOD\n", server, false, "\"ENV MOD <null> <null>\" is invalid\n");
   check_incomplete_line(25, "ENV DEL\n", server, false, "\"ENV DEL <null> <null>\" is invalid\n");
   // a test result without the expected value turns off the check instead of crashing the next line
   check_incomplete_line(26, "PARAM __JSV_TEST_RESULT\nPARAM A acct\nRESULT STATE ACCEPT\n", client, true,
                         "<none>");
   check_incomplete_line(27, "ENV ADD __JSV_TEST_RESULT\nENV ADD X y\nRESULT STATE ACCEPT\n", client, true,
                         "<none>");
   // PARAM without the name is ignored like an unknown parameter
   check_incomplete_line(28, "PARAM\nRESULT STATE ACCEPT\n", client, true, "<none>");
   // RESULT without the subcommand or the state
   check_incomplete_line(29, "RESULT\n", client, false, "JSV got unknown command \"\"");
   check_incomplete_line(30, "RESULT STATE\n", server, false, "JSV sent unknown result \"\"");
   check_incomplete_line(31, "RESULT STATE BOGUS text\n", client, false, "JSV sent unknown result \"BOGUS\"");
   // a line of blanks only never reaches the dispatcher, ocs_read_line() skips it
   check_incomplete_line(32, "   \n \t \nRESULT STATE ACCEPT\n", server, true, "<none>");
}

/**
 * @brief PARAM c_occasion sets the checkpoint occasion, not the interval (CS-3136)
 */
static void
test_checkpoint_params() {
   printf("\n--- PARAM c_occasion ---\n");
   bool accepted = false;

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   std::string text = communicate("PARAM c_occasion sx\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(33, "c_occasion: the job is accepted without an error", accepted && text == "<none>");
   CHECK(34, "c_occasion: the occasion is set",
         job->get<JB_checkpoint_attr>() == static_cast<uint32_t>(sge_parse_checkpoint_attr("sx")));
   CHECK(35, "c_occasion: the interval is not touched", job->get<JB_checkpoint_interval>() == 0);

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM c_occasion sq\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(36, "c_occasion with an unknown letter is an error and sets nothing",
         text != "<none>" && job->get<JB_checkpoint_attr>() == 0 && job->get<JB_checkpoint_interval>() == 0);
}

/**
 * @brief The arguments of the job as one string, "<none>" for a job without an argument list
 * @param job the job
 * @return the arguments separated by commas
 */
static std::string
job_args(const ocs::tom::ConstElement<ocs::tom::JB> job) {
   const auto args = job.get<JB_job_args>();
   if (!args) {
      return "<none>";
   }
   std::string result;
   bool first = true;
   for (const auto arg : args) {
      if (!first) {
         result += ",";
      }
      first = false;
      result += arg.get<ST_name>() != nullptr ? arg.get<ST_name>() : "";
   }
   return result;
}

/**
 * @brief Add arguments to a job
 * @param job the job
 * @param args the arguments
 */
static void
set_job_args(const ocs::tom::Element<ocs::tom::JB> job, std::initializer_list<const char *> args) {
   auto list = ocs::tom::ListPtr<ocs::tom::ST>::create("");
   for (const char *arg : args) {
      list->emplace_back<ST_name>(arg);
   }
   job.set<JB_job_args>(std::move(list));
}

/**
 * @brief PARAM CMDARGS and CMDARG<n> change the arguments of the job (CS-3142)
 */
static void
test_cmdarg_params() {
   printf("\n--- PARAM CMDARGS / CMDARG<n> ---\n");
   bool accepted = false;

   // a job without arguments gets the arguments of the JSV
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   std::string text = communicate("PARAM CMDARGS 1\nPARAM CMDARG0 x\nRESULT STATE ACCEPT\n", "", &accepted,
                                  job.get().raw());
   printf("      arguments: %s\n", job_args(*job).c_str());
   CHECK(37, "job without arguments: CMDARGS and CMDARG0 are applied", accepted && job_args(*job) == "x");

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM CMDARG1 y\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   printf("      arguments: %s\n", job_args(*job).c_str());
   CHECK(38, "job without arguments: CMDARG1 alone adds two arguments", accepted && job_args(*job) == ",y");

   // n equal to the number of arguments appends one
   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_job_args(*job, {"a", "b"});
   text = communicate("PARAM CMDARG2 x\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   printf("      arguments: %s\n", job_args(*job).c_str());
   CHECK(39, "two arguments: CMDARG2 appends a third one", accepted && job_args(*job) == "a,b,x");

   // n beyond the end fills the gap with empty arguments
   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_job_args(*job, {"a"});
   text = communicate("PARAM CMDARG3 x\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   printf("      arguments: %s\n", job_args(*job).c_str());
   CHECK(40, "one argument: CMDARG3 creates exactly four", accepted && job_args(*job) == "a,,,x");

   // an existing argument is replaced, the count is unchanged
   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_job_args(*job, {"a", "b"});
   text = communicate("PARAM CMDARG0 x\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(41, "two arguments: CMDARG0 replaces the first one", accepted && job_args(*job) == "x,b");

   // CMDARGS shrinks the list
   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_job_args(*job, {"a", "b", "c"});
   text = communicate("PARAM CMDARGS 1\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(42, "three arguments: CMDARGS 1 keeps the first one", accepted && job_args(*job) == "a");
}

/**
 * @brief A CMDARG index or a CMDARGS count beyond any sane number of arguments is rejected (CS-3220)
 *
 * Before the fix CMDARG4000000000 made the receiver create four billion empty arguments, CMDARG4294967295 on a
 * job without arguments lost the value, and CMDARG followed by anything but digits was taken for CMDARGS.
 */
static void
test_cmdarg_limits() {
   printf("\n--- PARAM CMDARG<n> / CMDARGS out of range ---\n");
   bool accepted = true;

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_job_args(*job, {"a", "b"});
   std::string text = communicate("PARAM CMDARG4000000000 x\nRESULT STATE ACCEPT\n", "", &accepted,
                                  job.get().raw());
   printf("      answer: \"%s\", arguments: %s\n", text.c_str(), job_args(*job).c_str());
   CHECK(52, "CMDARG4000000000 is an error, the arguments are unchanged",
         text != "<none>" && job_args(*job) == "a,b");

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM CMDARG4294967295 x\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   printf("      answer: \"%s\", arguments: %s\n", text.c_str(), job_args(*job).c_str());
   CHECK(53, "CMDARG4294967295 on a job without arguments is an error, no arguments",
         text != "<none>" && job_args(*job) == "<none>");

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_job_args(*job, {"a", "b"});
   text = communicate("PARAM CMDARGx 1\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   printf("      answer: \"%s\", arguments: %s\n", text.c_str(), job_args(*job).c_str());
   CHECK(54, "CMDARGx is an error, not CMDARGS", text != "<none>" && job_args(*job) == "a,b");

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_job_args(*job, {"a", "b"});
   text = communicate("PARAM CMDARG1y z\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(55, "CMDARG1y is an error", text != "<none>" && job_args(*job) == "a,b");

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   set_job_args(*job, {"a", "b"});
   text = communicate("PARAM CMDARGS 4000000000\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   printf("      answer: \"%s\", arguments: %s\n", text.c_str(), job_args(*job).c_str());
   CHECK(56, "CMDARGS 4000000000 is an error, the arguments are unchanged",
         text != "<none>" && job_args(*job) == "a,b");

   // the limit itself is still accepted
   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM CMDARG262143 x\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   const auto args = job->get<JB_job_args>();
   CHECK(57, "CMDARG262143 is accepted and creates 262144 arguments",
         accepted && text == "<none>" && args && args.size() == 262144);
   text = communicate("PARAM CMDARG262144 x\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(58, "CMDARG262144 is an error", text != "<none>" && job->get<JB_job_args>().size() == 262144);
}

/**
 * @brief The seconds since the epoch of a local date and time
 * @param year the year
 * @param month the month, 1 for January
 * @param day the day of the month
 * @param hour the hour
 * @param minute the minute
 * @param second the second
 * @return the time
 */
static time_t
local_time(const int year, const int month, const int day, const int hour, const int minute, const int second) {
   struct tm tm{};
   tm.tm_year = year - 1900;
   tm.tm_mon = month - 1;
   tm.tm_mday = day;
   tm.tm_hour = hour;
   tm.tm_min = minute;
   tm.tm_sec = second;
   tm.tm_isdst = -1;
   return mktime(&tm);
}

/**
 * @brief The start time and the deadline reach the JSV with the right month and come back unchanged (CS-3137)
 */
static void
test_date_params() {
   printf("\n--- PARAM a / dl sent to the JSV ---\n");
   auto old_job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   old_job->set<JB_owner>("user");
   old_job->set<JB_group>("group");
   const time_t start = local_time(2026, 12, 1, 12, 0, 0);
   const time_t deadline = local_time(2027, 1, 15, 8, 30, 5);
   old_job->set<JB_execution_time>(sge_time_t_to_gmt64(start));
   old_job->set<JB_deadline>(sge_time_t_to_gmt64(deadline));

   bool accepted = false;
   std::string sent;
   std::string text = communicate("STARTED\nRESULT STATE ACCEPT\n", "", &accepted, nullptr, nullptr,
                                  JSV_CONTEXT_CLIENT, old_job.get().raw(), &sent);
   CHECK(43, "STARTED: the job is accepted without an error", accepted && text == "<none>");
   const bool a_ok = sent.find("PARAM a 202612011200.00\n") != std::string::npos;
   const bool dl_ok = sent.find("PARAM dl 202701150830.05\n") != std::string::npos;
   if (!a_ok || !dl_ok) {
      printf("      sent:\n%s", sent.c_str());
   }
   CHECK(44, "the start time is sent with its month, December as 12", a_ok);
   CHECK(45, "the deadline is sent with its month, January as 01", dl_ok);

   // a JSV that passes both values back unchanged leaves the job unchanged
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM a 202612011200.00\nPARAM dl 202701150830.05\nRESULT STATE ACCEPT\n", "", &accepted,
                      job.get().raw());
   CHECK(46, "the values passed back are accepted", accepted && text == "<none>");
   CHECK(47, "the start time passed back is the one sent",
         job->get<JB_execution_time>() == sge_time_t_to_gmt64(start));
   CHECK(48, "the deadline passed back is the one sent", job->get<JB_deadline>() == sge_time_t_to_gmt64(deadline));
}

/**
 * @brief The checkpoint interval is sent as a time and read back as one (CS-3218)
 *
 * Before the fix c_interval was parsed as a date, so the value the JSV was sent was rejected when it came back.
 */
static void
test_checkpoint_interval() {
   printf("\n--- PARAM c_interval ---\n");
   auto old_job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   old_job->set<JB_owner>("user");
   old_job->set<JB_group>("group");
   old_job->set<JB_checkpoint_interval>(3725);

   bool accepted = false;
   std::string sent;
   std::string text = communicate("STARTED\nRESULT STATE ACCEPT\n", "", &accepted, nullptr, nullptr,
                                  JSV_CONTEXT_CLIENT, old_job.get().raw(), &sent);
   const bool sent_ok = sent.find("PARAM c_interval 01:02:05\n") != std::string::npos;
   if (!sent_ok) {
      printf("      sent:\n%s", sent.c_str());
   }
   CHECK(59, "the checkpoint interval is sent as hh:mm:ss", sent_ok);

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM c_interval 01:02:05\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   printf("      answer: \"%s\", interval: %u\n", text.c_str(), job->get<JB_checkpoint_interval>());
   CHECK(60, "the interval passed back unchanged is the one sent",
         accepted && text == "<none>" && job->get<JB_checkpoint_interval>() == 3725);

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM c_interval 00:05:00\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(61, "c_interval 00:05:00 is 300 seconds",
         accepted && text == "<none>" && job->get<JB_checkpoint_interval>() == 300);

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM c_interval 600\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(62, "c_interval 600 is 600 seconds, as with qsub -c",
         accepted && text == "<none>" && job->get<JB_checkpoint_interval>() == 600);

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM c_interval 5x\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(63, "c_interval 5x is an error", text != "<none>" && job->get<JB_checkpoint_interval>() == 0);
}

/**
 * @brief A priority or a binding amount that is not a number is rejected (CS-3143)
 */
static void
test_number_params() {
   printf("\n--- PARAM p / bamount that are not a number ---\n");
   bool accepted = true;

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   std::string text = communicate("PARAM p abc\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   printf("      answer: \"%s\"\n", text.c_str());
   CHECK(49, "priority abc is an error", text != "<none>");

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM bamount abc\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   printf("      answer: \"%s\"\n", text.c_str());
   CHECK(50, "binding amount abc is an error", text != "<none>");

   job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM p -10\nPARAM bamount 2\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(51, "priority -10 and binding amount 2 are accepted", accepted && text == "<none>");
}

/**
 * @brief -suspend_remote is sent to the JSV when it was specified and can be changed by it (CS-2194)
 */
static void
test_suspend_remote() {
   printf("\n--- PARAM suspend_remote ---\n");
   auto old_job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   old_job->set<JB_owner>("user");
   old_job->set<JB_group>("group");

   bool accepted = false;
   std::string sent;
   communicate("STARTED\nRESULT STATE ACCEPT\n", "", &accepted, nullptr, nullptr, JSV_CONTEXT_CLIENT,
               old_job.get().raw(), &sent);
   CHECK(64, "a job without -suspend_remote sends no PARAM suspend_remote",
         sent.find("PARAM suspend_remote") == std::string::npos);

   ocs_job_set_suspend_remote(*old_job, ocs::Ternary::Yes);
   communicate("STARTED\nRESULT STATE ACCEPT\n", "", &accepted, nullptr, nullptr, JSV_CONTEXT_CLIENT,
               old_job.get().raw(), &sent);
   const bool sent_ok = sent.find("PARAM suspend_remote y\n") != std::string::npos;
   if (!sent_ok) {
      printf("      sent:\n%s", sent.c_str());
   }
   CHECK(65, "-suspend_remote yes is sent as PARAM suspend_remote y", sent_ok);

   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->set<JB_type>(JOB_TYPE_QRSH);
   std::string text = communicate("PARAM suspend_remote n\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(66, "PARAM suspend_remote n sets no",
         accepted && text == "<none>" && ocs_job_get_suspend_remote(*job) == ocs::Ternary::No);

   text = communicate("PARAM suspend_remote y\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(67, "PARAM suspend_remote y sets yes",
         accepted && text == "<none>" && ocs_job_get_suspend_remote(*job) == ocs::Ternary::Yes);

   text = communicate("PARAM suspend_remote\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   CHECK(68, "deleting the parameter makes it not specified",
         accepted && text == "<none>" && ocs_job_get_suspend_remote(*job) == ocs::Ternary::Unset);

   ocs_job_set_suspend_remote(*job, ocs::Ternary::Yes);
   text = communicate("PARAM suspend_remote maybe\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw());
   printf("      answer: \"%s\"\n", text.c_str());
   CHECK(69, "PARAM suspend_remote maybe is an error and leaves the value unchanged",
         text != "<none>" && ocs_job_get_suspend_remote(*job) == ocs::Ternary::Yes);

   auto batch_job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   text = communicate("PARAM suspend_remote y\nRESULT STATE ACCEPT\n", "", &accepted, batch_job.get().raw());
   CHECK(70, "a batch job accepts PARAM suspend_remote y but does not store it",
         accepted && text == "<none>" && ocs_job_get_suspend_remote(*batch_job) == ocs::Ternary::Unset);
}

/**
 * @brief The value of an environment variable of a job, "<unset>" if the job has no such variable
 * @param job the job
 * @param name the name of the variable
 * @return the value, "<null>" for a variable without a value
 */
static std::string
job_env(const ocs::tom::ConstElement<ocs::tom::JB> job, const char *name) {
   const auto env_list = job.get<JB_env_list>();
   if (!env_list) {
      return "<unset>";
   }
   const auto var = env_list.find_first<VA_variable>(name);
   if (!var) {
      return "<unset>";
   }
   return var.get<VA_value>() != nullptr ? var.get<VA_value>() : "<null>";
}

/**
 * @brief Create a job with one environment variable
 * @param name the name of the variable
 * @param value its value
 * @return the job
 */
static ocs::tom::ElementPtr<ocs::tom::JB>
job_with_env(const char *name, const char *value) {
   auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
   job->emplace_back_in<JB_env_list, VA_variable>(name).set<VA_value>(value);
   return job;
}

/**
 * @brief ENV ADD and ENV MOD with an empty value set the variable to the empty string (CS-3421)
 *
 * The JSV libraries send an empty value as "ENV ADD NAME " with a trailing blank; a raw JSV may leave out the
 * blank. Both were rejected as a line without a value. ENV DEL still takes no value, a nonempty value is
 * still set as it is.
 */
static void
test_env_empty_value() {
   printf("\n--- ENV ADD / MOD with an empty value ---\n");
   const auto server = "worker";
   bool accepted = false;

   for (const char *context : {JSV_CONTEXT_CLIENT, server}) {
      const std::string where = std::string(" (") + context + ")";
      const bool is_client = strcmp(context, JSV_CONTEXT_CLIENT) == 0;
      const int id = is_client ? 71 : 79;

      auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
      std::string text = communicate("ENV ADD FOO \nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw(), nullptr,
                                     context);
      printf("      answer: \"%s\", FOO: \"%s\"\n", text.c_str(), job_env(*job, "FOO").c_str());
      CHECK(id, ("\"ENV ADD FOO \" sets FOO to the empty string" + where).c_str(),
            accepted && text == "<none>" && job_env(*job, "FOO").empty());

      job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
      text = communicate("ENV ADD FOO\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw(), nullptr, context);
      CHECK(id + 1, ("\"ENV ADD FOO\" without the blank sets FOO to the empty string" + where).c_str(),
            accepted && text == "<none>" && job_env(*job, "FOO").empty());

      job = job_with_env("FOO", "bar");
      text = communicate("ENV MOD FOO \nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw(), nullptr, context);
      printf("      answer: \"%s\", FOO: \"%s\"\n", text.c_str(), job_env(*job, "FOO").c_str());
      CHECK(id + 2, ("\"ENV MOD FOO \" sets an existing FOO to the empty string" + where).c_str(),
            accepted && text == "<none>" && job_env(*job, "FOO").empty());

      job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
      text = communicate("ENV MOD FOO\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw(), nullptr, context);
      CHECK(id + 3, ("\"ENV MOD FOO\" adds a missing FOO with the empty value" + where).c_str(),
            accepted && text == "<none>" && job_env(*job, "FOO").empty());

      job = job_with_env("FOO", "bar");
      text = communicate("ENV DEL FOO\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw(), nullptr, context);
      CHECK(id + 4, ("\"ENV DEL FOO\" removes FOO" + where).c_str(),
            accepted && text == "<none>" && job_env(*job, "FOO") == "<unset>");

      job = job_with_env("FOO", "bar");
      text = communicate("ENV DEL FOO x\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw(), nullptr, context);
      printf("      answer: \"%s\"\n", text.c_str());
      CHECK(id + 5, ("\"ENV DEL FOO x\" with a value is still invalid and keeps FOO" + where).c_str(),
            text == "\"ENV DEL FOO x\" is invalid\n" && job_env(*job, "FOO") == "bar");

      job = job_with_env("FOO", "bar");
      text = communicate("ENV ADD BAR a b\nENV MOD FOO c\nRESULT STATE ACCEPT\n", "", &accepted, job.get().raw(),
                         nullptr, context);
      CHECK(id + 6, ("a nonempty value is set as it is" + where).c_str(),
            accepted && text == "<none>" && job_env(*job, "BAR") == "a b" && job_env(*job, "FOO") == "c");

      // the test mode of the JSV expects the empty ADD to be accepted
      job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
      text = communicate("ENV ADD __JSV_TEST_RESULT 11\nENV ADD FOO \nENV MOD FOO\nRESULT STATE ACCEPT\n", "",
                         &accepted, job.get().raw(), nullptr, context);
      printf("      answer: \"%s\"\n", text.c_str());
      CHECK(id + 7, ("test mode: the empty ADD and MOD are expected to be accepted" + where).c_str(),
            accepted && text == "<none>" && job_env(*job, "FOO").empty());
   }
}

/**
 * @brief How a JSV URL is split into type, user and path, pinned as the dstring form split it (CS-3463)
 *
 * The path `none` passes the check for an executable file, so the split can be checked without one.
 * CS-3536: a client JSV with a user is refused, and a ':' or '@' inside the path is no separator.
 *
 * @return nothing
 */
static void
test_url_parse() {
   printf("\n--- ocs_jsv_url_parse ---\n");

   /**
    * @brief Parse a URL in the qmaster context
    * @param url the URL
    * @param type receives the type
    * @param user receives the user
    * @param path receives the path
    * @return what ocs_jsv_url_parse() returned
    */
   const auto parse = [](const char *url, std::optional<std::string> &type, std::optional<std::string> &user,
                         std::string &path) {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      return ocs_jsv_url_parse(url, &answer_list, type, user, path, false);
   };

   {
      std::optional<std::string> type, user;
      std::string path;
      CHECK(87, "a bare path has neither type nor user",
            parse("none", type, user, path) && !type && !user && path == "none");
   }
   {
      std::optional<std::string> type, user;
      std::string path;
      CHECK(88, "type, user and path, trailing blanks stripped",
            parse("script :root @none ", type, user, path) && type == "script" && user == "root" && path == "none");
   }
   {
      std::optional<std::string> type, user;
      std::string path;
      CHECK(89, "a separator at the start of its part gives no type and no user",
            parse(":@none", type, user, path) && !type && !user && path == "none");
   }
   {
      std::optional<std::string> type, user;
      std::string path;
      CHECK(90, "a type other than script is refused", !parse("lib:none", type, user, path) && type == "lib");
   }
   {
      std::optional<std::string> type, user;
      std::string path = "old";
      CHECK(91, "nullptr parses nothing and succeeds", parse(nullptr, type, user, path) && path == "old");
   }
   {
      // CS-3536: the error message alone did not reject the URL
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      std::optional<std::string> type, user;
      std::string path;
      const bool ok = ocs_jsv_url_parse("script:root@none", &answer_list, type, user, path, true);
      CHECK(92, "a client JSV with a user is refused", !ok && answer_list_has_error(&answer_list));
   }
   {
      std::optional<std::string> type, user;
      std::string path;
      CHECK(93, "a server JSV with type, user and absolute path",
            parse("script:root@/bin/sh", type, user, path) && type == "script" && user == "root" &&
            path == "/bin/sh");
   }
   {
      // CS-3536: an '@' or ':' behind the first '/' is part of the path
      char dir_template[] = "/tmp/test_sgeobj_jsv_XXXXXX";
      const char *dir = mkdtemp(dir_template);
      const std::string sub = std::string{dir != nullptr ? dir : "/nonexistent"} + "/a:b@c";
      const std::string script = sub + "/x";
      bool created = false;
      if (dir != nullptr && mkdir(sub.c_str(), 0700) == 0) {
         if (FILE *fp = fopen(script.c_str(), "w"); fp != nullptr) {
            fputs("#!/bin/sh\n", fp);
            fclose(fp);
            created = chmod(script.c_str(), 0700) == 0;
         }
      }
      std::optional<std::string> type, user;
      std::string path;
      CHECK(94, "a ':' and an '@' inside the path give neither type nor user",
            created && parse(script.c_str(), type, user, path) && !type && !user && path == script);
      unlink(script.c_str());
      rmdir(sub.c_str());
      if (dir != nullptr) {
         rmdir(dir);
      }
   }
}

/**
 * @brief Every JSV of a context gets the parts of a new URL, a URL with an error changes none (CS-3535)
 *
 * Only the first JSV of the context got type, user and command, the others kept no command. The result of
 * the parse was not checked, so a URL with an error was stored all the same. The JSVs are never started.
 *
 * @return nothing
 */
static void
test_list_update() {
   printf("\n--- jsv_list_update ---\n");
   const char *context = "test_list_update";
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   const bool added = jsv_list_add("first", context, &answer_list, "/bin/sh") &&
                      jsv_list_add("second", context, &answer_list, "/bin/sh");
   CHECK(95, "two JSVs in one context", added && ocs_jsv_list_describe(context).size() == 2);

   const bool updated = jsv_list_update("jsv", context, &answer_list, "script:root@/bin/true");
   auto described = ocs_jsv_list_describe(context);
   for (const auto &line : described) {
      printf("      %s\n", line.c_str());
   }
   CHECK(96, "a new URL reaches every JSV of the context",
         updated && described.size() == 2 && described[0] == "script root /bin/true" &&
         described[1] == "script root /bin/true");

   answer_list.reset();
   const bool refused = !jsv_list_update("jsv", context, &answer_list, "/no/such/jsv");
   described = ocs_jsv_list_describe(context);
   CHECK(97, "a URL with an error is reported and changes no JSV",
         refused && answer_list_has_error(&answer_list) && described.size() == 2 &&
         described[0] == "script root /bin/true" && described[1] == "script root /bin/true");

   jsv_list_remove("first", context);
   jsv_list_remove("second", context);
   CHECK(98, "the JSVs of the context are removed", ocs_jsv_list_describe(context).empty());
}

/**
 * @brief Set the server JSV URL of the master configuration
 * @param url the URL, the value of `url` in `jsv_params`
 * @return true if merge_configuration() accepted the configuration
 */
static bool
set_server_jsv_url(const std::string &url) {
   auto conf = ocs::tom::ElementPtr<ocs::tom::CONF>::create();
   conf->set<CONF_name>(ocs::tom::Host(SGE_GLOBAL_NAME));
   const auto entry = conf->emplace_back_in<CONF_entries, CF_name>("jsv_params");
   entry.set<CF_value>(("url=" + url).c_str());
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;
   return merge_configuration(&answer_list, QMASTER, "/tmp", *conf, {}).first == 0;
}

/**
 * @brief Whether an answer list holds a text
 * @param answer_list the answer list
 * @param text the text to look for
 * @return true if an answer contains @p text
 */
static bool
answer_contains(const ocs::tom::ListPtr<ocs::tom::AN> &answer_list, const std::string &text) {
   if (answer_list) {
      for (const auto answer : *answer_list) {
         if (answer.get<AN_text>() != nullptr && strstr(answer.get<AN_text>(), text.c_str()) != nullptr) {
            return true;
         }
      }
   }
   return false;
}

/**
 * @brief A server JSV that cannot be updated to the configured URL rejects the job (CS-3535)
 *
 * The result of jsv_list_update() was ignored: with a URL that cannot be parsed the job was verified by the
 * JSV of the former URL, or accepted without any JSV when none was registered yet. No JSV is started here,
 * the update fails before.
 *
 * @return nothing
 */
static void
test_verify_update_fails() {
   printf("\n--- jsv_do_verify: the configured URL cannot be used ---\n");
   const char *context = "test_verify_update";
   char dir_template[] = "/tmp/test_sgeobj_jsv_XXXXXX";
   const char *dir = mkdtemp(dir_template);
   const std::string old_script = std::string{dir != nullptr ? dir : "/nonexistent"} + "/old_jsv";
   const std::string missing = std::string{dir != nullptr ? dir : "/nonexistent"} + "/no_such_jsv";
   const std::string reason = "is either not a file or not executeable";
   const std::string rejected = "cannot be updated to the configured JSV URL";

   // no JSV registered yet, the configured URL names no script: the job must not pass without a JSV
   {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
      const bool configured = set_server_jsv_url(missing);
      const bool accepted = jsv_do_verify(context, job, &answer_list, false);
      CHECK(99, "no JSV yet and a URL without a script: the job is rejected with the reason",
            configured && !accepted && answer_contains(answer_list, reason) &&
            answer_contains(answer_list, rejected) && ocs_jsv_list_describe(context).empty());
   }

   // a JSV is registered, then the configured URL changes to one without a script
   {
      bool created = false;
      if (dir != nullptr) {
         if (FILE *fp = fopen(old_script.c_str(), "w"); fp != nullptr) {
            fputs("#!/bin/sh\n", fp);
            fclose(fp);
            created = chmod(old_script.c_str(), 0700) == 0;
         }
      }
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      const bool registered = created && jsv_list_add("jsv", context, &answer_list, old_script.c_str());
      // the former script is gone as well, so the JSV of the former URL cannot be started by mistake
      unlink(old_script.c_str());
      answer_list.reset();

      auto job = ocs::tom::ElementPtr<ocs::tom::JB>::create();
      const bool configured = set_server_jsv_url(missing);
      const bool accepted = jsv_do_verify(context, job, &answer_list, false);
      const auto described = ocs_jsv_list_describe(context);
      CHECK(100, "a registered JSV and a new URL without a script: the job is rejected with the reason",
            registered && configured && !accepted && answer_contains(answer_list, reason) &&
            answer_contains(answer_list, rejected));
      CHECK(101, "the JSV keeps the former URL", described.size() == 1 && described[0] == "- - " + old_script);
   }

   jsv_list_remove("jsv", context);
   set_server_jsv_url("none");
   if (dir != nullptr) {
      rmdir(dir);
   }
}

/**
 * @brief Entry point
 * @return 0 when every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   ocs::module_test::install_gcs_model();
   // a conversation can end before the test JSV wrote its whole answer
   signal(SIGPIPE, SIG_IGN);
   // the client context takes the timeout from the environment, not from the qmaster configuration
   setenv("SGE_JSV_TIMEOUT", "5", 1);

   test_reject_message();
   test_stderr_line();
   test_long_lines();
   test_line_separation();
   test_incomplete_lines();
   test_checkpoint_params();
   test_cmdarg_params();
   test_cmdarg_limits();
   test_date_params();
   test_checkpoint_interval();
   test_number_params();
   test_suspend_remote();
   test_env_empty_value();
   test_url_parse();
   test_list_update();
   test_verify_update_fails();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
