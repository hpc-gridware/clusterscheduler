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
#include <latch>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "uti/ocs_string_format.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/ocs_ShareTree.h"
#include "sgeobj/ocs_ShareTreeIndex.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_usage.h"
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
#include "sgeee.h"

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
   auto snapshot = ocs_sharetree_snapshot(*tree, *users, *projects, *usersets, ocs::tom::ConstList<ocs::tom::JB>());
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
   snapshot = ocs_sharetree_snapshot(*tree, *users, *projects, *usersets, ocs::tom::ConstList<ocs::tom::JB>());
   ocs_sharetree_print_append(text, snapshot, true, false, names, &format);
   check("S03", "only the named node, without field names, with the line prefix",
         same(text, "sharelog/other;;;20;\n"));

   rapidjson::StringBuffer json;
   format.field_names = "node_name,shares";
   snapshot = ocs_sharetree_snapshot(*tree, *users, *projects, *usersets, ocs::tom::ConstList<ocs::tom::JB>());
   ocs_sharetree_print_json(json, snapshot, true, false, nullptr, &format);
   const std::string json_text = json.GetString();
   check("S04", "one JSON object per node and line",
         json_text.find("\"type\":\"sharelog\",\"node_name\":\"/\",\"shares\":1}\n{") != std::string::npos &&
            json_text.find("\"node_name\":\"/user1\",\"shares\":10}\n{") != std::string::npos &&
            json_text.ends_with("\"node_name\":\"/other\",\"shares\":20}"));
}

/**
 * @brief Compute the node fields of a share tree as the share tree tick did up to CS-3513
 *
 * The steps of sge_sharetree_tick_handler() before CS-3513, one index search per active array task, on the
 * tree given, and calc_node_usage() with the time of the tick and a decay list as the tick called it, right after
 * the decay had stamped the users and projects with that time. The usage weights and the compensation factor are
 * the ones given, because the test has no scheduler configuration to read them from.
 *
 * @param root the root of the tree, its node fields are set
 * @param users the users, their usage time stamp is @p now
 * @param projects the projects, their usage time stamp is @p now
 * @param jobs the jobs
 * @param decay_list the decay list
 * @param now the time of the tick
 * @param config the usage weights and the compensation factor
 * @return nothing
 */
static void
ocs_test_tick_reference(const ocs::tom::Element<ocs::tom::STN> root, const ocs::tom::List<ocs::tom::UU> users,
                        const ocs::tom::List<ocs::tom::PR> projects, const ocs::tom::ConstList<ocs::tom::JB> jobs,
                        const ocs::tom::ConstList<ocs::tom::UA> decay_list, const uint64_t now,
                        const ocs::ShareTreeUsageConfig &config) {
   sge_init_share_tree_nodes(root);
   ocs::ShareTree::set_node_project_flag(root, projects);
   ocs::ShareTreeIndex index(root);
   for (const auto job : jobs) {
      for (const auto ja_task : job.get<JB_ja_tasks>()) {
         const u_long status = ja_task.get<JAT_status>();
         const u_long state = ja_task.get<JAT_state>();
         const bool active = (status & (JRUNNING | JMIGRATING | JTRANSFERING)) != 0 &&
                             (state & (JSUSPENDED | JSUSPENDED_ON_THRESHOLD)) == 0;
         if (!active || (job.get<JB_owner>() == nullptr && job.get<JB_project>() == nullptr)) {
            continue;
         }
         const auto leaf = index.search(job.get<JB_owner>(), job.get<JB_project>()).first;
         if (leaf) {
            leaf.set<STN_job_ref_count>(leaf.get<STN_job_ref_count>() + 1);
            leaf.set<STN_active_job_ref_count>(leaf.get<STN_active_job_ref_count>() + 1);
         }
      }
   }
   update_job_ref_count(root);
   update_active_job_ref_count(root);
   root.set<STN_m_share>(1.0);
   calculate_m_shares(root);
   ocs::ShareTree::calc_node_usage(root, users, projects, decay_list, now, nullptr, static_cast<u_long>(-1), &config);
   ocs_calc_node_targets(root, root, config.compensation_factor);
}

/**
 * @brief Add a job with array tasks of the given status and state to a job list
 * @param jobs the job list
 * @param number the job number
 * @param owner the owner, nullptr for none
 * @param project the project, nullptr for none
 * @param tasks the status and the state of each array task
 * @return nothing
 */
