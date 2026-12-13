#pragma once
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

/**
 * @file ocs_test_cell.h
 * @brief A private, minimal cell for module tests that read the bootstrap file (CS-3493).
 *
 * Host names compare as ocs::Bootstrap says (ignore_fqdn, default_domain), and Bootstrap reads
 * $SGE_ROOT/$SGE_CELL/common/bootstrap on first use and ends the process when there is none. A module
 * test that only needs these values creates a PrivateCell at the start of main(), before anything reads
 * the bootstrap: it does not depend on an installed cell then, and runs the same with and without one.
 */

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>

#include <unistd.h>

#include "uti/sge_stdlib.h"

namespace ocs::test {
   /**
    * @brief A throwaway SGE_ROOT below $TMPDIR (default /tmp) with the cell `default` and a bootstrap file
    *
    * The constructor creates the directory, writes the nine mandatory bootstrap entries (by default no default
    * domain, ignore_fqdn true, classic spooling, security off) and points SGE_ROOT and SGE_CELL
    * at it, also when they were set before. The destructor removes the directory, in the process that
    * created it only, so a forked child that leaves main() does not remove it under its parent. A process that
    * ends without returning from main() (abort, a signal, a ctest timeout) leaves the directory behind.
    */
   class PrivateCell {
   public:
      /**
       * @brief Create the cell and point SGE_ROOT and SGE_CELL at it
       *
       * @param name           prefix of the directory name below $TMPDIR, normally the name of the test
       * @param security_mode  value of the bootstrap's security_mode entry
       * @param ignore_fqdn    value of the bootstrap's ignore_fqdn entry
       * @param default_domain value of the bootstrap's default_domain entry, "none" for none
       */
      explicit PrivateCell(const char *name, const char *security_mode = "none", const bool ignore_fqdn = true,
                           const char *default_domain = "none")
         : creator_(getpid()) {
         const char *tmp_dir = getenv("TMPDIR");
         std::string templ = std::string(tmp_dir != nullptr && *tmp_dir != '\0' ? tmp_dir : "/tmp") + "/" + name +
                             "_XXXXXX";
         if (mkdtemp(templ.data()) == nullptr) {
            return;
         }
         root_ = templ;
         const std::filesystem::path common = std::filesystem::path(root_) / "default" / "common";
         std::error_code ec;
         std::filesystem::create_directories(common, ec);
         if (ec) {
            return;
         }
         FILE *fp = fopen((common / "bootstrap").c_str(), "w");
         if (fp == nullptr) {
            return;
         }
         // the nine entries Bootstrap requires
         fprintf(fp, "admin_user        none\n");
         fprintf(fp, "default_domain    %s\n", default_domain);
         fprintf(fp, "ignore_fqdn       %s\n", ignore_fqdn ? "true" : "false");
         fprintf(fp, "spooling_method   classic\n");
         fprintf(fp, "spooling_lib      libspoolc\n");
         fprintf(fp, "spooling_params   %s/default/spool\n", root_.c_str());
         fprintf(fp, "binary_path       %s/bin\n", root_.c_str());
         fprintf(fp, "qmaster_spool_dir %s/default/spool/qmaster\n", root_.c_str());
         fprintf(fp, "security_mode     %s\n", security_mode);
         if (fclose(fp) != 0) {
            return;
         }
         // sge_setenv() returns 1 on success
         ok_ = sge_setenv("SGE_ROOT", root_.c_str()) == 1 && sge_setenv("SGE_CELL", "default") == 1;
      }

      /**
       * @brief Remove the cell, in the process that created it only
       */
      ~PrivateCell() {
         if (!root_.empty() && getpid() == creator_) {
            std::error_code ec;
            std::filesystem::remove_all(root_, ec);
         }
      }

      PrivateCell(const PrivateCell &) = delete;
      PrivateCell &operator=(const PrivateCell &) = delete;

      /**
       * @brief Was the cell created and are SGE_ROOT and SGE_CELL pointing at it?
       *
       * @return true if the cell can be used
       */
      [[nodiscard]] bool
      ok() const {
         return ok_;
      }

      /**
       * @brief The directory that SGE_ROOT points at
       *
       * @return the directory, empty if it could not be created
       */
      [[nodiscard]] const std::string &
      root() const {
         return root_;
      }

   private:
      std::string root_; ///< the created SGE_ROOT, empty until mkdtemp() succeeded
      pid_t creator_;    ///< the process that created the cell and removes it
      bool ok_{false};   ///< the cell is complete and the environment points at it
   };
}
