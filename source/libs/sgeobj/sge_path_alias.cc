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
 * @brief Path aliases: rewriting paths that differ between hosts
 *
 * The directory structure is not always the same on every submit and execution
 * host, so certain paths have to be mapped per host. Administrators and users
 * activate the mechanism by creating one or both of #PATH_ALIAS_COMMON_FILE
 * and #PATH_ALIAS_HOME_FILE; the file format is documented on
 * `path_alias_read_from_file`.
 *
 * The order is:
 *
 * 1. a submit client determines the current working directory, then reads the
 *    cluster global alias file and the user's own one after it, as if the
 *    second were appended to the first;
 * 2. the resulting alias information travels with the job;
 * 3. on the execution host it is evaluated, and the leading part of the
 *    working directory is replaced where an entry's host matches the executing
 *    host.
 *
 * @see sge_path_alias.h
 */

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <pwd.h>
#include <string>
#include <vector>

#include "uti/sge_hostname.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_stdio.h"
#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"
#include "uti/ocs_strerror.h"

#include "comm/lists/cl_errors.h"

#include "sgeobj/sge_host.h"
#include "sgeobj/sge_answer.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/sge_utility.h"
#include "sgeobj/sge_path_alias.h"
#include "sgeobj/msg_sgeobjlib.h"
#include "sgeobj/tom/ocs_tom_PA.h"
#include "sgeobj/tom/ocs_tom_PN.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"
#include "tom/ocs_Select.h"

#include "msg_common.h"
#include "msg_daemons_common.h"

static int path_alias_read_from_file(ocs::tom::ListPtr<ocs::tom::PA> &path_alias_list,
                                     ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *file_name);

/**
 * @brief Read one line of an alias file, of any length
 *
 * Reads up to the next newline or the end of the file. Unlike ocs_read_line(), the line is returned
 * as it is: empty lines and leading whitespace are kept, because a '#' only starts a comment in the
 * first column.
 *
 * @param fp the alias file
 * @param[out] line the line without its newline
 *
 * @return false at the end of the file with nothing read, true otherwise
 *
 * @note MT-NOTE: ocs_path_alias_read_line() is MT safe
 */
static bool
ocs_path_alias_read_line(FILE *fp, std::string &line) {
   DENTER(BASIS_LAYER);
   line.clear();
   int c;
   while ((c = getc(fp)) != EOF && c != '\n') {
      line.push_back(static_cast<char>(c));
   }
   DRETURN(c != EOF || !line.empty());
}

/**
 * @brief Split a line of an alias file into its first four fields
 *
 * Fields are separated by any number of whitespace characters (as with sscanf's `%s`). Fields after
 * the fourth are ignored.
 *
 * @param line the line
 * @param[out] fields the fields found, empty strings for missing ones
 *
 * @return the number of fields found, at most the size of `fields`
 *
 * @note MT-NOTE: ocs_path_alias_split_line() is MT safe
 */
