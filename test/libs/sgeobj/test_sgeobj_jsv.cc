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
 * CS-3137: the start time (`a`) and the deadline (`dl`) were sent to the JSV with `tm_mon`, which counts the
 * months from 0, so the JSV saw the previous month. The tests check the text sent and that the values passed
 * back unchanged keep the job's timestamps.
 *
 * CS-3136: PARAM c_occasion set the checkpoint interval instead of the checkpoint occasion.
 *
 * CS-3218: the checkpoint interval was sent to the JSV as a time but parsed back as a date.
 *
 * CS-3142: CMDARG<n> was lost for a job without arguments or for n equal to the number of arguments.
 *
 * CS-3220: a CMDARG index without an upper bound made the receiver create billions of arguments.
 *
 * CS-3421: `ENV ADD` / `ENV MOD` with an empty value, which the JSV libraries send as `ENV ADD NAME `, was taken
 * for a line without a value and the job was rejected. The variable has to be set to the empty string.
 *
 * CS-3415: qmaster discards what a JSV wrote before START and the PARAM, ENV and RESULT lines before STARTED,
 * and reads the answer of a job up to its RESULT line also after rejecting one of its lines. The answer is
 * therefore written to a pipe only after START arrived, and starts with STARTED.
 *
 * CS-3536: a client JSV with a user was accepted, and an '@' inside the path split off a user.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <csignal>
#include <ctime>
#include <future>
#include <initializer_list>
#include <string>
#include <thread>

#include <fcntl.h>

#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "cull/cull.h"
#include "sgeobj/cull/sge_all_listsL.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_ckpt.h"
#include "sgeobj/sge_jsv.h"
#include "sgeobj/sge_jsv_script.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "uti/sge_dstring.h"
#include "uti/sge_time.h"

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
communicate(const char *out, const char *err, bool *accepted, lListElem *job = nullptr, int *errors = nullptr,
            const char *context = JSV_CONTEXT_CLIENT, lListElem *old_job = nullptr, std::string *sent = nullptr) {
   lListElem *jsv = lCreateElem(JSV_Type);
   lSetString(jsv, JSV_name, "test");
   lSetString(jsv, JSV_context, context);
   lSetString(jsv, JSV_command, "/no/such/jsv");
   lSetString(jsv, JSV_pid, "-1");

   lListElem *default_old_job = lCreateElem(JB_Type);
   lSetString(default_old_job, JB_owner, "user");
   lSetString(default_old_job, JB_group, "group");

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

   lSetRef(jsv, JSV_in, fp_in);
   lSetRef(jsv, JSV_out, fp_out);
   lSetRef(jsv, JSV_err, fp_err);
   lSetRef(jsv, JSV_new_job, job);
   lSetRef(jsv, JSV_old_job, old_job != nullptr ? old_job : default_old_job);

   lList *alp = nullptr;
   jsv_do_communication(jsv, &alp);
   *accepted = lGetBool(jsv, JSV_accept);

   std::string text = "<none>";
   int error_count = 0;
   const lListElem *answer_line;
   for_each_ep(answer_line, alp) {
      if (lGetUlong(answer_line, AN_quality) == ANSWER_QUALITY_ERROR) {
         if (error_count++ == 0) {
            text = lGetString(answer_line, AN_text) != nullptr ? lGetString(answer_line, AN_text) : "";
         }
      }
   }
   if (errors != nullptr) {
      *errors = error_count;
   }
   lFreeList(&alp);

   lSetRef(jsv, JSV_in, nullptr);
   lSetRef(jsv, JSV_out, nullptr);
   lSetRef(jsv, JSV_err, nullptr);
   lSetRef(jsv, JSV_new_job, nullptr);
   lSetRef(jsv, JSV_old_job, nullptr);
   lFreeElem(&jsv);
   lFreeElem(&default_old_job);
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

   lListElem *job = lCreateElem(JB_Type);
   accepted = false;
   text = communicate(("PARAM A " + message + "\nRESULT STATE ACCEPT\n").c_str(), "", &accepted, job);
   const char *account = lGetString(job, JB_account);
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
   lFreeElem(&job);
}

/**
 * @brief Empty lines and leading whitespace between the lines are skipped as before (CS-3208)
 */
