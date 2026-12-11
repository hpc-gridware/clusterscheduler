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
 * A spool file that fails to parse must not affect the next file read.
 *
 * The qmaster reads a classic spool directory file by file with
 * spool_flatfile_read_object(), HGRP_fields and qconf_sfi for host groups.
 * With one broken file in hostgroups/ the intact file read right after it
 * was reported as unreadable too, and a reserved or queue host group that is
 * missing after the read is re-created empty at startup and spooled.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

#include "uti/ocs_Bootstrap.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_unistd.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_answer.h"
#include "tom/ocs_Element.h"
#include "sgeobj/tom/ocs_tom_AR.h"
#include "sgeobj/tom/ocs_tom_HR.h"

#include "spool/flatfile/sge_flatfile.h"
#include "spool/flatfile/sge_flatfile_obj.h"
#include "spool/flatfile/ocs_spool_json.h"

#include "ocs_test_model.h"
#include "ocs_test_cell.h"

static int s_fail = 0;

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
 * @brief Write a string into a new temporary file.
 *
 * @param content the complete file content
 * @param path    buffer of at least 64 bytes receiving the file name
 * @return true if the file was written
 */
static bool
write_tmp_file(const char *content, char *path) {
   strcpy(path, "/tmp/test_spool_ff_read_error_XXXXXX");
   int fd = mkstemp(path);
   if (fd < 0) {
      return false;
   }
   size_t len = strlen(content);
   bool ret = write(fd, content, len) == static_cast<ssize_t>(len);
   close(fd);
   if (!ret) {
      unlink(path);
   }
   return ret;
}

/**
 * @brief Read one host group file the way the qmaster reads its classic spool.
 *
 * Prints the messages the read added to the answer list, so a failing read
 * shows its reason.
 *
 * @param alp  the answer list; spool_read_list() passes one list for all files
 *             of a directory, nullptr uses a fresh list for this read only
 * @param path the file to read
 * @param what label for the printed messages
 * @return the host group element, empty if the file could not be read
 */
static ocs::tom::ElementPtr<ocs::tom::HGRP>
read_hgroup(ocs::tom::ListPtr<ocs::tom::AN> *alp, const char *path, const char *what) {
   ocs::tom::ListPtr<ocs::tom::AN> own_alp;
   ocs::tom::ListPtr<ocs::tom::AN> *use_alp = alp != nullptr ? alp : &own_alp;
   int before = static_cast<int>((*use_alp)->size());

   ocs::tom::ElementPtr<ocs::tom::HGRP> ep(spool_flatfile_read_object(use_alp, ocs::tom::HGRP::descriptor.e, nullptr,
                                                                      HGRP_fields, nullptr, true, &qconf_sfi,
                                                                      SP_FORM_ASCII, nullptr, path));
   int i = 0;
   for (const ocs::tom::ConstElement<ocs::tom::AN> aep : use_alp->get()) {
      if (i++ >= before) {
         printf("      %s: %s\n", what, aep.get<AN_text>());
      }
   }
   own_alp.reset();
   return ep;
}

/**
 * @brief Check the host list of a host group read from file.
 *
 * @param ep       the host group, may be nullptr
 * @param expected the expected single host list entry
 * @return true if ep carries exactly that one entry
 */
static bool
has_single_member(const ocs::tom::ConstElement<ocs::tom::HGRP> ep, const char *expected) {
   if (ep == nullptr) {
      return false;
   }
   ocs::tom::ConstList<ocs::tom::HR> hosts = ep.get<HGRP_host_list>();
   return hosts.size() == 1 &&
          strcmp(hosts.front().get<HR_name>(), expected) == 0;
}

/**
 * @brief Does the answer list hold an error whose text contains a part?
 * @param alp  the answer list
 * @param part the text the error has to contain
 * @return true if one entry of @p alp contains @p part
 */
static bool
answer_contains(const ocs::tom::ListPtr<ocs::tom::AN> &alp, const char *const part) {
   if (alp == nullptr) {
      return false;
   }
   for (const ocs::tom::ConstElement<ocs::tom::AN> aep : alp.get()) {
      printf("      answer: %s\n", aep.get<AN_text>());
      if (strstr(aep.get<AN_text>(), part) != nullptr) {
         return true;
      }
   }
   return false;
}

/**
 * @brief An empty JSON spool file is reported, the reader does not pass a null text to the JSON parser (CS-3483)
 * @param id the number of the first check, advanced past the checks of this function
 */
