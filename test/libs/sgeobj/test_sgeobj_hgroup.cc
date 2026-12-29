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
 * @brief Unit tests for hgroup in `libs/sgeobj`
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#include "uti/ocs_Bootstrap.h"
#include "uti/ocs_Pattern.h"
#include "uti/sge_hostname.h"
#include "uti/ocs_Alloc.h"
#include "uti/sge_time.h"

#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_pack.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_hgroup.h"
#include "sgeobj/sge_host.h"
#include "sgeobj/sge_href.h"
#include "sgeobj/ocs_MatchCache.h"
#include "sgeobj/ocs_Matcher.h"
#include "sgeobj/sge_utility.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_PackCore.h"
#include "sgeobj/tom/ocs_tom_HM.h"
#include "sgeobj/tom/ocs_tom_HR.h"
#include "sgeobj/tom/ocs_tom_HGRP.h"
#include "sgeobj/tom/ocs_tom_EH.h"
#include "tom/ocs_ElementCore.h"

#include "ocs_test_model.h"

/*
 * CS-2438: admin and submit hosts become the members of the reserved host groups
 * "@admin_hosts" and "@submit_hosts"; "@exec_hosts" mirrors the execution host
 * list and is maintained by the system.
 *
 * hgroup_is_reserved() decides which groups may not be deleted, and
 * hgroup_is_system_maintained() which of them no role may write at all. The two
 * are deliberately separate: all three resist deletion, only @exec_hosts resists
 * modification. A single predicate would have made @admin_hosts read-only or
 * @exec_hosts deletable.
 *
 * The tests drive both predicates directly. The guards that use them live in the
 * qmaster (hgroup_del(), hgroup_mod()) and need a data store plus a GDI packet,
 * so they are covered by the testsuite checks rather than here.
 *
 * CS-2763: both predicates compare case-insensitively, because HGRP_name is an
 * SGE_HOST field and the object layer folds it. A predicate that answered
 * otherwise disagreed with the very lookup that finds the group.
 */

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

// ---------------------------------------------------------------------------
// hgroup_is_reserved()
// ---------------------------------------------------------------------------

static void
test_is_reserved() {
   printf("\n--- hgroup_is_reserved ---\n");

   // T01-T03: the three reserved names
   CHECK(1, "@admin_hosts is reserved", hgroup_is_reserved(ADMIN_HOSTGROUP));
   CHECK(2, "@submit_hosts is reserved", hgroup_is_reserved(SUBMIT_HOSTGROUP));
   CHECK(3, "@exec_hosts is reserved", hgroup_is_reserved(EXEC_HOSTGROUP));

   // T04: an ordinary group is not
   CHECK(4, "@allhosts is not reserved", !hgroup_is_reserved("@allhosts"));

   // T05: nullptr must not crash and must not be reserved -- hgroup_del() calls
   // this with lGetHost(), which returns nullptr for an unset field
   CHECK(5, "nullptr is not reserved", !hgroup_is_reserved(nullptr));

   // T06-T08: the leading '@' is part of the name. ocs::is_hgroup_name() is
   // name[0] == '@', so a bare "admin_hosts" is not a host group name at all and
   // must not be mistaken for the reserved one.
   CHECK(6, "admin_hosts without @ is not reserved", !hgroup_is_reserved("admin_hosts"));
   CHECK(7, "submit_hosts without @ is not reserved", !hgroup_is_reserved("submit_hosts"));
   CHECK(8, "exec_hosts without @ is not reserved", !hgroup_is_reserved("exec_hosts"));

   // T09-T11: look-alikes. A cluster may legitimately own these, and treating
   // them as reserved would make an admin's own group undeletable.
   CHECK(9, "@admin_host (singular) is not reserved", !hgroup_is_reserved("@admin_host"));
   CHECK(10, "@admin_hosts2 is not reserved", !hgroup_is_reserved("@admin_hosts2"));
   CHECK(11, "@my_admin_hosts is not reserved", !hgroup_is_reserved("@my_admin_hosts"));

   // T12-T13: matching is case INsensitive (CS-2763). These two used to assert
   // the opposite, on the stated parallel to the reserved usersets. The parallel
   // is false: US_name is an SGE_STRING field, HGRP_name is an SGE_HOST field,
   // and the object layer folds the latter. While these expectations stood,
   // "qconf -dhgrp @ADMIN_HOSTS" walked past the guard in hgroup_del() and was
   // stopped only by the spool file carrying the stored spelling.
   CHECK(12, "@ADMIN_HOSTS is reserved", hgroup_is_reserved("@ADMIN_HOSTS"));
   CHECK(13, "@Exec_Hosts is reserved", hgroup_is_reserved("@Exec_Hosts"));
   CHECK(13, "@Submit_Hosts is reserved", hgroup_is_reserved("@Submit_Hosts"));

   // T13a: folding must not reach past the name itself -- the look-alikes of
   // T09-T11 stay unreserved in any spelling
   CHECK(13, "@MY_ADMIN_HOSTS is not reserved", !hgroup_is_reserved("@MY_ADMIN_HOSTS"));
   CHECK(13, "@Admin_Hosts2 is not reserved", !hgroup_is_reserved("@Admin_Hosts2"));

   // T14: empty string
   CHECK(14, "empty name is not reserved", !hgroup_is_reserved(""));
}

// ---------------------------------------------------------------------------
// hgroup_is_system_maintained()
// ---------------------------------------------------------------------------

static void
test_is_system_maintained() {
   printf("\n--- hgroup_is_system_maintained ---\n");

   // T15: only @exec_hosts is refused for every role including manager
   CHECK(15, "@exec_hosts is system maintained", hgroup_is_system_maintained(EXEC_HOSTGROUP));

   // T15a: and in any spelling (CS-2763), for the reason given at T12-T13
   CHECK(15, "@EXEC_HOSTS is system maintained", hgroup_is_system_maintained("@EXEC_HOSTS"));
   CHECK(15, "@Exec_Hosts is system maintained", hgroup_is_system_maintained("@Exec_Hosts"));
   CHECK(15, "@my_exec_hosts is not system maintained",
         !hgroup_is_system_maintained("@my_exec_hosts"));

   // T16-T17: the writable reserved groups. This is the distinction that makes
   // two predicates necessary -- both are reserved, neither is read-only.
   CHECK(16, "@admin_hosts is writable", !hgroup_is_system_maintained(ADMIN_HOSTGROUP));
   CHECK(17, "@submit_hosts is writable", !hgroup_is_system_maintained(SUBMIT_HOSTGROUP));

   // T18-T19: ordinary group and nullptr
   CHECK(18, "@allhosts is not system maintained", !hgroup_is_system_maintained("@allhosts"));
   CHECK(19, "nullptr is not system maintained", !hgroup_is_system_maintained(nullptr));

   // T20: every system maintained group is also reserved -- the write refusal
   // would be pointless if the group could simply be deleted instead
   CHECK(20, "system maintained implies reserved",
         !hgroup_is_system_maintained(EXEC_HOSTGROUP) || hgroup_is_reserved(EXEC_HOSTGROUP));
}

// ---------------------------------------------------------------------------
// The constants themselves
// ---------------------------------------------------------------------------

static void
test_constants() {
   printf("\n--- reserved names ---\n");

   // T21-T23: all three must be valid host group names, or hgroup_check_name()
   // would reject the very groups the qmaster seeds at startup
   CHECK(21, "@admin_hosts is a host group name", ocs::is_hgroup_name(ADMIN_HOSTGROUP));
   CHECK(22, "@submit_hosts is a host group name", ocs::is_hgroup_name(SUBMIT_HOSTGROUP));
   CHECK(23, "@exec_hosts is a host group name", ocs::is_hgroup_name(EXEC_HOSTGROUP));

   // T24: the three names are distinct
   CHECK(24, "the reserved names are distinct",
         strcmp(ADMIN_HOSTGROUP, SUBMIT_HOSTGROUP) != 0 &&
         strcmp(ADMIN_HOSTGROUP, EXEC_HOSTGROUP) != 0 &&
         strcmp(SUBMIT_HOSTGROUP, EXEC_HOSTGROUP) != 0);

   // T25: they match what the RBAC specification names as predefined host groups
   // (04_Logical_View.md, "Source of Request" / "Protected Object Keys"). A typo
   // here would silently disconnect the rule engine from the seeded groups.
   CHECK(25, "names match the specification",
         strcmp(ADMIN_HOSTGROUP, "@admin_hosts") == 0 &&
         strcmp(SUBMIT_HOSTGROUP, "@submit_hosts") == 0 &&
         strcmp(EXEC_HOSTGROUP, "@exec_hosts") == 0);
}


// ---------------------------------------------------------------------------
// hgroup_update_cache() / hgroup_list_update_caches()  -- CS-2451
// ---------------------------------------------------------------------------

/*
 * hgroup_find_all_references() compares host names with sge_hostcmp(), which
 * consults ocs::Bootstrap for ignore_fqdn / default_domain. Bootstrap loads
 * $SGE_ROOT/$SGE_CELL/common/bootstrap on first access and calls sge_exit(1) if
 * it cannot, so a throwaway one is created here -- the same trick
 * test_sgeobj_qref.cc uses. The values only have to parse.
 */
