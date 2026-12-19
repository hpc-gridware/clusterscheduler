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
 * @brief Unit tests for the scheduler messages of `libs/sched/schedd_message.cc`
 *
 * schedd_mes_add(), schedd_mes_add_join() and schedd_mes_add_global() format the text of a message id with its
 * arguments. With an answer list (`qalter -w v`) the text goes into it, prefixed with the job. A text and its log
 * line are bounded by MAXMSGLEN, as they have always been (CS-3463 keeps the bound while it takes the dstring
 * buffers out). The tests pin the texts and the bound.
 */

#include <cstdio>
#include <cstring>
#include <string>

#include "uti/sge_rmon_macros.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/tom/ocs_tom_AN.h"
#include "tom/ocs_List.h"
#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_RUE.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_UU.h"

#include "rapidjson/stringbuffer.h"

#include "schedd_message.h"
#include "sge_resource_utilization.h"
#include "sge_sharetree_printing.h"
#include "sge_schedd_text.h"

#include "ocs_test_model.h"

static int failures = 0;

/**
 * @brief Record the outcome of one check
 * @param id   the test id, printed with the outcome
 * @param what what was checked
 * @param ok   whether it held
 */
static void
check(const char *id, const char *what, const bool ok) {
   if (ok) {
      printf("ok    [%s] %s\n", id, what);
   } else {
      printf("FAIL  [%s] %s\n", id, what);
      failures++;
   }
}

/**
 * @brief The text of the only answer in a list
 * @param answers the answer list
 * @return the text, or "<none>" unless the list holds exactly one answer
 */
static std::string
only_text(const ocs::tom::ListPtr<ocs::tom::AN> &answers) {
   if (!answers || answers->size() != 1) {
      return "<none>";
   }
   const char *text = answers->front().get<AN_text>();
   return text != nullptr ? text : "<null>";
}

/**
 * @brief Compare a text with the expected one and print both if they differ
 * @param got      the text
 * @param expected the expected text
 * @return true if they are equal
 */
static bool
same(const std::string &got, const std::string &expected) {
   if (got != expected) {
      printf("      expected \"%s\"\n      got      \"%s\"\n", expected.c_str(), got.c_str());
      return false;
   }
   return true;
}

/**
 * @brief Short messages are formatted whole
 */
static void
test_short_messages() {
   ocs::tom::ListPtr<ocs::tom::AN> answers;
   schedd_mes_add(&answers, false, 17, SCHEDD_INFO_HASNOPERMISSION_SS, "advance reservation", "42");
   check("T01", "a job message names the job",
         same(only_text(answers), "Job 17 has no permission for advance reservation \"42\""));
   answers.reset();

   schedd_mes_add(&answers, false, 0, SCHEDD_INFO_HASNOPERMISSION_SS, "advance reservation", "42");
   check("T02", "a message without a job is about \"your job\"",
         same(only_text(answers), "Your job has no permission for advance reservation \"42\""));
   answers.reset();

   schedd_mes_add_global(&answers, false, SCHEDD_INFO_HASNOPERMISSION_SS, "advance reservation", "42");
   check("T03", "a global message is the text alone",
         same(only_text(answers), "has no permission for advance reservation \"42\""));
   answers.reset();
}

/**
 * @brief A message and its log line are bounded by MAXMSGLEN
 *
 * "(-l <request>) cannot run at host <host> because <reason>" is longer than MAXMSGLEN with three arguments of
 * 150 characters, which the format cuts to 100 each.
 */
static void
test_bound() {
   const std::string request(150, 'r');
   const std::string host(150, 'h');
   const std::string reason(150, 'b');

   char full[1024];
   snprintf(full, sizeof(full), sge_schedd_text(SCHEDD_INFO_CANNOTRUNATHOST_SSS), request.c_str(), host.c_str(),
            reason.c_str());
   const std::string text = full;
   check("T10", "the whole text is longer than MAXMSGLEN", text.size() >= MAXMSGLEN);

   ocs::tom::ListPtr<ocs::tom::AN> answers;
   schedd_mes_add_global(&answers, false, SCHEDD_INFO_CANNOTRUNATHOST_SSS, request.c_str(), host.c_str(),
                         reason.c_str());
   check("T11", "a global message is cut at MAXMSGLEN - 1 characters",
         same(only_text(answers), text.substr(0, MAXMSGLEN - 1)));
   answers.reset();

   schedd_mes_add(&answers, false, 17, SCHEDD_INFO_CANNOTRUNATHOST_SSS, request.c_str(), host.c_str(),
                  reason.c_str());
   check("T12", "the log line of a job message is cut at MAXMSGLEN - 1 characters, after the job",
         same(only_text(answers), ("Job 17 " + text.substr(0, MAXMSGLEN - 1)).substr(0, MAXMSGLEN - 1)));
   answers.reset();
}