static void
ocs_test_add_job(const ocs::tom::List<ocs::tom::JB> jobs, const uint32_t number, const char *owner,
                 const char *project, const std::vector<std::pair<uint32_t, uint32_t>> &tasks) {
   const auto job = jobs.emplace_back<JB_job_number>(number);
   job.set<JB_owner>(owner);
   job.set<JB_project>(project);
   uint32_t task_number = 1;
   for (const auto &[status, state] : tasks) {
      const auto ja_task = job.emplace_back_in<JB_ja_tasks, JAT_task_number>(task_number++);
      ja_task.set<JAT_status>(status);
      ja_task.set<JAT_state>(state);
   }
}

/**
 * @brief The share tree report computes the job counts and target shares as the share tree tick did (CS-3513)
 *
 * Up to CS-3513 the tick computed STN_job_ref_count, STN_m_share and STN_adjusted_current_proportion in the master
 * share tree and the report copied them; now the report computes them on its copy. The test computes them with
 * the steps of the old tick on another copy and compares what the report prints for each node, including the
 * node of a user below a default node, which is a copy of the default node.
 */
static void
test_sharetree_targets() {
   auto tree = ocs::tom::ListPtr<ocs::tom::STN>::create("sharetree");
   const auto root = tree->emplace_back<STN_name>("Root");
   root.set<STN_shares>(1);
   root.emplace_back_in<STN_children, STN_name>("user1").set<STN_shares>(10);
   root.emplace_back_in<STN_children, STN_name>("user2").set<STN_shares>(20);
   const auto project = root.emplace_back_in<STN_children, STN_name>("prj1");
   project.set<STN_shares>(30);
   project.emplace_back_in<STN_children, STN_name>("default").set<STN_shares>(5);
   root.emplace_back_in<STN_children, STN_name>("default").set<STN_shares>(7);
   root.emplace_back_in<STN_children, STN_name>("idle").set<STN_shares>(40);

   // the usage as the decay of the last tick left it, stamped with the time of that tick
   const uint64_t tick_time = 1'800'000'000'000'000;
   auto users = ocs::tom::ListPtr<ocs::tom::UU>::create("users");
   const double cpu[] = {100.0, 400.0, 50.0};
   int i = 0;
   for (const char *name : {"user1", "user2", "user3"}) {
      const auto user = users->emplace_back<UU_name>(name);
      user.emplace_back_in<UU_usage, UA_name>(USAGE_ATTR_CPU).set<UA_value>(cpu[i++]);
      user.set<UU_usage_time_stamp>(tick_time);
   }
   auto projects = ocs::tom::ListPtr<ocs::tom::PR>::create("projects");
   const auto prj1 = projects->emplace_back<PR_name>("prj1");
   prj1.emplace_back_in<PR_usage, UA_name>(USAGE_ATTR_CPU).set<UA_value>(70.0);
   prj1.set<PR_usage_time_stamp>(tick_time);
   auto decay_list = ocs::tom::ListPtr<ocs::tom::UA>::create("decay list");
   decay_list->emplace_back<UA_name>(USAGE_ATTR_CPU).set<UA_value>(0.5);
   auto usersets = ocs::tom::ListPtr<ocs::tom::US>::create("usersets");

   auto jobs = ocs::tom::ListPtr<ocs::tom::JB>::create("jobs");
   ocs_test_add_job(*jobs, 1, "user1", nullptr, {{JRUNNING, 0}, {JRUNNING, 0}, {JIDLE, 0}});
   ocs_test_add_job(*jobs, 2, "user2", nullptr, {{JRUNNING, JSUSPENDED}, {JTRANSFERING, 0}});
   ocs_test_add_job(*jobs, 3, "user3", "prj1", {{JRUNNING, 0}});
   ocs_test_add_job(*jobs, 4, "user4", nullptr, {{JMIGRATING, 0}, {JRUNNING, JSUSPENDED_ON_THRESHOLD}});
   ocs_test_add_job(*jobs, 5, "user1", nullptr, {{JRUNNING, 0}});
   ocs_test_add_job(*jobs, 6, nullptr, nullptr, {{JRUNNING, 0}});

   ocs::ShareTreeUsageConfig config;
   config.usage_weight_list = ocs::tom::ListPtr<ocs::tom::UA>::create("usage weights");
   config.usage_weight_list->emplace_back<UA_name>(USAGE_ATTR_CPU).set<UA_value>(1.0);
   config.compensation_factor = 2.0;

   auto reference = tree->clone("reference");
   auto reference_users = users->clone("reference users");
   auto reference_projects = projects->clone("reference projects");
   ocs_test_tick_reference(reference->front(), *reference_users, *reference_projects, *jobs, *decay_list, tick_time,
                           config);

   format_t format;
   format.name_format = false;
   format.format_times = false;
   format.delim = ";";
   format.line_delim = "\n";
   format.rec_delim = "";
   format.str_format = "%s";
   format.field_names = "job_count,long_target_share,short_target_share";
   format.line_prefix = nullptr;

   // the expected lines, in the order of the tree; the user below a default node has the values of that node
   std::string expected;
   const auto append = [&expected](const ocs::tom::ConstElement<ocs::tom::STN> node) {
      ocs::uti::sprintf_append(expected, "%u;%f;%f;\n", node.get<STN_job_ref_count>(), node.get<STN_m_share>(),
                               node.get<STN_adjusted_current_proportion>());
   };
   const auto ref_root = reference->front();
   const auto ref_children = ref_root.get<STN_children>();
   const auto ref_project_default = ref_children.find_first<STN_name>("prj1").get<STN_children>().front();
   append(ref_root);
   append(ref_children.find_first<STN_name>("user1"));
   append(ref_children.find_first<STN_name>("user2"));
   append(ref_children.find_first<STN_name>("prj1"));
   append(ref_project_default);
   append(ref_project_default);
   append(ref_children.find_first<STN_name>("default"));
   append(ref_children.find_first<STN_name>("idle"));

   auto snapshot = ocs_sharetree_snapshot(*tree, *users, *projects, *usersets, *jobs);
   snapshot.usage_config.usage_weight_list = config.usage_weight_list->clone("usage weights");
   snapshot.usage_config.compensation_factor = config.compensation_factor;
   const char *names[] = {"/", "/user1", "/user2", "/prj1", "/prj1/default", "/prj1/default/user3", "/default",
                          "/idle", nullptr};
   std::string text;
   ocs_sharetree_print_append(text, snapshot, true, false, names, &format);

   check("G01", "the active tasks are counted per owner and project, one entry per pair",
         snapshot.active_tasks.size() == 4);
   check("G02", "job counts, long and short term target shares are the ones of the old share tree tick",
         same(text, expected));
   check("G03", "the counts reach the root: 3 of user1, 1 of user2, 1 below prj1, 1 on the default node",
         ref_root.get<STN_job_ref_count>() == 6);
   check("G04", "the input tree is not changed", tree->front().get<STN_job_ref_count>() == 0);
}

