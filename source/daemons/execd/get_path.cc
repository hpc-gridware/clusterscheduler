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
 *  Portions of this software are Copyright (c) 2023-2026 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/

/** @file
 * @brief Working out where a job's output goes on this host
 */
#include <pwd.h>
#include <cstring>
#include <cerrno>
#include <string>
#include <string_view>
#include <vector>

#include "uti/ocs_string_format.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_spool.h"
#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"
#include "uti/sge_stdlib.h"
#include "uti/ocs_strerror.h"

#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_pe_task.h"
#include "sgeobj/sge_job.h"
#include "sgeobj/tom/ocs_tom_PN.h"
#include "tom/ocs_Element.h"
#include "tom/ocs_List.h"

#include "get_path.h"
#include "msg_execd.h"

/** @brief The longest user name a leading `~user` of a job path may have, as LOGIN_NAME_MAX - 1 on Linux */
static constexpr size_t MAX_TILDE_USER_NAME_LEN = 255;

/**
 * @brief Append the home directory of a user to a path
 * @param exp_path the path the home directory is appended to
 * @param user the user name
 * @param log_name the name to log for @p user if it is unknown or has no home directory, or nullptr to log
 *        @p user itself; a name the job owner chose is passed through ocs_log_safe_name() for it
 * @return 1 on success, 0 if the user is unknown or has no home directory (an error is logged)
 */
static int
getHomeDir(std::string &exp_path, const char *user, const char *log_name = nullptr) {
   DENTER(TOP_LAYER);

   struct passwd pw_struct;
   // buffer of sge_getpwnam_r(), pwd points into it
   std::vector<char> buffer(get_pw_buffer_size());

   if (log_name == nullptr) {
      log_name = user;
   }
   const struct passwd *pwd = sge_getpwnam_r(user, &pw_struct, buffer.data(), buffer.size());
   if (pwd == nullptr) {
      ERROR(MSG_EXECD_INVALIDUSERNAME_S, log_name);
      DRETURN(0);
   }
   if (pwd->pw_dir == nullptr) {
      ERROR(MSG_EXECD_NOHOMEDIR_S, log_name);
      DRETURN(0);
   }

   exp_path.append(pwd->pw_dir);

   DRETURN(1);
}


/**
 * @brief Resolve one of a job's paths into a concrete filename
 *
 * Picks the entry that applies to this host, expands the pseudo variables, and
 * appends the job's own name when what the user gave is a directory.
 *
 * @param qualified_hostname this host, as the cluster knows it
 * @param lp the path list the user submitted, or an empty handle
 * @param cwd the job's working directory, for a relative path
 * @param owner the job owner, for the home directory
 * @param job_name the job's name
 * @param job_number the job id
 * @param ja_task_number the array task id
 * @param type which path this is, an `SGE_STD*` value
 * @param[out] pathstr receives the result
 * @param pathstr_len size of that buffer
 * @return 0 on success
 */
int sge_get_path(const char *qualified_hostname, const ocs::tom::ConstList<ocs::tom::PN> lp, const char *cwd,
                 const char *owner, const char *job_name, const uint32_t job_number,
                 const uint32_t ja_task_number, const int type,
                 char *pathstr, const size_t pathstr_len) {
   DENTER(TOP_LAYER);
   const char *path = nullptr, *host = nullptr;
   // the expanded path is no longer cut at SGE_PATH_MAX - 1, it is cut below at pathstr_len, which gives the
   // same result for the buffers of SGE_PATH_MAX bytes the callers pass
   std::string exp_path;

   *pathstr = '\0';

   /*
    * check if there's a path for this host
    */
   const auto ep_pn = lp.find_first<PN_host>(ocs::tom::Host(qualified_hostname));
   if (ep_pn) {
      path = expand_path(exp_path, ep_pn.get<PN_path>(), job_number, ja_task_number, job_name, owner,
                         qualified_hostname) ? exp_path.c_str() : nullptr;
      host = ep_pn.get<PN_host>();
   } else {
      /* 
       * hostname: wasn't set, look for a default 
       */
      for (const auto ep : lp) {
         path = expand_path(exp_path, ep.get<PN_path>(), job_number, ja_task_number, job_name, owner,
                            qualified_hostname) ? exp_path.c_str() : nullptr;
         host = ep.get<PN_host>();
         if (host == nullptr) {
            break;
         }
      }
   }

   /*
    * prepend cwd to path
    */
   if (path && path[0]!='\0' && path[0] != '/') {
      /* got relative path from -e/-o */
      snprintf(pathstr, pathstr_len, "%s/%s", cwd, path);
   } else if (path && path[0]!='\0' ) { 
      /* got absolute path from -e/-o */
      sge_strlcpy(pathstr, path, pathstr_len);
   } else if (type == SGE_STDIN) {
      sge_strlcpy(pathstr, "/dev/null", pathstr_len);
   } else if (type != SGE_SHELL) {
      /* no -e/-o directive (but not for shells) */
      sge_strlcpy(pathstr, cwd, pathstr_len);
   }

   DRETURN(0);
}

