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

/** @file
 * @brief The sge_share_mon procedure: its parameters and its report (CS-3515)
 *
 * sge_share_mon used to fetch the share tree, the users, the projects and the usersets and to render the report
 * itself; since CS-3515 qmaster renders it in a reader thread, from copies taken under the lock. The checks pin
 * what that move must not change or open up:
 *
 * - the string format of -s is applied in qmaster, so only a format with at most one %s conversion and a bounded
 *   width is accepted, and the delimiters and the field list are bounded in length;
 * - every switch survives the bundle, an empty text included, which travels over GDI as a null pointer;
 * - the controller renders the same text as the share tree printing did in the client, header and node
 *   selection included; one text is pinned;
 * - the report changes only the copies: the default nodes of the source tree get no user nodes.
 */

#include <cstdio>
#include <string>
#include <string_view>

#include "uti/ocs_OutputBuffer.h"
#include "uti/sge_rmon_macros.h"

#include "sgeobj/tom/ocs_tom_PR.h"
#include "sgeobj/tom/ocs_tom_SPP.h"
#include "sgeobj/tom/ocs_tom_ST.h"
#include "sgeobj/tom/ocs_tom_STN.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "sgeobj/tom/ocs_tom_UU.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "sched/sge_sharetree_printing.h"

#include "sharemon/ocs_ShareMonController.h"
#include "sharemon/ocs_ShareMonModel.h"
#include "sharemon/ocs_ShareMonParameter.h"
#include "sharemon/ocs_ShareMonView.h"

static int s_fail = 0;

/** @def CHECK
 * @brief Count and print the outcome of one check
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

/** @brief The objects of the test: a tree with a user, a project and two default nodes */
struct ocs_test_objects {
   ocs::tom::ListPtr<ocs::tom::STN> tree;       ///< Root with user1, other, prj1/default and default
   ocs::tom::ListPtr<ocs::tom::UU> users;       ///< user1, user2, user3
   ocs::tom::ListPtr<ocs::tom::PR> projects;    ///< prj1
   ocs::tom::ListPtr<ocs::tom::US> usersets;    ///< none
};

/**
 * @brief Build the objects of the test
 * @return the objects
 */
static ocs_test_objects
ocs_test_make_objects() {
   ocs_test_objects objects;
   objects.tree = ocs::tom::ListPtr<ocs::tom::STN>::create("sharetree");
   const auto root = objects.tree->emplace_back<STN_name>("Root");
   root.set<STN_shares>(1);
   root.emplace_back_in<STN_children, STN_name>("user1").set<STN_shares>(10);
   root.emplace_back_in<STN_children, STN_name>("other").set<STN_shares>(20);
   const auto project = root.emplace_back_in<STN_children, STN_name>("prj1");
   project.set<STN_shares>(30);
   project.emplace_back_in<STN_children, STN_name>("default").set<STN_shares>(5);
   root.emplace_back_in<STN_children, STN_name>("default").set<STN_shares>(7);

   objects.users = ocs::tom::ListPtr<ocs::tom::UU>::create("users");
   objects.users->emplace_back<UU_name>("user1");
   objects.users->emplace_back<UU_name>("user2");
   objects.users->emplace_back<UU_name>("user3");
   objects.projects = ocs::tom::ListPtr<ocs::tom::PR>::create("projects");
   objects.projects->emplace_back<PR_name>("prj1");
   objects.usersets = ocs::tom::ListPtr<ocs::tom::US>::create("usersets");
   return objects;
}

/**
 * @brief The number of nodes of a tree
 * @param node the root of the tree
 * @return the number of nodes
 */
static int
ocs_test_count_nodes(const ocs::tom::ConstElement<ocs::tom::STN> node) {
   int count = 1;
   for (const auto child : node.get<STN_children>()) {
      count += ocs_test_count_nodes(child);
   }
   return count;
}

/**
 * @brief The report of the controller for parameters that went through the bundle, as qmaster renders it
 * @param client the parameters as sge_share_mon sets them
 * @param objects the objects the report is computed from; only copies are changed
 * @return the report
 */
static std::string
ocs_test_controller_report(ocs::ShareMonParameter &client, const ocs_test_objects &objects) {
   const auto bundle = client.get_bundle();
   ocs::ShareMonParameter server(*bundle, nullptr);
   ocs::ShareMonModel model(nullptr, nullptr);
   model.get_snapshot() = ocs_sharetree_snapshot(*objects.tree, *objects.users, *objects.projects,
                                                 *objects.usersets, ocs::tom::ConstList<ocs::tom::JB>());
   ocs::ShareMonView view(server);
   ocs::OutputBuffer out;
   ocs::ShareMonController controller(out);
   controller.process_request(server, model, view);
   return std::string{out.view()};
}