static char s_sge_root[128];

static bool setup_bootstrap() {
   char path[256];

   snprintf(s_sge_root, sizeof(s_sge_root), "/tmp/test_sgeobj_hgroup_%ld", (long) getpid());
   if (mkdir(s_sge_root, 0755) != 0) {
      return false;
   }
   snprintf(path, sizeof(path), "%s/default", s_sge_root);
   if (mkdir(path, 0755) != 0) {
      return false;
   }
   snprintf(path, sizeof(path), "%s/default/common", s_sge_root);
   if (mkdir(path, 0755) != 0) {
      return false;
   }
   snprintf(path, sizeof(path), "%s/default/common/bootstrap", s_sge_root);

   FILE *fp = fopen(path, "w");
   if (fp == nullptr) {
      return false;
   }
   fprintf(fp,
           "admin_user        none\n"
           "default_domain    none\n"
           "ignore_fqdn       true\n"
           "spooling_method   classic\n"
           "spooling_lib      none\n"
           "spooling_params   none\n"
           "binary_path       none\n"
           "qmaster_spool_dir none\n"
           "security_mode     none\n");
   fclose(fp);

   setenv("SGE_ROOT", s_sge_root, 1);
   setenv("SGE_CELL", "default", 1);
   return true;
}

static void teardown_bootstrap() {
   char path[256];

   snprintf(path, sizeof(path), "%s/default/common/bootstrap", s_sge_root);
   unlink(path);
   snprintf(path, sizeof(path), "%s/default/common", s_sge_root);
   rmdir(path);
   snprintf(path, sizeof(path), "%s/default", s_sge_root);
   rmdir(path);
   rmdir(s_sge_root);
}

/**
 * @brief Append a host group with the given members
 *
 * Name validation off: these lists are built by hand, not accepted from a client.
 *
 * @param list the host group list, created if empty
 * @param name the group name
 * @param members the member names
 * @return the new element, or an empty handle if the group could not be created
 */
static ocs::tom::Element<ocs::tom::HGRP>
add_hgroup(ocs::tom::ListPtr<ocs::tom::HGRP> &list, const char *name,
           std::initializer_list<const char *> members) {
   ocs::tom::ListPtr<ocs::tom::HR> hrefs;

   for (const char *m : members) {
      href_list_add(hrefs, nullptr, m);
   }

   /* hgroup_create() takes ownership of hrefs, also when it fails */
   auto hgroup = hgroup_create(nullptr, name, std::move(hrefs), false);
   if (!hgroup) {
      return nullptr;
   }
   if (!list) {
      list = ocs::tom::ListPtr<ocs::tom::HGRP>::create("hgroups");
   }
   return list->push_back(std::move(hgroup));
}

/**
 * @brief Does the cache equal a fresh walk, element by element and in order?
 *
 * The cache must reproduce the walk exactly -- see the note on duplicates below.
 *
 * @param hgroup the group whose cache is compared
 * @param master_list the groups the walk resolves against
 * @return true if the cache equals the walk
 */
static bool
cache_equals_walk(const ocs::tom::ConstElement<ocs::tom::HGRP> hgroup,
                  const ocs::tom::ConstList<ocs::tom::HGRP> master_list) {
   ocs::tom::ListPtr<ocs::tom::HR> walked;

   if (!hgroup_find_all_references(hgroup, nullptr, master_list, &walked, nullptr)) {
      return false;
   }

   ocs::tom::ConstList<ocs::tom::HR> cached = hgroup.get<HGRP_cached_hosts>();
   bool ok = cached.size() == walked->size();
   ocs::tom::ConstElement<ocs::tom::HR> c = cached.front();
   ocs::tom::ConstElement<ocs::tom::HR> w = walked->front();

   while (ok && c != nullptr && w != nullptr) {
      ok = (sge_hostcmp(c.get<HR_name>(), w.get<HR_name>()) == 0);
      c = c.next();
      w = w.next();
   }
   return ok;
}

/**
 * @brief Does the cache of a group hold a host?
 *
 * @param master_list the groups
 * @param group the group whose cache is asked
 * @param host the host
 * @return true if the group exists and its cache holds the host
 */
static bool
cached_has(const ocs::tom::ConstList<ocs::tom::HGRP> master_list, const char *group, const char *host) {
   ocs::tom::ConstElement<ocs::tom::HGRP> hgroup = master_list.find_first<HGRP_name>(ocs::tom::Host(group));
   return hgroup != nullptr && href_list_locate(hgroup.get<HGRP_cached_hosts>(), host) != nullptr;
}

/**
 * @brief hgroup_update_cache() and hgroup_list_update_caches() fill and refresh the caches
 */
static void
test_update_cache() {
   printf("\n--- hgroup_update_cache ---\n");

   ocs::tom::ListPtr<ocs::tom::HGRP> master_list;

   /* @leaf -> two hosts;  @mid -> @leaf;  @top -> @mid + a host of its own */
   add_hgroup(master_list, "@leaf", {"hosta", "hostb"});
   add_hgroup(master_list, "@mid", {"@leaf"});
   add_hgroup(master_list, "@top", {"@mid", "hostc"});

   CHECK(26, "nothing is cached before the first update",
         master_list->find_first<HGRP_name>(ocs::tom::Host("@leaf")).get<HGRP_cache_version>() == 0);

   CHECK(27, "hgroup_list_update_caches succeeds",
         hgroup_list_update_caches(master_list, nullptr));

   CHECK(28, "@leaf caches its own hosts",
         cached_has(master_list, "@leaf", "hosta") && cached_has(master_list, "@leaf", "hostb"));
   CHECK(29, "@mid resolves one level down",
         cached_has(master_list, "@mid", "hosta") && cached_has(master_list, "@mid", "hostb"));
   CHECK(30, "@top resolves two levels down and keeps its own host",
         cached_has(master_list, "@top", "hosta") && cached_has(master_list, "@top", "hostc"));
   CHECK(31, "no group reference leaks into a cache",
         !cached_has(master_list, "@top", "@mid") && !cached_has(master_list, "@mid", "@leaf"));

   {
      bool all = true;

      for (const ocs::tom::ConstElement<ocs::tom::HGRP> hgroup : ocs::tom::ConstList<ocs::tom::HGRP>(master_list)) {
         all &= (hgroup.get<HGRP_cache_version>() != 0) && cache_equals_walk(hgroup, master_list);
      }
      CHECK(32, "every cache equals a fresh walk and carries a version", all);
   }

   /* the nested case: change @leaf, and the containers must follow */
   {
      ocs::tom::Element<ocs::tom::HGRP> leaf = master_list->find_first<HGRP_name>(ocs::tom::Host("@leaf"));
      ocs::tom::ListPtr<ocs::tom::HR> new_hosts;

      href_list_add(new_hosts, nullptr, "hosta");
      href_list_add(new_hosts, nullptr, "hostd");
      leaf.set<HGRP_host_list>(std::move(new_hosts));

      /* what the qmaster does in hgroup_success(): the group plus its referencees */
      ocs::tom::ListPtr<ocs::tom::HR> referencees;
      CHECK(33, "the referencees of @leaf are found transitively",
            hgroup_find_all_referencees(leaf, nullptr, master_list, &referencees) &&
            referencees->find_first<HR_name>(ocs::tom::Host("@mid")) != nullptr &&
            referencees->find_first<HR_name>(ocs::tom::Host("@top")) != nullptr);

      hgroup_update_cache(leaf, nullptr, master_list);
      for (const ocs::tom::ConstElement<ocs::tom::HR> href : ocs::tom::ConstList<ocs::tom::HR>(referencees)) {
         hgroup_update_cache(master_list->find_first<HGRP_name>(href.get<HR_name>()),
                             nullptr, master_list);
      }
      referencees.reset();

      CHECK(34, "the removed host is gone from @top",
            !cached_has(master_list, "@top", "hostb"));
      CHECK(35, "the added host reached @top",
            cached_has(master_list, "@top", "hostd"));
      CHECK(36, "@top still has its own host",
            cached_has(master_list, "@top", "hostc"));
   }

   /*
    * The empty result -- this is what HGRP_cache_version is FOR.
    *
    * the list library represents an empty list as nullptr, so "resolved to no hosts" and
    * "never computed" are the same value in HGRP_cached_hosts. Only the version
    * tells them apart, and a consumer that checked the list alone would fall
    * back to the walk forever on a group that legitimately resolves to nothing.
    *
    * Two ways to get there, both exercised: a group with no members at all, and
    * a group whose only member is a group that does not exist. The second is not
    * an error: href_list_find_references() skips a reference it cannot locate
    * and still reports success. Through GDI it cannot happen -- hgroup_mod()
    * rejects unknown references via hgroup_list_exists() -- but a spool file
    * written by hand can produce it, and it must not poison the cache.
    */
   {
      ocs::tom::Element<ocs::tom::HGRP> empty = add_hgroup(master_list, "@empty", {});
      ocs::tom::Element<ocs::tom::HGRP> dangling = add_hgroup(master_list, "@dangling", {"@does_not_exist"});

      CHECK(37, "a group with no members caches successfully",
            hgroup_update_cache(empty, nullptr, master_list));
      CHECK(38, "a dangling group reference is skipped, not an error",
            hgroup_update_cache(dangling, nullptr, master_list));
      CHECK(39, "both resolve to no hosts at all",
            empty.get<HGRP_cached_hosts>() == nullptr && dangling.get<HGRP_cached_hosts>() == nullptr);
      CHECK(40, "and both are still marked computed -- empty is not uncomputed",
            empty.get<HGRP_cache_version>() != 0 &&
            dangling.get<HGRP_cache_version>() != 0);
   }
}


