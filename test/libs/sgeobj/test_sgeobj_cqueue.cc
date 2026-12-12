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
 * @brief Unit tests for cluster queues in `libs/sgeobj`
 *
 * CS-3117: cqueue_purge_host() removes a host or host group entry from the
 * attribute lists of a cluster queue. When the removed entry was the last one
 * of a list, the list is freed - and the attribute field of the cluster queue
 * must then be nullptr, not a pointer to the freed list. The tests purge the
 * default entry "@/" of a template queue, where every attribute list holds
 * exactly that one entry, and check every attribute field afterwards.
 */

#include <cstdio>
#include <cstring>
#include <string>

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/sge_cqueue_verify.h"
#include "sgeobj/sge_qinstance.h"
#include "sgeobj/ocs_cqueue_attributes.h"
#include "sgeobj/sge_pe.h"
#include "sgeobj/sge_range.h"
#include "sgeobj/sge_str.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "sgeobj/tom/ocs_tom_QU.h"
#include "sgeobj/tom/ocs_tom_US.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "ocs_test_model.h"
#include "ocs_test_cell.h"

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
 * @brief Create the template cluster queue qconf -aq starts from
 * @param name the name of the queue
 * @return the queue, an empty handle if it could not be built
 */
static ocs::tom::ElementPtr<ocs::tom::CQ>
make_template_queue(const char *name) {
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   auto cqueue = cqueue_create(&alp, name);
   if (cqueue && !cqueue_set_template_attributes(*cqueue, &alp)) {
      cqueue.reset();
   }
   alp.reset();
   return cqueue;
}

/**
 * @brief Count the attribute lists of a cluster queue that are still set
 * @param cqueue the queue
 * @return the number of entries of ocs_cqueue_attributes whose list is not nullptr
 */
static int
count_attribute_lists(const ocs::tom::ConstElement<ocs::tom::CQ> cqueue) {
   int set = 0;
   ocs_for_each_cqueue_attr([cqueue, &set](const auto &attr) {
      if (cqueue.get<ocs_cqueue_attr_t<decltype(attr)>::cqueue_field>()) {
         set++;
      }
   });
   return set;
}

// ---------------------------------------------------------------------------
// cqueue_purge_host()
// ---------------------------------------------------------------------------

/**
 * @brief cqueue_purge_host() leaves no attribute field pointing at a freed list (CS-3117)
 */
static void
test_purge_default_entry() {
   printf("\n--- cqueue_purge_host: default entry ---\n");

   auto cqueue = make_template_queue("all.q");
   CHECK(1, "template queue created", static_cast<bool>(cqueue));
   if (!cqueue) {
      return;
   }
   const int lists_before = count_attribute_lists(*cqueue);
   CHECK(2, "the template sets attribute lists", lists_before > 0);

   // a host that is in no list changes nothing
   auto patterns = ocs::tom::ListPtr<ocs::tom::US>::from_string<US_name>("*", ",");
   ocs::tom::ListPtr<ocs::tom::AN> alp;
   const bool purged_unknown = cqueue_purge_host(*cqueue, &alp, *patterns, "no_such_host");
   CHECK(3, "purging an unknown host reports nothing deleted", !purged_unknown);
   CHECK(4, "purging an unknown host keeps every list", count_attribute_lists(*cqueue) == lists_before);

   // the default entry is the only entry of every list: each list becomes empty and is freed
   const bool purged_default = cqueue_purge_host(*cqueue, &alp, *patterns, "@/");
   CHECK(5, "purging @/ reports a deletion", purged_default);
   CHECK(6, "every emptied attribute field is nullptr", count_attribute_lists(*cqueue) == 0);

   // a second purge walks the (now unset) fields again; with dangling pointers this read freed memory
   const bool purged_again = cqueue_purge_host(*cqueue, &alp, *patterns, "@/");
   CHECK(7, "a second purge of @/ finds nothing to delete", !purged_again);
   CHECK(8, "a second purge leaves every field nullptr", count_attribute_lists(*cqueue) == 0);

   alp.reset();
}

/**
 * @brief The slots limit of queues and parallel environments (CS-3146)
 *
 * CS-173 raised the job and AR id limit that the slots checks shared, which lifted the slots limit too.
 * A new or modified queue or parallel environment above #OCS_MAX_SLOTS is refused again; a parallel
 * environment read from the spool at startup is only warned about, so qmaster still starts.
 */
static void
test_slots_limit() {
   printf("\n--- slots limit ---\n");

   auto cqueue = ocs::tom::ElementPtr<ocs::tom::CQ>::create();
   cqueue->set<CQ_name>("all.q");
   auto attr = ocs::tom::ElementPtr<ocs::tom::AULNG>::create();

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   attr->set<AULNG_value>(OCS_MAX_SLOTS);
   CHECK(9, "a queue with OCS_MAX_SLOTS slots is accepted", cqueue_verify_job_slots(*cqueue, &alp, *attr));
   attr->set<AULNG_value>(OCS_MAX_SLOTS + 1);
   CHECK(10, "a queue with more slots is refused", !cqueue_verify_job_slots(*cqueue, &alp, *attr));
   CHECK(11, "the refusal is an error", answer_list_has_error(&alp));
   alp.reset();
   attr.reset();

   CHECK(12, "a PE with OCS_MAX_SLOTS slots is accepted", pe_validate_slots(&alp, OCS_MAX_SLOTS, false) == STATUS_OK);
   CHECK(13, "a PE with more slots is refused", pe_validate_slots(&alp, OCS_MAX_SLOTS + 1, false) != STATUS_OK);
   alp.reset();
   CHECK(14, "at startup a PE with more slots is accepted",
         pe_validate_slots(&alp, OCS_MAX_SLOTS + 1, true) == STATUS_OK);
   CHECK(15, "and only warned about", alp != nullptr && !answer_list_has_error(&alp) &&
                                         answer_list_has_quality(&alp, ANSWER_QUALITY_WARNING));
   alp.reset();
}

