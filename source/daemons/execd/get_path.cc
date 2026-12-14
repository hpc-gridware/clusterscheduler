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
 *  Portions of this software are Copyright (c) 2023-2025 HPC-Gridware GmbH
 *
 ************************************************************************/
/*___INFO__MARK_END__*/
#include <pwd.h>
#include <cstring>
#include <cerrno>

#include "uti/sge_dstring.h"
#include "uti/sge_log.h"
#include "uti/sge_rmon_macros.h"
#include "uti/sge_spool.h"
#include "uti/sge_string.h"
#include "uti/sge_uidgid.h"
#include "uti/sge_unistd.h"

#include "sgeobj/sge_conf.h"
#include "sgeobj/sge_ja_task.h"
#include "sgeobj/sge_pe_task.h"
#include "sgeobj/sge_job.h"

#include "get_path.h"
#include "msg_execd.h"

/**
 * @brief Make a user name taken from a job path safe for a log entry
 *
 * Copies at most the first 32 characters, replaces every control character (below 0x20 and 0x7f) by '?' and
 * appends "..." if the name was cut, so that a job owner can neither forge log lines nor flood the log with a
 * long name (CS-3542).
 *
 * @param buf receives the name for the log entry
 * @param buf_size size of @p buf, at least 36 bytes
 * @param name the user name as it stands in the path, need not be terminated after @p name_len characters
 * @param name_len the length of the user name
 * @return @p buf
 */
static const char *
tilde_user_for_log(char *buf, size_t buf_size, const char *name, size_t name_len)
{
   const size_t max_logged = 32;
   const size_t len = name_len > max_logged ? max_logged : name_len;
   size_t i;

   if (buf_size < max_logged + sizeof("...")) {
      buf[0] = '\0';
      return buf;
   }
   for (i = 0; i < len; i++) {
      const unsigned char c = (unsigned char)name[i];
      buf[i] = (c < 0x20 || c == 0x7f) ? '?' : (char)c;
   }
   buf[i] = '\0';
   if (name_len > max_logged) {
      strcat(buf, "...");
   }
   return buf;
}

/**
 * @brief Append the home directory of a user to a path
 * @param dstr_exp_path the path the home directory is appended to
 * @param user the user name
 * @param log_name the name to log for @p user if it is unknown or has no home directory, or nullptr to log
 *        @p user itself; a name the job owner chose is passed through tilde_user_for_log() for it
 * @return 1 on success, 0 if the user is unknown or has no home directory (an error is logged)
 */
static int
getHomeDir(dstring *dstr_exp_path, const char *user, const char *log_name = nullptr)
{
   struct passwd *pwd;
   struct passwd pw_struct;
   char *buffer;
   int size;

   DENTER(TOP_LAYER);

   size = get_pw_buffer_size();
   buffer = sge_malloc(size);

   if (log_name == nullptr) {
      log_name = user;
   }
   pwd = sge_getpwnam_r(user, &pw_struct, buffer, size);
   if (pwd == nullptr) {
      ERROR(MSG_EXECD_INVALIDUSERNAME_S, log_name);
      sge_free(&buffer);
      DRETURN(0);
   }
   if (pwd->pw_dir == nullptr) {
      ERROR(MSG_EXECD_NOHOMEDIR_S, log_name);
      sge_free(&buffer);
      DRETURN(0);
   }

   sge_dstring_append(dstr_exp_path, pwd->pw_dir);

   sge_free(&buffer);
   DRETURN(1);
}