static size_t
ocs_path_alias_split_line(const std::string &line, std::array<std::string, 4> &fields) {
   DENTER(BASIS_LAYER);
   const auto is_blank = [](const char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
   size_t count = 0;
   size_t pos = 0;

   for (auto &field : fields) {
      field.clear();
   }
   while (count < fields.size()) {
      while (pos < line.size() && is_blank(line[pos])) {
         ++pos;
      }
      if (pos == line.size()) {
         break;
      }
      const size_t begin = pos;
      while (pos < line.size() && !is_blank(line[pos])) {
         ++pos;
      }
      fields[count++] = line.substr(begin, pos - begin);
   }
   DRETURN(count);
}

/**
 * @brief Read file content to list
 *
 * Read and parse the file with the name "file_name" and append
 * entries into "path_alias_list". Errors will be logged in "alpp".
 * File format:
 * - Blank lines (empty or whitespace only, including a lone '\r' left
 *   by a Windows editor) and lines beginning with a # sign in the first
 *   column are skipped.
 * - Each line - other than a blank line or a line preceded by # -
 *   must contain four strings separated by whitespace. Further
 *   strings are ignored.
 * - The first string specifies a source path, the second a submit
 *   host, the third an execution host, and the fourth the source
 *   path replacement.
 * - Both the submit and the execution host entries may consist
 *   of only a * sign, which matches any host.
 *
 * Lines may have any length. Each of the four strings must be shorter than
 * SGE_PATH_MAX; a longer one is rejected with an error, as such a path or host
 * name is not usable (path_alias_verify() rejects such paths on the execution side).
 *
 * @param[in,out] path_alias_list PA list, created if the handle is empty and the file holds an entry
 * @param alpp AN list pointer
 * @param file_name name of an alias file
 *
 * @return error state -1 - Error 0 - OK
 *
 * @note MT-NOTE: path_alias_read_from_file() is MT safe
 */
static int path_alias_read_from_file(ocs::tom::ListPtr<ocs::tom::PA> &path_alias_list,
                                     ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *file_name) {
   DENTER(GDI_LAYER);

   FILE *fd;
   char err[MAX_STRING_SIZE];
   std::string line;
   std::array<std::string, 4> fields;
   SGE_STRUCT_STAT sb;
   int ret = 0;

   if (!file_name) {
      CRITICAL(MSG_SGETEXT_NULLPTRPASSED_S, __func__);
      answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
      DRETURN(-1);
   }

   if ((SGE_STAT(file_name, &sb) != 0) && (errno == ENOENT)) {
      DRETURN(0);
   }    

   if (!(fd=(fopen(file_name, "r")))) {
      DRETURN(-1);
   }

   while (ocs_path_alias_read_line(fd, line)) {
      DPRINTF("Path Alias: >%s<\n", line.c_str());

      /* skip empty lines and comments */
      if (line.empty() || line[0] == '#') {
         continue;
      }

      /*
       * skip blank lines (whitespace only, e.g. a '\r' of a CRLF line end), check the others for correctness
       */
      const size_t field_count = ocs_path_alias_split_line(line, fields);
      if (field_count == 0) {
         continue;
      }
      if (field_count < fields.size()) {
         snprintf(err, sizeof(err), MSG_ALIAS_INVALIDSYNTAXOFPATHALIASFILEX_S, file_name);
         answer_list_add(alpp, err, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
         ret = -1;
         break;
      }
      if (std::ranges::any_of(fields, [](const std::string &field) { return field.size() >= SGE_PATH_MAX; })) {
         snprintf(err, sizeof(err), MSG_ALIAS_FIELDTOOLONG_SI, file_name,
                  static_cast<int>(SGE_PATH_MAX - 1));
         answer_list_add(alpp, err, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR);
         ret = -1;
         break;
      }
      auto &[origin, submit_host, exec_host, translation] = fields;

      /*
       * compress multiple slashes to one slash
       */
      sge_compress_slashes(origin.data());
      origin.resize(strlen(origin.c_str()));
      sge_compress_slashes(translation.data());
      translation.resize(strlen(translation.c_str()));

      if (!path_alias_list) {
         path_alias_list = ocs::tom::ListPtr<ocs::tom::PA>::create("");
      }
      const auto pal = path_alias_list->emplace_back<PA_origin>(origin.c_str());

      /*
       * set the values of the element
       */
      pal.set<PA_submit_host>(ocs::tom::Host(submit_host.c_str()));
      if (submit_host != "*" && (ocs_resolve_host<PA_submit_host>(pal) != CL_RETVAL_OK)) {
         snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_SGETEXT_CANTRESOLVEHOST_S, submit_host.c_str());
         answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
         ret = -1;
         break;
      }
      pal.set<PA_exec_host>(ocs::tom::Host(exec_host.c_str()));
      pal.set<PA_translation>(translation.c_str());
   }

   FCLOSE(fd);

   DRETURN(ret);
FCLOSE_ERROR:
   snprintf(SGE_EVENT, SGE_EVENT_SIZE, MSG_FILE_ERRORCLOSEINGXY_SS, file_name, ocs_strerror(errno));
   answer_list_add(alpp, SGE_EVENT, STATUS_EUNKNOWN, ANSWER_QUALITY_ERROR);
   return -1;
}

/**
 * @brief Initialize path_alias_list
 *
 * Intitialize "path_alias_list" according to the different
 * path aliasing files.
 * Following files will be used if available:
 *    $SGE_ROOT/$CELL/common/sge_aliases
 *    $HOME/.sge_aliases
 *
 * @param[in,out] path_alias_list PA list the entries are appended to; an empty handle if no entry
 *                                 is left for the host
 * @param alpp AN list pointer
 * @param cell_root the cell directory the common alias file lives under
 * @param user username
 * @param host hostname
 *
 * @return return state -1 - error 0 - OK
 *
 * @note MT-NOTE: path_alias_list_initialize() is MT safe
 */
int path_alias_list_initialize(ocs::tom::ListPtr<ocs::tom::PA> &path_alias_list,
                               ocs::tom::ListPtr<ocs::tom::AN> *alpp, const char *cell_root,
                               const char *user,
                               const char *host) {
   DENTER(TOP_LAYER);

   char filename[2][SGE_PATH_MAX];
   char err[MAX_STRING_SIZE];
   /* 
    * find names of different sge_path_alias files:
    *    global
    *    home directory
    */
   {
      struct passwd pw_struct{};
      // holds the strings pw_struct points to, home_dir among them
      std::vector<char> buffer;

      // A test run may point the per user files at a directory of its own, so that
      // clusters sharing one operating system user do not share one alias file.
      const char *home_dir = sge_get_user_home_override();

      if (home_dir == nullptr) {
         const int size = get_pw_buffer_size();
         buffer.resize(size);
         const struct passwd *pwd = sge_getpwnam_r(user, &pw_struct, buffer.data(), size);

         if (!pwd) {
            snprintf(err, sizeof(err), MSG_USER_INVALIDNAMEX_S, user);
            answer_list_add(alpp, err, STATUS_ENOSUCHUSER, ANSWER_QUALITY_ERROR);
            DRETURN(-1);
         }
         if (!pwd->pw_dir) {
            snprintf(err, sizeof(err), MSG_USER_NOHOMEDIRFORUSERX_S, user);
            answer_list_add(alpp, err, STATUS_EDISK, ANSWER_QUALITY_ERROR);
            DRETURN(-1);
         }
         home_dir = pwd->pw_dir;
      }

      snprintf(filename[0], sizeof(filename[0]), "%s/%s", cell_root, PATH_ALIAS_COMMON_FILE);
      snprintf(filename[1], sizeof(filename[1]), "%s/%s", home_dir, PATH_ALIAS_HOME_FILE);
   }

   /*
    * read files
    */
   {
      int i;

      for (i=0; i<2; i++) {
         if (path_alias_read_from_file(path_alias_list, alpp, filename[i]) != 0) {
            snprintf(err, sizeof(err), MSG_ALIAS_CANTREAD_SS, filename[i], ocs_strerror(errno));
            answer_list_add(alpp, err, STATUS_EDISK, ANSWER_QUALITY_ERROR);
            DRETURN(-1);
         }
      }
   }

   /*
    * remove the unnecessary hosts from the list, an emptied list is freed as lSelectDestroy() did
    */
   if (path_alias_list) {
      path_alias_list->remove_if(!(ocs::tom::field<PA_submit_host>() == "*" ||
                                   ocs::tom::field<PA_submit_host>() == host));
      if (path_alias_list->empty()) {
         path_alias_list.reset();
      }
   }

   DRETURN(0);
}


/**
 * @brief Append a path mapped according to an alias table
 *
 * "path_aliases" is used to map "inpath" for the host "myhost" into its alias path. Every entry whose origin
 * starts the path, and whose exec host is `*` or "myhost", replaces that leading part by its translation; the
 * entries are applied one after the other to the result of the ones before.
 *
 * The exec host of an entry is resolved in place, although the list is
 * passed as a constant one: ocs_resolve_host() writes through a writable handle of the entry.
 *
 * @param[out] out receives the mapped path, appended
 * @param path_aliases alias table (PA), may be an empty handle
 * @param inpath input path; nullptr appends nothing
 * @param myhost hostname
 *
 * @return @p out
 *
 * @note MT-NOTE: ocs_path_alias_append() is MT safe
 */
std::string &
ocs_path_alias_append(std::string &out, const ocs::tom::ConstList<ocs::tom::PA> path_aliases, const char *inpath,
                      const char *myhost) {
   DENTER(TOP_LAYER);

   if (inpath == nullptr) {
      DRETURN(out);
   }

   std::string the_path{inpath};

   if (!path_aliases.empty()) {
      for (const auto pap : path_aliases) {
         const char *origin = pap.get<PA_origin>();
         const size_t orign_str_len = strlen(origin);
         const char *exec_host = pap.get<PA_exec_host>();
         const char *translation = pap.get<PA_translation>();

         if (strncmp(origin, the_path.c_str(), orign_str_len) != 0) {
            /* path leaders aren't the same ==> no match */
            continue;
         }
 
         /* the paths are ok, what about the exec hosts ? */
         /* if exec_host is a '*' we have a match */
         if (*exec_host != '*') {
            /* no '*', so we have to look closer   */
            /* resolv the exec host from the alias */
            // the alias list is handed in read-only, but the resolved exec host is written back, as before
            const auto writable_pap =
                  ocs::tom::Element<ocs::tom::PA>::from_typed(const_cast<ocs::tom::ElementData *>(pap.raw()));
            if (ocs_resolve_host<PA_exec_host>(writable_pap) != CL_RETVAL_OK) {
               ERROR(MSG_SGETEXT_CANTRESOLVEHOST_S, exec_host);
               continue;
            }
            exec_host = pap.get<PA_exec_host>();

            /* and compare it to the executing host */
            if (sge_hostcmp(exec_host, myhost))
               continue;

         }
 
         /* the alias as leading part of cwd, then the trailer of the original cwd; the strncmp() above made
          * sure the path is at least as long as the origin */
         std::string aliased{translation != nullptr ? translation : ""};
         aliased.append(the_path, orign_str_len);

         DPRINTF("Path " SFQ " has been aliased to " SFQ "\n", inpath, aliased.c_str());
 
         /* and we have to start all over again for subsequent aliases */
         the_path = std::move(aliased);
      }
   } else {
      DPRINTF("\"path_aliases\" containes no elements\n");
   }

   out.append(the_path);
   DRETURN(out);
}

/**
 * @brief A path mapped according to an alias table
 *
 * A thin wrapper of ocs_path_alias_append(); never keep a c_str() of the result.
 *
 * @param path_aliases alias table (PA), may be an empty handle
 * @param inpath input path; nullptr gives the empty string
 * @param myhost hostname
 *
 * @return the mapped path
 *
 * @note MT-NOTE: ocs_path_alias() is MT safe
 */
std::string
ocs_path_alias(const ocs::tom::ConstList<ocs::tom::PA> path_aliases, const char *inpath, const char *myhost) {
   std::string out;
   ocs_path_alias_append(out, path_aliases, inpath, myhost);
   return out;
}

/**
 * @brief Map a path according to an alias table into a dstring, a bridge over ocs_path_alias_append()
 *
 * Goes with its last caller, sge_exec_job() in execd (CS-3463, step 2.10).
 *
 * @param path_aliases alias table (PA), may be an empty handle
 * @param alpp AN list pointer, unused
 * @param inpath input path
 * @param myhost hostname
 * @param[out] outpath receives the mapped path, replacing its content
 *
 * @return return state 0 - OK
 *
 * @note MT-NOTE: path_alias_list_get_path() is MT safe
 */
int path_alias_list_get_path(const ocs::tom::ConstList<ocs::tom::PA> path_aliases,
                             [[maybe_unused]] ocs::tom::ListPtr<ocs::tom::AN> *alpp,
                             const char *inpath, const char *myhost,
                             dstring *outpath) {
   if (inpath == nullptr) {
      sge_dstring_copy_string(outpath, nullptr);
   } else {
      std::string text;
      sge_dstring_copy_string(outpath, ocs_path_alias_append(text, path_aliases, inpath, myhost).c_str());
   }
   return 0;
}

/**
 * @brief Verify a path string
 *
 * Verifies if a path string has valid contents.
 *
 * @param path the string to verify
 * @param answer_list answer list to pass back error messages
 * @param name name of the path to check, e.g. "prolog" for error output
 * @param absolute does it have to be an absolute path?
 *
 * @return true on success, false on error with error message in answer_list
 *
 * @note MT-NOTE: path_verify() is MT safe
 */
bool path_verify(const char *path, ocs::tom::ListPtr<ocs::tom::AN> *answer_list, const char *name, bool absolute) {
   bool ret = true;

   if (path == nullptr || *path == '\0') {
      answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, 
                              MSG_PATH_ALIAS_INVALID_PATH);
      ret = false;
   }

   if (ret) {
      if (strlen(path) > SGE_PATH_MAX) {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, 
                                 MSG_PATH_TOOLONG_I, SGE_PATH_MAX);
         ret = false;
      }
   }

   /* check for absolute path */
   if (absolute) {
      if (path[0] != '/') {
         answer_list_add_sprintf(answer_list, STATUS_ESYNTAX, ANSWER_QUALITY_ERROR, 
                                 MSG_CONF_THEPATHGIVENFORXMUSTSTARTWITHANY_S, name);
         ret = false;
      }
   }

   /* 
    * TODO: we have to do additional checks here 
    * we could use a variant of verify_str_key, using different valid character definition
    * verify_str_key will be extended to do length check
    * shall we also check for absolute vs. relative path?
    * filename vs. directory path?
    */

   return ret;
}