// ---------------------------------------------------------------------------
// host_is_referenced() and the reserved groups -- CS-2438
// ---------------------------------------------------------------------------

/**
 * @brief host_is_referenced() decides whether "qconf -de" may delete an exec host
 *
 * It walks the host groups, and before CS-2438 the admin and submit host lists were NOT host groups, so being an
 * admin host never blocked a deletion. Seeding @admin_hosts with the qmaster host turned that into a deadlock: the
 * deletion is refused because the host is in @admin_hosts, and hgroup_mod() refuses to take the qmaster host out of
 * @admin_hosts, so no command sequence gets the user out of it. Caught by system_tests/clients/qconf,
 * qconf_de_check.
 */
static void
test_host_is_referenced_reserved() {
   printf("\n--- host_is_referenced and reserved groups ---\n");

   auto host = ocs::tom::ElementPtr<ocs::tom::EH>::create();
   host->set<EH_name>(ocs::tom::Host("hosta"));

   /* one group at a time, so a passing case cannot be masked by another group */
   for (int i = 0; i < 3; i++) {
      const char *reserved[] = {ADMIN_HOSTGROUP, SUBMIT_HOSTGROUP, EXEC_HOSTGROUP};
      ocs::tom::ListPtr<ocs::tom::HGRP> hgrp_list;
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;

      add_hgroup(hgrp_list, reserved[i], {"hosta"});
      bool referenced = host_is_referenced(*host, &answer_list, nullptr, hgrp_list);

      CHECK(41 + i, reserved[i], !referenced);
      answer_list.reset();
   }

   /* the skip must not swallow real references */
   {
      ocs::tom::ListPtr<ocs::tom::HGRP> hgrp_list;
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;

      add_hgroup(hgrp_list, "@userowned", {"hosta"});
      CHECK(44, "a user group still counts as a reference",
            host_is_referenced(*host, &answer_list, nullptr, hgrp_list));
      answer_list.reset();
   }

   /* the deliberate boundary: reserved groups are skipped as GROUPS, not as a
    * source of hosts. A user group that pulls in @admin_hosts is still that
    * user's own configuration naming this host, and they can edit it -- so it
    * counts, and there is no deadlock. */
   {
      ocs::tom::ListPtr<ocs::tom::HGRP> hgrp_list;
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;

      add_hgroup(hgrp_list, ADMIN_HOSTGROUP, {"hosta"});
      add_hgroup(hgrp_list, "@wraps_admin", {ADMIN_HOSTGROUP});
      CHECK(45, "a user group referencing a reserved group still counts",
            host_is_referenced(*host, &answer_list, nullptr, hgrp_list));
      answer_list.reset();
   }

}

/**
 * @brief What names a host, and what only happens to contain it -- CS-3745
 *
 * A host group or a cluster queue which reaches the host through @exec_hosts, at any depth, or through a matcher does
 * not keep it from being deleted. The queues have a queue instance on the host in every case, as in the qmaster.
 */
static void
test_host_is_referenced_names() {
   printf("\n--- host_is_referenced: named or only reached ---\n");

   auto host = ocs::tom::ElementPtr<ocs::tom::EH>::create();
   host->set<EH_name>(ocs::tom::Host("hosta"));

   ocs::tom::ListPtr<ocs::tom::HGRP> hgrp_list;
   add_hgroup(hgrp_list, EXEC_HOSTGROUP, {"hosta", "hostb"});
   add_hgroup(hgrp_list, "@inner", {EXEC_HOSTGROUP});
   add_hgroup(hgrp_list, "@outer", {"@inner"});
   add_hgroup(hgrp_list, "@pattern", {"host:hosta*"});
   const ocs::tom::Element<ocs::tom::HGRP> queue_group = add_hgroup(hgrp_list, "@@test.q", {});

   auto queue_list = ocs::tom::ListPtr<ocs::tom::CQ>::create("");
   const auto cqueue = queue_list->emplace_back<CQ_name>("test.q");
   auto qinstance_list = ocs::tom::ListPtr<ocs::tom::QU>::create("");
   qinstance_list->emplace_back<QU_qhostname>(ocs::tom::Host("hosta"));
   cqueue.set<CQ_qinstances>(std::move(qinstance_list));

   const auto referenced = [&](const std::vector<std::string> *leaving_groups = nullptr) {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      return host_is_referenced(*host, &answer_list, queue_list, hgrp_list, leaving_groups);
   };
   const auto set_queue_member = [&](const char *member) {
      ocs::tom::ListPtr<ocs::tom::HR> members;
      href_list_add(members, nullptr, member);
      queue_group.set<HGRP_host_list>(std::move(members));
   };

   // T136-T140: the queue reaches the host without naming it, and so do all the host groups
   int id = 136;
   for (const char *member : {EXEC_HOSTGROUP, "@inner", "@outer", "@pattern", "host:host*"}) {
      set_queue_member(member);
      CHECK(id++, member, !referenced());
   }

   // T141: the queue names the host
   set_queue_member("hosta");
   CHECK(141, "a queue which names the host is a reference", referenced());

   // T142-T144: a host group names it, and the queue uses that group through another one
   const ocs::tom::Element<ocs::tom::HGRP> named = add_hgroup(hgrp_list, "@named", {"hosta", EXEC_HOSTGROUP});
   add_hgroup(hgrp_list, "@wrap", {"@named"});
   set_queue_member("@wrap");
   CHECK(142, "a queue which reaches a group naming the host is a reference", referenced());
   set_queue_member("@outer");
   CHECK(143, "a group naming the host beside @exec_hosts is a reference", referenced());
   const std::vector<std::string> leaving{named.get<HGRP_name>().c_str()};
   set_queue_member("@wrap");
   CHECK(144, "an entry the caller takes out itself is none", !referenced(&leaving));

   // T145: the queue is still seen when the entry of the group does not count
   set_queue_member("hosta");
   CHECK(145, "a queue naming the host is a reference although the group is left", referenced(&leaving));
}

// ---------------------------------------------------------------------------
// classify_member() and its neighbours
// ---------------------------------------------------------------------------

/*
 * CS-2681: a host group member may describe a set of hosts instead of naming
 * one. The classification is what tells the three member classes apart, and it
 * lives in the core rather than behind the edition boundary because the host
 * name normaliser needs it and every host value of the system passes through
 * that. What the prefixes mean is interpreted elsewhere; here they are only
 * recognised.
 */
static void
test_classify_member() {
   printf("\n--- classify_member ---\n");

   // T46-T47: a leading '@' decides, and it decides first
   CHECK(46, "@gpu_nodes is a group reference",
         ocs::classify_member("@gpu_nodes") == ocs::MemberClass::GROUP_REFERENCE);
   CHECK(47, "@host:gpu* is a group reference, not a matcher",
         ocs::classify_member("@host:gpu*") == ocs::MemberClass::GROUP_REFERENCE);

   // T48-T50: the prefix comparison is not case-sensitive
   CHECK(48, "host:gpu* is a matcher",
         ocs::classify_member("host:gpu*") == ocs::MemberClass::MATCHER);
   CHECK(49, "HOST:gpu* is a matcher",
         ocs::classify_member("HOST:gpu*") == ocs::MemberClass::MATCHER);
   CHECK(50, "HoSt:gpu* is a matcher",
         ocs::classify_member("HoSt:gpu*") == ocs::MemberClass::MATCHER);

   // T51-T52: the reserved prefixes are matchers too, so that validation can
   // refuse them with a message of their own instead of reporting an unknown host
   CHECK(51, "ip:10.1.0.0-10.1.0.99 is a matcher",
         ocs::classify_member("ip:10.1.0.0-10.1.0.99") == ocs::MemberClass::MATCHER);
   CHECK(52, "ip6:fe80::/10 is a matcher",
         ocs::classify_member("ip6:fe80::/10") == ocs::MemberClass::MATCHER);
   CHECK(53, "ip6: is told apart from ip:",
         ocs::matcher_kind("ip6:fe80::/10") == ocs::MatcherKind::IP6);
   CHECK(54, "ip: is told apart from ip6:",
         ocs::matcher_kind("ip:10.1.0.5") == ocs::MatcherKind::IP);

   // T55-T59: everything else is a literal host name, unchanged
   CHECK(55, "node001 is a literal host name",
         ocs::classify_member("node001") == ocs::MemberClass::LITERAL_HOST);
   CHECK(56, "hostname01 is a literal host name - the prefix is host: and nothing else",
         ocs::classify_member("hostname01") == ocs::MemberClass::LITERAL_HOST);
   CHECK(57, "ip is a literal host name",
         ocs::classify_member("ip") == ocs::MemberClass::LITERAL_HOST);
   CHECK(58, "the empty name is a literal host name",
         ocs::classify_member("") == ocs::MemberClass::LITERAL_HOST);
   CHECK(59, "nullptr is a literal host name",
         ocs::classify_member(nullptr) == ocs::MemberClass::LITERAL_HOST);

   // T60-T63: the payload is the member without its prefix
   CHECK(60, "the payload of host:gpu* is gpu*",
         strcmp(ocs::matcher_payload("host:gpu*"), "gpu*") == 0);
   CHECK(61, "the payload of ip6:fe80::/10 is fe80::/10",
         strcmp(ocs::matcher_payload("ip6:fe80::/10"), "fe80::/10") == 0);
   CHECK(62, "the payload of HOST: is empty, not absent",
         ocs::matcher_payload("HOST:") != nullptr && ocs::matcher_payload("HOST:")[0] == '\0');
   CHECK(63, "a literal host name has no payload",
         ocs::matcher_payload("node001") == nullptr);
}