/**
 * @brief The objects of a share tree report for test_sharetree_print_concurrent()
 */
struct ocs_test_sharetree_objects {
   ocs::tom::ListPtr<ocs::tom::STN> tree;    ///< The share tree
   ocs::tom::ListPtr<ocs::tom::UU> users;    ///< The users
   ocs::tom::ListPtr<ocs::tom::PR> projects; ///< The projects
   ocs::tom::ListPtr<ocs::tom::US> usersets; ///< The usersets
   ocs::tom::ListPtr<ocs::tom::JB> jobs;     ///< The jobs, for the job counts and the target shares
};

/**
 * @brief Build a share tree with users that have usage and jobs, its names and values depending on a seed
 *
 * The shares grow with the square of the position of a node, and the usage, the usage time stamps and the
 * number of running tasks with the seed, so that two trees of different seeds differ in every printed field
 * but project_name, in every leaf.
 *
 * @param prefix put in front of every user name, so that two trees have no name in common
 * @param seed scales the shares, the usage and the time stamps; two trees of different seeds have different values
 * @return the objects
 */
static ocs_test_sharetree_objects
ocs_test_sharetree_build(const std::string &prefix, const uint32_t seed) {
   ocs_test_sharetree_objects objects{ocs::tom::ListPtr<ocs::tom::STN>::create("sharetree"),
                                      ocs::tom::ListPtr<ocs::tom::UU>::create("users"),
                                      ocs::tom::ListPtr<ocs::tom::PR>::create("projects"),
                                      ocs::tom::ListPtr<ocs::tom::US>::create("usersets"),
                                      ocs::tom::ListPtr<ocs::tom::JB>::create("jobs")};
   auto root = objects.tree->emplace_back<STN_name>("Root");
   root.set<STN_shares>(seed);
   auto group = root.emplace_back_in<STN_children, STN_name>((prefix + "group").c_str());
   group.set<STN_shares>(seed * seed);
   for (uint32_t i = 1; i <= 8; i++) {
      const std::string name = prefix + "user" + std::to_string(i);
      auto parent = i % 2 == 0 ? group : root;
      parent.emplace_back_in<STN_children, STN_name>(name.c_str()).set<STN_shares>(seed + i * i);
      auto user = objects.users->emplace_back<UU_name>(name.c_str());
      user.set<UU_usage_time_stamp>(1000000ULL * (seed * 100 + i));
      user.emplace_back_in<UU_usage, UA_name>(USAGE_ATTR_CPU).set<UA_value>(seed * i * 1.5 + i * i);
      user.emplace_back_in<UU_usage, UA_name>(USAGE_ATTR_MEM).set<UA_value>(seed * i * 2.25);
      user.emplace_back_in<UU_usage, UA_name>(USAGE_ATTR_IO).set<UA_value>(seed * i * 0.5);
      user.emplace_back_in<UU_long_term_usage, UA_name>(USAGE_ATTR_CPU).set<UA_value>(seed * i * 3.5 + i * i);
      user.emplace_back_in<UU_long_term_usage, UA_name>(USAGE_ATTR_MEM).set<UA_value>(seed * i * 4.25);
      user.emplace_back_in<UU_long_term_usage, UA_name>(USAGE_ATTR_IO).set<UA_value>(seed * i * 0.75);
      ocs_test_add_job(*objects.jobs, i, name.c_str(), nullptr,
                       std::vector<std::pair<uint32_t, uint32_t>>(seed + i, {JRUNNING, 0}));
   }
   return objects;
}

