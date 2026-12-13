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
 * @brief Unit tests for resource quota in `libs/sgeobj`
 */

#include <cstdio>
#include <cstring>
#include <string>

#include "uti/ocs_Pattern.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_component.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_hgroup.h"
#include "sgeobj/sge_href.h"
#include "sgeobj/sge_userset.h"
#include "sgeobj/sge_resource_quota.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_RQR.h"
#include "sgeobj/tom/ocs_tom_RQS.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "tom/ocs_Element.h"
#include "sgeobj/sge_answer.h"

#include "ocs_test_model.h"
#include "ocs_test_cell.h"

/** @brief The six filter parts of a resource quota rule, as written in the configuration
 *
 * Each is the text that would appear after `users`, `projects` and so on in a
 * `qconf -mrqs` rule - a list, possibly negated, possibly `*`.
 */
typedef struct {
   const char* users;      ///< the `users` part
   const char* group;      ///< the group part of `users`
   const char* projects;   ///< the `projects` part
   const char* pes;        ///< the `pes` part
   const char* hosts;      ///< the `hosts` part
   const char* queues;     ///< the `queues` part
} filter_t;

/** @brief One matching test: does a rule apply to a given request?
 *
 * The point of the table is the *pair*: `rule` is what an administrator wrote,
 * `query` is what a job asks for, and the test checks whether the two match.
 */
typedef struct {
   filter_t    rule;    ///< the rule as configured
   filter_t    query;   ///< the request to match against it
   const char* label;   ///< what this pair is checking, printed on failure
} filter_test_t;

// ---------------------------------------------------------------------------
// Test infrastructure
// ---------------------------------------------------------------------------

static int s_fail = 0;

/** @def CHECK
 * @brief Assert one condition and record the result
 *
 * Prints `PASS`/`FAIL` with the test's id and label and counts the failure, so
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
 * @brief Build an RQR rule element from the users/projects/pes/hosts/queues fields
 * @param f the filter strings of the rule
 * @return the rule
 */
static ocs::tom::ElementPtr<ocs::tom::RQR> build_rule(const filter_t &f) {
   auto rule = ocs::tom::ElementPtr<ocs::tom::RQR>::create();
   if (auto filter = rqs_parse_filter_from_string(f.users, nullptr)) {
      rule->set<RQR_filter_users>(std::move(filter));
   }
   if (auto filter = rqs_parse_filter_from_string(f.projects, nullptr)) {
      rule->set<RQR_filter_projects>(std::move(filter));
   }
   if (auto filter = rqs_parse_filter_from_string(f.pes, nullptr)) {
      rule->set<RQR_filter_pes>(std::move(filter));
   }
   if (auto filter = rqs_parse_filter_from_string(f.hosts, nullptr)) {
      rule->set<RQR_filter_hosts>(std::move(filter));
   }
   if (auto filter = rqs_parse_filter_from_string(f.queues, nullptr)) {
      rule->set<RQR_filter_queues>(std::move(filter));
   }
   return rule;
}