// ---------------------------------------------------------------------------
// sge_hostmatch_pattern()
// ---------------------------------------------------------------------------

/*
 * CS-2681: the comparison of a stored pattern against a host name. It differs
 * from sge_hostmatch() in that only the host side is normalised - the pattern
 * was brought into canonical form when it was written - and in that both sides
 * are lowered, as host names compare everywhere else in the system.
 *
 * Runs under the throwaway bootstrap environment of this file, that is with
 * ignore_fqdn set and no default domain. The domain rules cannot be varied
 * within one process: ocs::Bootstrap keeps its setters private and reads its
 * configuration once.
 */
static void
test_hostmatch_pattern() {
   printf("\n--- sge_hostmatch_pattern ---\n");

   CHECK(64, "the environment of this group has ignore_fqdn set",
         ocs::Bootstrap::get_ignore_fqdn() && !ocs::Bootstrap::has_default_domain());

   // T65-T71: the fnmatch metacharacters, negation among them
   CHECK(65, "node* matches node001", sge_hostmatch_pattern("node*", "node001") == 0);
   CHECK(66, "node* does not match gpu001", sge_hostmatch_pattern("node*", "gpu001") != 0);
   CHECK(67, "node00? matches node001", sge_hostmatch_pattern("node00?", "node001") == 0);
   CHECK(68, "node[0-9]* matches node001", sge_hostmatch_pattern("node[0-9]*", "node001") == 0);
   CHECK(69, "node[!0-9]* does not match node001",
         sge_hostmatch_pattern("node[!0-9]*", "node001") != 0);
   CHECK(70, "node[!0-9]* matches nodeX01",
         sge_hostmatch_pattern("node[!0-9]*", "nodeX01") == 0);
   CHECK(71, "a missing argument is an error, not a match",
         sge_hostmatch_pattern(nullptr, "node001") == -1 &&
         sge_hostmatch_pattern("node*", nullptr) == -1);

   // T72-T73: case-insensitive on both sides
   CHECK(72, "Node* matches node001", sge_hostmatch_pattern("Node*", "node001") == 0);
   CHECK(73, "node* matches NODE001", sge_hostmatch_pattern("node*", "NODE001") == 0);

   // T74: the candidate is normalised
   CHECK(74, "with ignore_fqdn, node* matches node001.example.com",
         sge_hostmatch_pattern("node*", "node001.example.com") == 0);

   // T75-T76: the pattern is not. sge_hostmatch() sends both sides through
   // sge_hostcpy(), which looks for a dot without knowing what a bracket
   // expression is and cuts this pattern down to "node[0" - the reason this
   // function exists is that the stored pattern must survive the comparison.
   CHECK(75, "with ignore_fqdn, a dot inside a bracket expression survives",
         sge_hostmatch_pattern("node[0.9]x", "node0x") == 0);
   CHECK(76, "sge_hostmatch would have cut the same pattern",
         sge_hostmatch("node[0.9]x", "node0x") != 0);

   // T77: a pattern whose domain no longer matches the domain rules in force
   // fails; it does not widen
   CHECK(77, "with ignore_fqdn, node*.example.com admits nothing",
         sge_hostmatch_pattern("node*.example.com", "node001") != 0);
}

// ---------------------------------------------------------------------------
// The three member classes on the write path
// ---------------------------------------------------------------------------

/**
 * @brief The member classes of a host group on the write path (CS-2682)
 *
 * Everything here is core code and answers the same in both editions - the branch structure is identical, only what
 * lies behind ocs::Matcher differs. Whether a matcher can be *stored* is therefore not tested here but in the
 * extension's own test, where the implementation exists.
 */
static void
test_member_classes() {
   printf("\n--- member classes on the write path ---\n");

   // A matcher must reach neither output of the difference. The host side of it
   // is what missing execution host objects are created from, so a matcher
   // landing there would bring an execution host named after it into being -
   // and through @exec_hosts that host would join the candidate set matchers
   // are resolved against.
   {
      auto before = ocs::tom::ListPtr<ocs::tom::HR>::create("before");
      auto after = ocs::tom::ListPtr<ocs::tom::HR>::create("after");
      ocs::tom::ListPtr<ocs::tom::HR> add_hosts;
      ocs::tom::ListPtr<ocs::tom::HR> add_groups;
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;

      before->emplace_back<HR_name>(ocs::tom::Host("node001"));
      after->emplace_back<HR_name>(ocs::tom::Host("node001"));
      after->emplace_back<HR_name>(ocs::tom::Host("node002"));
      after->emplace_back<HR_name>(ocs::tom::Host("@other"));
      after->emplace_back<HR_name>(ocs::tom::Host("host:gpu*"));

      CHECK(78, "the difference of two member lists succeeds",
            href_list_compare(after, &answer_list, before, &add_hosts, &add_groups, nullptr, nullptr));
      CHECK(79, "the added host is found",
            href_list_locate(*add_hosts, "node002") != nullptr);
      CHECK(80, "the added group is found",
            href_list_locate(*add_groups, "@other") != nullptr);
      CHECK(81, "the matcher is not among the hosts -- no execution host is made of it",
            href_list_locate(*add_hosts, "host:gpu*") == nullptr);
      CHECK(82, "and not among the groups either",
            href_list_locate(*add_groups, "host:gpu*") == nullptr);

      answer_list.reset();
   }

   // Two members denoting the same set are collapsed, and the collapse is
   // reported. Dropping one silently is what a security relevant object cannot
   // afford; the report carries STATUS_OK so it cannot fail the client. A debug
   // build refuses the duplicate already at the append (N-H-18), so the checks
   // are suspended while the input is built.
   {
      const ocs::tom::UniqueCheckSuspension suspension;
      auto members = ocs::tom::ListPtr<ocs::tom::HR>::create("members");
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;

      members->emplace_back<HR_name>(ocs::tom::Host("host:gpu*"));
      members->emplace_back<HR_name>(ocs::tom::Host("node001"));
      members->emplace_back<HR_name>(ocs::tom::Host("HOST:GPU*"));

      href_list_make_uniq(members, &answer_list);

      CHECK(83, "the duplicate matcher is gone, case notwithstanding",
            members->size() == 2);
      CHECK(84, "the collapse is reported",
            answer_list->size() == 1);
      CHECK(85, "and the report cannot fail the client",
            answer_list->front().get<AN_status>() == STATUS_OK);

      answer_list.reset();
   }

   // Two matchers that differ are two members. They would collide if the host
   // name normaliser truncated them at their first dot, as it does a host name.
   {
      auto members = ocs::tom::ListPtr<ocs::tom::HR>::create("members");
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;

      members->emplace_back<HR_name>(ocs::tom::Host("host:gpu*.a.example.com"));
      members->emplace_back<HR_name>(ocs::tom::Host("host:gpu*.b.example.com"));

      href_list_make_uniq(members, &answer_list);

      CHECK(86, "two different matchers stay two members",
            members->size() == 2);
      CHECK(87, "and each is found under its own name",
            href_list_locate(*members, "host:gpu*.a.example.com") != nullptr &&
            href_list_locate(*members, "host:gpu*.b.example.com") != nullptr);

      answer_list.reset();
   }

   // A host group member may be a matcher; the name of a host never may.
   {
      ocs::tom::ListPtr<ocs::tom::AN> answer_list;

      CHECK(88, "a host may not be named after a matcher",
            !verify_host_name(&answer_list, "host:gpu*"));
      answer_list.reset();

      CHECK(89, "an ordinary host name is still accepted",
            verify_host_name(&answer_list, "node001.example.com"));
      answer_list.reset();
   }
}

