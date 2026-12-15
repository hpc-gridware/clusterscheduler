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
 *   Copyright: 2003 by Sun Microsystems, Inc.
 * 
 *   All Rights Reserved.
 * 
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Temporary file name creation
 */

#include "uti/sge_tmpnam.h"

#include <cstdlib>
#include <cstdio>
#include <unistd.h>
#include <cstring>
#include <cerrno>
#include <string>
#include <utility>

#include "uti/msg_utilib.h"
#include "uti/ocs_string_format.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_string.h"
#include "uti/sge_unistd.h"
#include "uti/ocs_strerror.h"

#include <cinttypes>

static int elect_path(std::string &path);

static int spawn_file(std::string &path, int *fd, std::string &error_message);


/**
 * @brief Secure replacement for tmpnam()
 *
 * Generate a string that is a unique valid filename within a given
 * directory. The corresponding file is created as soon as the filename
 * has been generated, thus avoiding any delay between filename generation
 * and actual file usage. The file will have read and write access for the
 * user only.
 *
 * @p aBuffer points to an array of at least `SGE_PATH_MAX` length and receives
 * the generated filename upon successful completion. On failure nullptr is
 * returned and @p error_message describes the cause.
 *
 * If the environment variable `TMPDIR` is defined, its value is used as the
 * path prefix for the file. If `TMPDIR` is not set or does not refer to a
 * valid directory, the value of `P_tmpdir` is used. `P_tmpdir` shall be
 * defined in `<cstdio>`. If `P_tmpdir` is not defined or does not refer to a
 * valid directory, `/tmp` is used.
 *
 * Since the file already exists, the `O_EXCL` flag must not be used if the
 * returned filename is opened for usage within an application. It is the duty
 * of the calling application to delete the file denoted by the generated
 * filename after it is no longer needed.
 *
 * @param[out] aBuffer array of at least `SGE_PATH_MAX` bytes, receives the filename
 * @param[out] fd file descriptor of the created file, as returned by `mkstemp()`
 * @param[out] error_message error text on failure, its content is replaced; it is set in every case nullptr is
 *             returned and untouched on success
 *
 * @return @p aBuffer if successful, nullptr otherwise
 *
 * @note MT-NOTE: sge_tmpnam() is MT safe.
 */
char *sge_tmpnam(char *aBuffer, int *fd, std::string &error_message) {
   DENTER(TOP_LAYER);

   if (aBuffer == nullptr) {
      error_message = MSG_TMPNAM_GOT_NULL_PARAMETER;
      DRETURN(nullptr);
   }

   std::string s;
   if (elect_path(s) < 0) {
      error_message = MSG_TMPNAM_CANNOT_GET_TMP_PATH;
      DRETURN(nullptr);
   }

   if (s.back() != '/') {
      s.push_back('/');
   }

   if (spawn_file(s, fd, error_message) < 0) {
      DRETURN(nullptr);
   }

   sge_strlcpy(aBuffer, s.c_str(), SGE_PATH_MAX);

   DPRINTF("sge_tmpnam: returning %s\n", aBuffer);
   DRETURN(aBuffer);
}


/**
 * @brief Choose the directory for a temporary file
 *
 * The first of `$TMPDIR`, `P_tmpdir` and `/tmp` that is a directory.
 *
 * @param[out] path the directory is appended here
 * @return 0 on success, -1 when none of them is a directory
 */
static int elect_path(std::string &path) {
   const char *d;

   d = getenv("TMPDIR");
   if ((d != nullptr) && sge_is_directory(d)) {
      path.append(d);
      return 0;
   } else if (sge_is_directory(P_tmpdir)) {
      path.append(P_tmpdir);
      return 0;
   } else if (sge_is_directory("/tmp")) {
      path.append("/tmp/");
      return 0;
   }
   return -1;
}


/**
 * @brief Create and open a unique temp file under the directory prefix in @p path.
 *
 * Appends a "pid-<pid>-XXXXXX" template to the directory prefix already held in
 * @p path, creates the file with mkstemp(), and replaces @p path's
 * contents with the resulting path. The path is copied verbatim, never used as a
 * printf format string, because it carries the attacker-influenceable TMPDIR
 * value (CS-2354, CWE-134). On failure an explanatory message is written to
 * @p error_message.
 *
 * @param[in,out] path          in: directory prefix (with trailing '/'); out: full temp-file path
 * @param[out]    fd            file descriptor returned by mkstemp() on success
 * @param[out]    error_message error text on failure, its content is replaced
 * @return 0 on success, -1 on error
 */
static int spawn_file(std::string &path, int *fd, std::string &error_message) {
   // generate template filename for mkstemp()
   std::string tmp_file_string;
   ocs::uti::sprintf_assign(tmp_file_string, "pid-%u-XXXXXX", static_cast<unsigned int>(getpid()));

   // check final length of path: sge_tmpnam() hands the result out in a buffer of SGE_PATH_MAX bytes
   if (path.size() + tmp_file_string.size() >= SGE_PATH_MAX) {
      path.append(tmp_file_string);
      error_message.clear();
      ocs::uti::sprintf_append(error_message, MSG_TMPNAM_SGE_MAX_PATH_LENGTH_US, SGE_PATH_MAX, path.c_str());
      return -1;
   }

   // now build full path string for mkstemp(), which replaces the XXXXXX in place
   std::string tmp_string = path + tmp_file_string;

   // generate temp file by call to mkstemp()
   errno = 0;
   *fd = mkstemp(tmp_string.data());
   const int my_errno = errno;
   if (*fd == -1) {
      error_message.clear();
      ocs::uti::sprintf_append(error_message, MSG_TMPNAM_GOT_SYSTEM_ERROR_SS, ocs_strerror(my_errno), path.c_str());
      return -1;
   }

   // finally take over the resulting path, verbatim: tmp_string carries the attacker-influenceable TMPDIR value and
   // must never be interpreted as a printf format string (CS-2354, CWE-134)
   path = std::move(tmp_string);
   return 0;
}