static void
test_line_separation() {
   printf("\n--- empty lines and whitespace ---\n");
   lListElem *job = lCreateElem(JB_Type);
   bool accepted = false;

   std::string text = communicate("\n\n  PARAM A acct\n\n \t\n   PARAM N name\n\nRESULT STATE ACCEPT\n\n", "",
                                  &accepted, job);
   const char *account = lGetString(job, JB_account);
   const char *name = lGetString(job, JB_job_name);
   CHECK(15, "empty lines: the job is accepted without an error", accepted && text == "<none>");
   CHECK(16, "empty lines: both PARAM lines are applied",
         account != nullptr && strcmp(account, "acct") == 0 && name != nullptr && strcmp(name, "name") == 0);

   accepted = true;
   text = communicate("RESULT STATE ACCEPT\n", "\n\n  first error\n", &accepted);
   CHECK(17, "empty lines on stderr: the error line is read",
         !accepted && text.find("first error") != std::string::npos);
   lFreeElem(&job);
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
      lListElem *job = lCreateElem(JB_Type);
      const std::string text = communicate(out, "", &accepted, job, nullptr, context);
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
   const std::string send_error = "got \"\" as object for SEND command";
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

   lListElem *job = lCreateElem(JB_Type);
   std::string text = communicate("PARAM c_occasion sx\nRESULT STATE ACCEPT\n", "", &accepted, job);
   CHECK(33, "c_occasion: the job is accepted without an error", accepted && text == "<none>");
   CHECK(34, "c_occasion: the occasion is set",
         lGetUlong(job, JB_checkpoint_attr) == static_cast<u_long32>(sge_parse_checkpoint_attr("sx")));
   CHECK(35, "c_occasion: the interval is not touched", lGetUlong(job, JB_checkpoint_interval) == 0);
   lFreeElem(&job);

   job = lCreateElem(JB_Type);
   text = communicate("PARAM c_occasion sq\nRESULT STATE ACCEPT\n", "", &accepted, job);
   CHECK(36, "c_occasion with an unknown letter is an error and sets nothing",
         text != "<none>" && lGetUlong(job, JB_checkpoint_attr) == 0 && lGetUlong(job, JB_checkpoint_interval) == 0);
   lFreeElem(&job);
}

/**
 * @brief The arguments of the job as one string, "<none>" for a job without an argument list
 * @param job the job
 * @return the arguments separated by commas
 */
static std::string
job_args(const lListElem *job) {
   const lList *args = lGetList(job, JB_job_args);
   if (args == nullptr) {
      return "<none>";
   }
   std::string result;
   bool first = true;
   const lListElem *arg;
   for_each_ep(arg, args) {
      if (!first) {
         result += ",";
      }
      first = false;
      result += lGetString(arg, ST_name) != nullptr ? lGetString(arg, ST_name) : "";
   }
   return result;
}

/**
 * @brief Create a job with the given arguments
 * @param args the arguments
 * @return the new job, to be freed by the caller
 */
static lListElem *
job_with_args(std::initializer_list<const char *> args) {
   lListElem *job = lCreateElem(JB_Type);
   lList *list = nullptr;
   for (const char *arg : args) {
      lAddElemStr(&list, ST_name, arg, ST_Type);
   }
   lSetList(job, JB_job_args, list);
   return job;
}

/**
 * @brief PARAM CMDARGS and CMDARG<n> change the arguments of the job (CS-3142)
 */