// ---------------------------------------------------------------------------
// Enumeration: the three-class walk and its third output
// ---------------------------------------------------------------------------

/*
 * CS-2683. The walk is the second enumeration path -- the one that deliberately
 * does not use the cache. It has to know the third member class itself, expand
 * matchers over the candidate set, and hand the matchers back separately so an
 * interface can show them.
 *
 * Whether a matcher captures anything depends on the edition: the open source
 * build compiles the same branches but its expansion contributes no hosts. Both
 * are asserted, so the boundary is evidenced rather than assumed.
 */

/** @brief Add a host group with the given members to a list
 *
 * @param list the host group list, created if empty
 * @param name the group name
 * @param members the member names, nullptr-terminated
 * @return the new element
 */
static ocs::tom::Element<ocs::tom::HGRP>
add_group(ocs::tom::ListPtr<ocs::tom::HGRP> &list, const char *name, const char *const *members) {
   if (!list) {
      list = ocs::tom::ListPtr<ocs::tom::HGRP>::create("hgroups");
   }
   ocs::tom::Element<ocs::tom::HGRP> hgroup = list->emplace_back<HGRP_name>(ocs::tom::Host(name));
   ocs::tom::ListPtr<ocs::tom::HR> member_list;

   for (int i = 0; members[i] != nullptr; i++) {
      if (!member_list) {
         member_list = ocs::tom::ListPtr<ocs::tom::HR>::create("members");
      }
      member_list->emplace_back<HR_name>(ocs::tom::Host(members[i]));
   }
   hgroup.set<HGRP_host_list>(std::move(member_list));
   return hgroup;
}

/**
 * @brief The three-class walk and its third output
 */
static void
test_walk_three_classes() {
   printf("\n--- the three-class walk ---\n");

   const char *const exec_members[] = {"gpu001", "gpu002", "node001", nullptr};
   const char *const sub_members[] = {"login01", nullptr};
   const char *const top_members[] = {"host:gpu*", "node001", "@sub", nullptr};

   ocs::tom::ListPtr<ocs::tom::HGRP> hgroup_list;
   add_group(hgroup_list, EXEC_HOSTGROUP, exec_members);
   add_group(hgroup_list, "@sub", sub_members);
   ocs::tom::Element<ocs::tom::HGRP> top = add_group(hgroup_list, "@top", top_members);

   ocs::tom::ListPtr<ocs::tom::HR> hosts;
   ocs::tom::ListPtr<ocs::tom::HR> groups;
   ocs::tom::ListPtr<ocs::tom::HR> matchers;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   CHECK(90, "the walk succeeds",
         hgroup_find_all_references(top, &answer_list, hgroup_list, &hosts, &groups, &matchers));

   // T91-T92: the classes stay apart -- this is what keeps an execution host
   // from ever being created out of a pattern
   CHECK(91, "the matcher comes back separately",
         matchers->size() == 1 && href_list_locate(*matchers, "host:gpu*") != nullptr);
   CHECK(92, "and never as a host or a group",
         href_list_locate(*hosts, "host:gpu*") == nullptr &&
         href_list_locate(*groups, "host:gpu*") == nullptr);

   // T93: the literal member and the one reached through the reference
   CHECK(93, "the literal members are found, directly and through the reference",
         href_list_locate(*hosts, "node001") != nullptr &&
         href_list_locate(*hosts, "login01") != nullptr);

   // T94: the expansion, and the edition boundary
#ifdef WITH_EXTENSIONS
   CHECK(94, "the matcher captures the hosts of the candidate set that fit it",
         href_list_locate(*hosts, "gpu001") != nullptr &&
         href_list_locate(*hosts, "gpu002") != nullptr);
#else
   CHECK(94, "without the extensions the matcher captures nothing",
         href_list_locate(*hosts, "gpu001") == nullptr &&
         href_list_locate(*hosts, "gpu002") == nullptr);
#endif

   // T95: the walk can be asked for the hosts a configuration *names*, without
   // what its matchers describe. That distinction is what keeps a host a matcher
   // happens to capture from becoming undeletable: a matcher names nothing, and
   // a host leaving the set it describes is what the set is for.
   {
      ocs::tom::ListPtr<ocs::tom::HR> named;

      hgroup_find_all_references(top, &answer_list, hgroup_list, &named, nullptr, nullptr, false);
      CHECK(95, "without expansion only the named hosts come back",
            href_list_locate(*named, "node001") != nullptr &&
            href_list_locate(*named, "login01") != nullptr &&
            href_list_locate(*named, "gpu001") == nullptr &&
            href_list_locate(*named, "gpu002") == nullptr);
   }

   answer_list.reset();
}

// ---------------------------------------------------------------------------
// Enumeration: generated trees against an independent oracle
// ---------------------------------------------------------------------------

/*
 * N-W-1 demands that both enumeration paths yield the same set. Today they are
 * the same function, so that equality is structural -- which is exactly why it
 * is worth pinning: the note on the walk explains under what circumstances
 * somebody might be tempted to make the cache the faster of the two.
 *
 * The oracle makes the test more than a tautology. It flattens each tree by a
 * second, obvious implementation written here, so a wrong answer that both
 * paths share is caught as well.
 */

/// Deterministic, so a failure can be reproduced from the test name alone
static unsigned int s_seed = 20260913u;

/** @brief A small deterministic pseudo random number generator
 * @param bound exclusive upper bound
 * @return a value in [0, bound)
 */
static unsigned int
next_random(const unsigned int bound) {
   s_seed = s_seed * 1103515245u + 12345u;
   return (s_seed >> 16) % bound;
}

/** @brief Flatten a group the obvious way, independently of the product
 *
 * @param hgroup_list the groups
 * @param name the group to flatten
 * @param candidates the hosts a matcher is resolved against
 * @param[out] out receives the host names
 * @param depth guards against a cycle the generator should not produce
 */
static void
oracle_flatten(const ocs::tom::ConstList<ocs::tom::HGRP> hgroup_list, const char *name,
               const ocs::tom::ConstList<ocs::tom::HR> candidates, ocs::tom::ListPtr<ocs::tom::HR> &out,
               const int depth) {
   if (depth > 32) {
      return;
   }
   ocs::tom::ConstElement<ocs::tom::HGRP> hgroup = hgroup_list.find_first<HGRP_name>(ocs::tom::Host(name));

   if (hgroup == nullptr) {
      return;
   }
   for (ocs::tom::ConstElement<ocs::tom::HR> member : hgroup.get<HGRP_host_list>()) {
      const char *member_name = member.get<HR_name>();

      switch (ocs::classify_member(member_name)) {
         case ocs::MemberClass::GROUP_REFERENCE:
            oracle_flatten(hgroup_list, member_name, candidates, out, depth + 1);
            break;
         case ocs::MemberClass::MATCHER:
#ifdef WITH_EXTENSIONS
            for (const ocs::tom::ConstElement<ocs::tom::HR> candidate : candidates) {
               const char *host = candidate.get<HR_name>();

               if (sge_hostmatch_pattern(ocs::matcher_payload(member_name), host) == 0) {
                  href_list_add(out, nullptr, host);
               }
            }
#endif
            break;
         case ocs::MemberClass::LITERAL_HOST:
            href_list_add(out, nullptr, member_name);
            break;
      }
   }
}

/** @brief Do two host reference lists hold the same set of names?
 *
 * @param a one list
 * @param b the other
 * @return true if each holds exactly the names of the other
 */
static bool
same_host_set(const ocs::tom::ConstList<ocs::tom::HR> a, const ocs::tom::ConstList<ocs::tom::HR> b) {
   if (a.size() != b.size()) {
      return false;
   }
   for (const ocs::tom::ConstElement<ocs::tom::HR> href : a) {
      if (href_list_locate(b, href.get<HR_name>()) == nullptr) {
         return false;
      }
   }
   return true;
}

/** @brief Print the first disagreement, so a failure names its own case
 *
 * @param hgroup_list the generated tree
 * @param name the group that disagreed
 * @param expected what the oracle says
 * @param got what the product says
 * @param what which path produced it
 * @return nothing
 */
static void
dump_mismatch(const ocs::tom::ConstList<ocs::tom::HGRP> hgroup_list, const char *name,
              const ocs::tom::ConstList<ocs::tom::HR> expected, const ocs::tom::ConstList<ocs::tom::HR> got,
              const char *what) {
   printf("      mismatch in %s for %s\n", what, name);
   for (const ocs::tom::ConstElement<ocs::tom::HGRP> hgroup : hgroup_list) {
      printf("        %-14s = %s\n", hgroup.get<HGRP_name>().c_str(),
             ocs_href_list_text(hgroup.get<HGRP_host_list>()).c_str());
   }
   printf("        expected = %s\n        got      = %s\n", ocs_href_list_text(expected).c_str(),
          ocs_href_list_text(got).c_str());
}

/**
 * @brief Generated group trees against an independent oracle
 */