/**
 * @brief Retrieve the file staging host and path
 *
 * Retrieves the file staging host and path from the
 * job list element.
 *
 * @param lp the path sublist, or an empty handle
 * @param[out] fs_host buffer to hold the host name
 * @param fs_host_len size of that buffer
 * @param[out] fs_path buffer to hold the file path
 * @param fs_path_len size of that buffer
 *
 * @return Is file staging enabled for this (stdin/stdout/stderr) path sublist?
 */
bool sge_get_fs_path(const ocs::tom::ConstList<ocs::tom::PN> lp, char *fs_host, const size_t fs_host_len,
                     char *fs_path, const size_t fs_path_len) {
   DENTER(TOP_LAYER);

   bool       bFileStaging=false;

   const auto ep = lp.front();
   if (ep) {
      bFileStaging = ep.get<PN_file_staging>();
 
      if( bFileStaging ) {
         if(ep.get<PN_file_host>()) {
            sge_strlcpy(fs_host, ep.get<PN_file_host>(), fs_host_len);
         }
         if(ep.get<PN_path>()) {
            sge_strlcpy(fs_path, ep.get<PN_path>(), fs_path_len);
         }
      }
   }
   DRETURN(bFileStaging);
}

/** @brief Expand the pseudo variables a user may put in a path
 *
 * `$HOME`, `$USER`, `$JOB_ID`, `$JOB_NAME`, `$HOSTNAME` and `$TASK_ID`, and a leading `~` as a shell expands it:
 * `~` and `~/...` give the home directory of the job owner, `~user` and `~user/...` the home directory of `user`.
 * A user name that is unknown or longer than #MAX_TILDE_USER_NAME_LEN characters is logged as an error,
 * shortened and without control characters (see ocs_log_safe_name()), and the path is left as it is, as a
 * shell does. Before CS-3542 the user name was copied into a stack buffer without a bound, which crashed
 * sge_execd for `~`, `~user` and long names, and no `~` was ever expanded.
 *
 * @param[out] exp_path receives the expanded path, replacing its content; a nullptr @p in_path gives the empty
 *             string
 * @param in_path the path as the user gave it, or nullptr
 * @param job_id the job
 * @param ja_task_id the array task
 * @param job_name the job's name
 * @param user the job owner
 * @param host this host
 * @return true on success; false if the home directory of the job owner is needed (for `~` or `$HOME`) but
 *         cannot be found (an error is logged), @p exp_path then holds a partial result
 */
bool
expand_path(std::string &exp_path, const char *in_path, const uint32_t job_id, const uint32_t ja_task_id,
            const char *job_name, const char *user, const char *host) {
   DENTER(TOP_LAYER);

   char *t;
   const char *s;

   exp_path.clear();

   if (in_path) {
      s = in_path;
      // a leading ~ or ~user, up to the first '/' or the end of the path (CS-3542)
      if (s[0] == '~') {
         const std::string_view after_tilde{s + 1};
         const std::string_view name = after_tilde.substr(0, after_tilde.find('/'));
         if (name.empty()) {
            if (!getHomeDir(exp_path, user)) {
               DRETURN(false);
            }
            // keep the '/', if there is one
            s++;
         } else if (name.size() > MAX_TILDE_USER_NAME_LEN) {
            // no user has such a name, the path stays as it is
            ERROR(MSG_EXECD_INVALIDUSERNAME_S, ocs_log_safe_name(name).c_str());
         } else if (getHomeDir(exp_path, std::string{name}.c_str(), ocs_log_safe_name(name).c_str())) {
            s += 1 + name.size();
         }
         // an unknown user is logged by getHomeDir(), the path stays as it is
      }
      t = strchr((char *)s, '$');
      while (t) {
         exp_path.append(s, t - s);
         s = t;
         if (!strncmp(t, "$HOME", sizeof("$HOME") - 1)) {
            if (!getHomeDir(exp_path, user)) {
               DRETURN(false);
            }
            s = t + sizeof("$HOME") - 1;
         }
         if (!strncmp(t, "$JOB_ID", sizeof("$JOB_ID") - 1)) {
            ocs::uti::append_number(exp_path, job_id);
            s = t + sizeof("$JOB_ID") - 1;
         }
         if (ja_task_id) {
            if (!strncmp(t, "$TASK_ID", sizeof("$TASK_ID") - 1)) {
               ocs::uti::append_number(exp_path, ja_task_id);
               s = t + sizeof("$TASK_ID") - 1;
            }
         }
         if (!strncmp(t, "$JOB_NAME", sizeof("$JOB_NAME") - 1)) {
            ocs::uti::sprintf_append(exp_path, "%s", job_name);
            s = t + sizeof("$JOB_NAME") - 1;
         }
         if (!strncmp(t, "$USER", sizeof("$USER") - 1)) {
            ocs::uti::sprintf_append(exp_path, "%s", user);
            s = t + sizeof("$USER") - 1;
         }
         if (!strncmp(t, "$HOSTNAME", sizeof("$HOSTNAME") - 1)) {
            ocs::uti::sprintf_append(exp_path, "%s", host);
            s = t + sizeof("$HOSTNAME") - 1;
         }
         if (*s == '$')  {
            exp_path.push_back(*s);
            s++;
         }
         t = strchr((char *)s, '$');
      }
      exp_path.append(s);
   }

   DRETURN(true);
}

