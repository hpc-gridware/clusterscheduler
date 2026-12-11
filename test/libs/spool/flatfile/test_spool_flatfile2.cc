/*___INFO__MARK_BEGIN__*/
/*************************************************************************
 *
 *  The Contents of this file are made available subject to the terms of
 *  the Sun Industry Standards Source License Version 1.2
 *
 *  Sun Microsystems Inc., March, 2001
 *
 *
 *  Sun Industry Standards Source License Version 1.2
 *  =================================================
 *  The contents of this file are subject to the Sun Industry Standards
 *  Source License Version 1.2 (the "License"); You may not use this file
 *  except in compliance with the License. You may obtain a copy of the
 *  License at http://gridengine.sunsource.net/Gridengine_SISSL_license.html
 *
 *  Software provided under this License is provided on an "AS IS" basis,
 *  WITHOUT WARRANTY OF ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING,
 *  WITHOUT LIMITATION, WARRANTIES THAT THE SOFTWARE IS FREE OF DEFECTS,
 *  MERCHANTABLE, FIT FOR A PARTICULAR PURPOSE, OR NON-INFRINGING.
 *  See the License for the specific provisions governing your rights and
 *  obligations concerning the Software.
 *
 *   The Initial Developer of the Original Code is: Sun Microsystems, Inc.
 *
 *   Copyright: 2001 by Sun Microsystems, Inc.
 *
 *   All Rights Reserved.
 *
 *  Portions of this software are Copyright (c) 2023-2024,2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Further tests of the flatfile spooling format, beyond test_spool_flatfile
 */

#include <array>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <unistd.h>

#include <sys/wait.h>

#include "uti/ocs_Bootstrap.h"
#include "uti/sge_component.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"

#include "sgeobj/tom/ocs_tom_all.h"
#include "sgeobj/tom/ocs_tom_model.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_centry.h"
#include "sgeobj/sge_cqueue.h"
#include "sgeobj/tom/ocs_tom_ASTR.h"
#include "sgeobj/tom/ocs_tom_CE.h"
#include "sgeobj/tom/ocs_tom_CQ.h"
#include "tom/ocs_Element.h"

#include "spool/flatfile/sge_flatfile.h"
#include "spool/flatfile/sge_flatfile_obj.h"

#include "ocs_test_model.h"
#include "ocs_test_cell.h"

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
 * @brief The C string of a written file name, for the C style spooling and file functions
 *
 * @param file the name spool_flatfile_write_object() or spool_flatfile_write_list() returned
 * @return the name, or nullptr when the write failed
 */
static const char *path_of(const std::optional<std::string> &file) {
   return file ? file->c_str() : nullptr;
}

/**
 * @brief Compare two written files with diff(1)
 *
 * @param file1 the first file; std::nullopt when its write failed
 * @param file2 the second file; std::nullopt when its write failed
 * @return the exit status of diff: 0 when the files are identical; 1 when they differ, a write failed or diff
 *         could not be run
 */
static int diff(const std::optional<std::string> &file1, const std::optional<std::string> &file2) {
   if (!file1 || !file2) {
      return 1;
   }

   const char *path = "/usr/bin/diff";
   // built before fork(), the child only calls execv()
   std::array<char *, 4> argv{const_cast<char *>(path), const_cast<char *>(file1->c_str()),
                              const_cast<char *>(file2->c_str()), nullptr};
   int ret = 1;
   const pid_t pid = fork();
   if (pid == -1) {
      // without a child there is no verdict: wait() would leave stat_loc 0 and report the files equal
      return ret;
   }
   if (pid == 0) {
      execv(path, argv.data());
      // diff could not be run: the child must not go on with the test
      _exit(1);
   }
   int stat_loc = 0;
   waitpid(pid, &stat_loc, 0);
   if (WIFEXITED(stat_loc)) {
      ret = WEXITSTATUS(stat_loc);
   }
   return ret;
}

/**
 * @brief Run the checks of this module test
 * @param argc unused
 * @param argv unused
 * @return 0 if every check passed, 1 otherwise
 */