static void
test_generated_trees() {
   printf("\n--- generated group trees ---\n");

   constexpr int TREES = 40;
   constexpr int GROUPS = 8;
   constexpr int CANDIDATES = 12;
   const char *const patterns[] = {"host:h0*", "host:h1*", "host:h?1", "host:x*", "host:*"};

   int cache_mismatches = 0;
   int walk_mismatches = 0;
   int invariant_breaks = 0;
   int unfindable = 0;

   for (int tree = 0; tree < TREES; tree++) {
      auto hgroup_list = ocs::tom::ListPtr<ocs::tom::HGRP>::create("hgroups");
      auto exec_members = ocs::tom::ListPtr<ocs::tom::HR>::create("exec_members");
      char buffer[64];

      for (int h = 0; h < CANDIDATES; h++) {
         snprintf(buffer, sizeof(buffer), "h%02d", h);
         exec_members->emplace_back<HR_name>(ocs::tom::Host(buffer));
      }
      ocs::tom::Element<ocs::tom::HGRP> exec_group =
         hgroup_list->emplace_back<HGRP_name>(ocs::tom::Host(EXEC_HOSTGROUP));
      exec_group.set<HGRP_host_list>(std::move(exec_members));

      /* a group may only reference one already built, so no cycle can arise */
      for (int g = 0; g < GROUPS; g++) {
         auto members = ocs::tom::ListPtr<ocs::tom::HR>::create("members");
         const int count = 1 + next_random(4);

         for (int m = 0; m < count; m++) {
            switch (next_random(4)) {
               case 0:
                  if (g > 0) {
                     snprintf(buffer, sizeof(buffer), "@g%d", next_random(g));
                     break;
                  }
                  [[fallthrough]];
               case 1:
                  snprintf(buffer, sizeof(buffer), "%s", patterns[next_random(5)]);
                  break;
               case 2:
                  snprintf(buffer, sizeof(buffer), "h%02d", next_random(CANDIDATES));
                  break;
               default:
                  /* a host that is not an execution host, so it is in the group
                   * but never in the candidate set */
                  snprintf(buffer, sizeof(buffer), "outside%02d", next_random(5));
                  break;
            }
            // a host group holds a member once, as href_list_add() keeps it; a member drawn twice is skipped
            if (members->find_first<HR_name>(ocs::tom::Host(buffer)) == nullptr) {
               members->emplace_back<HR_name>(ocs::tom::Host(buffer));
            }
         }
         snprintf(buffer, sizeof(buffer), "@g%d", g);
         ocs::tom::Element<ocs::tom::HGRP> hgroup = hgroup_list->emplace_back<HGRP_name>(ocs::tom::Host(buffer));
         hgroup.set<HGRP_host_list>(std::move(members));
      }

      ocs::tom::ListPtr<ocs::tom::AN> answer_list;
      hgroup_list_update_caches(hgroup_list, &answer_list);
      answer_list.reset();

      const ocs::tom::ConstList<ocs::tom::HGRP> groups(hgroup_list);

      for (int g = 0; g < GROUPS; g++) {
         snprintf(buffer, sizeof(buffer), "@g%d", g);
         ocs::tom::Element<ocs::tom::HGRP> hgroup = hgroup_list->find_first<HGRP_name>(ocs::tom::Host(buffer));
         ocs::tom::ListPtr<ocs::tom::HR> expected;
         ocs::tom::ListPtr<ocs::tom::HR> walked;

         oracle_flatten(hgroup_list, buffer, exec_group.get<HGRP_host_list>(), expected, 0);
         hgroup_find_all_references(hgroup, nullptr, hgroup_list, &walked, nullptr, nullptr);

         if (!same_host_set(hgroup.get<HGRP_cached_hosts>(), expected)) {
            if (cache_mismatches == 0) {
               dump_mismatch(hgroup_list, buffer, expected, hgroup.get<HGRP_cached_hosts>(), "cache");
            }
            cache_mismatches++;
         }
         if (!same_host_set(walked, expected)) {
            if (walk_mismatches == 0) {
               dump_mismatch(hgroup_list, buffer, expected, walked, "walk");
            }
            walk_mismatches++;
         }

         /*
          * CS-2684, N-S-3. The two layers answer different questions and must
          * not contradict each other. Over the candidate set, where both can
          * speak about the same host, the agreement has to be exact:
          *
          *   admitted  => resolved   a host a matcher fits is in the candidate
          *                           set here, so the expansion must have taken
          *                           it as well
          *   resolved & not named
          *             => admitted   it got in through a matcher, so the point
          *                           question has to say so too
          *
          * Both directions hold in an open source build as well, where nothing
          * is admitted and nothing is expanded.
          */
         /*
          * Every entry of the cache has to be findable in it. The key is unique
          * and hashed, so a list that ever held two entries under one key cannot
          * be repaired by removing one -- that drops the key from the hash and
          * leaves the survivor present but unfindable, which on this list means
          * the membership test missing a host that is plainly in it. A linear
          * scan would not notice; this is the check that does.
          */
         for (ocs::tom::ConstElement<ocs::tom::HR> cached : hgroup.get<HGRP_cached_hosts>()) {
            if (href_list_locate(hgroup.get<HGRP_cached_hosts>(),
                                 cached.get<HR_name>()) == nullptr) {
               unfindable++;
            }
         }

         ocs::tom::ListPtr<ocs::tom::HR> named;
         hgroup_find_all_references(hgroup, nullptr, hgroup_list, &named, nullptr, nullptr, false);

         for (ocs::tom::ConstElement<ocs::tom::HR> candidate : exec_group.get<HGRP_host_list>()) {
            const char *host = candidate.get<HR_name>();
            const bool admitted = ocs::Matcher::admits(hgroup, host, groups);
            const bool resolved = href_list_locate(hgroup.get<HGRP_cached_hosts>(), host) != nullptr;
            const bool is_named = href_list_locate(*named, host) != nullptr;

            if (admitted && !resolved) {
               invariant_breaks++;
            }
            if (resolved && !is_named && !admitted) {
               invariant_breaks++;
            }
         }
      }
   }

   CHECK(97, "every cache of every generated tree matches the oracle", cache_mismatches == 0);
   CHECK(98, "and so does a fresh walk -- the two paths agree", walk_mismatches == 0);
   CHECK(99, "enumeration and the membership test never contradict each other",
         invariant_breaks == 0);
   CHECK(100, "every host in a cache can be found in it, not merely be present",
         unfindable == 0);
}


// ---------------------------------------------------------------------------
// The matching cache
// ---------------------------------------------------------------------------

/** @brief How many entries the matching cache of this group holds
 *
 * @param hgroup the group to look at
 * @return the number of entries
 */
static int
cache_size(const ocs::tom::ConstElement<ocs::tom::HGRP> hgroup) {
   return static_cast<int>(hgroup.get<HGRP_match_cache>().size());
}

/** @brief Is this host in the matching cache of this group, and findable?
 *
 * Findable rather than merely present: the key is hashed, and a host that is in
 * the list but has lost its key is exactly the fault a hash-keyed list can
 * develop (CS-2755).
 *
 * @param hgroup the group to look at
 * @param hostname the host in question
 * @return true if the entry can be found by name
 */
static bool
cache_holds(const ocs::tom::ConstElement<ocs::tom::HGRP> hgroup, const char *hostname) {
   return hgroup.get<HGRP_match_cache>().find_first<HM_name>(ocs::tom::Host(hostname)) != nullptr;
}

/** @brief Send an element through a pack buffer and read it back
 *
 * What a client asking for all fields receives, which is the boundary
 * #MT_NO_TRANSFER takes effect at.
 *
 * @param ep the element to pack
 *
 * @return the unpacked element, empty on failure
 */
static ocs::tom::ElementPtr<ocs::tom::HGRP>
round_trip(const ocs::tom::ConstElement<ocs::tom::HGRP> ep) {
   sge_pack_buffer pb;
   ocs::tom::ElementPtr<ocs::tom::HGRP> copy;

   if (ocs::tom::try_init_buffer(&pb, 100, false, false) != PACK_SUCCESS) {
      return copy;
   }
   bool packed = true;
   try {
      ocs::tom::pack_elem(&pb, ep, nullptr, 0);
   } catch (const ocs::tom::PackException &) {
      packed = false;
   }
   if (packed) {
      char *buf = ocs::uti::c_alloc_uninit<char>(pb.bytes_used);
      sge_pack_buffer copy_pb;

      if (buf != nullptr) {
         memcpy(buf, pb.bytes.data(), pb.bytes_used);
         if (ocs::tom::try_init_buffer_from(&copy_pb, buf, pb.bytes_used, false) == PACK_SUCCESS) {
            try {
               copy = ocs::tom::ElementPtr<ocs::tom::HGRP>::unpack(copy_pb, 0);
            } catch (const ocs::tom::PackException &) {
               copy.reset();
            }
         }
         // the pack buffer holds the bytes also when their header is wrong
         ocs::tom::clear_buffer(&copy_pb);
      }
   }
   ocs::tom::clear_buffer(&pb);

   return copy;
}

