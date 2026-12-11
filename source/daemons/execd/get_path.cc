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
#include <vector>

#include "uti/ocs_string_format.h"
#include "uti/sge_dstring.h"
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

/**
 * @brief Append the home directory of a user to a path
 * @param dstr_exp_path the path the home directory is appended to
 * @param user the user name
 * @return 1 on success, 0 if the user is unknown or has no home directory (an error is logged)
 */
static int
getHomeDir(dstring *dstr_exp_path, const char *user) {
   DENTER(TOP_LAYER);

   struct passwd pw_struct;
   // buffer of sge_getpwnam_r(), pwd points into it
   std::vector<char> buffer(get_pw_buffer_size());

   const struct passwd *pwd = sge_getpwnam_r(user, &pw_struct, buffer.data(), buffer.size());
   if (pwd == nullptr) {
      ERROR(MSG_EXECD_INVALIDUSERNAME_S, user);
      DRETURN(0);
   }
   if (pwd->pw_dir == nullptr) {
      ERROR(MSG_EXECD_NOHOMEDIR_S, user);
      DRETURN(0);
   }

   sge_dstring_append(dstr_exp_path, pwd->pw_dir);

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
   char exp_path_buf[SGE_PATH_MAX];
   dstring dstr_exp_path;

   sge_dstring_init(&dstr_exp_path, exp_path_buf, sizeof(exp_path_buf));
   *pathstr = '\0';

   /*
    * check if there's a path for this host
    */
   const auto ep_pn = lp.find_first<PN_host>(ocs::tom::Host(qualified_hostname));
   if (ep_pn) {
      path = expand_path(&dstr_exp_path, ep_pn.get<PN_path>(), job_number, ja_task_number, job_name, owner,
                         qualified_hostname);
      host = ep_pn.get<PN_host>();
   } else {
      /* 
       * hostname: wasn't set, look for a default 
       */
      for (const auto ep : lp) {
         path = expand_path(&dstr_exp_path, ep.get<PN_path>(), job_number, ja_task_number, job_name, owner,
                            qualified_hostname);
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

const char *
/** @brief Expand the pseudo variables a user may put in a path
 *
 * `$HOME`, `$USER`, `$JOB_ID`, `$JOB_NAME`, `$HOSTNAME` and `$TASK_ID`.
 *
 * @param[out] dstr_exp_path receives the expanded path
 * @param in_path the path as the user gave it
 * @param job_id the job
 * @param ja_task_id the array task
 * @param job_name the job's name
 * @param user the job owner
 * @param host this host
 * @return the expanded path
 */
expand_path(dstring *dstr_exp_path, const char *in_path, uint32_t job_id, uint32_t ja_task_id,
            const char *job_name, const char *user, const char *host) {
   DENTER(TOP_LAYER);

   char *t;
   const char *s;
   char tmp[255];
   
   sge_dstring_clear(dstr_exp_path);

   if (in_path) {
      s = in_path;
      /*
      ** handle ~/ and ~username/
      */
      if (s[0] == '~') {
         t = strchr((char *)s, '/');
         strncpy(tmp, s+1, t-s+1);
         strcat(tmp, "");
         if (!strcmp(tmp, "")) {
            if (!getHomeDir(dstr_exp_path, user)) {
               DRETURN(nullptr);
            }
            s = s + 2;
         } else if (!getHomeDir(dstr_exp_path, tmp)) {
            s = t;
         }
      }
      t = strchr((char *)s, '$');
      while (t) {
         sge_dstring_nappend(dstr_exp_path, s, t-s);
         s = t;
         if (!strncmp(t, "$HOME", sizeof("$HOME") - 1)) {
            if (!getHomeDir(dstr_exp_path, user)) {
               DRETURN(nullptr);
            }
            s = t + sizeof("$HOME") - 1;
         }
         if (!strncmp(t, "$JOB_ID", sizeof("$JOB_ID") - 1)) {
            sge_dstring_sprintf_append(dstr_exp_path, sge_u32, job_id);
            s = t + sizeof("$JOB_ID") - 1;
         }
         if (ja_task_id) {
            if (!strncmp(t, "$TASK_ID", sizeof("$TASK_ID") - 1)) {
               sge_dstring_sprintf_append(dstr_exp_path, sge_u32, ja_task_id);
               s = t + sizeof("$TASK_ID") - 1;
            }
         }
         if (!strncmp(t, "$JOB_NAME", sizeof("$JOB_NAME") - 1)) {
            sge_dstring_sprintf_append(dstr_exp_path, "%s", job_name);
            s = t + sizeof("$JOB_NAME") - 1;
         }
         if (!strncmp(t, "$USER", sizeof("$USER") - 1)) {
            sge_dstring_sprintf_append(dstr_exp_path, "%s", user);
            s = t + sizeof("$USER") - 1;
         }
         if (!strncmp(t, "$HOSTNAME", sizeof("$HOSTNAME") - 1)) {
            sge_dstring_sprintf_append(dstr_exp_path, "%s", host);
            s = t + sizeof("$HOSTNAME") - 1;
         }
         if (*s == '$')  {
            sge_dstring_append_char(dstr_exp_path, *s);
            s++;
         }
         t = strchr((char *)s, '$');
      }
      sge_dstring_append(dstr_exp_path, s);
   }

   DRETURN(sge_dstring_get_string(dstr_exp_path));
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
 * @param err_str optional buffer to hold error strings. If it is nullptr, errors are output.
 *
 * @return the path of the jobs/jatasks active job directory, or nullptr if the function call failed.
 *
 * @see `ocs_active_job_file_path()`, #sge_make_pe_task_active_dir
 */
const char *sge_make_ja_task_active_dir(const ocs::tom::ConstElement<ocs::tom::JB> job,
                                        const ocs::tom::ConstElement<ocs::tom::JAT> ja_task, dstring *err_str) {
   DENTER(TOP_LAYER);

   // the returned path points into this buffer, it stays valid until the next call; allocated once and never
   // destroyed, so that no destructor runs at exit(), also in a forked child (CS-3105)
   static std::string &path_buffer = *new std::string;
   const char *path;
   int result;


   if (err_str != nullptr) {
      sge_dstring_clear(err_str);
   }
   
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
               if (err_str != nullptr) {
                  sge_dstring_sprintf(err_str, MSG_FILE_RMDIR_SS, path, error_string.c_str());
               } else {
                  ERROR(MSG_FILE_RMDIR_SS, path, error_string.c_str());
                  DRETURN(nullptr);
               }
            }
         }

         result = sge_mkdir(path, 0755, false, false);
      }
   }   

   if (result == -1) {
      /* error creating directory */
      if (err_str != nullptr) {
         sge_dstring_sprintf(err_str, MSG_FILE_CREATEDIR_SS, path, ocs_strerror(errno));
      } else {
         ERROR(MSG_FILE_CREATEDIR_SS, path, ocs_strerror(errno));
      }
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
 * @param err_str optional buffer to hold error strings. If it is nullptr, errors are output.
 *
 * @return the path of the jobs/jatasks active job directory, or nullptr if the function call failed.
 *
 * @see `ocs_active_job_file_path()`, #sge_make_ja_task_active_dir
 */
const char *sge_make_pe_task_active_dir(const ocs::tom::ConstElement<ocs::tom::JB> job,
                                        const ocs::tom::ConstElement<ocs::tom::JAT> ja_task,
                                        const ocs::tom::ConstElement<ocs::tom::PET> pe_task, dstring *err_str) {
   DENTER(TOP_LAYER);

   // the returned path points into this buffer, it stays valid until the next call; allocated once and never
   // destroyed, so that no destructor runs at exit(), also in a forked child (CS-3105)
   static std::string &path_buffer = *new std::string;
   const char *path;

   if(err_str != nullptr) {
      sge_dstring_clear(err_str);
   }
  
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
      if(err_str != nullptr) {
         sge_dstring_sprintf(err_str, MSG_FILE_CREATEDIR_SS, path, ocs_strerror(errno));
      } else {
         ERROR(MSG_FILE_CREATEDIR_SS, path, ocs_strerror(errno));
      }
      DRETURN(nullptr);
   }

   DRETURN(path);
}