static void
test_empty_json_file(int &id) {
   char empty[64];
   const bool written = write_tmp_file("", empty);
   CHECK(id, "empty temporary JSON file written", written); id++;
   if (!written) {
      return;
   }

   {
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      ocs::tom::ElementPtr<ocs::tom::HGRP> ep(spool_flatfile_read_object(&alp, ocs::tom::HGRP::descriptor.e,
                                                                         nullptr, HGRP_fields, nullptr, true,
                                                                         &qconf_sfi, SP_FORM_JSON, nullptr, empty));
      CHECK(id, "empty JSON object file is rejected with \"is empty\"",
            ep == nullptr && answer_contains(alp, "is empty") && answer_contains(alp, empty)); id++;
   }
   {
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      ocs::tom::RawListPtr lp(spool_flatfile_read_list(&alp, ocs::tom::HGRP::descriptor.e, HGRP_fields, nullptr,
                                                       true, &qconf_sfi, SP_FORM_JSON, nullptr, empty, nullptr));
      CHECK(id, "empty JSON list file is rejected with \"is empty\" and its name",
            !lp && answer_contains(alp, "is empty") && answer_contains(alp, empty)); id++;
   }
   {
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      FILE *const file = fopen(empty, "r");
      ocs::tom::ElementPtr<ocs::tom::HGRP> ep(spool_flatfile_read_object(&alp, ocs::tom::HGRP::descriptor.e,
                                                                         nullptr, HGRP_fields, nullptr, true,
                                                                         &qconf_sfi, SP_FORM_JSON, file, nullptr));
      if (file != nullptr) {
         fclose(file);
      }
      CHECK(id, "empty JSON stream without a path is rejected with \"is empty\" and \"-\"",
            file != nullptr && ep == nullptr && answer_contains(alp, "\"-\" is empty")); id++;
   }
   {
      char blank[64];
      const bool blank_written = write_tmp_file(" \n\t\n", blank);
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      ocs::tom::ElementPtr<ocs::tom::HGRP> ep;
      if (blank_written) {
         ep = ocs::tom::ElementPtr<ocs::tom::HGRP>(spool_flatfile_read_object(&alp, ocs::tom::HGRP::descriptor.e,
                                                                              nullptr, HGRP_fields, nullptr, true,
                                                                              &qconf_sfi, SP_FORM_JSON, nullptr,
                                                                              blank));
      }
      sge_unlink(nullptr, blank);
      CHECK(id, "JSON file of white space only is rejected with \"is empty\" and its name",
            blank_written && ep == nullptr && answer_contains(alp, "is empty") && answer_contains(alp, blank)); id++;
   }
   {
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const auto ep = spool_json_read_object(&alp, ocs::tom::HGRP::descriptor.e, HGRP_fields, nullptr, nullptr);
      CHECK(id, "spool_json_read_object() without a text reports invalid JSON",
            !ep && answer_contains(alp, "invalid JSON")); id++;
   }
   {
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      const auto lp = spool_json_read_list(&alp, ocs::tom::HGRP::descriptor.e, HGRP_fields, nullptr, nullptr);
      CHECK(id, "spool_json_read_list() without a text reports invalid JSON",
            !lp && answer_contains(alp, "invalid JSON")); id++;
   }
   sge_unlink(nullptr, empty);
}

/**
 * @brief An object whose first field is a number field without a value is reported, not converted from a null
 *        text (CS-3484)
 *
 * The advance reservation is the object whose first field, `id`, is an unsigned number. The scanner yields no
 * text for it only when the name and its delimiter end the file: "id" followed by a newline is a syntax error of
 * its own.
 *
 * @param id the number of the first check, advanced past the checks of this function
 */
static void
test_empty_first_number_field(int &id) {
   char empty_id[64];
   char with_id[64];
   const bool written = write_tmp_file("id ", empty_id) &&
                        write_tmp_file("id 5\nname ar1\n", with_id);
   CHECK(id, "temporary advance reservation files written", written); id++;
   if (!written) {
      return;
   }

   {
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      ocs::tom::ElementPtr<ocs::tom::AR> ep(spool_flatfile_read_object(&alp, ocs::tom::AR::descriptor.e, nullptr,
                                                                       AR_fields, nullptr, true, &qconf_sfi,
                                                                       SP_FORM_ASCII, nullptr, empty_id));
      CHECK(id, "an empty first number field is rejected with \"has no value\"",
            ep == nullptr && answer_contains(alp, "\"id\" has no value")); id++;
   }
   {
      ocs::tom::ListPtr<ocs::tom::AN> alp;
      ocs::tom::ElementPtr<ocs::tom::AR> ep(spool_flatfile_read_object(&alp, ocs::tom::AR::descriptor.e, nullptr,
                                                                       AR_fields, nullptr, true, &qconf_sfi,
                                                                       SP_FORM_ASCII, nullptr, with_id));
      CHECK(id, "the first number field with a value reads, as before",
            ep != nullptr && ep->get<AR_id>() == 5U); id++;
   }
   sge_unlink(nullptr, empty_id);
   sge_unlink(nullptr, with_id);
}