/**
 * @brief The matching cache, layer 3a (CS-2685)
 *
 * The cache the matcher walk writes to and reads from, in isolation from the walk - the core owns the
 * structure, the commercial edition owns only the question of whether a host is admitted at all.
 */
static void
test_match_cache() {
   printf("\n--- matching cache ---\n");

   auto hgroup_list = ocs::tom::ListPtr<ocs::tom::HGRP>::create("hgroups");
   ocs::tom::Element<ocs::tom::HGRP> hgroup = hgroup_list->emplace_back<HGRP_name>(ocs::tom::Host("@gpu_nodes"));

   // T101-T103: an empty cache misses, an insertion is findable, and a second
   // lookup hits
   CHECK(101, "an empty cache does not admit", !ocs::MatchCache::lookup(hgroup, "gpu001"));

   ocs::MatchCache::insert(hgroup, "gpu001");
   CHECK(102, "an inserted host is findable by name", cache_holds(hgroup, "gpu001"));
   CHECK(103, "and the lookup answers with it", ocs::MatchCache::lookup(hgroup, "gpu001"));

   // T104: the key is unique and hashed, and a list that ever held two entries
   // under one key could not be repaired
   ocs::MatchCache::insert(hgroup, "gpu001");
   CHECK(104, "inserting the same host twice leaves one entry", cache_size(hgroup) == 1);

   // T105: a host nobody inserted is not admitted - only positive results are
   // cached, so the key space cannot be determined from outside
   CHECK(105, "an unknown host is not admitted", !ocs::MatchCache::lookup(hgroup, "storage01"));

   // T106: a hit advances the time of last use; this is not a read path
   {
      ocs::tom::Element<ocs::tom::HM> entry =
         hgroup.get<HGRP_match_cache>().find_first<HM_name>(ocs::tom::Host("gpu001"));
      entry.set<HM_last_used>(1);
      ocs::MatchCache::lookup(hgroup, "gpu001");
      CHECK(106, "a hit advances the time of last use", entry.get<HM_last_used>() > 1);
   }

   // T107: expiry. The entry is back-dated by two days, which is past any
   // plausible configured period, and the reclamation that rides on the next
   // insertion drops it. There is no sweeper to wait for.
   {
      const uint64_t two_days = sge_gmt32_to_gmt64(2 * 24 * 3600);
      ocs::tom::Element<ocs::tom::HM> entry =
         hgroup.get<HGRP_match_cache>().find_first<HM_name>(ocs::tom::Host("gpu001"));

      entry.set<HM_last_used>(sge_get_gmt64() - two_days);
      ocs::MatchCache::insert(hgroup, "gpu002");

      CHECK(107, "an entry unused for longer than the period is reclaimed",
            !cache_holds(hgroup, "gpu001") && cache_holds(hgroup, "gpu002"));
   }
   hgroup_list.reset();

   // T108-T110: the move across an event merge, and the pruning that goes with
   // it. An entry whose host has meanwhile entered the resolved membership is
   // not merely stale but unreachable: layer 3 is entered only after layer 2 has
   // said no.
   {
      auto before_list = ocs::tom::ListPtr<ocs::tom::HGRP>::create("hgroups");
      auto after_list = ocs::tom::ListPtr<ocs::tom::HGRP>::create("hgroups");
      ocs::tom::Element<ocs::tom::HGRP> before = before_list->emplace_back<HGRP_name>(ocs::tom::Host("@gpu_nodes"));
      ocs::tom::Element<ocs::tom::HGRP> after = after_list->emplace_back<HGRP_name>(ocs::tom::Host("@gpu_nodes"));

      ocs::MatchCache::insert(before, "gpu001");
      ocs::MatchCache::insert(before, "gpu002");

      // gpu002 has become an execution host in the meantime
      auto resolved = ocs::tom::ListPtr<ocs::tom::HR>::create("resolved");
      resolved->emplace_back<HR_name>(ocs::tom::Host("gpu002"));
      after.set<HGRP_cached_hosts>(std::move(resolved));

      auto cache = ocs::MatchCache::detach(before);
      CHECK(108, "detaching takes the cache off the old element",
            static_cast<bool>(cache) && cache_size(before) == 0);

      ocs::MatchCache::adopt(after, std::move(cache));
      CHECK(109, "the new element carries it, and the caller's handle is empty",
            !cache && cache_holds(after, "gpu001"));
      CHECK(110, "an entry that has entered the resolved membership is dropped",
            !cache_holds(after, "gpu002") && cache_size(after) == 1);

      before_list.reset();
      after_list.reset();
   }

   // T111: nothing to carry, and nothing that has to be guarded against
   {
      CHECK(111, "detaching from nothing and adopting nothing are both harmless",
            !ocs::MatchCache::detach(nullptr) &&
            (ocs::MatchCache::adopt(nullptr, ocs::tom::ListPtr<ocs::tom::HM>()), true));
   }

   // T112-T116: the matching cache is process-local derived state and must not
   // leave the object. The property that says so, MT_NO_TRANSFER, is covered
   // generically by the list library tests on a synthetic type; what is checked here is
   // its first real user, because this is the field where a regression would
   // actually confer - qconf asks for all fields.
   {
      // a free element, so that the descriptor travels with it, which is what
      // a client that knows nothing of the type needs
      auto hgroup = ocs::tom::ElementPtr<ocs::tom::HGRP>::create();
      auto members = ocs::tom::ListPtr<ocs::tom::HR>::create("members");

      hgroup->set<HGRP_name>(ocs::tom::Host("@gpu_nodes"));
      members->emplace_back<HR_name>(ocs::tom::Host("host:gpu*"));
      hgroup->set<HGRP_host_list>(std::move(members));
      ocs::MatchCache::insert(*hgroup, "gpu001");

      auto at_client = round_trip(*hgroup);

      CHECK(112, "a host group reaches a client that asks for all fields",
            at_client != nullptr &&
            sge_hostcmp(at_client->get<HGRP_name>(), "@gpu_nodes") == 0);
      CHECK(113, "its matching cache arrives empty", at_client->get<HGRP_match_cache>() == nullptr);
      CHECK(114, "the field is still addressable, so nobody lands in an error path",
            at_client->has<HGRP_match_cache>());
      CHECK(115, "the member list, which is what defines the group, arrives in full",
            at_client->get<HGRP_host_list>().size() == 1);
      CHECK(116, "and what the qmaster holds is unchanged", cache_holds(*hgroup, "gpu001"));

      at_client.reset();
   }
}


// ---------------------------------------------------------------------------
// The diagnostic walk
// ---------------------------------------------------------------------------

/*
 * CS-2686, N-I-7. Which route makes a host a member - the question "qconf
 * -shgrp_why" asks, and the one the definition stops answering by inspection
 * once a group carries a matcher. The order is that of the membership test, and
 * the first route found is the answer.
 */