static void
test_cmdarg_params() {
   printf("\n--- PARAM CMDARGS / CMDARG<n> ---\n");
   bool accepted = false;

   // a job without arguments gets the arguments of the JSV
   lListElem *job = lCreateElem(JB_Type);
   std::string text = communicate("PARAM CMDARGS 1\nPARAM CMDARG0 x\nRESULT STATE ACCEPT\n", "", &accepted, job);
   printf("      arguments: %s\n", job_args(job).c_str());
   CHECK(37, "job without arguments: CMDARGS and CMDARG0 are applied", accepted && job_args(job) == "x");
   lFreeElem(&job);

   job = lCreateElem(JB_Type);
   text = communicate("PARAM CMDARG1 y\nRESULT STATE ACCEPT\n", "", &accepted, job);
   printf("      arguments: %s\n", job_args(job).c_str());
   CHECK(38, "job without arguments: CMDARG1 alone adds two arguments", accepted && job_args(job) == ",y");
   lFreeElem(&job);

   // n equal to the number of arguments appends one
   job = job_with_args({"a", "b"});
   text = communicate("PARAM CMDARG2 x\nRESULT STATE ACCEPT\n", "", &accepted, job);
   printf("      arguments: %s\n", job_args(job).c_str());
   CHECK(39, "two arguments: CMDARG2 appends a third one", accepted && job_args(job) == "a,b,x");
   lFreeElem(&job);

   // n beyond the end fills the gap with empty arguments
   job = job_with_args({"a"});
   text = communicate("PARAM CMDARG3 x\nRESULT STATE ACCEPT\n", "", &accepted, job);
   printf("      arguments: %s\n", job_args(job).c_str());
   CHECK(40, "one argument: CMDARG3 creates exactly four", accepted && job_args(job) == "a,,,x");
   lFreeElem(&job);

   // an existing argument is replaced, the count is unchanged
   job = job_with_args({"a", "b"});
   text = communicate("PARAM CMDARG0 x\nRESULT STATE ACCEPT\n", "", &accepted, job);
   CHECK(41, "two arguments: CMDARG0 replaces the first one", accepted && job_args(job) == "x,b");
   lFreeElem(&job);

   // CMDARGS shrinks the list
   job = job_with_args({"a", "b", "c"});
   text = communicate("PARAM CMDARGS 1\nRESULT STATE ACCEPT\n", "", &accepted, job);
   CHECK(42, "three arguments: CMDARGS 1 keeps the first one", accepted && job_args(job) == "a");
   lFreeElem(&job);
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

   lListElem *job = job_with_args({"a", "b"});
   std::string text = communicate("PARAM CMDARG4000000000 x\nRESULT STATE ACCEPT\n", "", &accepted, job);
   printf("      answer: \"%s\", arguments: %s\n", text.c_str(), job_args(job).c_str());
   CHECK(52, "CMDARG4000000000 is an error, the arguments are unchanged", text != "<none>" && job_args(job) == "a,b");
   lFreeElem(&job);

   job = lCreateElem(JB_Type);
   text = communicate("PARAM CMDARG4294967295 x\nRESULT STATE ACCEPT\n", "", &accepted, job);
   printf("      answer: \"%s\", arguments: %s\n", text.c_str(), job_args(job).c_str());
   CHECK(53, "CMDARG4294967295 on a job without arguments is an error, no arguments",
         text != "<none>" && job_args(job) == "<none>");
   lFreeElem(&job);

   job = job_with_args({"a", "b"});
   text = communicate("PARAM CMDARGx 1\nRESULT STATE ACCEPT\n", "", &accepted, job);
   printf("      answer: \"%s\", arguments: %s\n", text.c_str(), job_args(job).c_str());
   CHECK(54, "CMDARGx is an error, not CMDARGS", text != "<none>" && job_args(job) == "a,b");
   lFreeElem(&job);

   job = job_with_args({"a", "b"});
   text = communicate("PARAM CMDARG1y z\nRESULT STATE ACCEPT\n", "", &accepted, job);
   CHECK(55, "CMDARG1y is an error", text != "<none>" && job_args(job) == "a,b");
   lFreeElem(&job);

   job = job_with_args({"a", "b"});
   text = communicate("PARAM CMDARGS 4000000000\nRESULT STATE ACCEPT\n", "", &accepted, job);
   printf("      answer: \"%s\", arguments: %s\n", text.c_str(), job_args(job).c_str());
   CHECK(56, "CMDARGS 4000000000 is an error, the arguments are unchanged",
         text != "<none>" && job_args(job) == "a,b");
   lFreeElem(&job);

   // the limit itself is still accepted
   job = lCreateElem(JB_Type);
   text = communicate("PARAM CMDARG262143 x\nRESULT STATE ACCEPT\n", "", &accepted, job);
   CHECK(57, "CMDARG262143 is accepted and creates 262144 arguments",
         accepted && text == "<none>" && lGetNumberOfElem(lGetList(job, JB_job_args)) == 262144);
   text = communicate("PARAM CMDARG262144 x\nRESULT STATE ACCEPT\n", "", &accepted, job);
   CHECK(58, "CMDARG262144 is an error",
         text != "<none>" && lGetNumberOfElem(lGetList(job, JB_job_args)) == 262144);
   lFreeElem(&job);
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
   lListElem *old_job = lCreateElem(JB_Type);
   lSetString(old_job, JB_owner, "user");
   lSetString(old_job, JB_group, "group");
   const time_t start = local_time(2026, 12, 1, 12, 0, 0);
   const time_t deadline = local_time(2027, 1, 15, 8, 30, 5);
   // both are stored as microseconds since the epoch
   lSetUlong64(old_job, JB_execution_time, sge_time_t_to_gmt64(start));
   lSetUlong64(old_job, JB_deadline, sge_time_t_to_gmt64(deadline));

   bool accepted = false;
   std::string sent;
   std::string text = communicate("STARTED\nRESULT STATE ACCEPT\n", "", &accepted, nullptr, nullptr,
                                  JSV_CONTEXT_CLIENT, old_job, &sent);
   CHECK(43, "STARTED: the job is accepted without an error", accepted && text == "<none>");
   const bool a_ok = sent.find("PARAM a 202612011200.00\n") != std::string::npos;
   const bool dl_ok = sent.find("PARAM dl 202701150830.05\n") != std::string::npos;
   if (!a_ok || !dl_ok) {
      printf("      sent:\n%s", sent.c_str());
   }
   CHECK(44, "the start time is sent with its month, December as 12", a_ok);
   CHECK(45, "the deadline is sent with its month, January as 01", dl_ok);

   // a JSV that passes both values back unchanged leaves the job unchanged
   lListElem *job = lCreateElem(JB_Type);
   text = communicate("PARAM a 202612011200.00\nPARAM dl 202701150830.05\nRESULT STATE ACCEPT\n", "", &accepted,
                      job);
   CHECK(46, "the values passed back are accepted", accepted && text == "<none>");
   CHECK(47, "the start time passed back is the one sent",
         lGetUlong64(job, JB_execution_time) == sge_time_t_to_gmt64(start));
   CHECK(48, "the deadline passed back is the one sent",
         lGetUlong64(job, JB_deadline) == sge_time_t_to_gmt64(deadline));
   lFreeElem(&job);
   lFreeElem(&old_job);
}