/**
 * @brief Run the checks of this module test
 * @param argc unused
 * @param argv unused
 * @return 0 if every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_spool_flatfile_read_error");

   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_spool_flatfile_read_error");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      DRETURN(1);
   }

   // see test_spool_flatfile2: resolve the bootstrap while errors still reach stderr
   ocs::Bootstrap::get_ignore_fqdn();

   component_set_daemonized(true);
   ocs::module_test::install_gcs_model();

   int id = 1;
   char broken[64];
   char intact[64];
   char intact_none[64];

   // the content qmaster_spooling_issue2442 writes, and two host groups exactly as the qmaster spools them
   bool files_ok = write_tmp_file("wrong_argument\n", broken) &&
                   write_tmp_file("# Version: 9.2.0prealpha (170926-0748)\n# \n# DO NOT MODIFY THIS FILE MANUALLY!\n# \n"
                                  "group_name @@all.q\nhostlist @exec_hosts\n", intact) &&
                   write_tmp_file("# Version: 9.2.0prealpha (170926-0748)\n# \n# DO NOT MODIFY THIS FILE MANUALLY!\n# \n"
                                  "group_name @exec_hosts\nhostlist NONE\n", intact_none);
   CHECK(id, "temporary spool files written", files_ok); id++;
   if (!files_ok) {
      DRETURN(1);
   }

   auto ep = read_hgroup(nullptr, intact, "intact, first read");
   CHECK(id, "intact host group file reads", has_single_member(*ep, "@exec_hosts")); id++;
   ep.reset();

   ep = read_hgroup(nullptr, intact_none, "intact NONE, first read");
   CHECK(id, "intact host group file with hostlist NONE reads", ep != nullptr); id++;
   ep.reset();

   ep = read_hgroup(nullptr, broken, "broken");
   CHECK(id, "broken host group file is rejected", ep == nullptr); id++;
   ep.reset();

   ep = read_hgroup(nullptr, intact, "intact, right after the broken one");
   CHECK(id, "intact host group file reads right after a broken one", has_single_member(*ep, "@exec_hosts")); id++;
   ep.reset();

   ep = read_hgroup(nullptr, broken, "broken, again");
   CHECK(id, "broken host group file is rejected again", ep == nullptr); id++;
   ep.reset();

   ep = read_hgroup(nullptr, intact_none, "intact NONE, right after the broken one");
   CHECK(id, "intact host group file with hostlist NONE reads right after a broken one", ep != nullptr); id++;
   ep.reset();

   ep = read_hgroup(nullptr, intact, "intact, second read after the broken one");
   CHECK(id, "intact host group file reads again after that", has_single_member(*ep, "@exec_hosts")); id++;
   ep.reset();

   // one answer list for the whole directory, as spool_read_list() does it
   {
      ocs::tom::ListPtr<ocs::tom::AN> alp;

      ep = read_hgroup(&alp, intact, "shared list, intact before the broken one");
      CHECK(id, "shared answer list: intact file before a broken one reads",
            has_single_member(*ep, "@exec_hosts")); id++;
      ep.reset();

      ep = read_hgroup(&alp, broken, "shared list, broken");
      CHECK(id, "shared answer list: broken file is rejected", ep == nullptr); id++;
      ep.reset();

      ep = read_hgroup(&alp, intact, "shared list, intact after the broken one");
      CHECK(id, "shared answer list: intact file after a broken one reads",
            has_single_member(*ep, "@exec_hosts")); id++;
      ep.reset();

      ep = read_hgroup(&alp, intact_none, "shared list, second intact after the broken one");
      CHECK(id, "shared answer list: second intact file after a broken one reads", ep != nullptr); id++;
      ep.reset();

      alp.reset();
   }

   test_empty_json_file(id);
   test_empty_first_number_field(id);

   sge_unlink(nullptr, broken);
   sge_unlink(nullptr, intact);
   sge_unlink(nullptr, intact_none);

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