/**
 * @brief Create a jatask's active job directory
 *
 * Creates the active jobs sub directory for a job array task.
 * If it already exists (because the task has been restarted)
 * and the execd is configured to keep the active job directories
 * (execd_param KEEP_ACTIVE), it is renamed to `old_name`.n, where
 * n is a number from 0 to 9. If a job is restarted more than 10 times,
 * the old active job dir will be removed and only the first 10 be kept.
 *
 * @param job the job, or an empty handle
 * @param ja_task the array task, or an empty handle
 * @param[out] err_str receives the error text, replacing its content; it is cleared first and stays empty if
 *             nothing went wrong or if @p job or @p ja_task is an empty handle. A failed removal of the old
 *             directory is only reported here, the directory is still created then.
 *
 * @return the path of the jobs/jatasks active job directory, or nullptr if the function call failed.
 *
 * @see `ocs_active_job_file_path()`, #sge_make_pe_task_active_dir
 */
const char *sge_make_ja_task_active_dir(const ocs::tom::ConstElement<ocs::tom::JB> job,
                                        const ocs::tom::ConstElement<ocs::tom::JAT> ja_task, std::string &err_str) {
   DENTER(TOP_LAYER);

   // the returned path points into this buffer, it stays valid until the next call; allocated once and never
   // destroyed, so that no destructor runs at exit(), also in a forked child (CS-3105)
   static std::string &path_buffer = *new std::string;
   const char *path;
   int result;

   err_str.clear();

   if (!job || !ja_task) {
      DRETURN(nullptr);
   }

   /* build path to active dir */
   path_buffer = ocs_active_job_file_path(job.get<JB_job_number>(), ja_task.get<JAT_task_number>(), nullptr, nullptr);
   path = path_buffer.c_str();

   /* try to create it */
   result = sge_mkdir(path, 0755, false, false);
   if (result == -1) {
      /* if it already exists and keep_active: try to rename it */
      if (errno == EEXIST && mconf_get_keep_active() != KEEP_ACTIVE_FALSE && ja_task.get<JAT_job_restarted>() > 0) {
         std::string new_path;
         int success = 0;

         for (int i = 0; i < 10; i++) {
            new_path.clear();
            ocs::uti::sprintf_append(new_path, "%s.%d", path, i);
            if (rename(path, new_path.c_str()) == 0) {
               success = 1;
               break;
            } 
         }
         
         /* if it couldn't be renamed: try to remove it */
         if (success == 0) {
            std::string error_string;

            DPRINTF("could not rename old active job dir " SFN " - removing it\n", path);

            if (ocs_rmdir(path, error_string)) {
               err_str.clear();
               ocs::uti::sprintf_append(err_str, MSG_FILE_RMDIR_SS, path, error_string.c_str());
            }
         }

         result = sge_mkdir(path, 0755, false, false);
      }
   }   

   if (result == -1) {
      /* error creating directory */
      err_str.clear();
      ocs::uti::sprintf_append(err_str, MSG_FILE_CREATEDIR_SS, path, ocs_strerror(errno));
      DRETURN(nullptr);
   }

   DRETURN(path);
}

/**
 * @brief Create a petask's active job directory
 *
 * Creates the active job sub directory for a pe task.
 *
 * @param job the job, or an empty handle
 * @param ja_task the array task, or an empty handle
 * @param pe_task the pe task, or an empty handle
 *
 * @return the path of the jobs/jatasks active job directory, or nullptr if the function call failed; a failure
 *         to create the directory is logged (the optional error buffer, which no caller passed, is gone since
 *         CS-3463)
 *
 * @see `ocs_active_job_file_path()`, #sge_make_ja_task_active_dir
 */
const char *sge_make_pe_task_active_dir(const ocs::tom::ConstElement<ocs::tom::JB> job,
                                        const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                                        const ocs::tom::ConstElement<ocs::tom::PET> pe_task) {
   DENTER(TOP_LAYER);

   // the returned path points into this buffer, it stays valid until the next call; allocated once and never
   // destroyed, so that no destructor runs at exit(), also in a forked child (CS-3105)
   static std::string &path_buffer = *new std::string;
   const char *path;

   if (!job || !ja_task || !pe_task) {
      DRETURN(nullptr);
   }

   /* build path to active dir */
   path_buffer = ocs_active_job_file_path(job.get<JB_job_number>(), ja_task.get<JAT_task_number>(),
                                          pe_task.get<PET_id>(), nullptr);
   path = path_buffer.c_str();

   /* try to create it */
   if (sge_mkdir(path, 0755, false, false) == -1) {
      /* error creating directory */
      ERROR(MSG_FILE_CREATEDIR_SS, path, ocs_strerror(errno));
      DRETURN(nullptr);
   }

   DRETURN(path);
}