/**
 * @brief Run the checks of this module test
 * @param argc unused
 * @param argv unused
 * @return 0 if every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_sge_resource_quota");

   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_sgeobj_resource_quota");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      DRETURN(1);
   }

   component_set_daemonized(true);
   ocs::module_test::install_gcs_model();

   // test fixtures: @hgrp1→{host1}, @hgrp2→{host2}; userset1→{user1}, userset2→{@staff}
   auto hgroup_list = ocs::tom::ListPtr<ocs::tom::HGRP>::create("");
   auto hgroup = ocs::tom::ElementPtr<ocs::tom::HGRP>::create();
   hgroup->set<HGRP_name>(ocs::tom::Host("@hgrp1"));
   hgroup->emplace_back_in<HGRP_host_list, HR_name>("host1");
   hgroup_list->push_back(std::move(hgroup));
   auto hgroup_hgrp = ocs::tom::ElementPtr<ocs::tom::HGRP>::create();
   hgroup_hgrp->set<HGRP_name>(ocs::tom::Host("@hgrp2"));
   hgroup_hgrp->emplace_back_in<HGRP_host_list, HR_name>("host2");
   hgroup_list->push_back(std::move(hgroup_hgrp));

   auto userset_list = ocs::tom::ListPtr<ocs::tom::US>::create("");
   auto userset = ocs::tom::ElementPtr<ocs::tom::US>::create();
   userset->set<US_name>("userset1");
   userset->emplace_back_in<US_entries, UE_name>("user1");
   userset_list->push_back(std::move(userset));
   auto userset_us = ocs::tom::ElementPtr<ocs::tom::US>::create();
   userset_us->set<US_name>("userset2");
   userset_us->emplace_back_in<US_entries, UE_name>("@staff");
   userset_list->push_back(std::move(userset_us));

   // positive filter matching — T01–T48
   filter_test_t positive_tests[] = {
   // simple search
      {{"user1,user2,user3", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user3", "staff", "*", "*", "*", "*"},
       "simple: user3 in user list"},
      {{nullptr, nullptr, "project1,project2,project3", nullptr, nullptr, nullptr},
       {"*", "staff", "project2", "*", "*", "*"},
       "simple: project2 in project list"},
      {{nullptr, nullptr, nullptr, "pe1,pe2,pe3", nullptr, nullptr},
       {"*", "staff", "*", "pe3", "*", "*"},
       "simple: pe3 in pe list"},
      {{nullptr, nullptr, nullptr, nullptr, "h1,h2,h3", nullptr},
       {"*", "staff", "*", "*", "h3", "*"},
       "simple: h3 in host list"},

   // CS-2680, N-B-5: the matcher notation on the reference side. "host:h3" is an
   // equivalent spelling of "h3" - the prefix is spelling, and the pattern
   // behind it is what the entry denotes.
      {{nullptr, nullptr, nullptr, nullptr, "host:h3", nullptr},
       {"*", "staff", "*", "*", "h3", "*"},
       "matcher notation: host:h3 matches h3"},
      {{nullptr, nullptr, nullptr, nullptr, "host:h*", nullptr},
       {"*", "staff", "*", "*", "h3", "*"},
       "matcher notation: host:h* matches h3"},
      {{nullptr, nullptr, nullptr, nullptr, "h1,host:h2,h3", nullptr},
       {"*", "staff", "*", "*", "h2", "*"},
       "matcher notation: both spellings in one filter"},
      {{nullptr, nullptr, nullptr, nullptr, "HOST:h3", nullptr},
       {"*", "staff", "*", "*", "h3", "*"},
       "matcher notation: the prefix is not case sensitive"},
      {{nullptr, nullptr, nullptr, nullptr, nullptr, "queue1,queue2,queue3"},
       {"*", "staff", "*", "*", "*", "queue1"},
       "simple: queue1 in queue list"},
   // wildcard query
      {{"user1,user2,user3", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user*", "*", "staff", "*", "*", "*"},
       "wildcard query: user* matches user list"},
      {{nullptr, nullptr, "project1,project2,project3", nullptr, nullptr, nullptr},
       {"*", "staff", "project*", "*", "*", "*"},
       "wildcard query: project* matches project list"},
      {{nullptr, nullptr, nullptr, "pe1,pe2,pe3", nullptr, nullptr},
       {"*", "staff", "*", "pe*", "*", "*"},
       "wildcard query: pe* matches pe list"},
      {{nullptr, nullptr, nullptr, nullptr, "h1,h2,h3", nullptr},
       {"*", "staff", "*", "*", "h*", "*"},
       "wildcard query: h* matches host list"},
      {{nullptr, nullptr, nullptr, nullptr, nullptr, "queue1,queue2,queue3"},
       {"*", "staff", "*", "*", "*", "que*"},
       "wildcard query: que* matches queue list"},
   // wildcard rule definition
      {{"user*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user3", "staff", "*", "*", "*", "*"},
       "wildcard rule: user* matches user3"},
      {{nullptr, nullptr, "project*", nullptr, nullptr, nullptr},
       {"*", "staff", "project2", "*", "*", "*"},
       "wildcard rule: project* matches project2"},
      {{nullptr, nullptr, nullptr, "pe*", nullptr, nullptr},
       {"*", "staff", "*", "pe3", "*", "*"},
       "wildcard rule: pe* matches pe3"},
      {{nullptr, nullptr, nullptr, nullptr, "h*", nullptr},
       {"*", "staff", "*", "*", "h1", "*"},
       "wildcard rule: h* matches h1"},
      {{nullptr, nullptr, nullptr, nullptr, nullptr, "queue*"},
       {"*", "staff", "*", "*", "*", "queue1"},
       "wildcard rule: queue* matches queue1"},
   // wildcard rule definition + wildcard query
      {{"user*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"u*", "staff", "*", "*", "*", "*"},
       "wildcard both: user*/u*"},
      {{nullptr, nullptr, "project*", nullptr, nullptr, nullptr},
       {"*", "staff", "pro*", "*", "*", "*"},
       "wildcard both: project*/pro*"},
      {{nullptr, nullptr, nullptr, "pe*", nullptr, nullptr},
       {"*", "staff", "*", "p*", "*", "*"},
       "wildcard both: pe*/p*"},
      {{nullptr, nullptr, nullptr, nullptr, "host*", nullptr},
       {"*", "staff", "*", "*", "h*", "*"},
       "wildcard both: host*/h*"},
      {{nullptr, nullptr, nullptr, nullptr, nullptr, "queue*"},
       {"*", "staff", "*", "*", "*", "qu*"},
       "wildcard both: queue*/qu*"},
   // hostgroup rule definition
      {{nullptr, nullptr, nullptr, nullptr, "@hgrp1", nullptr},
       {"*", "staff", "*", "*", "host1", "*"},
       "@hgrp1 rule matches host1 query"},
      {{nullptr, nullptr, nullptr, nullptr, "@hgrp1", nullptr},
       {"*", "staff", "*", "*", "ho*", "*"},
       "@hgrp1 rule matches ho* query"},
      {{nullptr, nullptr, nullptr, nullptr, "@hgr*", nullptr},
       {"*", "staff", "*", "*", "host1", "*"},
       "@hgr* rule matches host1 query"},
      {{nullptr, nullptr, nullptr, nullptr, "@hgr*", nullptr},
       {"*", "staff", "*", "*", "hos*", "*"},
       "@hgr* rule matches hos* query"},
      {{nullptr, nullptr, nullptr, nullptr, "@hgrp1", nullptr},
       {"*", "staff", "*", "*", "@hgrp1", "*"},
       "@hgrp1 rule matches @hgrp1 query"},
      {{nullptr, nullptr, nullptr, nullptr, "host1", nullptr},
       {"*", "staff", "*", "*", "@hgrp1", "*"},
       "host1 rule matches @hgrp1 query"},
      {{nullptr, nullptr, nullptr, nullptr, "ho*", nullptr},
       {"*", "staff", "*", "*", "@hgrp1", "*"},
       "ho* rule matches @hgrp1 query"},
      {{nullptr, nullptr, nullptr, nullptr, "host1", nullptr},
       {"*", "staff", "*", "*", "@hgrp*", "*"},
       "host1 rule matches @hgrp* query"},
      {{nullptr, nullptr, nullptr, nullptr, "ho*", nullptr},
       {"*", "staff", "*", "*", "@hgrp*", "*"},
       "ho* rule matches @hgrp* query"},
      {{nullptr, nullptr, nullptr, nullptr, "ho*", nullptr},
       {"*", "staff", "*", "*", "*", "*"},
       "ho* rule matches * query"},
      {{nullptr, nullptr, nullptr, nullptr, "!@hgrp1", nullptr},
       {"*", "staff", "*", "*", "*", "*"},
       "!@hgrp1 rule matches * query"},
      {{nullptr, nullptr, nullptr, nullptr, "!@hgrp1", nullptr},
       {"*", "staff", "*", "*", "@hgrp*", "*"},
       "!@hgrp1 rule matches @hgrp* query (covers non-excluded groups)"},
      {{nullptr, nullptr, nullptr, nullptr, "@hgrp2", nullptr},
       {"*", "staff", "*", "*", "host2", "*"},
       "@hgrp2 rule matches host2 query"},
   // userset rule definition
      {{"@userset1", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user1", "staff", "*", "*", "*", "*"},
       "@userset1 rule matches user1 query"},
      {{"@userset1", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"use*", "staff", "*", "*", "*", "*"},
       "@userset1 rule matches use* query"},
      {{"@users*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user1", "staff", "*", "*", "*", "*"},
       "@users* rule matches user1 query"},
      {{"@users*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user*", "staff", "*", "*", "*", "*"},
       "@users* rule matches user* query"},
      {{"user1", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"@userset1", "staff", "*", "*", "*", "*"},
       "user1 rule matches @userset1 query"},
      {{"us*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"@userset1", "staff", "*", "*", "*", "*"},
       "us* rule matches @userset1 query"},
      {{"user1", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"@use*", "staff", "*", "*", "*", "*"},
       "user1 rule matches @use* query"},
      {{"use*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"@use*", "staff", "*", "*", "*", "*"},
       "use* rule matches @use* query"},
      {{"@user*2", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user1", "staff", "*", "*", "*", "*"},
       "@user*2 rule matches user1 with group staff"},
      {{"@user*2", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user1", "*", "*", "*", "*", "*"},
       "@user*2 rule matches user1 with group *"},
      {{"!@user*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"*", "*", "*", "*", "*", "*"},
       "!@user* rule matches * with any group"},
      {{"@userset2", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user1", "staff", "*", "*", "*", "*"},
       "@userset2 exact name: user1 matches via primary group staff"},
   // project definition
      {{nullptr, nullptr, "!*", nullptr, nullptr, nullptr},
       {"*", "staff", nullptr, "*", "*", "*"},
       "project !* rule matches null project query"},
   // multi-dimension: users + hosts both constrained
      {{"user1", nullptr, nullptr, nullptr, "host1", nullptr},
       {"user1", "staff", "*", "*", "host1", "*"},
       "multi-dim: user1 and host1 both match"},
   // empty rule matches everything
      {{nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},
       {"*", "staff", "*", "*", "*", "*"},
       "empty rule matches any query"},
   };

   // negative filter matching — T49–T80
   filter_test_t negative_tests[] = {
   // simple search fails
      {{"*,!user3", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user3", "staff", "*", "*", "*", "*"},
       "*,!user3 rule excludes user3"},
      {{"user1,user2", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user3", "staff", "*", "*", "*", "*"},
       "user1,user2 rule excludes user3"},
      {{nullptr, nullptr, "*,!project2", nullptr, nullptr, nullptr},
       {"*", "staff", "project2", "*", "*", "*"},
       "*,!project2 rule excludes project2"},
      {{nullptr, nullptr, "project1,project3", nullptr, nullptr, nullptr},
       {"*", "staff", "project2", "*", "*", "*"},
       "project1,project3 rule excludes project2"},
      {{nullptr, nullptr, nullptr, "*,!pe3", nullptr, nullptr},
       {"*", "staff", "*", "pe3", "*", "*"},
       "*,!pe3 rule excludes pe3"},
      {{nullptr, nullptr, nullptr, "pe1,pe2", nullptr, nullptr},
       {"*", "staff", "*", "pe3", "*", "*"},
       "pe1,pe2 rule excludes pe3"},
      {{nullptr, nullptr, nullptr, nullptr, "*,!h3", nullptr},
       {"*", "staff", "*", "*", "h3", "*"},
       "*,!h3 rule excludes h3"},
      {{nullptr, nullptr, nullptr, nullptr, "h1,h2", nullptr},
       {"*", "staff", "*", "*", "h3", "*"},
       "h1,h2 rule excludes h3"},
      {{nullptr, nullptr, nullptr, nullptr, nullptr, "*,!queue1"},
       {"*", "staff", "*", "*", "*", "queue1"},
       "*,!queue1 rule excludes queue1"},
      {{nullptr, nullptr, nullptr, nullptr, nullptr, "queue2,queue3"},
       {"*", "staff", "*", "*", "*", "queue1"},
       "queue2,queue3 rule excludes queue1"},
   // negated wildcard fails
      {{"!us*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user*", "staff", "*", "*", "*", "*"},
       "!us* rule excludes user* query"},
      {{nullptr, nullptr, "!pro*", nullptr, nullptr, nullptr},
       {"*", "staff", "project*", "*", "*", "*"},
       "!pro* rule excludes project* query"},
      {{nullptr, nullptr, nullptr, "!p*", nullptr, nullptr},
       {"*", "staff", "*", "pe*", "*", "*"},
       "!p* rule excludes pe* query"},
      {{nullptr, nullptr, nullptr, nullptr, "!h*", nullptr},
       {"*", "staff", "*", "*", "hos*", "*"},
       "!h* rule excludes hos* query"},
      {{nullptr, nullptr, nullptr, nullptr, nullptr, "!qu*"},
       {"*", "staff", "*", "*", "*", "que*"},
       "!qu* rule excludes que* query"},
   // negated hostgroup fails
      {{nullptr, nullptr, nullptr, nullptr, "!@hgrp1", nullptr},
       {"*", "staff", "*", "*", "host1", "*"},
       "!@hgrp1 rule excludes host1"},
      {{nullptr, nullptr, nullptr, nullptr, "!@hgrp1", nullptr},
       {"*", "staff", "*", "*", "ho*", "*"},
       "!@hgrp1 rule excludes ho* query"},
      {{nullptr, nullptr, nullptr, nullptr, "!@hgr*", nullptr},
       {"*", "staff", "*", "*", "host1", "*"},
       "!@hgr* rule excludes host1"},
      {{nullptr, nullptr, nullptr, nullptr, "!@hgr*", nullptr},
       {"*", "staff", "*", "*", "hos*", "*"},
       "!@hgr* rule excludes hos* query"},
      {{nullptr, nullptr, nullptr, nullptr, "!hgrp1", nullptr},
       {"*", "staff", "*", "*", "hgrp1", "*"},
       "!hgrp1 rule excludes hgrp1"},
      {{nullptr, nullptr, nullptr, nullptr, "!hgrp*", nullptr},
       {"*", "staff", "*", "*", "hgrp*", "*"},
       "!hgrp* rule excludes hgrp*"},
   // negated userset fails
      {{"!@userset1", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user1", "staff", "*", "*", "*", "*"},
       "!@userset1 rule excludes user1"},
      {{"!@userset1", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"use*", "staff", "*", "*", "*", "*"},
       "!@userset1 rule excludes use* query"},
      {{"!@users*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user1", "staff", "*", "*", "*", "*"},
       "!@users* rule excludes user1"},
      {{"!@users*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user*", "staff", "*", "*", "*", "*"},
       "!@users* rule excludes user* query"},
      {{"!@userset2", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user1", "staff", "*", "*", "*", "*"},
       "!@userset2 rule excludes user1 whose group staff is in userset2"},
      {{"@userset1,!@userset2", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user1", "staff", "*", "*", "*", "*"},
       "userset1+!userset2: user1 in userset1 but excluded via userset2"},
      {{"@user*2", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"user1", nullptr, "*", "*", "*", "*"},
       "@user*2 rule excludes user1 with null group"},
   // project definition fails
      {{nullptr, nullptr, "*", nullptr, nullptr, nullptr},
       {"*", "staff", nullptr, "*", "*", "*"},
       "* project rule excludes null project query"},
      {{nullptr, nullptr, "!*", nullptr, nullptr, nullptr},
       {"*", "staff", "project1", "*", "*", "*"},
       "!* project rule excludes non-null project"},
   // multi-dimension: user matches but host does not
      {{"user1", nullptr, nullptr, nullptr, "host1", nullptr},
       {"user1", "staff", "*", "*", "host2", "*"},
       "multi-dim: user1 matches but host2 not in host1 rule"},
   // !* user rule matches nothing
      {{"!*", nullptr, nullptr, nullptr, nullptr, nullptr},
       {"*", "staff", "*", "*", "*", "*"},
       "!* user rule matches nothing"},
   // CS-2680, N-B-5: the notation narrows exactly as the bare pattern does, and
   // it excludes exactly as the bare pattern does
      {{nullptr, nullptr, nullptr, nullptr, "host:h*", nullptr},
       {"*", "staff", "*", "*", "x3", "*"},
       "matcher notation: host:h* does not match x3"},
      {{nullptr, nullptr, nullptr, nullptr, "!host:h3", nullptr},
       {"*", "staff", "*", "*", "h3", "*"},
       "matcher notation: !host:h3 excludes h3"},
   };

   // run positive tests
   printf("\n--- positive filter matching ---\n");
   int id = 1;
   for (int i = 0; i < (int)(sizeof(positive_tests) / sizeof(positive_tests[0])); i++) {
      auto rule = build_rule(positive_tests[i].rule);
      const filter_t &q = positive_tests[i].query;
      CHECK(id++, positive_tests[i].label,
            rqs_is_matching_rule(*rule, q.users, q.group, ocs::tom::ConstList<ocs::tom::ST>(), q.projects,
                                 q.pes, q.hosts, q.queues, *userset_list, *hgroup_list));
   }

   // run negative tests
   printf("\n--- negative filter matching ---\n");
   for (int i = 0; i < (int)(sizeof(negative_tests) / sizeof(negative_tests[0])); i++) {
      auto rule = build_rule(negative_tests[i].rule);
      const filter_t &q = negative_tests[i].query;
      CHECK(id++, negative_tests[i].label,
            !rqs_is_matching_rule(*rule, q.users, q.group, ocs::tom::ConstList<ocs::tom::ST>(), q.projects,
                                  q.pes, q.hosts, q.queues, *userset_list, *hgroup_list));
   }

   // supplementary-group userset matching — T81–T83 (GCS only; skipped if WITH_EXTENSIONS not built)
   printf("\n--- supplementary-group matching ---\n");
   mconf_set_enable_sup_grp_eval(true);
   if (!mconf_get_enable_sup_grp_eval()) {
      printf("skipped — WITH_EXTENSIONS not built\n");
   } else {
      // userset2 has entry "@staff"; "nobody" is not in any userset by name or primary group
      filter_t userset2_rule = {"@userset2", nullptr, nullptr, nullptr, nullptr, nullptr};

      auto sup_staff = ocs::tom::ListPtr<ocs::tom::ST>::create("");
      sup_staff->emplace_back<ST_name>("staff");

      auto sup_other = ocs::tom::ListPtr<ocs::tom::ST>::create("");
      sup_other->emplace_back<ST_name>("other");

      // T81: match via supplementary group
      auto rule = build_rule(userset2_rule);
      CHECK(id++, "sup-grp: @userset2 matches nobody via supplementary group staff",
            rqs_is_matching_rule(*rule, "nobody", nullptr, sup_staff, nullptr,
                                 "*", "*", "*", *userset_list, *hgroup_list));
      rule.reset();

      // T82: no match when supplementary group is not in userset2
      rule = build_rule(userset2_rule);
      CHECK(id++, "sup-grp: @userset2 no match when supplementary group is other",
            !rqs_is_matching_rule(*rule, "nobody", nullptr, sup_other, nullptr,
                                  "*", "*", "*", *userset_list, *hgroup_list));
      rule.reset();

      // T83: same data but flag disabled — supplementary group path is skipped
      mconf_set_enable_sup_grp_eval(false);
      rule = build_rule(userset2_rule);
      CHECK(id++, "sup-grp: @userset2 no match with flag disabled",
            !rqs_is_matching_rule(*rule, "nobody", nullptr, sup_staff, nullptr,
                                  "*", "*", "*", *userset_list, *hgroup_list));
      rule.reset();

      sup_staff.reset();
      sup_other.reset();
   }

   /*
    * CS-2680, N-B-5: what a reference-side entry denotes. Only "host:" is
    * stripped - the reserved address prefixes are refused where a rule set is
    * written, and stripping one here would turn an address range into a host
    * name pattern that fits nothing.
    */
   printf("\n--- reference_pattern ---\n");
   CHECK(id++, "host: is stripped",
         strcmp(ocs::reference_pattern("host:gpu*"), "gpu*") == 0);
   CHECK(id++, "and the comparison is not case sensitive",
         strcmp(ocs::reference_pattern("HOST:gpu*"), "gpu*") == 0);
   CHECK(id++, "a plain pattern and a plain name are returned unchanged",
         strcmp(ocs::reference_pattern("gpu*"), "gpu*") == 0 &&
         strcmp(ocs::reference_pattern("gpu001"), "gpu001") == 0);
   CHECK(id++, "a host group reference is returned unchanged",
         strcmp(ocs::reference_pattern("@gpu_nodes"), "@gpu_nodes") == 0);
   CHECK(id++, "an address prefix is left alone, so it cannot quietly become a pattern",
         strcmp(ocs::reference_pattern("ip:10.0.0.0/8"), "ip:10.0.0.0/8") == 0 &&
         strcmp(ocs::reference_pattern("ip6:fd00::/8"), "ip6:fd00::/8") == 0);
   CHECK(id++, "an empty payload stays empty, and nothing is dereferenced",
         strcmp(ocs::reference_pattern("host:"), "") == 0 &&
         ocs::reference_pattern(nullptr) == nullptr);

   /*
    * CS-2680, N-B-5: what a host filter refuses to store. Both forms would
    * otherwise be accepted, displayed back unchanged and quietly match nothing -
    * and in an exclusion filter, matching nothing widens the limit instead of
    * narrowing it.
    *
    * The rules carry no limits, which verification accepts; that keeps the case
    * to the filter and needs no complex entry to be set up.
    */
   printf("\n--- host filter verification ---\n");
   {
      struct {
         const char *hosts;
         bool acceptable;
         const char *label;
      } scope_tests[] = {
         {"host:h*",        true,  "a matcher notation is accepted"},
         {"h*",             true,  "and so is the spelling without the prefix"},
         {"@hgrp1",         true,  "and a host group reference"},
         {"h1,host:h2",     true,  "and both spellings in one filter"},
         {"host:",          false, "an empty pattern is refused"},
         {"!host:",         false, "also in an exclusion filter, where it would widen"},
         {"ip:10.0.0.0/8",  false, "an address matcher is refused"},
         {"ip6:fd00::/8",   false, "and so is an IPv6 one"},
         {"h1,ip:10.0.0.1", false, "one bad entry refuses the whole filter"},
      };

      for (auto &t : scope_tests) {
         auto rqs = ocs::tom::ElementPtr<ocs::tom::RQS>::create();
         auto rules = ocs::tom::ListPtr<ocs::tom::RQR>::create("");
         ocs::tom::ListPtr<ocs::tom::AN> alp;

         rqs->set<RQS_name>("cs2687");
         auto rule = ocs::tom::ElementPtr<ocs::tom::RQR>::create();
         if (auto filter = rqs_parse_filter_from_string(t.hosts, nullptr)) {
            rule->set<RQR_filter_hosts>(std::move(filter));
         }
         rules->push_back(std::move(rule));
         rqs->set<RQS_rule>(std::move(rules));

         const bool ret = rqs_verify_attributes(*rqs, &alp, true, ocs::tom::ConstList<ocs::tom::CE>());

         CHECK(id++, t.label, ret == t.acceptable &&
               (t.acceptable || alp->size() > 0));

         alp.reset();
      }
   }

   /*
    * CS-3133: a complex used only in the formula of a dynamic limit is referenced. The formula is the value
    * of the limit (`slots=$num_proc*2`), the name is the limited complex.
    */
   printf("\n--- complexes referenced in a resource quota set ---\n");
   {
      auto rqs = ocs::tom::ElementPtr<ocs::tom::RQS>::create();
      rqs->set<RQS_name>("cs3133");
      auto rule = ocs::tom::ElementPtr<ocs::tom::RQR>::create();
      auto dynamic_limit = ocs::tom::ElementPtr<ocs::tom::RQRL>::create();
      dynamic_limit->set<RQRL_name>("slots");
      dynamic_limit->set<RQRL_value>("$num_proc*2");
      auto static_limit = ocs::tom::ElementPtr<ocs::tom::RQRL>::create();
      static_limit->set<RQRL_name>("h_vmem");
      static_limit->set<RQRL_value>("4G");
      auto limits = ocs::tom::ListPtr<ocs::tom::RQRL>::create("");
      limits->push_back(std::move(dynamic_limit));
      limits->push_back(std::move(static_limit));
      rule->set<RQR_limit>(std::move(limits));
      auto rules = ocs::tom::ListPtr<ocs::tom::RQR>::create("");
      rules->push_back(std::move(rule));
      rqs->set<RQS_rule>(std::move(rules));

      /**
       * @brief Is the complex of this name referenced by the resource quota set?
       * @param name the name of the complex
       * @return the result of sge_centry_referenced_in_rqs()
       */
      auto referenced = [&rqs](const char *name) {
         auto centry = ocs::tom::ElementPtr<ocs::tom::CE>::create();
         centry->set<CE_name>(name);
         return sge_centry_referenced_in_rqs(*rqs, *centry);
      };

      CHECK(id++, "the complex in the formula of a dynamic limit is referenced", referenced("num_proc"));
      CHECK(id++, "the complex a dynamic limit limits is referenced", referenced("slots"));
      CHECK(id++, "the complex of a static limit is referenced", referenced("h_vmem"));
      CHECK(id++, "a complex that appears nowhere is not referenced", !referenced("mem_free"));
      CHECK(id++, "a complex whose name is a prefix of the one in the formula is not referenced",
            !referenced("num"));
   }

   // the formatters, pinned as their dstring forms wrote them (CS-3463)
   {
      std::string out = "x";
      const auto expanded = rqs_parse_filter_from_string("{a,!b}", nullptr);
      CHECK(id++, "an expanding filter is written in braces, an excluded name with !, appended",
            ocs_rqs_filter_append(out, *expanded, nullptr) && out == "x{a,!b}");

      out.clear();
      const auto plain = rqs_parse_filter_from_string("a,b", nullptr);
      CHECK(id++, "a plain filter is written without braces", ocs_rqs_filter_append(out, *plain, nullptr) &&
                                                             out == "a,b");

      out.clear();
      CHECK(id++, "no filter writes nothing",
            !ocs_rqs_filter_append(out, ocs::tom::ConstElement<ocs::tom::RQRF>(), nullptr) && out.empty());
   }
   {
      // the expanding filters count per name, the others are left empty; order user/project/pe/queue/host
      const filter_t f = {"{*}", nullptr, "project1", "{*}", "{*}", "{*}"};
      auto rule = build_rule(f);
      std::string name = "old";
      CHECK(id++, "the rue name names the expanding filters and leaves the others empty",
            ocs_rqs_rue_name(name, *rule, "user1", "project1", "host1", "all.q", "pe1") &&
            name == "user1//pe1/all.q/host1/");
      name = "kept";
      CHECK(id++, "an empty rule gives no rue name and leaves the string as it was",
            !ocs_rqs_rue_name(name, ocs::tom::ConstElement<ocs::tom::RQR>(), "u", "p", "h", "q", "pe") &&
            name == "kept");
   }
   {
      auto rqs = ocs::tom::ElementPtr<ocs::tom::RQS>::create();
      rqs->set<RQS_name>("set1");
      auto rules = ocs::tom::ListPtr<ocs::tom::RQR>::create("");
      const filter_t user9 = {"user9", nullptr, nullptr, nullptr, nullptr, nullptr};
      auto named_rule = build_rule(user9);
      named_rule->set<RQR_name>("first");
      rules->push_back(std::move(named_rule));
      const filter_t user1 = {"user1", nullptr, nullptr, nullptr, nullptr, nullptr};
      rules->push_back(build_rule(user1));
      rqs->set<RQS_rule>(std::move(rules));

      /**
       * @brief Ask the set for the rule of a user
       * @param user the user of the request
       * @param rule_name receives the name of the rule
       * @return true if a rule matched
       */
      auto match = [&](const char *user, std::string &rule_name) {
         return static_cast<bool>(ocs_rqs_matching_rule(*rqs, user, "staff", ocs::tom::ConstList<ocs::tom::ST>(),
                                                        "p", "pe", "host1", "all.q", *userset_list, *hgroup_list,
                                                        rule_name));
      };

      std::string rule_name = "old";
      CHECK(id++, "a matching rule without a name is named by its position",
            match("user1", rule_name) && rule_name == "set1/2");
      CHECK(id++, "a matching rule with a name is named by it", match("user9", rule_name) && rule_name == "set1/first");
      rule_name = "kept";
      CHECK(id++, "without a match the rule name is left as it was", !match("user5", rule_name) && rule_name == "kept");
   }

   hgroup_list.reset();
   userset_list.reset();

   printf("\n%s — %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