/**
 * @brief Verify path alias list
 *
 * Verify a path alias list as it is sent with job or pe task start orders
 * to sge_execd.
 *
 * @param path_aliases path alias list (PA), may be an empty handle
 * @param answer_list answer list to pass back error messages
 *
 * @return true on success, false on error with error message in answer_list
 *
 * @note MT-NOTE: path_alias_verify() is MT safe
 *
 * @see #path_verify
 */
bool path_alias_verify(const ocs::tom::ConstList<ocs::tom::PA> path_aliases,
                       ocs::tom::ListPtr<ocs::tom::AN> *answer_list) {
   bool ret = true;

   for (const auto ep : path_aliases) {
      /* 
       * PA_origin and PA_translation may not be nullptr or empty string
       * they have to be valid paths.
       */
      if (ret) {
         ret = path_verify(ep.get<PA_origin>(), answer_list, "path_alias: origin", false);
      }
      if (ret) {
         ret = path_verify(ep.get<PA_translation>(), answer_list, "path_alias: translation", false);
      }

       /*
       * PA_submit_host and PA_exec_host have to be either '*' or a valid
       * hostname (no need to resolve them).
       */
      if (ret) {
         ret = verify_host_name(answer_list, ep.get<PA_submit_host>());
      }
      if (ret) {
         ret = verify_host_name(answer_list, ep.get<PA_exec_host>());
      }

      if (!ret) {
         break;
      }
   }

   return ret;
}

/**
 * @brief Verify a path list
 *
 * Verify a path list, e.g. the path specification in JB_stdout_path_list,
 * coming from a qsub -o `path_list`.
 *
 * @param path_list the path list to verify (PN), may be an empty handle
 * @param answer_list answer list to pass back error messages
 * @param name name of the checked attribute for error output
 *
 * @return true: everything ok, else false
 *
 * @note MT-NOTE: path_list_verify() is MT safe
 */
bool path_list_verify(const ocs::tom::ConstList<ocs::tom::PN> path_list, ocs::tom::ListPtr<ocs::tom::AN> *answer_list,
                      const char *name) {
   bool ret = true;

   for (const auto ep : path_list) {
      const char *host;

      ret = path_verify(ep.get<PN_path>(), answer_list, name, false);
      if (!ret) {
         break;
      }

      host = ep.get<PN_host>();
      if (host != nullptr) {
         ret = verify_host_name(answer_list, host);
         if (!ret) {
            break;
         }
      }

      host = ep.get<PN_file_host>();
      if (host != nullptr) {
         ret = verify_host_name(answer_list, host);
         if (!ret) {
            break;
         }
      }
   }

   return ret;
}