/**
 * @brief Render a share tree once as text and once as JSON, each from a fresh snapshot
 * @param objects the objects of the report, not changed
 * @param format the format; it leaves out the time of the print, so the text is fixed
 * @return the text followed by the JSON lines, in which the time of the print is replaced by "T"
 */
static std::string
ocs_test_sharetree_render(const ocs_test_sharetree_objects &objects, const format_t &format) {
   // the usage weights of the scheduler configuration, which the test does not have
   const auto set_config = [](ocs::ShareTreeSnapshot &snapshot) {
      snapshot.usage_config.usage_weight_list = ocs::tom::ListPtr<ocs::tom::UA>::create("usage weights");
      snapshot.usage_config.usage_weight_list->emplace_back<UA_name>(USAGE_ATTR_CPU).set<UA_value>(1.0);
      snapshot.usage_config.usage_weight_list->emplace_back<UA_name>(USAGE_ATTR_MEM).set<UA_value>(0.5);
      snapshot.usage_config.compensation_factor = 2.0;
   };

   std::string text;
   ocs_sharetree_print_hdr_append(text, &format);
   auto snapshot = ocs_sharetree_snapshot(*objects.tree, *objects.users, *objects.projects, *objects.usersets,
                                          *objects.jobs);
   set_config(snapshot);
   ocs_sharetree_print_append(text, snapshot, true, false, nullptr, &format);
   rapidjson::StringBuffer json;
   snapshot = ocs_sharetree_snapshot(*objects.tree, *objects.users, *objects.projects, *objects.usersets,
                                     *objects.jobs);
   set_config(snapshot);
   ocs_sharetree_print_json(json, snapshot, true, false, nullptr, &format);

   // the line prefix puts the time of the print into every JSON object
   std::string json_text = json.GetString();
   constexpr std::string_view time_key = "\"time\":";
   for (auto pos = json_text.find(time_key); pos != std::string::npos; pos = json_text.find(time_key, pos)) {
      pos += time_key.size();
      const auto end = json_text.find_first_not_of("0123456789", pos);
      json_text.replace(pos, end - pos, "T");
   }
   return text + json_text;
}

/**
 * @brief The fields of the text form of two renders that differ in every leaf
 *
 * A leaf is a line with a user name; the inner nodes have none and share the root name "/".
 *
 * @param first the first render, one node per line with the line prefix "sharelog" and the field names
 * @param second the second render, of a tree of the same shape
 * @param fields the number of fields per line
 * @return per field whether its value differs in every leaf; all false if the renders have different shapes
 */