/**
 * @brief The checkpoint interval is sent as a time and read back as one (CS-3218)
 *
 * Before the fix c_interval was parsed as a date, so the value the JSV was sent was rejected when it came back.
 */
static void
test_checkpoint_interval() {
   printf("\n--- PARAM c_interval ---\n");
   lListElem *old_job = lCreateElem(JB_Type);
   lSetString(old_job, JB_owner, "user");
   lSetString(old_job, JB_group, "group");
   lSetUlong(old_job, JB_checkpoint_interval, 3725);

   bool accepted = false;
   std::string sent;
   std::string text = communicate("STARTED\nRESULT STATE ACCEPT\n", "", &accepted, nullptr, nullptr,
                                  JSV_CONTEXT_CLIENT, old_job, &sent);
   const bool sent_ok = sent.find("PARAM c_interval 01:02:05\n") != std::string::npos;
   if (!sent_ok) {
      printf("      sent:\n%s", sent.c_str());
   }
   CHECK(59, "the checkpoint interval is sent as hh:mm:ss", sent_ok);
   lFreeElem(&old_job);

   lListElem *job = lCreateElem(JB_Type);
   text = communicate("PARAM c_interval 01:02:05\nRESULT STATE ACCEPT\n", "", &accepted, job);
   printf("      answer: \"%s\", interval: " sge_u32 "\n", text.c_str(), lGetUlong(job, JB_checkpoint_interval));
   CHECK(60, "the interval passed back unchanged is the one sent",
         accepted && text == "<none>" && lGetUlong(job, JB_checkpoint_interval) == 3725);
   lFreeElem(&job);

   job = lCreateElem(JB_Type);
   text = communicate("PARAM c_interval 00:05:00\nRESULT STATE ACCEPT\n", "", &accepted, job);
   CHECK(61, "c_interval 00:05:00 is 300 seconds",
         accepted && text == "<none>" && lGetUlong(job, JB_checkpoint_interval) == 300);
   lFreeElem(&job);

   job = lCreateElem(JB_Type);
   text = communicate("PARAM c_interval 600\nRESULT STATE ACCEPT\n", "", &accepted, job);
   CHECK(62, "c_interval 600 is 600 seconds, as with qsub -c",
         accepted && text == "<none>" && lGetUlong(job, JB_checkpoint_interval) == 600);
   lFreeElem(&job);

   job = lCreateElem(JB_Type);
   text = communicate("PARAM c_interval 5x\nRESULT STATE ACCEPT\n", "", &accepted, job);
   CHECK(63, "c_interval 5x is an error", text != "<none>" && lGetUlong(job, JB_checkpoint_interval) == 0);
   lFreeElem(&job);
}