int sge_get_path(const char *qualified_hostname, const lList *lp, const char *cwd, const char *owner, 
                 const char *job_name, u_long32 job_number, 
                 u_long32 ja_task_number, int type,
                 char *pathstr, size_t pathstr_len) 
{
   const lListElem *ep = nullptr;
   const char *path = nullptr, *host = nullptr;
   char exp_path_buf[SGE_PATH_MAX];
   dstring dstr_exp_path;

   DENTER(TOP_LAYER);

   sge_dstring_init(&dstr_exp_path, exp_path_buf, sizeof(exp_path_buf));
   *pathstr = '\0';

   /*
    * check if there's a path for this host
    */
   ep = lGetElemHost(lp, PN_host, qualified_hostname);
   if (ep != nullptr) {
      path = expand_path(&dstr_exp_path, lGetString(ep, PN_path), job_number, ja_task_number, job_name, owner, qualified_hostname);
      host = lGetHost(ep, PN_host);
   } else {
      /* 
       * hostname: wasn't set, look for a default 
       */
      for_each_ep(ep, lp) {
         path = expand_path(&dstr_exp_path, lGetString(ep, PN_path), job_number, ja_task_number, job_name, owner, qualified_hostname);
         host = lGetHost(ep, PN_host);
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

/****** execd/fileio/sge_get_fs_path() ********************************
*  NAME
*     sge_get_fs_path() -- Retrieve the file staging host and path
*
*  SYNOPSIS
*     bool sge_get_fs_path( lList* lp, char* fs_host, char* fs_path )
*
*  FUNCTION
*     Retrieves the file staging host and path from the
*     job list element.
*
*  INPUTS
*     lList *lp        - pointer to the path sublist
*     char  *fs_host   - buffer to hold the host name
*     char  *fs_path   - buffer to hold the file path
*
*  RESULT
*     bool - Is file staging enabled for this (stdin/stdout/stderr)
*            path sublist?
*
*  EXAMPLES
*
*  NOTES
*
*  SEE ALSO
*******************************************************************************/
bool sge_get_fs_path(const lList* lp, char* fs_host, size_t fs_host_len, char* fs_path, size_t fs_path_len)
{
   const lListElem* ep;
   bool       bFileStaging=false;

   DENTER(TOP_LAYER);

   if(lp && (ep=lFirst(lp))) {
      bFileStaging = (bool)lGetBool(ep, PN_file_staging);
 
      if( bFileStaging ) {
         if(lGetHost(ep, PN_file_host)) {
            sge_strlcpy(fs_host, lGetHost(ep, PN_file_host), fs_host_len);
         }
         if(lGetString(ep, PN_path)) {
            sge_strlcpy(fs_path, lGetString(ep, PN_path), fs_path_len);
         }
      }
   }
   DRETURN(bFileStaging);
}

/**
 * @brief Expand the pseudo variables a user may put in a path
 *
 * `$HOME`, `$USER`, `$JOB_ID`, `$JOB_NAME`, `$HOSTNAME` and `$TASK_ID`, and a leading `~` as a shell expands it:
 * `~` and `~/...` give the home directory of the job owner, `~user` and `~user/...` the home directory of `user`.
 * A user name that is unknown or longer than 255 characters is logged as an error, shortened and without
 * control characters (see tilde_user_for_log()), and the path is left as it is, as a shell does. Before CS-3542
 * the user name was copied into a stack buffer without a bound, which crashed sge_execd for `~`, `~user` and long
 * names, and no `~` was ever expanded.
 *
 * @param dstr_exp_path receives the expanded path, replacing its content
 * @param in_path the path as the user gave it, or nullptr
 * @param job_id the job
 * @param ja_task_id the array task
 * @param job_name the job's name
 * @param user the job owner
 * @param host this host
 * @return the expanded path in @p dstr_exp_path; nullptr if the home directory of the job owner is needed (for
 *         `~` or `$HOME`) but cannot be found (an error is logged)
 */
const char*
expand_path(dstring *dstr_exp_path, const char *in_path, u_long32 job_id, u_long32 ja_task_id,
            const char *job_name, const char *user, const char *host)
{
   char *t;
   const char *s;
   // a user name of a leading ~user, at most 255 characters
   char tmp[256];
   // that user name as it is logged, see tilde_user_for_log()
   char log_name[40];
   
   DENTER(TOP_LAYER);

   sge_dstring_clear(dstr_exp_path);

   if (in_path) {
      s = in_path;
      // a leading ~ or ~user, up to the first '/' or the end of the path (CS-3542)
      if (s[0] == '~') {
         const char *name = s + 1;
         const size_t name_len = strcspn(name, "/");
         if (name_len == 0) {
            if (!getHomeDir(dstr_exp_path, user)) {
               DRETURN(nullptr);
            }
            // keep the '/', if there is one
            s = name;
         } else if (name_len >= sizeof(tmp)) {
            // no user has such a name, the path stays as it is
            ERROR(MSG_EXECD_INVALIDUSERNAME_S, tilde_user_for_log(log_name, sizeof(log_name), name, name_len));
         } else {
            memcpy(tmp, name, name_len);
            tmp[name_len] = '\0';
            // an unknown user is logged by getHomeDir(), the path stays as it is
            if (getHomeDir(dstr_exp_path, tmp, tilde_user_for_log(log_name, sizeof(log_name), name, name_len))) {
               s = name + name_len;
            }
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
            sge_dstring_sprintf_append(dstr_exp_path, sge_uu32, job_id);
            s = t + sizeof("$JOB_ID") - 1;
         }
         if (ja_task_id) {
            if (!strncmp(t, "$TASK_ID", sizeof("$TASK_ID") - 1)) {
               sge_dstring_sprintf_append(dstr_exp_path, sge_uu32, ja_task_id);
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

/****** execd/fileio/sge_make_ja_task_active_dir() *********************************
*  NAME
*     sge_make_ja_task_active_dir() -- create a jatask's active job directory
*
*  SYNOPSIS
*     const char* sge_make_ja_task_active_dir(const lListElem *job, 
*                                             const lListElem *ja_task, 
*                                             dstring *err_str) 
*
*  FUNCTION
*     Creates the active jobs sub directory for a job array task.
*     If it already exists (because the task has been restarted)
*     and the execd is configured to keep the active job directories
*     (execd_param KEEP_ACTIVE), it is renamed to <old_name>.n, where
*     n is a number from 0 to 9. If a job is restarted more than 10 times,
*     the old active job dir will be removed and only the first 10 be kept.
*
*  INPUTS
*     const lListElem *job     - job object
*     const lListElem *ja_task - ja task object
*     dstring *err_str         - optional buffer to hold error strings. If it is
*                                nullptr, errors are output.
*
*  RESULT
*     const char* - the path of the jobs/jatasks active job directory, or nullptr if
*                   the function call failed.
*
*  SEE ALSO
*     execd/fileio/sge_get_active_job_file_path()
*     execd/fileio/sge_make_pe_task_active_dir()
*******************************************************************************/
const char *sge_make_ja_task_active_dir(const lListElem *job, const lListElem *ja_task, dstring *err_str)
{
   static dstring path_buffer = DSTRING_INIT;
   const char *path;
   int result;


   DENTER(TOP_LAYER);
   
   if (err_str != nullptr) {
      sge_dstring_clear(err_str);
   }
   
   if (job == nullptr || ja_task == nullptr) {
      DRETURN(nullptr);
   }

   /* build path to active dir */
   path = sge_get_active_job_file_path(&path_buffer,
                                       lGetUlong(job, JB_job_number), 
                                       lGetUlong(ja_task, JAT_task_number), 
                                       nullptr, nullptr);

   /* try to create it */
   result = sge_mkdir(path, 0755, false, false);
   if (result == -1) {
      /* if it already exists and keep_active: try to rename it */
      if (errno == EEXIST && mconf_get_keep_active() != KEEP_ACTIVE_FALSE && lGetUlong(ja_task, JAT_job_restarted) > 0) {
         dstring new_path = DSTRING_INIT;
         int success = 0;

         for (int i = 0; i < 10; i++) {
            sge_dstring_sprintf(&new_path, "%s.%d", path, i);
            if (rename(path, sge_dstring_get_string(&new_path)) == 0) {
               success = 1;
               break;
            } 
         }
         
         /* if it couldn't be renamed: try to remove it */
         if (success == 0) {
            dstring error_string;
            char error_string_buffer[MAX_STRING_SIZE];

            sge_dstring_init(&error_string, error_string_buffer, sizeof(error_string_buffer));

            DPRINTF("could not rename old active job dir " SFN " - removing it\n", path);

            if (sge_rmdir(path, &error_string)) {
               if (err_str != nullptr) {
                  sge_dstring_sprintf(err_str, MSG_FILE_RMDIR_SS, path, sge_dstring_get_string(&error_string));
               } else {
                  ERROR(MSG_FILE_RMDIR_SS, path, SGE_EVENT);
                  DRETURN(nullptr);
               }
            }
         }

         sge_dstring_free(&new_path);

         result = sge_mkdir(path, 0755, false, false);
      }
   }   

   if (result == -1) {
      /* error creating directory */
      if (err_str != nullptr) {
         sge_dstring_sprintf(err_str, MSG_FILE_CREATEDIR_SS, path, strerror(errno));
      } else {
         ERROR(MSG_FILE_CREATEDIR_SS, path, strerror(errno));
      }
      DRETURN(nullptr);
   }

   DRETURN(path);
}

/****** execd/fileio/sge_make_pe_task_active_dir() *********************************
*  NAME
*     sge_make_pe_task_active_dir() -- create a petask's active job directory
*
*  SYNOPSIS
*     const char* sge_make_pe_task_active_dir(const lListElem *job, 
*                                             const lListElem *ja_task, 
*                                             const lListElem *pe_task, 
*                                             dstring *err_str) 
*
*  FUNCTION
*     Creates the active job sub directory for a pe task.
*
*  INPUTS
*     const lListElem *job     - the job object
*     const lListElem *ja_task - the ja task object
*     const lListElem *pe_task - the pe task object
*     dstring *err_str         - optional buffer to hold error strings. If it is
*                                nullptr, errors are output.
*
*  RESULT
*     const char* - the path of the jobs/jatasks active job directory, or nullptr if
*                   the function call failed.
*
*  SEE ALSO
*     execd/fileio/sge_get_active_job_file_path()
*     execd/fileio/sge_make_ja_task_active_dir()
*******************************************************************************/
const char *sge_make_pe_task_active_dir(const lListElem *job, const lListElem *ja_task, const lListElem *pe_task, dstring *err_str)
{
   static dstring path_buffer = DSTRING_INIT;
   const char *path;

   DENTER(TOP_LAYER);
  
   if(err_str != nullptr) {
      sge_dstring_clear(err_str);
   }
  
   if(job == nullptr || ja_task == nullptr || pe_task == nullptr) {
      DRETURN(nullptr);
   }

   /* build path to active dir */
   path = sge_get_active_job_file_path(&path_buffer,
                                       lGetUlong(job, JB_job_number), 
                                       lGetUlong(ja_task, JAT_task_number), 
                                       lGetString(pe_task, PET_id), 
                                       nullptr);

   /* try to create it */
   if (sge_mkdir(path, 0755, false, false) == -1) {
      /* error creating directory */
      if(err_str != nullptr) {
         sge_dstring_sprintf(err_str, MSG_FILE_CREATEDIR_SS, path, strerror(errno));
      } else {
         ERROR(MSG_FILE_CREATEDIR_SS, path, strerror(errno));
      }
      DRETURN(nullptr);
   }

   DRETURN(path);
}