/**
 * @brief Run ocs_cqueue_name_split() and its dstring bridge on one name and compare against the expectation
 *
 * @param id the id of the first of the two checks
 * @param name the name to split
 * @param ret the expected return value
 * @param cqueue the expected cluster queue part
 * @param host the expected host part
 * @param has_hostname the expected host flag
 * @param has_domain the expected domain flag
 */
static void
check_name_split(const int id, const char *name, const bool ret, const char *cqueue, const char *host,
                 const bool has_hostname, const bool has_domain) {
   std::string cqueue_part = "stale";
   std::string host_part = "stale";
   bool is_host = !has_hostname;
   bool is_domain = !has_domain;
   const bool got = ocs_cqueue_name_split(name, cqueue_part, host_part, &is_host, &is_domain);
   std::string label = std::string("ocs_cqueue_name_split(\"") + name + "\")";
   CHECK(id, label.c_str(), got == ret && cqueue_part == cqueue && host_part == host && is_host == has_hostname &&
                               is_domain == has_domain);

   // the bridge: a part that is not in the name leaves the text of an unwritten dstring nullptr
   dstring cqueue_buffer = DSTRING_INIT;
   dstring host_buffer = DSTRING_INIT;
   const bool bridge_got = cqueue_name_split(name, &cqueue_buffer, &host_buffer, nullptr, nullptr);
   const char *bridge_cqueue = sge_dstring_get_string(&cqueue_buffer);
   const char *bridge_host = sge_dstring_get_string(&host_buffer);
   label = std::string("cqueue_name_split(\"") + name + "\") gives nullptr for a missing part";
   CHECK(id + 1, label.c_str(),
         bridge_got == ret && (*cqueue == '\0' ? bridge_cqueue == nullptr : strcmp(bridge_cqueue, cqueue) == 0) &&
            (*host == '\0' ? bridge_host == nullptr : strcmp(bridge_host, host) == 0));
   sge_dstring_free(&cqueue_buffer);
   sge_dstring_free(&host_buffer);
}

/**
 * @brief The parts of a queue instance name and the full name of a queue instance (CS-3463)
 *
 * The expectations are those of the former dstring implementation of cqueue_name_split() and
 * qinstance_get_name().
 */
static void
test_name_split() {
   printf("\n--- ocs_cqueue_name_split / ocs_qinstance_name ---\n");

   check_name_split(16, "all.q", true, "all.q", "", false, false);
   check_name_split(18, "all.q@host1", true, "all.q", "host1", true, false);
   check_name_split(20, "all.q@@hgrp", true, "all.q", "@hgrp", false, true);
   check_name_split(22, "@host1", true, "", "host1", true, false);
   check_name_split(24, "all.q@", false, "all.q", "", false, false);
   check_name_split(26, "all.q@@", false, "all.q", "", false, false);
   check_name_split(28, "a@b@c", true, "a", "b@c", true, false);

   // nullptr leaves both parts as they are
   std::string cqueue_part = "keep";
   std::string host_part = "keep";
   bool is_host = true;
   bool is_domain = true;
   CHECK(30, "a nullptr name returns true, leaves the parts and clears the flags",
         ocs_cqueue_name_split(nullptr, cqueue_part, host_part, &is_host, &is_domain) && cqueue_part == "keep" &&
            host_part == "keep" && !is_host && !is_domain);

   auto qinstance = ocs::tom::ElementPtr<ocs::tom::QU>::create();
   qinstance->set<QU_qname>("all.q");
   qinstance->set<QU_qhostname>(ocs::tom::Host("host1"));
   std::string name = "x ";
   CHECK(31, "ocs_qinstance_name() is <cqueue>@<host>", ocs_qinstance_name(*qinstance) == "all.q@host1");
   CHECK(32, "ocs_qinstance_name_append() keeps the content", ocs_qinstance_name_append(name, *qinstance) ==
                                                                  "x all.q@host1");
   CHECK(33, "an empty handle appends nothing",
         ocs_qinstance_name(ocs::tom::ConstElement<ocs::tom::QU>()).empty());
   DSTRING_STATIC(buffer, 64);
   CHECK(34, "the bridge qinstance_get_name() gives the same text",
         strcmp(qinstance_get_name(*qinstance, &buffer), "all.q@host1") == 0);
   CHECK(35, "the bridge gives nullptr for an empty handle",
         qinstance_get_name(ocs::tom::ConstElement<ocs::tom::QU>(), &buffer) == nullptr);
}

/**
 * @brief Entry point
 * @return 0 when every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_sgeobj_cqueue");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      return 1;
   }

   ocs::module_test::install_gcs_model();

   test_purge_default_entry();
   test_slots_limit();
   test_name_split();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   return s_fail == 0 ? 0 : 1;
}