/**
 * @brief The value of an environment variable of a job, "<unset>" if the job has no such variable
 * @param job the job (JB_Type)
 * @param name the name of the variable
 * @return the value, "<null>" for a variable without a value
 */
static std::string
job_env(const lListElem *job, const char *name) {
   const lListElem *var = lGetElemStr(lGetList(job, JB_env_list), VA_variable, name);
   if (var == nullptr) {
      return "<unset>";
   }
   const char *value = lGetString(var, VA_value);
   return value != nullptr ? value : "<null>";
}

/**
 * @brief Create a job with one environment variable
 * @param name the name of the variable
 * @param value its value
 * @return the job (JB_Type), to be freed by the caller
 */
static lListElem *
job_with_env(const char *name, const char *value) {
   lListElem *job = lCreateElem(JB_Type);
   lListElem *var = lAddSubStr(job, VA_variable, name, JB_env_list, VA_Type);
   lSetString(var, VA_value, value);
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
   const char *const server = "worker";
   bool accepted = false;

   for (const char *context : {JSV_CONTEXT_CLIENT, server}) {
      const std::string where = std::string(" (") + context + ")";
      const bool is_client = strcmp(context, JSV_CONTEXT_CLIENT) == 0;
      const int id = is_client ? 71 : 79;

      lListElem *job = lCreateElem(JB_Type);
      std::string text = communicate("ENV ADD FOO \nRESULT STATE ACCEPT\n", "", &accepted, job, nullptr, context);
      printf("      answer: \"%s\", FOO: \"%s\"\n", text.c_str(), job_env(job, "FOO").c_str());
      CHECK(id, ("\"ENV ADD FOO \" sets FOO to the empty string" + where).c_str(),
            accepted && text == "<none>" && job_env(job, "FOO").empty());
      lFreeElem(&job);

      job = lCreateElem(JB_Type);
      text = communicate("ENV ADD FOO\nRESULT STATE ACCEPT\n", "", &accepted, job, nullptr, context);
      CHECK(id + 1, ("\"ENV ADD FOO\" without the blank sets FOO to the empty string" + where).c_str(),
            accepted && text == "<none>" && job_env(job, "FOO").empty());
      lFreeElem(&job);

      job = job_with_env("FOO", "bar");
      text = communicate("ENV MOD FOO \nRESULT STATE ACCEPT\n", "", &accepted, job, nullptr, context);
      printf("      answer: \"%s\", FOO: \"%s\"\n", text.c_str(), job_env(job, "FOO").c_str());
      CHECK(id + 2, ("\"ENV MOD FOO \" sets an existing FOO to the empty string" + where).c_str(),
            accepted && text == "<none>" && job_env(job, "FOO").empty());
      lFreeElem(&job);

      job = lCreateElem(JB_Type);
      text = communicate("ENV MOD FOO\nRESULT STATE ACCEPT\n", "", &accepted, job, nullptr, context);
      CHECK(id + 3, ("\"ENV MOD FOO\" adds a missing FOO with the empty value" + where).c_str(),
            accepted && text == "<none>" && job_env(job, "FOO").empty());
      lFreeElem(&job);

      job = job_with_env("FOO", "bar");
      text = communicate("ENV DEL FOO\nRESULT STATE ACCEPT\n", "", &accepted, job, nullptr, context);
      CHECK(id + 4, ("\"ENV DEL FOO\" removes FOO" + where).c_str(),
            accepted && text == "<none>" && job_env(job, "FOO") == "<unset>");
      lFreeElem(&job);

      job = job_with_env("FOO", "bar");
      text = communicate("ENV DEL FOO x\nRESULT STATE ACCEPT\n", "", &accepted, job, nullptr, context);
      printf("      answer: \"%s\"\n", text.c_str());
      CHECK(id + 5, ("\"ENV DEL FOO x\" with a value is still invalid and keeps FOO" + where).c_str(),
            text == "\"ENV DEL FOO x\" is invalid\n" && job_env(job, "FOO") == "bar");
      lFreeElem(&job);

      job = job_with_env("FOO", "bar");
      text = communicate("ENV ADD BAR a b\nENV MOD FOO c\nRESULT STATE ACCEPT\n", "", &accepted, job, nullptr,
                         context);
      CHECK(id + 6, ("a nonempty value is set as it is" + where).c_str(),
            accepted && text == "<none>" && job_env(job, "BAR") == "a b" && job_env(job, "FOO") == "c");
      lFreeElem(&job);

      // the test mode of the JSV expects the empty ADD to be accepted
      job = lCreateElem(JB_Type);
      text = communicate("ENV ADD __JSV_TEST_RESULT 11\nENV ADD FOO \nENV MOD FOO\nRESULT STATE ACCEPT\n", "",
                         &accepted, job, nullptr, context);
      printf("      answer: \"%s\"\n", text.c_str());
      CHECK(id + 7, ("test mode: the empty ADD and MOD are expected to be accepted" + where).c_str(),
            accepted && text == "<none>" && job_env(job, "FOO").empty());
      lFreeElem(&job);
   }
}