/**
 * @brief The text of the current utilization of a resource (CS-3463)
 *
 * Pins what ocs_utilization_append() writes into the classic reporting file: the `%f` text of
 * RUE_utilized_now, appended, and nothing for an empty handle.
 */
static void
test_utilization_text() {
   auto rue = ocs::tom::ElementPtr<ocs::tom::RUE>::create();
   rue->set<RUE_name>("slots");
   rue->set<RUE_utilized_now>(2.5);

   std::string text = "slots=";
   check("U01", "the utilization is appended as %f", same(ocs_utilization_append(text, *rue), "slots=2.500000"));
   text = "x";
   check("U02", "an empty handle appends nothing",
         same(ocs_utilization_append(text, ocs::tom::ConstElement<ocs::tom::RUE>()), "x"));
}

/**
 * @brief The text and the JSON form of the share tree dump (CS-3463)
 *
 * A root with two leaves, one standing for a known user, printed with a field selection that leaves
 * out the times and the computed shares, so the text is fixed. Pins the header, the node names
 * (the root is "/", its children "/<name>"), the user of a leaf, the delimiters, appending to what the
 * string held, the selection by node names and the JSON lines.
 */
static void
test_sharetree_print() {
   auto tree = ocs::tom::ListPtr<ocs::tom::STN>::create("sharetree");
   auto root = tree->emplace_back<STN_name>("Root");
   root.set<STN_shares>(1);
   root.emplace_back_in<STN_children, STN_name>("user1").set<STN_shares>(10);
   root.emplace_back_in<STN_children, STN_name>("other").set<STN_shares>(20);

   auto users = ocs::tom::ListPtr<ocs::tom::UU>::create("users");
   users->emplace_back<UU_name>("user1");
   auto projects = ocs::tom::ListPtr<ocs::tom::PR>::create("projects");
   auto usersets = ocs::tom::ListPtr<ocs::tom::US>::create("usersets");

   format_t format;
   format.name_format = true;
   format.format_times = false;
   format.delim = ";";
   format.line_delim = "\n";
   format.rec_delim = "\n";
   format.str_format = "%s";
   format.field_names = "node_name,user_name,project_name,shares";
   format.line_prefix = nullptr;

   std::string text = "x";
   ocs_sharetree_print_hdr_append(text, &format);
   check("S01", "the header names the selected fields and is appended",
         same(text, "xnode_name;user_name;project_name;shares;\n\n"));

   // CS-3515: the printing works on a copy, which it changes
   auto snapshot = ocs_sharetree_snapshot(*tree, *users, *projects, *usersets);
   text = "x";
   ocs_sharetree_print_append(text, snapshot, true, false, nullptr, &format);
   check("S02", "every node, the root as /, a leaf with its user, appended",
         same(text, "xnode_name=/;user_name=;project_name=;shares=1;\n"
                    "node_name=/user1;user_name=user1;project_name=;shares=10;\n"
                    "node_name=/other;user_name=;project_name=;shares=20;\n"));

   const char *names[] = {"/other", nullptr};
   format.name_format = false;
   format.line_prefix = "sharelog";
   text.clear();
   snapshot = ocs_sharetree_snapshot(*tree, *users, *projects, *usersets);
   ocs_sharetree_print_append(text, snapshot, true, false, names, &format);
   check("S03", "only the named node, without field names, with the line prefix",
         same(text, "sharelog/other;;;20;\n"));

   rapidjson::StringBuffer json;
   format.field_names = "node_name,shares";
   snapshot = ocs_sharetree_snapshot(*tree, *users, *projects, *usersets);
   ocs_sharetree_print_json(json, snapshot, true, false, nullptr, &format);
   const std::string json_text = json.GetString();
   check("S04", "one JSON object per node and line",
         json_text.find("\"type\":\"sharelog\",\"node_name\":\"/\",\"shares\":1}\n{") != std::string::npos &&
            json_text.find("\"node_name\":\"/user1\",\"shares\":10}\n{") != std::string::npos &&
            json_text.ends_with("\"node_name\":\"/other\",\"shares\":20}"));
}

/**
 * @brief Run the tests
 * @return 0 if all checks held, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_sched_messages");

   ocs::module_test::install_gcs_model();

   test_short_messages();
   test_bound();
   test_utilization_text();
   test_sharetree_print();

   printf("\n%s: %d failure(s)\n", failures == 0 ? "PASSED" : "FAILED", failures);
   DRETURN(failures == 0 ? 0 : 1);
}