int main(int /*argc*/, char * /*argv*/[]) {
   DENTER_MAIN(TOP_LAYER, "test_spool_flatfile2");

   // CS-3493: a private cell with the bootstrap file, so that the test needs no installed one
   const ocs::test::PrivateCell cell("test_spool_flatfile2");
   if (!cell.ok()) {
      printf("FAIL  cannot create a private cell\n");
      DRETURN(1);
   }

   // Resolve the bootstrap configuration while log output still reaches stderr.
   // The CQ fixture below sets a host field, and hashing a host key goes through
   // sge_hostcpy(), which needs the ignore_fqdn bootstrap setting. That lookup
   // aborts the process when SGE_ROOT is unset, and once we are daemonized
   // sge_log() no longer writes to stderr - the test would then die without any
   // indication why. Touching it here keeps the critical error visible while the
   // checks themselves stay free of log noise.
   ocs::Bootstrap::get_ignore_fqdn();

   component_set_daemonized(true);
   ocs::module_test::install_gcs_model();

   ocs::tom::ListPtr<ocs::tom::AN> alp;
   int id = 1;

   // build a minimal CQ with a terminate_method sublist entry
   auto created = cqueue_create(nullptr, "template");
   cqueue_set_template_attributes(*created, &alp);
   alp.reset();

   created->set<CQ_name>("foobar");

   auto lp = ocs::tom::ListPtr<ocs::tom::ASTR>::create("Shell Terminate Methods");
   auto ep = ocs::tom::ElementPtr<ocs::tom::ASTR>::create();
   ep->set<ASTR_href>(ocs::tom::Host("global"));
   ep->set<ASTR_value>("/tmp/myterminate_method.sh");
   lp->push_back(std::move(ep));
   created->set<CQ_terminate_method>(std::move(lp));

   auto cqueue_list = ocs::tom::ListPtr<ocs::tom::CQ>::create("CQ List");
   const auto cqueue = cqueue_list->push_back(std::move(created));

   // --- field alignment ---
   CHECK(id, "spool_flatfile_align_object with CQ_fields returns true",
         spool_flatfile_align_object(&alp, CQ_fields)); id++;
   CHECK(id, "aligned field width is positive",
         CQ_fields[0].width > 0); id++;
   alp.reset();

   // --- single-object round-trip ---
   {
      std::optional<std::string> file1;
      std::optional<std::string> file2;
      file1 = spool_flatfile_write_object(&alp, cqueue, false,
                                          CQ_fields, &qconf_sfi,
                                          SP_DEST_TMP, SP_FORM_ASCII, nullptr, false);
      ocs::tom::ElementPtr<ocs::tom::CQ> reread(spool_flatfile_read_object(&alp, ocs::tom::CQ::descriptor.e, nullptr,
                                                                           CQ_fields, nullptr, true, &qconf_sfi,
                                                                           SP_FORM_ASCII, nullptr, path_of(file1)));
      if (reread) {
         file2 = spool_flatfile_write_object(&alp, *reread, false,
                                             CQ_fields, &qconf_sfi,
                                             SP_DEST_TMP, SP_FORM_ASCII, nullptr, false);
         reread.reset();
      }
      CHECK(id, "CQ single-object write-read-write round-trip produces identical output",
            diff(file1, file2) == 0); id++;
      sge_unlink(nullptr, path_of(file1));
      sge_unlink(nullptr, path_of(file2));
      alp.reset();
   }

   // --- list round-trip (CE objects, the canonical qconf_ce_list_sfi use case) ---
   {
      std::optional<std::string> file1;
      std::optional<std::string> file2;
      ocs::tom::ListPtr<ocs::tom::CE> read_list;

      auto ce_list = ocs::tom::ListPtr<ocs::tom::CE>::create("CE List");
      auto ce = ocs::tom::ElementPtr<ocs::tom::CE>::create();
      ce->set<CE_name>("test_ce");
      ce->set<CE_shortcut>("tc");
      ce->set<CE_valtype>(1);
      ce->set<CE_relop>(CMPLXEQ_OP);
      ce->set<CE_requestable>(REQU_YES);
      ce->set<CE_defaultval>("0");
      ce->set<CE_urgency_weight>("1");
      ce_list->push_back(std::move(ce));
      spool_flatfile_align_list(&alp, *ce_list, CE_fields, 0);
      alp.reset();

      file1 = spool_flatfile_write_list(&alp, *ce_list, CE_fields,
                                        &qconf_ce_list_sfi,
                                        SP_DEST_TMP, SP_FORM_ASCII, nullptr, false);
      CHECK(id, "CE list write: spool_flatfile_write_list returns non-null", file1.has_value()); id++;

      if (file1.has_value()) {
         read_list = ocs::tom::ListPtr<ocs::tom::CE>(spool_flatfile_read_list(&alp, ocs::tom::CE::descriptor.e,
                                                                              CE_fields, nullptr, true,
                                                                              &qconf_ce_list_sfi, SP_FORM_ASCII,
                                                                              nullptr, path_of(file1)));
      }
      CHECK(id, "CE list read: spool_flatfile_read_list returns non-null", read_list != nullptr); id++;

      if (read_list != nullptr) {
         spool_flatfile_align_list(&alp, *read_list, CE_fields, 0);
         alp.reset();
         file2 = spool_flatfile_write_list(&alp, *read_list, CE_fields,
                                           &qconf_ce_list_sfi,
                                           SP_DEST_TMP, SP_FORM_ASCII, nullptr, false);
         read_list.reset();
      }
      CHECK(id, "CE list write-read-write round-trip produces identical output",
            diff(file1, file2) == 0); id++;
      sge_unlink(nullptr, path_of(file1));
      sge_unlink(nullptr, path_of(file2));
      alp.reset();
      ce_list.reset();
   }

   // --- error handling ---
   CHECK(id, "spool_flatfile_align_object rejects null fields: returns false",
         !spool_flatfile_align_object(&alp, nullptr)); id++;
   alp.reset();
   CHECK(id, "spool_flatfile_align_list rejects null list: returns false",
         !spool_flatfile_align_list(&alp, nullptr, CQ_fields, 0)); id++;
   alp.reset();
   CHECK(id, "spool_flatfile_align_list rejects null fields: returns false",
         !spool_flatfile_align_list(&alp, *cqueue_list, nullptr, 0)); id++;
   alp.reset();

   cqueue_list.reset();

   printf("\n%s - %d failure(s)\n", s_fail == 0 ? "PASS" : "FAIL", s_fail);
   DRETURN(s_fail == 0 ? 0 : 1);
}