/**
 * @brief Parse a JSV URL into strings
 *
 * @param url the URL
 * @param in_client whether the URL is the one of a client JSV
 * @param[out] type receives the type, "<null>" if the URL has none
 * @param[out] user receives the user, "<null>" if the URL has none
 * @param[out] path receives the path, "<null>" if the URL has none
 * @param[out] has_error receives whether the answer list holds an error
 * @return what jsv_url_parse() returned
 */
static bool
ocs_parse_url(const char *const url, const bool in_client, std::string &type, std::string &user, std::string &path,
              bool &has_error) {
   dstring input = DSTRING_INIT;
   dstring d_type = DSTRING_INIT;
   dstring d_user = DSTRING_INIT;
   dstring d_path = DSTRING_INIT;
   lList *answer_list = nullptr;
   sge_dstring_copy_string(&input, url);
   const bool ok = jsv_url_parse(&input, &answer_list, &d_type, &d_user, &d_path, in_client);
   const auto to_string = [](const dstring *const d) {
      const char *const s = sge_dstring_get_string(d);
      return std::string{s != nullptr ? s : "<null>"};
   };
   type = to_string(&d_type);
   user = to_string(&d_user);
   path = to_string(&d_path);
   has_error = answer_list_has_error(&answer_list);
   lFreeList(&answer_list);
   sge_dstring_free(&input);
   sge_dstring_free(&d_type);
   sge_dstring_free(&d_user);
   sge_dstring_free(&d_path);
   return ok;
}

/**
 * @brief A client JSV with a user is refused, a ':' or '@' inside the path is no separator (CS-3536)
 *
 * The path `none` passes the check for an executable file, so the split can be checked without one.
 *
 * @return nothing
 */
static void
test_url_parse() {
   printf("\n--- JSV URL parsing ---\n");
   std::string type, user, path;
   bool has_error = false;

   // the error message alone did not reject the URL
   bool ok = ocs_parse_url("script:root@none", true, type, user, path, has_error);
   CHECK(92, "a client JSV with a user is refused", !ok && has_error);

   ok = ocs_parse_url("script:root@none", false, type, user, path, has_error);
   CHECK(93, "a server JSV with type, user and path",
         ok && !has_error && type == "script" && user == "root" && path == "none");

   ok = ocs_parse_url("script:root@/bin/sh", false, type, user, path, has_error);
   CHECK(94, "a server JSV with type, user and absolute path",
         ok && !has_error && type == "script" && user == "root" && path == "/bin/sh");

   // an '@' or ':' behind the first '/' is part of the path
   char dir_template[] = "/tmp/test_sgeobj_jsv_XXXXXX";
   const char *const dir = mkdtemp(dir_template);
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
   ok = created && ocs_parse_url(script.c_str(), false, type, user, path, has_error);
   CHECK(95, "a ':' and an '@' inside the path give neither type nor user",
         ok && !has_error && type == "<null>" && user == "<null>" && path == script);
   unlink(script.c_str());
   rmdir(sub.c_str());
   if (dir != nullptr) {
      rmdir(dir);
   }
}

/**
 * @brief Entry point
 * @return 0 when every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   lInit(nmv);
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
   test_env_empty_value();
   test_url_parse();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