static void
test_why() {
   printf("\n--- why ---\n");

   const char *const leaf[] = {"node009", "host:login*", nullptr};
   const char *const mid[] = {"@leaf", "node005", nullptr};
   const char *const top[] = {"node001", "@mid", "host:gpu*", nullptr};

   ocs::tom::ListPtr<ocs::tom::HGRP> hgroup_list;
   add_group(hgroup_list, "@leaf", leaf);
   add_group(hgroup_list, "@mid", mid);
   ocs::tom::Element<ocs::tom::HGRP> group = add_group(hgroup_list, "@top", top);

   std::string found_in;
   std::string detail;

   // T117: named in the group that was asked. The group is not reported then -
   // it is the one in the question.
   CHECK(117, "a literal member of the group itself is reported as such",
         ocs_hgroup_why(group, "node001", hgroup_list, found_in, detail) ==
                 ocs::Matcher::Route::LITERAL &&
         found_in.empty());

   // T118-T119: named in a group it reaches, directly and transitively; the
   // group that holds the entry is named, not the one in between
   CHECK(118, "a literal member of a referenced group names that group",
         ocs_hgroup_why(group, "node005", hgroup_list, found_in, detail) ==
                 ocs::Matcher::Route::GROUP_REFERENCE &&
         found_in == "@mid");
   CHECK(119, "and so does one two levels down",
         ocs_hgroup_why(group, "node009", hgroup_list, found_in, detail) ==
                 ocs::Matcher::Route::GROUP_REFERENCE &&
         found_in == "@leaf");

   // T120-T121: the matcher route, of the group itself and of one it reaches -
   // and the edition boundary. A build without the extensions carries the same
   // walk and the same command; what it cannot do is find a matcher, because in
   // that build no group ever comes to hold one.
#ifdef WITH_EXTENSIONS
   CHECK(120, "a matcher of the group is reported with the matcher itself",
         ocs_hgroup_why(group, "gpu999", hgroup_list, found_in, detail) ==
                 ocs::Matcher::Route::MATCHER &&
         detail == "host:gpu*" &&
         found_in.empty());
   CHECK(121, "a matcher of a referenced group names that group too",
         ocs_hgroup_why(group, "login07", hgroup_list, found_in, detail) ==
                 ocs::Matcher::Route::MATCHER &&
         detail == "host:login*" &&
         found_in == "@leaf");
#else
   CHECK(120, "without the extensions a matcher explains nothing",
         ocs_hgroup_why(group, "gpu999", hgroup_list, found_in, detail) ==
                 ocs::Matcher::Route::NOT_A_MEMBER);
   CHECK(121, "and neither does one of a referenced group",
         ocs_hgroup_why(group, "login07", hgroup_list, found_in, detail) ==
                 ocs::Matcher::Route::NOT_A_MEMBER);
#endif

   // T122: a host nothing explains
   CHECK(122, "a host no route reaches is not a member",
         ocs_hgroup_why(group, "storage01", hgroup_list, found_in, detail) ==
                 ocs::Matcher::Route::NOT_A_MEMBER);

   // T123: the order is the rule. "gpu001" is both named in the group and fitted
   // by its matcher; what somebody entered by name is the more informative
   // answer, so that is what is reported.
   {
      const char *const both[] = {"gpu001", "host:gpu*", nullptr};
      ocs::tom::ListPtr<ocs::tom::HGRP> list;
      ocs::tom::Element<ocs::tom::HGRP> g = add_group(list, "@both", both);

      CHECK(123, "a host that is named and also matched is reported as named",
            ocs_hgroup_why(g, "gpu001", list, found_in, detail) ==
                    ocs::Matcher::Route::LITERAL);
   }

   // T124: the degenerate arguments
   CHECK(124, "a missing group or host has no route",
         ocs_hgroup_why(ocs::tom::ConstElement<ocs::tom::HGRP>(), "node001", hgroup_list, found_in, detail) ==
                 ocs::Matcher::Route::NOT_A_MEMBER &&
         ocs_hgroup_why(group, nullptr, hgroup_list, found_in, detail) ==
                 ocs::Matcher::Route::NOT_A_MEMBER);

   hgroup_list.reset();

   // T125: a cycle terminates. Writing one is refused, so this is a guard - but
   // a diagnostic command must be able to return whatever it is handed.
   {
      const char *const a_members[] = {"@cycle_b", nullptr};
      const char *const b_members[] = {"@cycle_a", nullptr};
      ocs::tom::ListPtr<ocs::tom::HGRP> cyclic;
      ocs::tom::Element<ocs::tom::HGRP> a = add_group(cyclic, "@cycle_a", a_members);
      std::string g;
      std::string d;

      add_group(cyclic, "@cycle_b", b_members);
      CHECK(125, "a cycle terminates and finds no route",
            ocs_hgroup_why(a, "node001", cyclic, g, d) == ocs::Matcher::Route::NOT_A_MEMBER);
   }
}

/**
 * @brief The name of a queue host group, pinned as the dstring form wrote it (CS-3463)
 *
 * @return nothing
 */
static void
test_queue_group_name() {
   printf("\n--- queue group name ---\n");

   // T133: the prefix and the queue name
   CHECK(133, "the queue host group of all.q is @@all.q", ocs_hgroup_queue_group_name("all.q") == "@@all.q");

   // T134: appended, the content before is kept
   std::string out = "x";
   CHECK(134, "the name is appended", ocs_hgroup_queue_group_name_append(out, "q") == "x@@q");

   // T135: without a queue name nothing; the dstring form returned nullptr
   CHECK(135, "no queue name gives no name", ocs_hgroup_queue_group_name(nullptr).empty());
}

/**
 * @brief Split a member list into its three classes [T126-T128]
 *
 * CS-2686, N-I-14. The three classes taken apart for a consumer that should not
 * have to tell them apart by their text.
 */
static void
test_split_members() {
   printf("\n--- split members ---\n");

   const char *const mixed[] = {"node001", "@other", "host:gpu*", "node002", nullptr};
   const char *const plain[] = {"node001", "@other", nullptr};

   ocs::tom::ListPtr<ocs::tom::HGRP> list;
   ocs::tom::Element<ocs::tom::HGRP> with = add_group(list, "@with", mixed);
   ocs::tom::Element<ocs::tom::HGRP> without = add_group(list, "@without", plain);

   {
      const auto [has_matcher, hosts, groups, matchers] =
         hgroup_split_members(ocs::tom::ConstElement<ocs::tom::HGRP>(with));

      // T126-T127: every entry lands in exactly one class, in the stored order
      CHECK(126, "a group carrying a matcher reports that it does", has_matcher);
      CHECK(127, "and every member lands in its class, in the order stored",
            hosts->size() == 2 && groups->size() == 1 && matchers->size() == 1 &&
            sge_hostcmp(hosts->front().get<HR_name>(), "node001") == 0 &&
            strcmp(matchers->front().get<HR_name>(), "host:gpu*") == 0);
   }

   {
      const auto [has_matcher, hosts, groups, matchers] =
         hgroup_split_members(ocs::tom::ConstElement<ocs::tom::HGRP>(without));

      // T128: without a matcher the split says nothing the leading '@' does not,
      // and the caller is told so - that is what keeps the output of every existing
      // configuration unchanged
      CHECK(128, "a group with no matcher reports that the split adds nothing",
            !has_matcher && hosts->size() == 1 && groups->size() == 1);
   }
}

// ---------------------------------------------------------------------------
// The referencee walk  [T129–T131]
//
// CS-2755. hgroup_find_all_referencees() answers "which groups reach this one",
// and its result is what hgroup_refresh_caches() walks to recompute the caches
// and to send one event per entry.
//
// A group can be reached both directly and through another group. The walk then
// meets it twice: once among the direct referencees, once among those found by
// the recursion. Merging the two by concatenating the lists put two entries
// under one key -- and HR_name is MT_UNIQUE | MT_HASH, so the second entry
// displaces the first in the hash and the list starts answering differently
// depending on whether it is scanned or looked up. The deduplication that
// follows in hgroup_refresh_caches() then removed the key altogether.
//
//   @top  ->  @a, @x        @top reaches @x directly ...
//   @a    ->  @x            ... and through @a
//   @x    ->  a host
// ---------------------------------------------------------------------------

/**
 * @brief The referencee walk lists a group reachable by two paths once
 */
static void
test_find_all_referencees() {
   printf("\n--- the referencee walk ---\n");

   const char *const x_members[] = {"node001", nullptr};
   const char *const a_members[] = {"@x", nullptr};
   const char *const top_members[] = {"@a", "@x", nullptr};

   ocs::tom::ListPtr<ocs::tom::HGRP> hgroup_list;
   ocs::tom::Element<ocs::tom::HGRP> x = add_group(hgroup_list, "@x", x_members);
   add_group(hgroup_list, "@a", a_members);
   add_group(hgroup_list, "@top", top_members);

   ocs::tom::ListPtr<ocs::tom::HR> referencees;
   ocs::tom::ListPtr<ocs::tom::AN> answer_list;

   CHECK(129, "the referencee walk succeeds",
         hgroup_find_all_referencees(x, &answer_list, hgroup_list, &referencees));

   // T130: @top is reachable by two paths and must still appear once. Two
   // entries under one key is a state the list is not supposed to reach.
   CHECK(130, "a group reachable by two paths is listed once",
         referencees->size() == 2);

   // T131: and every entry is findable through the key, which is a different
   // code path from walking the list -- href_list_locate() goes through the
   // hash. This is the half that a linear comparison cannot see.
   CHECK(131, "every referencee is findable by name",
         href_list_locate(*referencees, "@a") != nullptr &&
         href_list_locate(*referencees, "@top") != nullptr);

   // T132: the whole chain, as hgroup_refresh_caches() runs it. With a duplicate
   // present the key still resolves -- to the second entry -- so T131 alone does
   // not catch it. It is the deduplication that follows which used to drop the
   // key from the hash and leave the survivor in the list but unfindable, on the
   // list this function hands back for the cache refresh and the events.
   referencees->unique<HR_name>();
   CHECK(132, "after deduplication every referencee is still findable",
         referencees->size() == 2 &&
         href_list_locate(*referencees, "@a") != nullptr &&
         href_list_locate(*referencees, "@top") != nullptr);

   referencees.reset();
   answer_list.reset();
}

// ---------------------------------------------------------------------------

/**
 * @brief Run the checks of the host group module
 * @param argc unused
 * @param argv unused
 * @return 0 if every check holds, 1 otherwise or if the set-up fails
 */
int main(int /*argc*/, char * /*argv*/[]) {
   ocs::module_test::install_gcs_model();

   test_is_reserved();
   test_is_system_maintained();
   test_constants();
   test_classify_member();

   if (!setup_bootstrap()) {
      printf("FAIL - cannot create the throwaway bootstrap environment\n");
      return 1;
   }
   test_update_cache();
   test_host_is_referenced_reserved();
   test_host_is_referenced_names();
   test_hostmatch_pattern();
   test_member_classes();
   test_walk_three_classes();
   test_generated_trees();
   test_match_cache();
   test_why();
   test_queue_group_name();
   test_split_members();
   test_find_all_referencees();
   teardown_bootstrap();

   printf("\n%s — %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