/**
 * @brief The report as sge_share_mon rendered it in the client before CS-3515
 * @param format the format
 * @param header whether the header comes first
 * @param group_nodes whether the inner nodes are reported
 * @param names the nodes to report, nullptr terminated; nullptr for all
 * @param objects the objects the report is computed from
 * @return the report
 */
static std::string
ocs_test_client_report(const format_t &format, const bool header, const bool group_nodes, const char **names,
                       const ocs_test_objects &objects) {
   std::string text;
   if (header) {
      ocs_sharetree_print_hdr_append(text, &format);
   }
   auto snapshot = ocs_sharetree_snapshot(*objects.tree, *objects.users, *objects.projects, *objects.usersets,
                                          ocs::tom::ConstList<ocs::tom::JB>());
   ocs_sharetree_print_append(text, snapshot, group_nodes, false, names, &format);
   return text;
}

/**
 * @brief Run the checks
 * @return 0 if all checks held, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_procedure_sharemon");
   int id = 1;

   printf("\n--- the string format of -s ---\n");
   for (const char *format : {"%s", "", "plain text", "[%-20.5s]", "%%", "100%% %s", "%08s", "% #+s", "%256.256s"}) {
      CHECK(id, (std::string("accepted: ") + format).c_str(), ocs::ShareMonParameter::is_valid_string_format(format));
      id++;
   }
   for (const char *format : {"%s%s", "%d", "%n", "%*s", "%.*s", "%ls", "%", "%5", "%s %x", "%1$s", "%257s",
                              "%2000000000s", "%.99999999999999999999s"}) {
      CHECK(id, (std::string("refused: ") + format).c_str(), !ocs::ShareMonParameter::is_valid_string_format(format));
      id++;
   }
   {
      ocs::ShareMonParameter parameter("sge_share_mon");
      parameter.set_string_format("%n");
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      CHECK(id, "a refused format is reported with STATUS_ESYNTAX",
            !parameter.check_format(&answer_list) && answer_list_has_status(&answer_list, STATUS_ESYNTAX));
      id++;
   }
   {
      const std::string longest(ocs::ShareMonParameter::MAX_FORMAT_LENGTH, ',');
      const std::string too_long = longest + ",";
      ocs::ShareMonParameter parameter("sge_share_mon");
      parameter.set_delimiter(longest.c_str());
      parameter.set_line_delimiter(longest.c_str());
      parameter.set_record_delimiter(longest.c_str());
      parameter.set_field_names(longest.c_str());
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      CHECK(id, "texts of the longest length are accepted", parameter.check_format(&answer_list)); id++;
      for (const char *option : {"-d", "-l", "-r", "-f"}) {
         ocs::ShareMonParameter one("sge_share_mon");
         const std::string_view opt{option};
         if (opt == "-d") {
            one.set_delimiter(too_long.c_str());
         } else if (opt == "-l") {
            one.set_line_delimiter(too_long.c_str());
         } else if (opt == "-r") {
            one.set_record_delimiter(too_long.c_str());
         } else {
            one.set_field_names(too_long.c_str());
         }
         ocs::tom::ListPtr<ocs::tom::AN> refused;
         CHECK(id, (std::string("a longer text of ") + option + " is refused with STATUS_ESYNTAX").c_str(),
               !one.check_format(&refused) && answer_list_has_status(&refused, STATUS_ESYNTAX));
         id++;
      }
   }

   printf("\n--- the switches survive the bundle ---\n");
   {
      ocs::ShareMonParameter client("sge_share_mon");
      client.set_delimiter("|");
      client.set_line_delimiter(";");
      client.set_record_delimiter("###");
      client.set_string_format("[%s]");
      client.set_field_names("node_name,shares");
      client.set_name_format(true);
      client.set_format_times(true);
      client.set_decay_usage(true);
      client.set_group_nodes(false);
      client.set_header(true);
      client.add_node_name("/user1");
      client.add_node_name("/prj1/default");
      const auto bundle = client.get_bundle();
      ocs::ShareMonParameter server(*bundle, nullptr);
      const format_t format = server.get_format();
      CHECK(id, "the delimiters", std::string(format.delim) == "|" && std::string(format.line_delim) == ";" &&
                                  std::string(format.rec_delim) == "###"); id++;
      CHECK(id, "the string format and the fields",
            std::string(format.str_format) == "[%s]" && format.field_names != nullptr &&
            std::string(format.field_names) == "node_name,shares"); id++;
      CHECK(id, "the flags", format.name_format && format.format_times && server.get_decay_usage() &&
                             !server.get_group_nodes() && server.get_header() && format.line_prefix == nullptr); id++;
      const char **names = server.get_node_names();
      CHECK(id, "the node names", names != nullptr && std::string(names[0]) == "/user1" &&
                                  std::string(names[1]) == "/prj1/default" && names[2] == nullptr); id++;
   }
   {
      ocs::ShareMonParameter client("sge_share_mon");
      const auto bundle = client.get_bundle();
      ocs::ShareMonParameter server(*bundle, nullptr);
      const format_t format = server.get_format();
      CHECK(id, "the defaults: tab, line breaks, %s, all fields, all nodes, inner nodes, no header",
            std::string(format.delim) == "\t" && std::string(format.line_delim) == "\n" &&
            std::string(format.rec_delim) == "\n" && std::string(format.str_format) == "%s" &&
            format.field_names == nullptr && server.get_node_names() == nullptr && server.get_group_nodes() &&
            !server.get_header() && !format.name_format && !format.format_times && !server.get_decay_usage()); id++;
   }
   {
      // GDI packs an empty text as a null pointer: what arrives for -d '' -f '' and a node named ''
      ocs::ShareMonParameter client("sge_share_mon");
      client.set_delimiter("");
      client.set_field_names("");
      client.add_node_name("");
      const auto bundle = client.get_bundle();
      for (const char *name : {"delimiter", "field_names", "node_names"}) {
         const auto entry = bundle->find_first<SPP_name>(name);
         entry.get_as<SPP_value_list, ocs::tom::ST>().front().set<ST_name>(nullptr);
      }
      ocs::ShareMonParameter server(*bundle, nullptr);
      const format_t format = server.get_format();
      const char **names = server.get_node_names();
      CHECK(id, "an empty text arrives as a null pointer and is read as the empty text",
            format.delim != nullptr && *format.delim == '\0' && format.field_names != nullptr &&
            *format.field_names == '\0' && names != nullptr && names[0] != nullptr && *names[0] == '\0'); id++;
   }

   printf("\n--- the controller renders what the client rendered ---\n");
   {
      const auto objects = ocs_test_make_objects();
      const char *fields = "node_name,user_name,project_name,shares,job_count,level%,total%,usage";

      ocs::ShareMonParameter client("sge_share_mon");
      client.set_field_names(fields);
      client.set_header(true);
      format_t format = client.get_format();
      const std::string expected = ocs_test_client_report(format, true, true, nullptr, objects);
      const std::string report = ocs_test_controller_report(client, objects);
      printf("%s", report.c_str());
      CHECK(id, "header and every node, the default nodes resolved", report == expected); id++;
      // pinned, so that a change of the printing shows here and not only as a difference of two paths
      CHECK(id, "the pinned text of this tree",
            report == "node_name\tuser_name\tproject_name\tshares\tjob_count\tlevel%\ttotal%\tusage\t\n\n"
                      "/\t\t\t1\t0\t1.000000\t1.000000\t0.000000\t\n"
                      "/user1\tuser1\t\t10\t0\t0.149254\t0.149254\t0.000000\t\n"
                      "/other\t\t\t20\t0\t0.298507\t0.298507\t0.000000\t\n"
                      "/prj1\t\tprj1\t30\t0\t0.447761\t0.447761\t0.000000\t\n"
                      "/prj1/default\t\tprj1\t5\t0\t1.000000\t0.447761\t0.000000\t\n"
                      "/prj1/default/user1\tuser1\tprj1\t5\t0\t0.333333\t0.149254\t0.000000\t\n"
                      "/prj1/default/user2\tuser2\tprj1\t5\t0\t0.333333\t0.149254\t0.000000\t\n"
                      "/prj1/default/user3\tuser3\tprj1\t5\t0\t0.333333\t0.149254\t0.000000\t\n"
                      "/default\t\t\t7\t0\t0.104478\t0.104478\t0.000000\t\n"
                      "/default/user2\tuser2\t\t7\t0\t0.500000\t0.052239\t0.000000\t\n"
                      "/default/user3\tuser3\t\t7\t0\t0.500000\t0.052239\t0.000000\t\n"); id++;
      CHECK(id, "the users of the default nodes are reported",
            report.find("/prj1/default/user2\t") != std::string::npos &&
            report.find("/default/user3\t") != std::string::npos); id++;

      ocs::ShareMonParameter leaves("sge_share_mon");
      leaves.set_field_names(fields);
      leaves.set_group_nodes(false);
      leaves.set_name_format(true);
      leaves.set_delimiter("|");
      leaves.set_string_format("<%s>");
      leaves.add_node_name("/user1");
      leaves.add_node_name("/prj1/default/user3");
      const char *names[] = {"/user1", "/prj1/default/user3", nullptr};
      format = leaves.get_format();
      const std::string expected_leaves = ocs_test_client_report(format, false, false, names, objects);
      const std::string report_leaves = ocs_test_controller_report(leaves, objects);
      printf("%s", report_leaves.c_str());
      CHECK(id, "only the named leaves, name=value, own delimiter and string format",
            report_leaves == expected_leaves && !report_leaves.empty()); id++;

      CHECK(id, "the source tree is unchanged: its default nodes got no user nodes",
            ocs_test_count_nodes(objects.tree->front()) == 6); id++;
   }

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