static std::vector<bool>
ocs_test_sharetree_fields_differ(const std::string &first, const std::string &second, const size_t fields) {
   std::vector<bool> differ(fields, true);
   const auto split = [](const std::string &text, const char delim) {
      std::vector<std::string> parts;
      size_t start = 0;
      for (auto pos = text.find(delim); pos != std::string::npos; pos = text.find(delim, start)) {
         parts.push_back(text.substr(start, pos - start));
         start = pos + 1;
      }
      parts.push_back(text.substr(start));
      return parts;
   };
   const auto first_lines = split(first, '\n');
   const auto second_lines = split(second, '\n');
   size_t nodes = 0;
   for (size_t l = 0; l < first_lines.size() && l < second_lines.size(); l++) {
      if (!first_lines[l].starts_with("sharelog") || !second_lines[l].starts_with("sharelog")) {
         continue;
      }
      const auto first_fields = split(first_lines[l], ';');
      const auto second_fields = split(second_lines[l], ';');
      if (first_fields.size() != fields + 1 || second_fields.size() != fields + 1) {
         return std::vector<bool>(fields, false);
      }
      if (first_fields[2] == "user_name=" || second_fields[2] == "user_name=") {
         continue;
      }
      for (size_t f = 0; f < fields; f++) {
         if (first_fields[f] == second_fields[f]) {
            differ[f] = false;
         }
      }
      nodes++;
   }
   return nodes > 0 ? differ : std::vector<bool>(fields, false);
}

/**
 * @brief Two share tree renders run concurrently and give the result each gives alone (CS-3619)
 *
 * Up to CS-3619 the values of the node being printed were variables of the module and every render was
 * serialised by a mutex. Now each render keeps them itself, so renders run in parallel, as they do in the
 * reader threads of qmaster (sge_share_mon) and in the sharelog writers. Two threads render two trees many times
 * each, text and JSON with every field but the time of the print. The trees differ in every printed field but
 * project_name, in every leaf (checked), so a value of one render that leaks into the other changes its result.
 * The check is probabilistic: it found the module variables without the mutex in every run, but cannot prove
 * that no race is left.
 *
 * @return nothing
 */
static void
test_sharetree_print_concurrent() {
   format_t format;
   format.name_format = true;
   format.format_times = false;
   format.delim = ";";
   format.line_delim = "\n";
   format.rec_delim = "\n";
   format.str_format = "%s";
   format.field_names = "usage_time,node_name,user_name,project_name,shares,job_count,level%,total%,"
                        "long_target_share,short_target_share,actual_share,usage,cpu,mem,io,ltcpu,ltmem,ltio";
   format.line_prefix = "sharelog";
   constexpr size_t fields = 18;
   constexpr size_t project_name_field = 3;

   const ocs_test_sharetree_objects objects[] = {ocs_test_sharetree_build("a", 3), ocs_test_sharetree_build("b", 7)};
   const std::string expected[] = {ocs_test_sharetree_render(objects[0], format),
                                   ocs_test_sharetree_render(objects[1], format)};

   constexpr int rounds = 500;
   int mismatches[] = {0, 0};
   std::latch start(2);
   // std::thread, not std::jthread: the libc++ of FreeBSD has no std::jthread
   std::vector<std::thread> threads;
   for (int t = 0; t < 2; t++) {
      threads.emplace_back([&objects, &expected, &format, &mismatches, &start, t]() {
         start.arrive_and_wait();
         for (int round = 0; round < rounds; round++) {
            if (ocs_test_sharetree_render(objects[t], format) != expected[t]) {
               mismatches[t]++;
            }
         }
      });
   }
   for (auto &thread : threads) {
      thread.join();
   }

   const auto differ = ocs_test_sharetree_fields_differ(expected[0], expected[1], fields);
   bool all_differ = true;
   for (size_t f = 0; f < fields; f++) {
      if (f != project_name_field && !differ[f]) {
         printf("      field %zu has the same value in a leaf of both trees\n", f);
         all_differ = false;
      }
   }
   check("C01", "the two trees differ in every field but project_name, in every leaf, so a leaked value shows",
         all_differ && expected[0].find("\"time\":T,") != std::string::npos);
   check("C02", "every concurrent render of the first tree equals its render alone", mismatches[0] == 0);
   check("C03", "every concurrent render of the second tree equals its render alone", mismatches[1] == 0);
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
   test_sharetree_print_concurrent();
   test_sharetree_targets();

   printf("\n%s: %d failure(s)\n", failures == 0 ? "PASSED" : "FAILED", failures);
   DRETURN(failures == 0 ? 0 : 1);
}
